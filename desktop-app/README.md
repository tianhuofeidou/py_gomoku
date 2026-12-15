# 棋逢小鲸桌面正式版

桌面正式版使用 Tauri v2 前端与 Rust 服务桥接层，Rust 启动并长期持有 C++ `gomoku-service` 子进程。界面只通过 JSON 服务协议调用重置、落子、分析、悔棋与棋局重建，不在前端实现五子棋选点算法。

## 前端开发与校验

```powershell
npm install
npm run dev
npm run build
```

前端不使用第三方 npm 依赖，`npm install --offline` 可生成锁定文件，`npm run build` 通过 Node.js 内置模块生成生产静态资源。Tauri v2 全局 API 由应用配置注入。

## 原生服务

开发时可以设置 `GOMOKU_SERVICE` 指向本机 `gomoku-service`，Rust 后端也会从仓库 `build/native/`、CMake 常见输出目录及应用资源目录自动发现服务。

打包时将对应目标平台的服务二进制放入 `src-tauri/binaries/`，文件名使用 Tauri sidecar 约定，例如 Windows x64 的 `gomoku-service-x86_64-pc-windows-msvc.exe`，由 `bundle.externalBin` 收集。当前仓库尚未安装 Rust/Cargo，因此 Rust 后端编译、Tauri 打包和 sidecar 运行仍待 rustup 安装后验证。

## 棋谱存储

完整对局记录写入 Tauri 应用数据目录下的 `games.json`，包含时间、模式、人类执子、胜负、总手数和按序的 `(r, c, player)` 落子。复盘按着法前缀重建服务棋局，并可请求原生引擎分析当前步。

根目录 `play.py` 与 `desktop/play.py` 保持原样，供本地 Tkinter 调试使用。
