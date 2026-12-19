package com.example.gomoku

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Rect
import androidx.compose.ui.layout.boundsInRoot
import androidx.compose.ui.layout.onGloballyPositioned
import androidx.compose.ui.platform.LocalLifecycleOwner
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.LifecycleEventObserver
import androidx.lifecycle.viewmodel.compose.viewModel
import com.example.gomoku.theme.GomokuTheme
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import kotlin.math.roundToInt

@Composable
fun GomokuApp(model: GomokuViewModel = viewModel()) {
    val game by model.state.collectAsState()
    val records by model.records.collectAsState()
    val replay by model.replay.collectAsState()
    val prefs by model.preferences.collectAsState()
    val pet by model.pet.collectAsState()
    var page by rememberSaveable { mutableStateOf("game") }
    var assist by rememberSaveable { mutableStateOf(false) }
    var boardRect by remember { mutableStateOf<Rect?>(null) }
    val review = replay
    val stats = remember(records) { records.gameStats() }
    val lifecycleOwner = LocalLifecycleOwner.current

    DisposableEffect(lifecycleOwner) {
        val observer = LifecycleEventObserver { _, event ->
            when (event) {
                Lifecycle.Event.ON_RESUME -> model.setForeground(true)
                Lifecycle.Event.ON_PAUSE, Lifecycle.Event.ON_STOP -> model.setForeground(false)
                else -> Unit
            }
        }
        lifecycleOwner.lifecycle.addObserver(observer)
        onDispose {
            lifecycleOwner.lifecycle.removeObserver(observer)
            model.setForeground(false)
        }
    }

    fun closeAssistPanel() {
        if (assist) {
            assist = false
            model.closeAssist()
        }
    }

    fun navigate(destination: String) {
        closeAssistPanel()
        model.closeReplay()
        page = destination
        if (destination == "records") model.openRecordsPage()
    }

    BackHandler(assist || review != null || page != "game") {
        when {
            assist -> closeAssistPanel()
            review != null -> navigate("records")
            else -> navigate("game")
        }
    }

    GomokuTheme(darkTheme = prefs.dark) {
        val colors = MaterialTheme.colorScheme
        Surface(color = colors.background, contentColor = colors.onBackground) {
            Box(Modifier.fillMaxSize()) {
                Box(Modifier.fillMaxSize().safeDrawingPadding()) {
                    Column(
                        Modifier.align(Alignment.TopCenter).widthIn(max = 720.dp).fillMaxSize()
                            .padding(horizontal = 16.dp, vertical = 8.dp),
                    ) {
                        when {
                            review != null -> {
                                TopBar("棋谱复盘", { navigate("records") }, "返回记忆", { navigate("game") }, "回到对局")
                                ReplayContent(review, prefs, model)
                            }
                            page == "records" -> {
                                TopBar("记忆", { navigate("game") }, "返回", { navigate("settings") }, "设置")
                                RecordsContent(records, stats, pet, model::openReplay)
                            }
                            page == "settings" -> {
                                TopBar("设置", { navigate("game") }, "返回", { navigate("records") }, "记忆")
                                SettingsContent(game, prefs, model, pet.speech)
                            }
                            else -> {
                                TopBar("棋逢小鲸", { navigate("records") }, "记忆", { navigate("settings") }, "设置")
                                GameContent(game, stats, pet, prefs, model, onBoardBounds = { boardRect = it }) { r, c ->
                                    closeAssistPanel()
                                    model.place(r, c)
                                }
                            }
                        }
                    }
                }
                if ((page == "game" || review != null) && (prefs.showPet || (review == null && pet.pending != null))) {
                    XiaojingPet(
                        state = pet, visible = prefs.showPet, pending = pet.pending.takeIf { review == null },
                        expanded = assist,
                        onOpen = { if (!assist && pet.pending == null) { assist = true; model.openAssist() } },
                        busy = game.busy || review?.busy == true,
                        onPoke = { peek -> model.poke(peek) },
                        onShake = model::shake,
                        onDragEnd = { drop ->
                            val rect = boardRect
                            var coveredCenter = false
                            var coveredWinLine = false
                            if (rect != null && rect.width > 0f && page == "game" && review == null) {
                                val w = rect.width
                                val outer = if (prefs.showCoords) w * 0.045f else 0f
                                val inner = w - outer * 2f
                                val cell = inner / 15f
                                val pad = outer + cell / 2f
                                val cx = rect.left + pad + 7f * cell
                                val cy = rect.top + pad + 7f * cell
                                coveredCenter = cx in drop.left..(drop.left + drop.width) &&
                                    cy in drop.top..(drop.top + drop.height)
                                val line = winningLineCells(game.moves, game.winner ?: 0)
                                if (line.isNotEmpty()) {
                                    coveredWinLine = line.any { (r, c) ->
                                        val x = rect.left + pad + c * cell
                                        val y = rect.top + pad + r * cell
                                        x in drop.left..(drop.left + drop.width) &&
                                            y in drop.top..(drop.top + drop.height)
                                    }
                                }
                            }
                            model.petDragEnd(drop, coveredCenter, coveredWinLine)
                        },
                        onRespond = model::respond,
                    )
                }
            }
            if (assist && (page == "game" || review != null) && prefs.showPet && (review != null || pet.pending == null)) {
                val busy = game.busy || review?.busy == true
                AssistDialog(
                    pet = pet, suggestion = if (review != null) review.suggestion else game.suggestion,
                    evaluation = if (review != null) review.evaluation else game.evaluation,
                    canAnalyze = !busy && (review != null || model.canPlay()),
                    busy = busy, canAccept = review == null && game.suggestion != null && model.canPlay(),
                    gamePage = review == null, allowBoardTouches = review == null && game.analyzing,
                    dismiss = { closeAssistPanel() },
                    analyze = { if (review != null) model.analyzeReplay() else model.analyze() },
                    accept = { model.acceptSuggestion(); closeAssistPanel() },
                )
            }
        }
    }
}

