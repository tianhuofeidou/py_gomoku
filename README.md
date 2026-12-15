# 棋逢小鲸

当前源码版本：**v2.0.0**。棋逢小鲸是 15×15、黑方先行的自由五子棋项目。v2.0.0 将 C++20 原生核心用于桌面与 Android 正式客户端，同时保留 Python 引擎和旧 Tkinter 界面作为源码中的参考与本地调试入口。

## v2.0.0

- C++20 原生核心引擎接入桌面、Android 服务与协议层。全量 11 个单元测试、协议测试及差分验证通过。Python 引擎和旧 Tkinter 调试界面继续保留在源码中。
- 全新 Tauri v2 独立桌面端提供暖米白与深色双主题、棋谱记录和复盘、小鲸悬浮桌宠与 6 种状态立绘、AI 辅助落子分析及参考胜率，并包含 5 档好感系统和主动悔棋、认输、求和交互。
- Android 移除 Chaquopy 和内嵌 Python，改用纯 C++ JNI。APK 体积从约 69 MB 大幅缩小，并同步桌面端 UI、小鲸桌宠、复盘与 AI 辅助能力。

## 项目结构

| 目录 | 内容 |
| --- | --- |
| `engine/`、`protocol/`、`tests/` | C++20 核心、协议/服务桥接与单元、协议及差分测试 |
| `desktop-app/` | Tauri v2 + Rust 桌面端、Web 前端与打包配置 |
| `android/` | Kotlin、Jetpack Compose 与 C++ JNI Android 客户端 |
| `gomoku/` | 保留的 Python 引擎、测试及本地工具 |
| `docs/` | 使用说明、算法参考与版本记录 |
| `.github/workflows/` | Python/C++/桌面前端 CI、三端构建与 tag 发布工作流 |

## 构建

桌面 Tauri 构建需安装 Node.js、Rust 工具链与 CMake。CI 和发布工作流先用 CMake Release 构建 `gomoku-service`，再按 Tauri sidecar 命名放入 `desktop-app/src-tauri/binaries/`，由 Tauri v2 构建 Windows 安装包或 macOS 应用包。

Android 使用 Gradle、Android SDK、NDK `28.2.13676358` 和 CMake `3.22.1` 构建 JNI APK，不运行 Chaquopy 或 Python。具体离线构建入口见 [Android 说明](android/README.md)。

Python 旧入口仅用于源码调试：

```powershell
D:\python3.14\python.exe play.py
D:\python3.14\python.exe -m unittest discover -s gomoku/tests -v
```

旧 Tkinter `play.py` 不作为 v2.0.0 桌面 Release 打包入口。正式发布资产由 GitHub Actions 按 `v*` tag 构建并发布，下载后使用同版本 `SHA256SUMS.txt` 校验。Android 当前构建 debug APK，签名验证指 debug 构建签名，不代表配置了 Android release 签名。

候选、搜索、评分与五态判定的 Python 参考设计见 [算法设计文档](docs/算法设计文档.md)，版本功能与验证记录见 [版本更新](docs/版本更新.md)。
