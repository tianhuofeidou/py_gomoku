# 棋逢小鲸 Android v2.0.0

客户端使用 Kotlin、Jetpack Compose 和 C++ JNI。`gomoku_native` 直接桥接仓库原生服务层 `gomoku::handle_json`，正式运行不包含 Chaquopy 或 Python 运行时。引擎核心唯一来源为仓库根目录 `engine/` 与 `gomoku-service` 公共 JSON 协议。

## 功能

- 人机对弈与双人摆棋，黑方先行。人机模式选执白时由小鲸先走。底部提供悔棋、认输、求和和新局。
- 对局默认以红点标记最后一手。设置可开启手数、切换主题、显示或隐藏桌宠，以及开启或静音台词。
- 小鲸桌宠可以拖动、贴边收纳和轻点互动。长按小鲸或点「AI 辅助」可查看推荐坐标、局面参考分和黑白估计胜率，也可以采纳推荐落点。
- 人机对局按好感等级处理悔棋和求和。小鲸可主动请求悔棋、认输或提议和棋，等待回应时暂停对局操作。
- 「记忆」显示人机战绩、好感等级和历史棋谱。复盘始终显示手数，可拖动进度或逐步查看，也可请求 AI 落子分析。
- 不显示五态标签、叶子评估或引擎内部调试信息。

完整对局以 JSON 保存在应用私有目录，记录时间、模式、人类执子、胜负、总手数和有序落子坐标 `(r, c, player)`。

## 本地离线构建

本机 Gradle、Android SDK、NDK 与 CMake 缓存就绪后，在 `android/` 目录运行：

```powershell
$env:ANDROID_HOME = 'D:\Android\Sdk'
\.\gradlew.bat --offline --no-daemon --max-workers=2 -Pandroid.builder.sdkDownload=false assembleDebug
```

默认 `versionCode=20000`、`versionName=2.0.0`，可用 `-PversionCode` 和 `-PversionName` 覆盖。APK 仅构建 `arm64-v8a` 与 `x86_64`，使用 NDK `28.2.13676358` 和 CMake `3.22.1`。

输出位置为 `app/build/outputs/apk/debug/app-debug.apk`。当前只生成 debug APK，正式签名发布仍由发布工作流处理。

## 旧 Python 同步

Android v2.0.0 已切换到 C++ JNI，不再生成或同步 `app/src/main/python/`。旧 Tkinter 桌面入口仍保留为本地调试界面。
