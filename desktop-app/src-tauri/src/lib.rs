use serde_json::{json, Value};
use std::collections::VecDeque;
use std::env;
use std::fs;
use std::io::{BufRead, BufReader, Write};
use std::path::PathBuf;
use std::process::{Child, ChildStdin, ChildStdout, Command, Stdio};
use std::sync::mpsc::{self, Sender};
use std::sync::{Arc, Mutex};
use std::thread::{self, JoinHandle};
use tauri::{AppHandle, Manager, State};

const SESSION: &str = "tauri-desktop";
const REPLAY: &str = "tauri-replay";

type ServiceResponse = Result<Value, String>;
type ResponseSender = Sender<ServiceResponse>;

struct PendingState {
    queue: VecDeque<(u64, ResponseSender)>,
    next_id: u64,
    closed: Option<String>,
}

struct SharedService {
    pending: Mutex<PendingState>,
    child: Mutex<Child>,
}

struct GomokuService {
    shared: Arc<SharedService>,
    writer: Mutex<Option<ChildStdin>>,
    reader: Mutex<Option<JoinHandle<()>>>,
}

#[derive(Default)]
struct SlotState {
    service: Option<Arc<GomokuService>>,
    closed: bool,
}

#[derive(Default)]
struct ServiceSlot {
    state: Mutex<SlotState>,
}

impl ServiceSlot {
    fn get_or_start(&self, app: &AppHandle) -> Result<Arc<GomokuService>, String> {
        let mut slot = self.state.lock().map_err(|_| "原生服务锁已损坏".to_owned())?;
        if slot.closed {
            return Err("原生服务已关闭".to_owned());
        }
        if let Some(service) = slot.service.as_ref() {
            return Ok(Arc::clone(service));
        }
        let service = Arc::new(GomokuService::start(app)?);
        slot.service = Some(Arc::clone(&service));
        Ok(service)
    }

    fn shutdown(&self) {
        let service = match self.state.lock() {
            Ok(mut slot) => {
                slot.closed = true;
                slot.service.take()
            }
            Err(_) => None,
        };
        if let Some(service) = service {
            service.shutdown();
        }
    }
}

#[derive(Default)]
struct AppState {
    service: Arc<ServiceSlot>,
    replay_service: Arc<ServiceSlot>,
    replay_lock: Arc<Mutex<()>>,
}

impl AppState {
    fn shutdown(&self) {
        self.service.shutdown();
        self.replay_service.shutdown();
    }
}

fn parse_service_response(response: &str) -> ServiceResponse {
    let value: Value = serde_json::from_str(response.trim_end()).map_err(|error| format!("解析服务响应失败：{error}"))?;
    if value.get("ok").and_then(Value::as_bool) == Some(false) {
        return Err(value.get("error").and_then(Value::as_str).unwrap_or("原生服务请求失败").to_owned());
    }
    Ok(value)
}

fn fail_all_pending(shared: &SharedService, reason: String) {
    let (message, senders): (String, Vec<ResponseSender>) = match shared.pending.lock() {
        Ok(mut pending) => {
            if pending.closed.is_none() {
                pending.closed = Some(reason);
            }
            let message = pending.closed.clone().unwrap_or_else(|| "gomoku-service 已停止".to_owned());
            let senders = pending.queue.drain(..).map(|(_, sender)| sender).collect();
            (message, senders)
        }
        Err(_) => return,
    };
    for sender in senders {
        let _ = sender.send(Err(message.clone()));
    }
}

fn reader_loop(shared: Arc<SharedService>, mut output: BufReader<ChildStdout>) {
    let mut stop_reason: Option<String> = None;
    loop {
        let mut response = String::new();
        match output.read_line(&mut response) {
            Ok(0) => {
                let status = shared.child.lock().ok().and_then(|mut child| child.try_wait().ok().flatten());
                stop_reason = Some(format!("gomoku-service 已关闭输出流，退出状态：{status:?}"));
                break;
            }
            Ok(_) => {
                let parsed = parse_service_response(&response);
                let sender = match shared.pending.lock() {
                    Ok(mut pending) => {
                        if pending.closed.is_some() {
                            break;
                        }
                        pending.queue.pop_front().map(|(_, sender)| sender)
                    }
                    Err(_) => {
                        stop_reason = Some("原生服务队列锁已损坏".to_owned());
                        break;
                    }
                };
                if let Some(sender) = sender {
                    let _ = sender.send(parsed);
                }
            }
            Err(error) => {
                stop_reason = Some(format!("读取服务响应失败：{error}"));
                break;
            }
        }
    }
    let reason = stop_reason.unwrap_or_else(|| "gomoku-service 响应读取已停止".to_owned());
    fail_all_pending(&shared, reason);
}