@Composable
private fun TopBar(
    title: String, action: () -> Unit, label: String, second: () -> Unit, secondLabel: String,
) {
    Row(Modifier.fillMaxWidth().padding(bottom = 6.dp), verticalAlignment = Alignment.CenterVertically) {
        Text(title, Modifier.weight(1f), style = MaterialTheme.typography.titleLarge, fontWeight = FontWeight.Bold)
        TextButton(onClick = action, contentPadding = PaddingValues(horizontal = 8.dp)) { Text(label) }
        Text("·", color = MaterialTheme.colorScheme.secondary)
        TextButton(onClick = second, contentPadding = PaddingValues(horizontal = 8.dp)) { Text(secondLabel) }
    }
}

@Composable
internal fun WarmCard(modifier: Modifier = Modifier, content: @Composable ColumnScope.() -> Unit) {
    Surface(modifier, shape = RoundedCornerShape(14.dp), color = MaterialTheme.colorScheme.surfaceVariant,
        contentColor = MaterialTheme.colorScheme.onSurface) {
        Column(Modifier.padding(12.dp), verticalArrangement = Arrangement.spacedBy(6.dp), content = content)
    }
}

@Composable
private fun Pill(label: String, gold: Boolean = false, onClick: (() -> Unit)? = null) {
    val colors = MaterialTheme.colorScheme
    val bg = if (gold) colors.tertiaryContainer else colors.background
    val fg = if (gold) colors.onTertiaryContainer else colors.onSurface
    if (onClick != null) {
        Surface(onClick = onClick, shape = RoundedCornerShape(50), color = bg, contentColor = fg) {
            Text(label, Modifier.padding(horizontal = 10.dp, vertical = 5.dp), style = MaterialTheme.typography.labelMedium)
        }
    } else {
        Surface(shape = RoundedCornerShape(50), color = bg, contentColor = fg) {
            Text(label, Modifier.padding(horizontal = 10.dp, vertical = 5.dp), style = MaterialTheme.typography.labelMedium)
        }
    }
}

private fun side(player: Int) = if (player == 1) "黑" else "白"

