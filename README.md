<div align="center">

<img src="assets/mascot/whale_idle.png" alt="棋逢小鲸" width="148" />

# 棋逢小鲸 · Gomoku

**纯算法驱动的 C++20 五子棋 AI × 会撒娇、会悔棋的互动桌宠**

*核心算法由作者独立构思与设计，程序工程及跨平台实现由作者与大语言模型协作完成。*

![Version](https://img.shields.io/badge/version-v2.1.1-704A2A?style=flat-square)
![Engine](https://img.shields.io/badge/Engine-C%2B%2B20-00599C?style=flat-square)
![Desktop](https://img.shields.io/badge/Desktop-Tauri%20v2-24C8DB?style=flat-square)
![Android](https://img.shields.io/badge/Android-Kotlin%20%2B%20C%2B%2B%20JNI-3DDC84?style=flat-square)
![Rule](https://img.shields.io/badge/Rule-15%C3%9715%20%E6%97%A0%E7%A6%81%E6%89%8B-D5B378?style=flat-square)
![License](https://img.shields.io/badge/License-MIT-blue?style=flat-square)

[前往 Releases](https://github.com/tianhuofeidou/qifeng-xiaojing/releases) · [核心亮点](#核心亮点) · [小鲸互动桌宠](#小鲸互动桌宠) · [下载与上手](#下载与上手) · [从源码构建](#从源码构建)

</div>

---

## 界面预览

<div align="center">
<table>
  <tr>
    <td align="center" width="50%">
      <img src="assets/screenshots/desktop-light.png" alt="桌面端日间模式与小鲸 AI 辅助" /><br />
      <sub>桌面端 · 暖米白日间模式 + 小鲸 AI 军师辅助</sub>
    </td>
    <td align="center" width="50%">
      <img src="assets/screenshots/desktop-dark.png" alt="桌面端深色模式" /><br />
      <sub>桌面端 · 深色护眼模式</sub>
    </td>
  </tr>
</table>
<p>
  <img src="assets/screenshots/android-play.png" alt="Android 纯 C++ JNI 实机界面" width="260" /><br />
  <sub>Android 客户端 · 纯 C++ JNI 原生对弈与小鲸贴边探头</sub>
</p>
</div>

---

## 项目简介

**棋逢小鲸** 是一款完全离线运行的 **15×15 无禁手（黑方先行）五子棋** 对弈软件。

你的对手是一只名叫 **「小鲸」** 的互动桌宠。她会认真思考每一步棋，也会因为走错棋向你撒娇悔棋，陷入绝境时主动认输，甚至在势均力敌时向你提出和棋。

她的棋力完全来自作者原创设计的纯算法搜索引擎，无需神经网络、模型文件或云端服务；在 **v2.0.0** 中已全面迁移至 **C++20 原生内核**，并提供 **Tauri v2 独立桌面端** 与 **纯 C++ JNI Android 客户端**。

---

## v2.1.1 性能修复

- **缩短部分局面的长考。** 本版回到 v2.0.4 的搜索算法和开局库，保留 v2.1 的对弈记忆、独立辅助分析和落子中断。辅助分析会重新验证短杀，不再复用 v2.1.0 的完整战术证明树。详见[算法设计](ALGORITHM.md)。
- **小鲸专心看棋。** 思考时不再贴边探头。戳她、拖动她或打开辅助面板时，她可以立即换句回应。待确认的请求仍会保留。

## v2.1.0 更新

- **小鲸记得你们下过的棋了。** 开启对弈记忆后，她会参考过去的胜负，在前 10 手里尝试换招。记忆保存在本机，可在设置中关闭或清除。
- **多陪你下几手。** 面对不利局面，小鲸会结合连续几轮的分析和以往的交手表现，决定是否提出认输。
- **随时接手。** 军师还在分析时，你可以直接落子。旧建议会失效，悔棋和新局也不会沿用上一局面的坐标。
- **更多互动。** 新增 100 个互动场景、1,245 句台词。试试花月、浦月开局，或让小鲸当军师，教你怎么赢她。
- **战术搜索升级。** 扩展了连续冲四、活三和防守应手的搜索，更新开局库，改进跨回合复用。这部分改动已在 v2.1.1 回退。

## 核心亮点

### 1. C++20 纯算法引擎
棋逢小鲸采用作者原创设计的纯算法搜索体系，无需神经网络、模型权重或云端推理。

核心机制包括增量棋型分析、动态攻防档位、候选叫权、温度驱动搜索、五态胜负判定、跨回合续推及 VCF 续冲解杀，并支持根节点临时禁着重搜与标准 Gomocup / Piskvork 对战协议（`pbrain-gomoku`）。

> 说明：引擎中的必胜与必败仅代表当前有限搜索树能够支持的结论，不构成全盘穷举证明。  
> 📖 [深入了解棋逢小鲸的算法设计（ALGORITHM.md）](ALGORITHM.md)

### 2. 清爽对弈体验与 AI 军师
- **双主题极简棋盘**：暖米白日间配色 + 深色护眼模式，无多余调试杂项干扰；默认最新落子红点提示，可在设置中自由切换显示手数。
- **防误触开局设计**：底部正中设 **「开始」** 按钮，开局前可在状态卡一键切换 **`执黑 / 执白`** 与 **`人机 / 人人`**，执白时点击「开始」后小鲸才会落第一手。
- **AI 军师辅助**：右键小鲸（Android 端长按/菜单）展开辅助面板，可查看 **AI 推荐落子坐标、局面参考分、黑白局势优势条**，并支持一键采纳落子，人机切磋或人人摆棋复盘都顺手。
- **完整棋谱记忆与复盘**：每局自动存档，进入 **「记忆」** 可查看人机胜负平统计、小鲸好感等级，并点开任意历史对局进行进度滑块 / 逐手回放与复盘 AI 分析。

---

## 小鲸互动桌宠

<div align="center">
<table>
  <tr>
    <td align="center"><img src="assets/mascot/whale_idle.png" width="84" /><br /><sub>常态</sub></td>
    <td align="center"><img src="assets/mascot/whale_think.png" width="84" /><br /><sub>深思</sub></td>
    <td align="center"><img src="assets/mascot/whale_smug.png" width="84" /><br /><sub>得意</sub></td>
    <td align="center"><img src="assets/mascot/whale_panic.png" width="84" /><br /><sub>慌张</sub></td>
    <td align="center"><img src="assets/mascot/whale_dizzy.png" width="84" /><br /><sub>转晕</sub></td>
    <td align="center"><img src="assets/mascot/whale_peek.png" width="60" /><br /><sub>贴边探头</sub></td>
  </tr>
</table>
</div>

- **自由拖拽与互动反馈**：拖动小鲸带有流畅的弹簧钟摆动画；拖到窗口左右边缘松手会自动吸附切换为**扒墙探头**形态，拖离即切回站立；来回快速晃动会触发**蚊香眼**晕乎表情。
- **与小鲸互动**：轻点小鲸触发 Q 弹动画与傲娇吐槽（连戳会生气），桌面端右键点击、安卓端长按可调出 AI 军师面板（人机对弈时找小鲸帮着打自己还会被她调侃）。
- **5 档好感度与主动交互**：从 `Lv.1 陌生对手` 逐步培养至 `Lv.5 棋逢知己`（每日加分上限 +10，按本机 00:00 刷新）：
  - 好感越高，每局允许玩家悔棋次数越多、对玩家求和的容忍度越高（前 10 手禁和，第 11 手起结合五态判定）；
  - 小鲸会按当前局势与好感等级的性格概率，**主动弹出卡片请求悔棋**（同意后走根节点临时禁着重搜）、**绝境主动认输**或 **40 手僵持后主动求和**；
  - 台词会随好感度、时段和对局经历变化，覆盖每日问候、连胜/连败开场、局势逆转、递进吐槽、复盘与主动交互。

---

## 下载与上手

前往 [GitHub Releases](https://github.com/tianhuofeidou/qifeng-xiaojing/releases) 获取对应平台安装包：

| 平台 | 架构 / 产物说明 | 备注 |
| :--- | :--- | :--- |
| **Windows** | x64 · Tauri v2 独立桌面版 | 内置 C++20 `gomoku-service`，开箱即用 |
| **macOS** | Apple Silicon · Tauri v2 桌面应用包 | 内置 C++20 原生服务 |
| **Android** | `arm64-v8a` / `x86_64` · 纯 C++ JNI APK | 已彻底移除 Chaquopy / Python；当前为 debug 签名构建 |

> 建议下载后对照同版本 `SHA256SUMS.txt` 核验文件完整性。

---

## 仓库结构

```text
.
├── engine/                 # C++20 核心引擎、开局库数据、JSON 服务与 JNI 桥接
├── protocol/               # C++20 Gomocup/Piskvork 对战协议（pbrain-gomoku）
├── tests/                  # C++20 单元测试与协议冒烟测试
├── desktop-app/            # Tauri v2 + Rust 正式桌面客户端
├── android/                # Kotlin + Jetpack Compose + C++ JNI Android 客户端
├── assets/                 # 应用图标与 6 套小鲸定稿立绘
├── scripts/native/         # 原生编译、打包、协议冒烟与资产校验脚本
├── .github/workflows/      # CI 自动测试与三端 Release 构建工作流
├── ALGORITHM.md            # 温度驱动的选择性深度推演算法设计文档
└── CMakeLists.txt          # C++20 顶层构建配置
```

---

## 从源码构建

### 1. 构建 C++20 原生引擎并运行测试

需要 CMake ≥ 3.20、支持 C++20 的编译器（GCC / Clang / MSVC）及 Python 3（仅用于协议冒烟脚本）：

```bash
cmake -S . -B build/release -DCMAKE_BUILD_TYPE=Release
cmake --build build/release --parallel
ctest --test-dir build/release --output-on-failure
```

构建完成后可得到：
- `gomoku-service`：桌面端本地 JSON 原生服务
- `pbrain-gomoku`：Gomocup / Piskvork 标准协议引擎
- gomoku-llm-cli：面向大模型的精简终端对弈接口，只返回棋盘、着法、轮次与赛果

gomoku-llm-cli 默认由大模型执黑。它从标准输入逐行读取 MOVE <行> <列>（零基坐标），
每次落子后自动让引擎应手，并向标准输出返回一行 JSON 局面。可用
--llm-color white 让大模型执白。接口不返回候选排名、分数、五态或搜索统计。

### 2. 构建 Tauri v2 桌面端（Windows / macOS）

需要 Node.js 22+ 与 Rust 工具链：

1. 先按上方步骤编出 Release 版 `gomoku-service`，并按目标三元组复制到 `desktop-app/src-tauri/binaries/`；
2. 构建前端与独立桌面 Release：

```bash
cd desktop-app
npm ci
npm run build
cd src-tauri
cargo build --release --features custom-protocol
```

### 3. 构建 Android 纯 C++ JNI 客户端

需要 JDK 17+、Android SDK、NDK `28.2.13676358` 与 CMake `3.22.1`（详见 [android/README.md](android/README.md)）：

```bash
cd android
./gradlew :app:assembleDebug
```

---

## 开源协议

本项目采用 [MIT License](LICENSE) 开源协议。Copyright © 2026 `tianhuofeidou`。
