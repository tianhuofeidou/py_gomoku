# 原生迁移脚本（scripts/native）

本目录是 v1.17.0 一次性项目迁移新增的构建、打包、回归与资产校验脚本，只使用
Python 标准库；不会联网安装依赖、不会自动上传或发布 Release、不填写任何凭据。
所有脚本均从仓库根目录执行，输出默认落在 `build/native/` 与 `dist/native/`。

> 当前状态：脚本由 `ci` 角色准备，尚未由本角色编译或运行；只有集成验收（accept）
> 角色可以编译和测试。原生 C++ 与旧 Python 的算法等价性尚未由这些冒烟脚本证明。

## 脚本清单

| 脚本 | 用途 | 主要依赖 |
| --- | --- | --- |
| `build_native.py` | 配置/构建根 CMake（默认全部目标含测试，保证 `gomoku_core`、`pbrain-gomoku`、`gomoku-service` 与 CTest 可执行文件就绪） | CMake、C++ 编译器 |
| `smoke_protocol.py` | 黑盒冒烟 `pbrain-gomoku` 与 `gomoku-service` JSON 行协议 | 已构建可执行文件 |
| `package_native.py` | 把两个原生可执行文件打成平台归档并写 `SHA256SUMS.txt` | 已构建可执行文件 |
| `package_desktop.py` | 打包迁移版 `desktop/play.py` 并内嵌 `gomoku-service`；`--entry legacy` 保留旧根 `play.py` 打包（不修改 GUI） | 预装 PyInstaller；macOS 需 `sips`/`iconutil`/`ditto` |
| `build_jni.py` | 用 Android NDK 构建 `arm64-v8a`、`x86_64` JNI 共享库并可打 zip | Android NDK、CMake、Ninja |
| `run_regression.py` | Python 回归、Android 引擎同步检查、可选 CTest、可选 Node 桥接 | Python 3.14、可选 CTest/Node |
| `verify_assets.py` | 按 `SHA256SUMS.txt` 校验本地资产，可要求指定资产存在 | 无 |

## 常用命令（待 accept 执行）

```bash
# 三平台原生构建（Windows/macOS/Linux 通用）
python scripts/native/build_native.py --build-dir build/native/ci --config Release --jobs 2

# 原生协议与 JSON 服务冒烟
python scripts/native/smoke_protocol.py --build-dir build/native/ci

# 原生资产打包与校验
python scripts/native/package_native.py --build-dir build/native/ci --out-dir build/native/assets --version v1.17.0
python scripts/native/verify_assets.py --dir build/native/assets --require "gomoku-native-v1.17.0-*"

# 回归（传入构建目录时运行 CTest）
python scripts/native/run_regression.py --build-dir build/native/ci

# 桌面打包（默认 desktop/play.py，内嵌 gomoku-service；仅在已预装 PyInstaller 的环境执行）
python scripts/native/package_desktop.py --build-dir build/native/ci --out-dir build/native/desktop-assets --version v1.17.0
# 旧根 play.py 兼容打包（不内嵌服务）
python scripts/native/package_desktop.py --entry legacy --out-dir build/native/desktop-assets --version v1.17.0

# Android JNI（无 NDK 时明确失败；不自动下载 NDK）
python scripts/native/build_jni.py --build-dir build/native/android-jni --package-dir build/native/assets --version v1.17.0
```

## 退出码约定

- `0`：步骤成功；
- `1`：校验/冒烟失败或子步骤返回非零；
- `2`：参数错误、契约/清单缺失或必需文件不存在；
- `3`：目标资产已存在且未允许覆盖，或 NDK 缺失；
- `4`：构建/打包产物或依赖工具缺失；
- `5` 及以上：归档写入或清单更新等本地 I/O 失败。

## 边界

- `package_desktop.py` 默认打包 `desktop/play.py` 并内嵌 `gomoku-service`，不表示 GUI
  或桌面功能已人工验收；`--entry legacy` 只复现旧根 `play.py` 打包；
- `build_native.py` 默认构建 CMake 默认全部目标以生成 CTest 测试可执行文件，可用
  `--target` 只构建指定目标；会固定传入当前解释器作为 `GOMOKU_PYTHON`；
- `build_jni.py` 的 CMake 目标名可从根/`engine/` 的 `CMakeLists.txt` 自动发现（当前
  桥接目标为 `gomoku_bridge_jni`，仅在 Android 构建定义），也可用 `--target` 显式指定；
  配置时关闭测试目标，不会修改 `android/` 目录；
- `smoke_protocol.py` 只检查公共契约的基本行为，不比较棋力，也不证明与 Python
  版本在全部局面下等价；
- 工作流 `.github/workflows/native-ci.yml` 不包含上传/发布步骤，也不含手动触发入口。
