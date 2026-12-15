use serde_json::{json, Value};
use std::env;
use std::fs;
use std::io::{BufRead, BufReader, Write};
use std::path::PathBuf;
use std::process::{Child, ChildStdin, ChildStdout, Command, Stdio};
use std::sync::{Arc, Mutex};
use tauri::{AppHandle, Manager, State};

const SESSION: &str = "tauri-desktop";

#[derive(Default)]
struct AppState {
    service: Arc<Mutex<Option<GomokuService>>>,
}

struct GomokuService {
    child: Child,
    input: ChildStdin,
    output: BufReader<ChildStdout>,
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
        let input = child.stdin.take().ok_or("gomoku-service stdin 未建立")?;
        let output = child.stdout.take().ok_or("gomoku-service stdout 未建立")?;
        Ok(Self { child, input, output: BufReader::new(output) })
    }

    fn request(&mut self, request: Value) -> Result<Value, String> {
        if let Some(status) = self.child.try_wait().map_err(|error| format!("检查服务进程失败：{error}"))? {
            return Err(format!("gomoku-service 已退出，退出状态：{status}"));
        }
        let line = serde_json::to_string(&request).map_err(|error| format!("编码服务请求失败：{error}"))?;
        self.input.write_all(line.as_bytes()).map_err(|error| format!("写入服务请求失败：{error}"))?;
        self.input.write_all(b"\n").map_err(|error| format!("写入服务换行失败：{error}"))?;
        self.input.flush().map_err(|error| format!("刷新服务请求失败：{error}"))?;
        let mut response = String::new();
        let bytes = self.output.read_line(&mut response).map_err(|error| format!("读取服务响应失败：{error}"))?;
        if bytes == 0 {
            let status = self.child.try_wait().ok().flatten();
            return Err(format!("gomoku-service 已关闭输出流，退出状态：{status:?}"));
        }
        let value: Value = serde_json::from_str(response.trim_end()).map_err(|error| format!("解析服务响应失败：{error}"))?;
        if value.get("ok").and_then(Value::as_bool) == Some(false) {
            return Err(value.get("error").and_then(Value::as_str).unwrap_or("原生服务请求失败").to_owned());
        }
        Ok(value)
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
    let service_arc = Arc::clone(&state.service);
    tauri::async_runtime::spawn_blocking(move || {
        let mut slot = service_arc.lock().map_err(|_| "原生服务锁已损坏".to_owned())?;
        if slot.is_none() {
            *slot = Some(GomokuService::start(&app)?);
        }
        slot.as_mut().expect("service initialized").request(payload)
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
async fn analyze(app: AppHandle, state: State<'_, AppState>, player: i32, forbidden_root_move: Option<[i32; 2]>, temp_scale: Option<f64>) -> Result<Value, String> {
    run_service_request(app, state, json!({
        "op": "analyze", "session": SESSION, "player": player,
        "forbidden_root_move": forbidden_root_move, "temp_scale": temp_scale.unwrap_or(1.0)
    })).await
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
        .invoke_handler(tauri::generate_handler![reset, move_stone, analyze, undo, rebuild, read_records, write_records])
        .run(tauri::generate_context!())
        .expect("启动棋逢小鲸桌面应用失败");
}