impl GomokuService {
    fn start(app: &AppHandle) -> Result<Self, String> {
        let executable = resolve_service(app)?;
        let mut command = Command::new(&executable);
        command.stdin(Stdio::piped()).stdout(Stdio::piped()).stderr(Stdio::inherit());
        #[cfg(windows)]
        {
            use std::os::windows::process::CommandExt;
            command.creation_flags(0x08000000);
        }
        let mut child = command
            .spawn()
            .map_err(|error| format!("启动 gomoku-service 失败（{}）：{error}", executable.display()))?;
        let input = match child.stdin.take() {
            Some(input) => input,
            None => {
                let _ = child.kill();
                let _ = child.wait();
                return Err("gomoku-service stdin 未建立".to_owned());
            }
        };
        let output = match child.stdout.take() {
            Some(output) => output,
            None => {
                drop(input);
                let _ = child.kill();
                let _ = child.wait();
                return Err("gomoku-service stdout 未建立".to_owned());
            }
        };
        let shared = Arc::new(SharedService {
            pending: Mutex::new(PendingState { queue: VecDeque::new(), next_id: 0, closed: None }),
            child: Mutex::new(child),
        });
        let reader_shared = Arc::clone(&shared);
        let reader = match thread::Builder::new()
            .name("gomoku-service-reader".to_owned())
            .spawn(move || reader_loop(reader_shared, BufReader::new(output)))
        {
            Ok(handle) => handle,
            Err(error) => {
                if let Ok(mut child) = shared.child.lock() {
                    let _ = child.kill();
                    let _ = child.wait();
                }
                return Err(format!("启动服务响应线程失败：{error}"));
            }
        };
        Ok(Self {
            shared,
            writer: Mutex::new(Some(input)),
            reader: Mutex::new(Some(reader)),
        })
    }

    fn request(&self, request: Value) -> Result<Value, String> {
        let line = serde_json::to_string(&request).map_err(|error| format!("编码服务请求失败：{error}"))?;
        let receiver = {
            let mut writer = self.writer.lock().map_err(|_| "原生服务写锁已损坏".to_owned())?;
            let (sender, receiver) = mpsc::channel();
            let id = {
                let mut pending = self.shared.pending.lock().map_err(|_| "原生服务队列锁已损坏".to_owned())?;
                if let Some(reason) = &pending.closed {
                    return Err(reason.clone());
                }
                pending.next_id = pending.next_id.wrapping_add(1);
                let id = pending.next_id;
                pending.queue.push_back((id, sender));
                id
            };
            let write_result = match writer.as_mut() {
                Some(input) => (|| -> std::io::Result<()> {
                    input.write_all(line.as_bytes())?;
                    input.write_all(b"\n")?;
                    input.flush()
                })(),
                None => Err(std::io::Error::new(std::io::ErrorKind::NotConnected, "gomoku-service stdin 已关闭")),
            };
            if let Err(error) = write_result {
                let message = format!("写入服务请求失败：{error}");
                let (pending_message, senders) = match self.shared.pending.lock() {
                    Ok(mut pending) => {
                        pending.queue.retain(|(pending_id, _)| *pending_id != id);
                        if pending.closed.is_none() {
                            pending.closed = Some(message.clone());
                        }
                        let pending_message = pending.closed.clone().unwrap_or_else(|| message.clone());
                        let senders = pending.queue.drain(..).map(|(_, sender)| sender).collect::<Vec<_>>();
                        (pending_message, senders)
                    }
                    Err(_) => (message.clone(), Vec::new()),
                };
                let _ = writer.take();
                drop(writer);
                for sender in senders {
                    let _ = sender.send(Err(pending_message.clone()));
                }
                self.kill_child();
                return Err(message);
            }
            receiver
        };
        match receiver.recv() {
            Ok(response) => response,
            Err(_) => Err("gomoku-service 响应通道已关闭".to_owned()),
        }
    }

