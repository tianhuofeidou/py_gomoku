package com.example.gomoku

import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.RepeatMode
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.spring
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.semantics.onClick
import androidx.compose.ui.semantics.onLongClick
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.launch
import kotlin.math.PI
import kotlin.math.abs
import kotlin.math.cos
import kotlin.math.roundToInt
import kotlin.math.sign

@Composable
internal fun XiaojingPet(
    state: PetState, visible: Boolean, pending: PetRequest?, expanded: Boolean,
    onOpen: () -> Unit, busy: Boolean, onPoke: (Boolean) -> Unit, onShake: () -> Unit,
    onDragEnd: (PetDrop) -> Unit, onRespond: (Boolean) -> Unit,
) {
    val density = LocalDensity.current
    val poke by rememberUpdatedState(onPoke)
    val shake by rememberUpdatedState(onShake)
    val dropEnd by rememberUpdatedState(onDragEnd)
    val open by rememberUpdatedState(onOpen)
    var savedX by rememberSaveable { mutableFloatStateOf(1f) }
    var savedY by rememberSaveable { mutableFloatStateOf(.58f) }
    var dock by rememberSaveable { mutableIntStateOf(1) }
    var dragging by remember { mutableStateOf(false) }
    var dizzy by remember { mutableStateOf(false) }
    val angle = remember { Animatable(0f) }
    val bounce = remember { Animatable(1f) }
    val dizzyTransition = rememberInfiniteTransition(label = "dizzyWobble")
    val dizzyPhase by dizzyTransition.animateFloat(
        initialValue = 0f,
        targetValue = 1f,
        animationSpec = infiniteRepeatable(
            animation = tween(durationMillis = 850, easing = LinearEasing),
            repeatMode = RepeatMode.Restart,
        ),
        label = "dizzyPhase",
    )
    val scope = rememberCoroutineScope()

    LaunchedEffect(state.bounce) {
        if (state.bounce != 0) {
            bounce.snapTo(.89f)
            bounce.animateTo(1f, spring(dampingRatio = .34f, stiffness = 440f))
        }
    }

    LaunchedEffect(state.resetDockSeq) {
        if (state.resetDockSeq > 0) {
            dock = 1
            savedX = 1f
            savedY = .58f
        }
    }

    val safeInsets = WindowInsets.safeDrawing.asPaddingValues()
    BoxWithConstraints(Modifier.fillMaxSize()) {
        if (!visible) {
            pending?.let {
                RequestCard(it, busy, onRespond, Modifier.align(Alignment.TopCenter).padding(top = safeInsets.calculateTopPadding() + 60.dp).widthIn(max = 290.dp))
            }
            return@BoxWithConstraints
        }
        val petWidth = 96.dp
        val petHeight = 126.dp
        val width = maxWidth
        val height = maxHeight
        val safeTop = safeInsets.calculateTopPadding()
        val safeBottom = safeInsets.calculateBottomPadding()
        val travelX = with(density) { (width - petWidth).coerceAtLeast(1.dp).toPx() }
        val travelY = with(density) { (height - safeTop - safeBottom - petHeight - 56.dp).coerceAtLeast(1.dp).toPx() }
        val top = with(density) { (safeTop + 48.dp).toPx() }
        val x = if (dock == -1) 0f else if (dock == 1) travelX else savedX * travelX
        val y = top + savedY * travelY
        val left = x < travelX / 2
        val peek = !dragging && dock != 0 && !expanded && pending == null && state.mood == PetMood.IDLE
        val peekNow by rememberUpdatedState(peek)
        val sprite = when {
            dizzy || state.mood == PetMood.DIZZY -> R.drawable.whale_dizzy
            peek -> R.drawable.whale_peek
            state.mood == PetMood.THINK -> R.drawable.whale_think
            state.mood == PetMood.SMUG -> R.drawable.whale_smug
            state.mood == PetMood.PANIC -> R.drawable.whale_panic
            else -> R.drawable.whale_idle
        }

        val bubbleWidth = minOf(width - 16.dp, 255.dp)
        val bubbleX = with(density) {
            (x + if (left) 4.dp.toPx() else petWidth.toPx() - bubbleWidth.toPx())
                .coerceIn(0f, (width - bubbleWidth).toPx())
        }
        var bubbleHeight by remember { mutableIntStateOf(0) }
        val bubbleY = (y - bubbleHeight - with(density) { 6.dp.toPx() }).coerceAtLeast(with(density) { safeTop.toPx() })
        val bubble = Modifier.offset { IntOffset(bubbleX.roundToInt(), bubbleY.roundToInt()) }
            .width(bubbleWidth).onSizeChanged { bubbleHeight = it.height }
        if (pending != null) {
            RequestCard(pending, busy, onRespond, bubble)
        } else if (state.mood == PetMood.THINK && !dragging && state.speech.isEmpty()) {
            val thinkX = with(density) {
                (x + if (left) 12.dp.toPx() else petWidth.toPx() - 78.dp.toPx())
                    .coerceIn(8.dp.toPx(), (width - 78.dp).toPx())
            }
            val thinkY = (y - with(density) { 36.dp.toPx() }).coerceAtLeast(with(density) { safeTop.toPx() })
            ThinkBubble(Modifier.offset { IntOffset(thinkX.roundToInt(), thinkY.roundToInt()) })
        } else if (state.speech.isNotEmpty() && !dragging) {
            Surface(bubble, color = MaterialTheme.colorScheme.surface, shape = RoundedCornerShape(13.dp), shadowElevation = 4.dp) {
                Text(state.speech, Modifier.padding(horizontal = 12.dp, vertical = 9.dp),
                    style = MaterialTheme.typography.bodySmall)
            }
        }

        val isDizzy = !dragging && (dizzy || state.mood == PetMood.DIZZY)
        val wobble = if (isDizzy) -cos(dizzyPhase * (2f * PI.toFloat())) else 0f
        val wobbleX = with(density) { wobble * 2.dp.toPx() }
        Box(Modifier.offset { IntOffset(x.roundToInt(), y.roundToInt()) }.size(petWidth, petHeight)) {
            Image(
                painterResource(sprite), contentDescription = "小鲸",
                alignment = if (peek) Alignment.CenterEnd else Alignment.BottomCenter,
                modifier = Modifier.fillMaxSize()
                    .semantics {
                        onClick("戳小鲸") { poke(peekNow); true }
                        onLongClick("小鲸 AI 辅助") { open(); true }
                    }
                    .pointerInput(travelX, travelY) {
                        val distance = 6.dp.toPx()
                        val fling = 14.dp.toPx()
                        val dockDistance = 32.dp.toPx()
                        awaitEachGesture {
                            val down = awaitFirstDown()
                            val hold = PetHold(down.uptimeMillis, viewConfiguration.longPressTimeoutMillis)
                            var startX = if (dock == -1) 0f else if (dock == 1) travelX else savedX * travelX
                            var startY = savedY * travelY
                            var direction = 0f
                            var shakes = 0
                            var longPress = false
                            try {
                                while (true) {
                                    val event = if (dragging || longPress) awaitPointerEvent() else {
                                        val remaining = hold.remaining(android.os.SystemClock.uptimeMillis())
                                        if (remaining <= 0L) null else withTimeoutOrNull(remaining) { awaitPointerEvent() }
                                    }
                                    if (event == null) {
                                        longPress = true
                                        open()
                                        continue
                                    }
                                    val change = event.changes.firstOrNull { it.id == down.id } ?: break
                                    if (!dragging && !longPress && hold.remaining(change.uptimeMillis) == 0L) {
                                        longPress = true
                                        open()
                                    }
                                    if (!change.pressed) {
                                        change.consume()
                                        if (!dragging && !longPress) poke(peekNow)
                                        break
                                    }
                                    if (longPress) continue
                                    val delta = change.position - down.position
                                    if (!dragging && delta.getDistance() < distance) continue
                                    dragging = true
                                    dock = 0
                                    val step = change.position - change.previousPosition
                                    startX = (startX + step.x).coerceIn(0f, travelX)
                                    startY = (startY + step.y).coerceIn(0f, travelY)
                                    savedX = startX / travelX
                                    savedY = startY / travelY
                                    if (abs(step.x) > fling) {
                                        val next = step.x.sign
                                        if (direction != 0f && direction != next) shakes += 2
                                        else if (abs(step.x) > 26.dp.toPx()) shakes++
                                        direction = next
                                        dizzy = shakes >= 6
                                    }
                                    scope.launch { angle.animateTo((-step.x / density.density * .65f).coerceIn(-18f, 18f), tween(75)) }
                                    change.consume()
                                }
                            } finally {
                                if (dragging) {
                                    dock = when {
                                        startX <= dockDistance -> -1
                                        startX >= travelX - dockDistance -> 1
                                        else -> 0
                                    }
                                    val finalDock = dock
                                    val wasDizzy = dizzy
                                    val finalX = when (finalDock) {
                                        -1 -> 0f
                                        1 -> travelX
                                        else -> savedX * travelX
                                    }
                                    val finalY = top + savedY * travelY
                                    val pw = with(density) { petWidth.toPx() }
                                    val ph = with(density) { petHeight.toPx() }
                                    if (wasDizzy) shake()
                                    dragging = false
                                    dizzy = false
                                    scope.launch { angle.animateTo(0f, spring(dampingRatio = .45f)) }
                                    dropEnd(PetDrop(finalX, finalY, pw, ph, finalDock, wasDizzy))
                                }
                            }
                        }
                    }
                    .graphicsLayer {
                        rotationZ = if (peek) 0f else angle.value + wobble * 4.5f
                        translationX = wobbleX
                        scaleX = (if (peek && dock == -1) -1 else 1) * bounce.value
                        scaleY = 2f - bounce.value
                    },
            )
            if (pending == null && !dragging) {
                Surface(
                    onClick = onOpen,
                    modifier = Modifier.align(Alignment.BottomCenter).offset(y = 14.dp),
                    shape = RoundedCornerShape(50),
                    color = MaterialTheme.colorScheme.surface,
                    shadowElevation = 3.dp,
                ) {
                    Text(
                        "AI 辅助",
                        Modifier.padding(horizontal = 8.dp, vertical = 3.dp),
                        style = MaterialTheme.typography.labelSmall,
                        color = MaterialTheme.colorScheme.primary,
                    )
                }
            }
        }
    }
}