@Composable
private fun ColumnScope.GameContent(
    game: GameUiState, stats: GameStats, pet: PetState, preferences: GamePreferences, model: GomokuViewModel,
    onBoardBounds: (Rect) -> Unit, onBoardTap: (Int, Int) -> Unit,
) {
    val active = model.canPlay() && game.moves.isNotEmpty()
    val status = when {
        game.winner == 0 -> "和棋"
        game.winner != null && game.mode == "ai" -> if (game.winner == game.human) "你赢了" else "小鲸获胜"
        game.winner != null -> "${side(game.winner)}方获胜"
        !game.started -> "点击下方「开始」开局"
        pet.pending != null -> when (pet.pending.type) {
            PetRequestType.UNDO -> "小鲸想悔棋，等你回应…"
            PetRequestType.RESIGN -> "小鲸想认输，等你回应…"
            PetRequestType.DRAW -> "小鲸提议和棋，等你回应…"
        }
        game.busy -> {
            if (game.dizzyHolding) "小鲸被你甩晕了，缓神中…"
            else {
                val base = when {
                    game.analyzing -> "小鲸正在分析…"
                    game.mode == "ai" && game.current != game.human -> "小鲸正在思考…"
                    else -> "处理中…"
                }
                if (game.thinkingSeconds >= XiaojingRules.THINK_TIMER_THRESHOLD_SEC) "$base (${game.thinkingSeconds}s)" else base
            }
        }
        game.mode == "ai" && game.current != game.human -> "轮到小鲸"
        game.mode == "ai" -> "轮到你落子"
        else -> "${side(game.current)}方落子"
    }
    WarmCard(Modifier.fillMaxWidth()) {
        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(6.dp)) {
            Column(Modifier.weight(1f)) {
                Text("第 ${game.moves.size + if (game.winner == null) 1 else 0} 手",
                    style = MaterialTheme.typography.headlineSmall, fontWeight = FontWeight.Bold)
                Text(status, color = MaterialTheme.colorScheme.secondary, style = MaterialTheme.typography.bodySmall)
            }
            if (game.mode == "ai") {
                Pill("你执${side(game.human)} ⇄", onClick = if (!game.busy) ({ model.switchSide(if (game.human == 1) 2 else 1) }) else null)
            } else {
                Pill("${side(game.current)}方落子")
            }
            Pill(if (game.mode == "ai") "人机对弈 ⇄" else "人人对弈 ⇄", gold = true,
                onClick = if (!game.busy) ({ model.switchMode(if (game.mode == "ai") "local" else "ai") }) else null)
        }
    }
    BoxWithConstraints(Modifier.fillMaxWidth().weight(1f).padding(vertical = 10.dp), contentAlignment = Alignment.Center) {
        BoardCanvas(
            game.board, game.moves, game.suggestion, model.canBoardInput(), preferences.dark, onBoardTap,
            Modifier.size(minOf(maxWidth, maxHeight)).onGloballyPositioned { onBoardBounds(it.boundsInRoot()) },
            showNumbers = preferences.showNumbers,
            boardTheme = preferences.boardTheme, showCoords = preferences.showCoords,
        )
    }
    game.error?.let {
        Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
            Text(it, Modifier.weight(1f), color = MaterialTheme.colorScheme.error)
            TextButton(model::clearError) { Text("关闭") }
        }
    }
    Text("你的战绩 ${stats.wins}胜 ${stats.losses}负 ${stats.draws}平 · 胜率 ${stats.rate}%",
        Modifier.align(Alignment.CenterHorizontally).padding(bottom = 5.dp),
        color = MaterialTheme.colorScheme.secondary, style = MaterialTheme.typography.bodySmall)
    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
        Action("悔棋", active, Modifier.weight(1f), model::undo)
        Action("认输", active, Modifier.weight(1f), model::resign)
        Button({ model.startGame() }, Modifier.weight(1f), enabled = !game.started && !game.busy && game.winner == null,
            shape = RoundedCornerShape(10.dp), contentPadding = PaddingValues(4.dp)) { Text("开始", maxLines = 1) }
        Action("求和", active, Modifier.weight(1f), model::offerDraw)
        Action("新局", true, Modifier.weight(1f)) { model.newGame() }
    }
}