    fn kill_child(&self) {
        if let Ok(mut child) = self.shared.child.lock() {
            let _ = child.kill();
        }
    }

    fn shutdown(&self) {
        fail_all_pending(&self.shared, "gomoku-service 已关闭".to_owned());
        self.kill_child();
        if let Ok(mut writer) = self.writer.lock() {
            let _ = writer.take();
        }
        let handle = match self.reader.lock() {
            Ok(mut reader) => reader.take(),
            Err(_) => None,
        };
        if let Some(handle) = handle {
            let _ = handle.join();
        }
        if let Ok(mut child) = self.shared.child.lock() {
            let _ = child.wait();
        }
    }
}

impl Drop for GomokuService {
    fn drop(&mut self) {
        self.shutdown();
    }
}

fn resolve_service(app: &AppHandle) -> Result<PathBuf, String> {
    let mut candidates = Vec::new();
    if let Some(path) = env::var_os("GOMOKU_SERVICE") {
        candidates.push(PathBuf::from(path));
    }
    if let Ok(resources) = app.path().resource_dir() {
        candidates.push(resources.join(service_file_name()));
        candidates.push(resources.join("binaries").join(service_file_name()));
        if let Ok(entries) = fs::read_dir(resources.join("binaries")) {
            candidates.extend(entries.filter_map(Result::ok).map(|entry| entry.path()));
        }
        if let Ok(entries) = fs::read_dir(&resources) {
            candidates.extend(entries.filter_map(Result::ok).map(|entry| entry.path()));
        }
    }
    if let Ok(executable) = env::current_exe() {
        if let Some(parent) = executable.parent() {
            candidates.push(parent.join(service_file_name()));
            candidates.push(parent.join("binaries").join(service_file_name()));
        }
    }
    let repository = PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("..").join("..");
    for base in [repository, env::current_dir().unwrap_or_default()] {
        candidates.extend([
            base.join("build/native/ci").join(service_file_name()),
            base.join("build/native/ci/Release").join(service_file_name()),
            base.join("build/native/ci/Debug").join(service_file_name()),
            base.join("build/native/Release").join(service_file_name()),
            base.join("build/native/Debug").join(service_file_name()),
            base.join("build/Release").join(service_file_name()),
            base.join("build/Debug").join(service_file_name()),
            base.join("engine/build/Release").join(service_file_name()),
        ]);
    }
    candidates.into_iter().find(|path| {
        path.is_file()
            && path.file_name().and_then(|name| name.to_str()).is_some_and(|name| {
                name == service_file_name() || name.starts_with("gomoku-service-")
            })
    }).ok_or_else(|| {
        "找不到 gomoku-service。可设置 GOMOKU_SERVICE，或先构建桌面原生服务并放入 build/native/ci。".to_owned()
    })
}

fn service_file_name() -> &'static str {
    if cfg!(windows) { "gomoku-service.exe" } else { "gomoku-service" }
}

async fn run_service_request(app: AppHandle, state: State<'_, AppState>, payload: Value) -> Result<Value, String> {
    let slot = Arc::clone(&state.service);
    tauri::async_runtime::spawn_blocking(move || {
        let service = slot.get_or_start(&app)?;
        service.request(payload)
    })
    .await
    .map_err(|error| format!("后台计算线程异常：{error}"))?
}

#[tauri::command]
async fn reset(app: AppHandle, state: State<'_, AppState>, human_player: i32) -> Result<Value, String> {
    run_service_request(app, state, json!({
        "op": "reset", "session": SESSION, "human": human_player
    })).await
}

#[tauri::command]
async fn move_stone(app: AppHandle, state: State<'_, AppState>, r: i32, c: i32, player: i32) -> Result<Value, String> {
    run_service_request(app, state, json!({
        "op": "move", "session": SESSION, "r": r, "c": c, "player": player
    })).await
}