@Composable
private fun RequestCard(request: PetRequest, busy: Boolean, respond: (Boolean) -> Unit, modifier: Modifier) {
    val (title, acceptLabel, rejectLabel) = when (request.type) {
        PetRequestType.UNDO -> Triple("小鲸请求悔棋", "同意悔棋", "拒绝")
        PetRequestType.RESIGN -> Triple("小鲸请求认输", "接受认输", "不许投降")
        PetRequestType.DRAW -> Triple("小鲸提议和棋", "同意和棋", "继续下")
    }
    Surface(modifier, color = MaterialTheme.colorScheme.surface, shape = RoundedCornerShape(14.dp), shadowElevation = 5.dp) {
        Column(Modifier.padding(12.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
            Text(title, fontWeight = FontWeight.Bold)
            Text(request.text, style = MaterialTheme.typography.bodyMedium)
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                Button({ respond(true) }, enabled = !busy) { Text(acceptLabel) }
                OutlinedButton({ respond(false) }, enabled = !busy) { Text(rejectLabel) }
            }
        }
    }
}

@Composable
internal fun AffinityStrip(pet: PetState) {
    val tier = pet.level
    Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
            Text("Lv.${tier.number} ${tier.name}", fontWeight = FontWeight.Bold)
            Text("好感 ${pet.points}")
        }
        LinearProgressIndicator(progress = { pet.points / 100f }, modifier = Modifier.fillMaxWidth(),
            color = MaterialTheme.colorScheme.primary, trackColor = MaterialTheme.colorScheme.outline)
    }
}