@Composable
private fun Action(label: String, enabled: Boolean, modifier: Modifier = Modifier, onClick: () -> Unit) {
    FilledTonalButton(onClick, modifier, enabled, shape = RoundedCornerShape(10.dp),
        colors = ButtonDefaults.filledTonalButtonColors(containerColor = MaterialTheme.colorScheme.surfaceVariant,
            contentColor = MaterialTheme.colorScheme.onSurface), contentPadding = PaddingValues(4.dp)) {
        Text(label, maxLines = 1)
    }
}

@Composable
private fun SettingsContent(game: GameUiState, prefs: GamePreferences, model: GomokuViewModel, speech: String) {
    var confirmAction by remember { mutableStateOf<String?>(null) }
    var notice by remember { mutableStateOf<String?>(null) }
    Column(Modifier.verticalScroll(rememberScrollState()).padding(bottom = 16.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
        WarmCard(Modifier.fillMaxWidth()) {
            Text("对局设置（切换后自动开新局）", fontWeight = FontWeight.Bold)
            Choice("对弈模式", "人机对弈", "人人对弈", game.mode == "local", !game.busy) {
                model.newGame(if (it) "local" else "ai", game.human, silent = true)
            }
            Choice("你执哪方", "执黑", "执白", game.human == 2, !game.busy) {
                model.newGame(game.mode, if (it) 2 else 1, silent = true)
            }
        }
        WarmCard(Modifier.fillMaxWidth()) {
            Text("棋盘与音效", fontWeight = FontWeight.Bold)
            Choice("界面主题", "浅色", "深色", prefs.dark) { value -> model.setDarkTheme(value) }
            Column(verticalArrangement = Arrangement.spacedBy(4.dp)) {
                Text("棋盘样式", style = MaterialTheme.typography.bodyMedium)
                Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                    for ((key, label) in listOf("wood" to "经典木纹", "walnut" to "胡桃木", "bamboo" to "竹韵清雅")) {
                        FilterChip(
                            selected = prefs.boardTheme == key,
                            onClick = { model.setBoardTheme(key) },
                            label = { Text(label) },
                        )
                    }
                }
            }
            Choice("显示手数", "关闭", "显示", prefs.showNumbers) { value -> model.updatePreferences { it.copy(showNumbers = value) } }
            Choice("棋盘坐标", "关闭", "A-O / 1-15", prefs.showCoords) { value -> model.updatePreferences { it.copy(showCoords = value) } }
            Choice("落子音效", "静音", "开启", prefs.sound) { value -> model.updatePreferences { it.copy(sound = value) } }
            if (prefs.showPet && prefs.banter && speech.isNotEmpty()) {
                Text(speech, style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.primary)
            }
        }
        WarmCard(Modifier.fillMaxWidth()) {
            Text("小鲸桌宠", fontWeight = FontWeight.Bold)
            Choice("显示小鲸桌宠", "隐藏", "开启", prefs.showPet) { value -> model.updatePreferences { it.copy(showPet = value) } }
            Choice("开启小鲸台词", "静音", "开启", prefs.banter) { value -> model.updatePreferences { it.copy(banter = value) } }
            Choice("小鲸主动交互", "关闭", "开启", prefs.proactive) { value -> model.updatePreferences { it.copy(proactive = value) } }
            Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                Text("桌宠位置", Modifier.weight(1f), style = MaterialTheme.typography.bodyMedium)
                OutlinedButton(onClick = {
                    model.resetPetPosition()
                    notice = "已将小鲸归位到右侧屏幕边缘"
                }) { Text("归位到边缘") }
            }
        }
        WarmCard(Modifier.fillMaxWidth()) {
            Text("对弈记忆", fontWeight = FontWeight.Bold)
            Choice("允许小鲸记住我的棋风", "关闭", "开启", prefs.memoryEnabled) { value ->
                model.setMemoryEnabled(value)
            }
            Text(
                "小鲸会在本机记住人机对弈中的表现，调整前 10 手的选择和认输时机。清除记忆会保留好感度和历史棋谱。",
                color = MaterialTheme.colorScheme.secondary,
                style = MaterialTheme.typography.bodySmall,
            )
        }
        WarmCard(Modifier.fillMaxWidth()) {
            Text("数据管理", fontWeight = FontWeight.Bold)
            Text("清空类操作需要二次确认，操作不可撤销。", color = MaterialTheme.colorScheme.secondary, style = MaterialTheme.typography.bodySmall)
            DangerRow(
                label = "清除对弈记忆",
                confirming = confirmAction == "memory",
                onRequest = { confirmAction = "memory" },
                onCancel = { confirmAction = null },
                onConfirm = {
                    model.clearHiddenMemory()
                    confirmAction = null
                    notice = "已清除对弈记忆，不影响好感度与棋谱"
                },
            )
            DangerRow(
                label = "清空对局记录与战绩",
                confirming = confirmAction == "records",
                onRequest = { confirmAction = "records" },
                onCancel = { confirmAction = null },
                onConfirm = {
                    model.clearRecords()
                    confirmAction = null
                    notice = "已清空全部对局记录与战绩"
                },
            )
            DangerRow(
                label = "重置小鲸好感度",
                confirming = confirmAction == "affinity",
                onRequest = { confirmAction = "affinity" },
                onCancel = { confirmAction = null },
                onConfirm = {
                    model.resetAffinity()
                    confirmAction = null
                    notice = "已重置小鲸好感度至初始值"
                },
            )
            DangerRow(
                label = "重置全部数据与设置",
                confirming = confirmAction == "all",
                onRequest = { confirmAction = "all" },
                onCancel = { confirmAction = null },
                onConfirm = {
                    model.resetAllData()
                    confirmAction = null
                    notice = "已恢复默认设置并清空全部本地数据"
                },
            )
            notice?.let {
                Text(it, color = MaterialTheme.colorScheme.primary, style = MaterialTheme.typography.bodySmall)
            }
        }
    }
}