#[tauri::command]
async fn analyze(app: AppHandle, state: State<'_, AppState>, player: i32, forbidden_root_move: Option<[i32; 2]>, temp_scale: Option<f64>, assist: Option<bool>) -> Result<Value, String> {
    run_service_request(app, state, json!({
        "op": "analyze", "session": SESSION, "player": player,
        "purpose": if assist.unwrap_or(false) { "assist" } else { "play" },
        "forbidden_root_move": forbidden_root_move, "temp_scale": temp_scale.unwrap_or(1.0)
    })).await
}

// Rebuild and analyze in one serialized replay sequence on a dedicated service instance,
// so replay work neither mixes plies nor cancels the main game's analysis.
#[tauri::command]
async fn analyze_replay(app: AppHandle, state: State<'_, AppState>, player: i32, moves: Vec<Value>) -> Result<Value, String> {
    let slot = Arc::clone(&state.replay_service);
    let replay_lock = Arc::clone(&state.replay_lock);
    tauri::async_runtime::spawn_blocking(move || {
        let _guard = replay_lock.lock().map_err(|_| "复盘服务锁已损坏".to_owned())?;
        let service = slot.get_or_start(&app)?;
        let rebuilt = service.request(json!({"op":"rebuild", "session":REPLAY, "moves":moves}))?;
        if rebuilt["ok"] != true { return Ok(rebuilt); }
        service.request(json!({"op":"analyze", "session":REPLAY, "player":player}))
    }).await.map_err(|error| format!("后台计算线程异常：{error}"))?
}

#[tauri::command]
async fn undo(app: AppHandle, state: State<'_, AppState>, human_player: i32, by: String) -> Result<Value, String> {
    run_service_request(app, state, json!({
        "op": "undo", "session": SESSION, "human": human_player, "by": by
    })).await
}

#[tauri::command]
async fn rebuild(app: AppHandle, state: State<'_, AppState>, moves: Vec<Value>) -> Result<Value, String> {
    run_service_request(app, state, json!({
        "op": "rebuild", "session": SESSION, "moves": moves
    })).await
}

#[tauri::command]
async fn cancel_search(app: AppHandle, state: State<'_, AppState>) -> Result<Value, String> {
    run_service_request(app, state, json!({
        "op": "cancel", "session": SESSION
    })).await
}

#[tauri::command]
fn read_records(app: AppHandle) -> Result<Vec<Value>, String> {
    let file = records_path(&app)?;
    if !file.is_file() { return Ok(Vec::new()); }
    let contents = fs::read_to_string(&file).map_err(|error| format!("读取棋谱失败：{error}"))?;
    serde_json::from_str(&contents).map_err(|error| format!("棋谱 JSON 格式错误：{error}"))
}

#[tauri::command]
fn write_records(app: AppHandle, records: Vec<Value>) -> Result<(), String> {
    let file = records_path(&app)?;
    let parent = file.parent().ok_or("无法确定棋谱目录")?;
    fs::create_dir_all(parent).map_err(|error| format!("创建棋谱目录失败：{error}"))?;
    let data = serde_json::to_vec_pretty(&records).map_err(|error| format!("序列化棋谱失败：{error}"))?;
    fs::write(&file, data).map_err(|error| format!("保存棋谱失败：{error}"))
}

fn records_path(app: &AppHandle) -> Result<PathBuf, String> {
    app.path().app_data_dir().map(|dir| dir.join("games.json")).map_err(|error| format!("定位本地棋谱目录失败：{error}"))
}

pub fn run() {
    tauri::Builder::default()
        .manage(AppState::default())
        .invoke_handler(tauri::generate_handler![reset, move_stone, analyze, analyze_replay, undo, rebuild, cancel_search, read_records, write_records])
        .build(tauri::generate_context!())
        .expect("启动棋逢小鲸桌面应用失败")
        .run(|app, event| {
            if matches!(event, tauri::RunEvent::Exit) {
                app.state::<AppState>().shutdown();
            }
        });
}