@Composable
internal fun EvaluationDetails(move: Move?, evaluation: PositionEvaluation?) {
    val black = evaluation?.blackWinRate ?: 50
    WarmCard(Modifier.fillMaxWidth()) {
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
            Text("AI 落子推荐")
            Text(move?.coord ?: "未分析", fontWeight = FontWeight.Bold)
        }
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
            Text("局面参考分")
            Text(evaluation?.summary ?: "—", fontWeight = FontWeight.Bold)
        }
        LinearProgressIndicator(progress = { black / 100f },
            modifier = Modifier.fillMaxWidth().height(8.dp).clip(RoundedCornerShape(50)),
            color = Color(0xFF383430), trackColor = Color(0xFFE9DFD4))
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
            Text("黑方估计 $black%", style = MaterialTheme.typography.bodySmall)
            Text("白方估计 ${100 - black}%", style = MaterialTheme.typography.bodySmall)
        }
    }
}

@Composable
private fun ThinkBubble(modifier: Modifier = Modifier) {
    val transition = rememberInfiniteTransition(label = "thinkDots")
    val phase by transition.animateFloat(
        initialValue = 0f,
        targetValue = 3f,
        animationSpec = infiniteRepeatable(
            animation = tween(durationMillis = 1050, easing = LinearEasing),
            repeatMode = RepeatMode.Restart,
        ),
        label = "phase",
    )
    Surface(
        modifier = modifier,
        color = MaterialTheme.colorScheme.surface,
        shape = RoundedCornerShape(50),
        shadowElevation = 4.dp,
    ) {
        Row(
            Modifier.padding(horizontal = 12.dp, vertical = 7.dp),
            horizontalArrangement = Arrangement.spacedBy(6.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            for (i in 0..2) {
                val dist = abs(phase - i).coerceAtMost(abs(phase - i - 3f)).coerceAtMost(abs(phase - i + 3f))
                val active = (1f - dist).coerceIn(0f, 1f)
                Box(
                    Modifier
                        .size(7.dp)
                        .graphicsLayer {
                            translationY = -active * 4f
                            alpha = 0.35f + active * 0.65f
                        }
                        .clip(CircleShape)
                        .background(Color(0xFF4C80F1))
                )
            }
        }
    }
}

@Composable
internal fun AssistDialog(
    pet: PetState, suggestion: Move?, evaluation: PositionEvaluation?, canAnalyze: Boolean, busy: Boolean,
    canAccept: Boolean, gamePage: Boolean, allowBoardTouches: Boolean = false,
    dismiss: () -> Unit, analyze: () -> Unit, accept: () -> Unit,
) {
    val backdropInteraction = remember { MutableInteractionSource() }
    val cardInteraction = remember { MutableInteractionSource() }
    val container = Modifier
        .fillMaxSize()
        .background(Color.Black.copy(alpha = 0.14f))
        .safeDrawingPadding()
        .padding(horizontal = 14.dp, vertical = 54.dp)
    val backdrop = if (allowBoardTouches) container else container.clickable(
        interactionSource = backdropInteraction, indication = null, onClick = dismiss,
    )
    Box(backdrop) {
        Surface(
            Modifier
                .align(Alignment.TopEnd)
                .widthIn(max = 310.dp)
                .clickable(interactionSource = cardInteraction, indication = null, onClick = {}),
            shape = RoundedCornerShape(16.dp),
            color = MaterialTheme.colorScheme.surface,
            shadowElevation = 8.dp,
        ) {
            Column(Modifier.verticalScroll(rememberScrollState()).padding(14.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                    Text("小鲸 AI 辅助", Modifier.weight(1f), fontWeight = FontWeight.Bold)
                    TextButton(dismiss) { Text("关闭") }
                }
                AffinityStrip(pet)
                EvaluationDetails(suggestion, evaluation)
                Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                    Button(analyze, enabled = canAnalyze) { Text(if (busy) "分析中…" else "落子分析") }
                    if (gamePage) OutlinedButton(accept, enabled = canAccept) { Text("采纳落子") }
                }
            }
        }
    }
}