@Composable
private fun DangerRow(
    label: String,
    confirming: Boolean,
    onRequest: () -> Unit,
    onCancel: () -> Unit,
    onConfirm: () -> Unit,
) {
    Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(6.dp)) {
        Text(label, Modifier.weight(1f), style = MaterialTheme.typography.bodyMedium)
        if (confirming) {
            TextButton(onClick = onCancel, contentPadding = PaddingValues(horizontal = 8.dp)) { Text("取消") }
            Button(
                onClick = onConfirm,
                colors = ButtonDefaults.buttonColors(containerColor = MaterialTheme.colorScheme.error, contentColor = MaterialTheme.colorScheme.onError),
                contentPadding = PaddingValues(horizontal = 10.dp, vertical = 4.dp),
            ) { Text("确认") }
        } else {
            OutlinedButton(onClick = onRequest, contentPadding = PaddingValues(horizontal = 10.dp, vertical = 4.dp)) {
                Text("清除", color = MaterialTheme.colorScheme.error)
            }
        }
    }
}

@Composable
private fun Choice(label: String, first: String, second: String, value: Boolean, enabled: Boolean = true, change: (Boolean) -> Unit) {
    Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(6.dp)) {
        Text(label, Modifier.weight(1f), style = MaterialTheme.typography.bodyMedium)
        FilterChip(!value, { if (value) change(false) }, { Text(first) }, enabled = enabled)
        FilterChip(value, { if (!value) change(true) }, { Text(second) }, enabled = enabled)
    }
}

@Composable
private fun RecordsContent(records: List<GameRecord>, stats: GameStats, pet: PetState, open: (GameRecord) -> Unit) {
    LazyColumn(verticalArrangement = Arrangement.spacedBy(10.dp)) {
        item {
            WarmCard(Modifier.fillMaxWidth()) {
                Text("人机战绩", fontWeight = FontWeight.Bold)
                Text("${stats.wins} 胜 · ${stats.losses} 负 · ${stats.draws} 平 · 胜率 ${stats.rate}%")
            }
        }
        item { WarmCard(Modifier.fillMaxWidth()) { AffinityStrip(pet) } }
        item { Text("历史棋谱", fontWeight = FontWeight.Bold, modifier = Modifier.padding(top = 4.dp)) }
        if (records.isEmpty()) item { Text("完成一局后，棋谱会保存在这里。", color = MaterialTheme.colorScheme.secondary) }
        items(records, key = { it.id }) { record ->
            Surface(onClick = { open(record) }, shape = RoundedCornerShape(14.dp),
                color = MaterialTheme.colorScheme.surfaceVariant, modifier = Modifier.fillMaxWidth()) {
                Row(Modifier.padding(12.dp), verticalAlignment = Alignment.CenterVertically) {
                    Column(Modifier.weight(1f)) {
                        Text(if (record.mode == "ai") "人机对弈 · 你执${side(record.humanPlayer)}" else "人人对弈")
                        Text("${recordTime(record.at)} · ${record.moves.size} 手",
                            color = MaterialTheme.colorScheme.secondary, style = MaterialTheme.typography.bodySmall)
                    }
                    Pill(recordResult(record))
                }
            }
        }
    }
}

@Composable
private fun ColumnScope.ReplayContent(replay: ReplayState, prefs: GamePreferences, model: GomokuViewModel) {
    val total = replay.record.moves.size
    val listLimit = 190.dp
    BoxWithConstraints(Modifier.fillMaxWidth().weight(1f).padding(bottom = 8.dp)) {
        val boardSize = minOf(maxWidth, (maxHeight * 0.60f).coerceAtLeast(minOf(maxWidth, 230.dp)))
        Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState()),
            horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.spacedBy(8.dp)) {
            WarmCard(Modifier.fillMaxWidth()) {
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Text("${replay.step} / $total 手", Modifier.weight(1f), fontWeight = FontWeight.Bold)
                    Pill(recordResult(replay.record))
                }
            }
            BoardCanvas(
                replay.board, replay.visibleMoves, replay.suggestion, false, prefs.dark, { _, _ -> },
                Modifier.size(boardSize), showNumbers = true, boardTheme = prefs.boardTheme, showCoords = prefs.showCoords,
            )
            WarmCard(Modifier.fillMaxWidth()) {
                Slider(replay.step.toFloat(), { model.replayTo(it.roundToInt()) }, enabled = !replay.busy && total > 0,
                    valueRange = 0f..total.coerceAtLeast(1).toFloat())
                Row(horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                    Action("首手", !replay.busy && replay.step > 0, Modifier.weight(1f)) { model.replayTo(0) }
                    Action("上一步", !replay.busy && replay.step > 0, Modifier.weight(1f)) { model.replayTo(replay.step - 1) }
                    Action("下一步", !replay.busy && replay.step < total, Modifier.weight(1f)) { model.replayTo(replay.step + 1) }
                    Action("末手", !replay.busy && replay.step < total, Modifier.weight(1f)) { model.replayTo(total) }
                }
                Button(model::analyzeReplay, enabled = !replay.busy) {
                    Text(if (replay.busy) "分析中…" else "落子分析")
                }
                replay.evaluation?.let { EvaluationDetails(replay.suggestion, it) }
                replay.error?.let { Text(it, color = MaterialTheme.colorScheme.error) }
            }
            if (total > 0) WarmCard(Modifier.fillMaxWidth()) {
                Text("着法记录", fontWeight = FontWeight.Bold)
                LazyColumn(Modifier.fillMaxWidth().heightIn(max = listLimit)) {
                    items(total) { index ->
                        val move = replay.record.moves[index]
                        TextButton({ model.replayTo(index + 1) }, Modifier.fillMaxWidth(), enabled = !replay.busy) {
                            Text("第 ${index + 1} 手 · ${side(move.player)}方", Modifier.weight(1f),
                                fontWeight = if (index + 1 == replay.step) FontWeight.Bold else FontWeight.Normal)
                            Text(move.coord)
                        }
                    }
                }
            }
        }
    }
}

private fun recordResult(record: GameRecord): String = when {
    record.winner == 0 -> "和棋"
    record.mode != "ai" -> "${side(record.winner)}胜"
    record.winner == record.humanPlayer -> "胜"
    else -> "负"
}

private fun recordTime(at: Long): String = SimpleDateFormat("MM-dd HH:mm", Locale.getDefault()).format(Date(at))
