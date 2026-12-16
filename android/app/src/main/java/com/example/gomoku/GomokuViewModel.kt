package com.example.gomoku

import android.app.Application
import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioTrack
import android.util.AtomicFile
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import com.example.gomoku.XiaojingDialogue as Lines
import com.example.gomoku.XiaojingRules as Rules
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.asStateFlow
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.text.SimpleDateFormat
import java.util.Calendar
import java.util.Date
import java.util.Locale
import java.util.UUID
import kotlin.math.abs
import kotlin.math.exp
import kotlin.math.floor
import kotlin.random.Random

class GomokuViewModel(application: Application) : AndroidViewModel(application) {
    private val file = AtomicFile(File(application.filesDir, "gomoku-v2-state.json"))
    private val main = "android-main"
    private val review = "android-replay"
    private val game = MutableStateFlow(GameUiState())
    val state = game.asStateFlow()
    private val history = MutableStateFlow<List<GameRecord>>(emptyList())
    val records = history.asStateFlow()
    private val replayPage = MutableStateFlow<ReplayState?>(null)
    val replay = replayPage.asStateFlow()
    private val prefs = MutableStateFlow(GamePreferences())
    val preferences = prefs.asStateFlow()
    private val whale = MutableStateFlow(PetState())
    val pet = whale.asStateFlow()

    private var ready = false
    private var activeJob: Job? = null
    private var generation = 0L
    private var needsNativeSync = false
    private var dialogue = DialogueHistory()
    private var speech: Job? = null
    private var pokeCount = 0
    private var dailyGain = 0
    private var gainDay = ""
    private var greetingDay = ""
    private var replayDay = ""
    private var replayRewards = 0
    private var previousAi: PositionEvaluation? = null
    private val rolled = mutableSetOf<String>()
    private var undoCount = 0
    private var drawOffers = 0
    private var flatStreak = 0
    private var usedAssist = false
    private var zone = 0
    private var stage = 0
    private var lastBanter = -10
    private val level get() = whale.value.level

    init {
        act("初始化失败") {
            load()
            if (game.value.moves.isNotEmpty() || game.value.winner != null) {
                game.value = game.value.copy(started = true)
            }
            reset(main, game.value.human)
            restore(main, game.value.moves)
            ready = true
            if (game.value.started && aiTurn() && whale.value.pending == null) ai()
            greet()
        }
    }

    fun newGame(mode: String = game.value.mode, human: Int = game.value.human, silent: Boolean = false) {
        val gen = ++generation
        activeJob?.cancel()
        activeJob = null
        speech?.cancel()
        needsNativeSync = true
        game.value = GameUiState(mode = mode, human = human, started = false, busy = false, thinkingSeconds = 0)
        whale.value = whale.value.copy(pending = null, mood = PetMood.IDLE, speech = "")
        previousAi = null
        rolled.clear()
        undoCount = 0
        drawOffers = 0
        flatStreak = 0
        usedAssist = false
        zone = 0
        stage = 0
        lastBanter = -10
        ready = true
        save()
        viewModelScope.launch {
            try {
                reset(main, human)
                if (gen == generation) needsNativeSync = false
            } catch (_: Exception) {
                // 若旧搜索尚未释放锁或被取消，后续开局前会由 needsNativeSync 自动补做 reset
            }
        }
    }

    fun startGame() {
        val cur = game.value
        if (!ready || cur.busy || cur.started || cur.winner != null) return
        act("开局失败") {
            if (needsNativeSync) {
                reset(main, cur.human)
                needsNativeSync = false
            }
            game.value = game.value.copy(started = true)
            if (aiTurn()) ai()
            else if (cur.mode == "ai") newGameLine()
        }
    }

    fun resetPetPosition() {
        whale.value = whale.value.copy(resetDockSeq = whale.value.resetDockSeq + 1)
    }

    fun clearRecords() {
        history.value = emptyList()
        save()
    }

    fun resetAffinity() {
        dailyGain = 0
        gainDay = ""
        greetingDay = ""
        replayDay = ""
        replayRewards = 0
        dialogue = DialogueHistory()
        whale.value = whale.value.copy(points = Rules.INITIAL_AFFINITY)
        save()
    }

    fun resetAllData() {
        history.value = emptyList()
        dailyGain = 0
        gainDay = ""
        greetingDay = ""
        replayDay = ""
        replayRewards = 0
        dialogue = DialogueHistory()
        prefs.value = GamePreferences()
        whale.value = whale.value.copy(
            points = Rules.INITIAL_AFFINITY,
            resetDockSeq = whale.value.resetDockSeq + 1,
        )
        newGame("ai", 1, silent = true)
    }

    fun updatePreferences(change: (GamePreferences) -> GamePreferences) {
        prefs.value = change(prefs.value)
        if (!prefs.value.banter || !prefs.value.showPet) whale.value = whale.value.copy(speech = "")
        save()
    }

    fun canPlay(): Boolean = game.value.let {
        ready && it.started && !it.busy && it.winner == null && whale.value.pending == null && !aiTurn()
    }

    fun place(r: Int, c: Int) {
        val before = game.value
        if (!before.started && before.winner == null && !before.busy) {
            speak(
                listOf(
                    "还没点下面「开始」就想偷跑落子呀？",
                    "先点下方正中的「开始」按钮再落子哦～",
                    "别急别急，点一下底部的「开始」就可以开局啦！",
                ),
                if (level.number <= 2) PetMood.SMUG else PetMood.IDLE,
            )
            bounce()
            return
        }
        if (!canPlay() || before.moves.any { it.r == r && it.c == c }) return
        act("落子失败") {
            if (needsNativeSync) {
                reset(main, before.human)
                restore(main, before.moves)
                needsNativeSync = false
            }
            val move = Move(r, c, before.current)
            commit(move)
            if (before.mode == "ai" && before.suggestion == move) usedAssist = true
            drawOffers = 0
            if (game.value.winner != null) naturalEnd(false)
            else if (aiTurn()) {
                save()
                ai()
            }
        }
    }

    fun acceptSuggestion() {
        game.value.suggestion?.let { place(it.r, it.c) }
    }

    fun analyze() {
        if (!canPlay()) return
        act("分析失败") {
            val ev = evaluate(main, game.value.current)
            game.value = game.value.copy(suggestion = ev.move, evaluation = ev)
            val local = game.value.mode != "ai"
            speak(when {
                local -> Lines.analyzeLocal
                level.number >= 4 -> Lines.analyzeHigh
                level.number <= 2 -> Lines.analyzeLow
                else -> Lines.analyzeMid
            }, if (!local && level.number >= 4) PetMood.IDLE else PetMood.SMUG,
                values = arrayOf("coord" to (ev.move?.coord ?: "—")))
        }
    }

    fun undo() {
        if (!actionAllowed()) return
        val before = game.value
        act("悔棋失败") {
            if (before.mode == "ai" && undoCount >= level.maxUndos) {
                affinity(-1)
                speak(Lines.undoLimit, PetMood.SMUG, values = arrayOf("undos" to undoCount))
                bounce()
                return@act
            }
            val by = if (before.mode == "ai") "human" else "last"
            applyBoard(native { NativeBridge.undo(main, before.human, by) })
            if (before.moves == game.value.moves) return@act
            if (previousAi?.move !in game.value.moves) previousAi = null
            undoCount++
            game.value = game.value.copy(evaluation = null)
            if (before.mode == "ai") {
                if (undoCount >= 3) affinity(-1)
                when {
                    level.number >= 4 -> speak(Lines.undoHigh)
                    undoCount == 1 -> speak(Lines.undoFirst, PetMood.SMUG)
                    else -> speak(Lines.undoAgain, PetMood.PANIC)
                }
            }
        }
    }

    fun offerDraw() {
        if (!actionAllowed()) return
        act("求和失败") {
            val before = game.value
            if (before.mode != "ai") {
                finish(0, 0)
                return@act
            }
            drawOffers++
            if (before.moves.size < Rules.MIN_DRAW_PLY) {
                denyDraw(Lines.drawEarly)
                return@act
            }
            val ev = evaluate(main, before.current)
            game.value = game.value.copy(evaluation = ev)
            val accepted = when (ev.aiState) {
                1 -> false
                -1 -> true
                2 -> ev.aiAdvantage <= level.drawThreshold * 0.5
                -2 -> ev.aiAdvantage <= level.drawThreshold * 1.5
                else -> ev.aiAdvantage <= level.drawThreshold
            }
            if (!accepted) {
                denyDraw(Lines.drawRejected)
                return@act
            }
            finish(0, if (before.moves.size >= Rules.DRAW_REWARD_PLY) 2 else 0)
            if (ev.aiAdvantage < -80 || ev.aiState == -1) speak(Lines.drawRelief, PetMood.PANIC)
            else speak(Lines.drawEven)
        }
    }

    private fun denyDraw(lines: List<String>) {
        if (drawOffers >= 2) affinity(-1)
        speak(lines, PetMood.SMUG)
        bounce()
    }

    fun resign() {
        if (!actionAllowed()) return
        act("认输失败") {
            val before = game.value
            val early = before.moves.size < Rules.SHORT_RESIGN_PLY
            val resigning = if (before.mode == "ai") before.human else before.current
            finish(3 - resigning, if (early) -1 else 1)
            if (before.mode == "ai") {
                if (early) speak(Lines.resignEarly, PetMood.PANIC, 4800)
                else speak(Lines.resignNormal, PetMood.SMUG, 4800)
            }
        }
    }

    fun respond(accepted: Boolean) {
        val request = whale.value.pending ?: return
        act("处理小鲸请求失败") {
            val high = level.number >= 4
            when {
                request.type == PetRequestType.DRAW && accepted -> {
                    finish(0, 1)
                    speak(if (high) Lines.drawYesHigh else Lines.drawYes, duration = 4800)
                }
                request.type == PetRequestType.DRAW -> {
                    commitAi(request.evaluation, false)
                    speak(if (high) Lines.drawNoHigh else Lines.drawNo, PetMood.SMUG)
                }
                accepted -> retryAi(request.evaluation, high)
                else -> {
                    commitAi(request.evaluation, false)
                    speak(if (high) Lines.undoNoHigh else Lines.undoNo, PetMood.PANIC)
                }
            }
            whale.value = whale.value.copy(pending = null)
        }
    }

    private suspend fun retryAi(original: PositionEvaluation, high: Boolean) {
        val snapshot = game.value
        val old = checkNotNull(previousAi?.move) { "缺少上一手落点" }
        val retry = try {
            val undone = native { NativeBridge.undo(main, snapshot.human, "ai") }
            check(undone.getJSONArray("moves").length() == snapshot.moves.size - 2) { "主动悔棋未退回两手" }
            evaluate(main, old.player, old.r to old.c, Rules.UNDO_TEMP_SCALE).also { ev ->
                val move = checkNotNull(ev.move) { "没有替代走法" }
                check(!ev.noAlternative && move != old) { "没有合法替代走法" }
                commit(move)
            }
        } catch (error: Exception) {
            if (error is CancellationException) throw error
            restore(main, snapshot.moves)
            game.value = snapshot
            commitAi(original, false)
            speak(Lines.undoFallback, PetMood.PANIC, 4400)
            return
        }
        previousAi = retry
        flatStreak = 0
        affinity(2)
        game.value = game.value.copy(evaluation = retry)
        if (game.value.winner != null) naturalEnd(true)
        else {
            speak(if (high) Lines.undoYesHigh else Lines.undoYes, if (high) PetMood.IDLE else PetMood.SMUG, 4800)
            bounce()
        }
    }

    private suspend fun ai() {
        val before = game.value
        val ev = evaluate(main, before.current)
        game.value = game.value.copy(evaluation = ev)
        val tier = level
        val ply = before.moves.size
        if (prefs.value.proactive && ev.hasValidScore && ev.move != null) {
            val prev = previousAi
            if (ply >= Rules.MIN_AI_UNDO_PLY && prev?.hasOtherNonLosingCandidate == true &&
                prev.move == before.moves.getOrNull(ply - 2) &&
                ((prev.aiState == 1 || prev.aiAdvantage >= 0) && ev.aiState == -1 ||
                    prev.aiAdvantage - ev.aiAdvantage >= Rules.UNDO_DROP && ev.aiAdvantage <= Rules.UNDO_LOW) &&
                roll("undo", tier.undoProbability)
            ) {
                ask(PetRequestType.UNDO, ev, if (tier.number >= 4) Lines.undoAskHigh else Lines.undoAsk, PetMood.PANIC)
                return
            }
            if (ply >= Rules.MIN_AI_RESIGN_PLY && ev.allCandidatesChecked && ev.allCandidatesLosing &&
                roll("resign", tier.resignProbability)
            ) {
                finish(before.human, 4)
                speak(when {
                    tier.number <= 2 -> Lines.aiResignLow
                    tier.number >= 4 -> Lines.aiResignHigh
                    else -> Lines.aiResignMid
                }, PetMood.PANIC, 5200)
                return
            }
            flatStreak = if (ev.aiState == 0 && ev.aiAdvantage in Rules.DRAW_RANGE) flatStreak + 1 else 0
            if (ply >= Rules.MIN_AI_DRAW_PLY && flatStreak >= Rules.DRAW_STREAK && roll("draw", tier.drawProbability)) {
                ask(PetRequestType.DRAW, ev, if (tier.number >= 4) Lines.drawAskHigh else Lines.drawAsk, PetMood.IDLE)
                return
            }
        }
        commitAi(ev)
    }

    private fun roll(action: String, probability: Double) = rolled.add(action) && Random.nextDouble() < probability

    private fun ask(type: PetRequestType, ev: PositionEvaluation, lines: List<String>, mood: PetMood) {
        mood(mood)
        whale.value = whale.value.copy(pending = PetRequest(type, ev, dialogue.pick(lines)))
        bounce()
    }

    private suspend fun commitAi(ev: PositionEvaluation, banter: Boolean = true) {
        commit(checkNotNull(ev.move) { "引擎未返回合法落点" })
        val previous = previousAi?.aiAdvantage ?: 0
        previousAi = ev
        if (game.value.winner != null) naturalEnd(true)
        else if (banter) banter(ev, previous)
    }

    private fun naturalEnd(aiMoved: Boolean) {
        val current = game.value
        val winner = checkNotNull(current.winner)
        finish(winner, if (winner == current.human || current.moves.size >= Rules.LONG_GAME_PLY) 4 else 2)
        if (current.mode != "ai") return
        val low = level.number <= 2
        when {
            winner == current.human && aiMoved -> speak(if (low) Lines.aiEndHumanLow else Lines.aiEndHuman, PetMood.PANIC, 5000)
            winner == current.human -> speak(if (low) Lines.humanWinLow else Lines.humanWin, PetMood.PANIC, 5000)
            !aiMoved -> speak(Lines.humanEndOther, PetMood.SMUG, 5000)
            usedAssist && winner != 0 -> speak(Lines.assistLoss, PetMood.SMUG, 5200)
            else -> speak(if (low) Lines.aiWinLow else Lines.aiWin, PetMood.SMUG, 5000)
        }
    }

    private fun finish(winner: Int, reward: Int) {
        val current = game.value
        game.value = current.copy(winner = winner, suggestion = null)
        history.value = listOf(GameRecord(UUID.randomUUID().toString(), System.currentTimeMillis(),
            current.mode, if (current.mode == "ai") current.human else 0, winner, current.moves)) + history.value
        if (current.mode == "ai") affinity(reward)
    }

    private fun banter(ev: PositionEvaluation, previous: Int) {
        // 正负表示占优方，绝对值区分略优和胜势。
        val next = when {
            ev.aiState == 1 || ev.aiAdvantage >= 480 -> 2
            ev.aiAdvantage >= 280 -> 1
            ev.aiState == -1 || ev.aiAdvantage <= -480 -> -2
            ev.aiAdvantage <= -280 -> -1
            else -> 0
        }
        val ply = game.value.moves.size
        val old = zone
        zone = next
        val low = level.number <= 2
        val swing = ev.aiAdvantage - previous
        if (old > 0 && next < 0 && (swing <= -420 || ev.aiState == -1)) {
            stage = 1
            lastBanter = ply
            speak(if (low) Lines.reverseHumanLow else Lines.reverseHuman, PetMood.PANIC)
            return
        }
        if (old < 0 && next > 0 && (swing >= 420 || ev.aiState == 1)) {
            stage = 1
            lastBanter = ply
            speak(if (low) Lines.reverseAiLow else Lines.reverseAi, PetMood.SMUG)
            return
        }
        if (old != next) {
            stage = 1
            if (next == 0) {
                mood(PetMood.IDLE)
                return
            }
            if (ply - lastBanter < 4 && ply > 4) return
        } else {
            if (next == 0 || stage >= 3 || ply - lastBanter < 6) return
            stage++
        }
        lastBanter = ply
        val stages = when {
            next < 0 && low -> listOf(Lines.humanLow1, Lines.humanLow2, Lines.humanLow3)
            next < 0 -> listOf(Lines.human1, Lines.human2, Lines.human3)
            low -> listOf(Lines.aiLow1, Lines.aiLow2, Lines.aiLow3)
            level.number >= 4 -> listOf(Lines.aiHigh1, Lines.aiHigh2, Lines.aiHigh3)
            else -> listOf(Lines.aiMid1, Lines.aiMid2, Lines.aiMid3)
        }
        speak(stages[stage - 1], if (next > 0) PetMood.SMUG else PetMood.PANIC)
    }

    private fun newGameLine() {
        val outcomes = history.value.takeWhile { it.mode == "ai" && it.winner != 0 }
            .map { if (it.winner == it.humanPlayer) 1 else -1 }
        val streak = outcomes.takeWhile { it == outcomes.firstOrNull() }.sum()
        when {
            streak <= -3 -> speak(if (level.number <= 2) Lines.streakLossLow else Lines.streakLoss,
                PetMood.SMUG, values = arrayOf("streak" to abs(streak), "next" to abs(streak) + 1))
            streak >= 3 -> speak(Lines.streakWin, PetMood.PANIC, values = arrayOf("streak" to streak))
            level.number <= 2 -> speak(Lines.newLow, PetMood.SMUG)
            level.number >= 4 -> speak(Lines.newHigh)
            else -> speak(Lines.newMid)
        }
    }

    fun openReplay(record: GameRecord) {
        replayPage.value = ReplayState(record, record.moves.size)
        val today = today()
        if (replayDay != today) {
            replayDay = today
            replayRewards = 0
        }
        if (replayRewards < 3) {
            replayRewards++
            affinity(1)
        }
        speak(Lines.replayOpen)
        save()
    }

    fun closeReplay() {
        replayPage.value = null
    }

    fun replayTo(step: Int) {
        val current = replayPage.value ?: return
        if (current.busy) return
        replayPage.value = current.copy(step = step.coerceIn(0, current.record.moves.size),
            suggestion = null, evaluation = null, error = null)
    }

    fun analyzeReplay() {
        val current = replayPage.value ?: return
        if (current.busy || game.value.busy) return
        val running = current.copy(busy = true, suggestion = null, evaluation = null, error = null)
        replayPage.value = running
        viewModelScope.launch {
            try {
                reset(review, current.current)
                restore(review, current.visibleMoves)
                val ev = evaluate(review, current.current)
                if (replayPage.value !== running) return@launch
                replayPage.value = running.copy(busy = false, evaluation = ev, suggestion = ev.move,
                    error = if (ev.move == null) "这一局面已无可分析的落点" else null)
                ev.move?.let { speak(Lines.replayAnalyzed, PetMood.SMUG, values = arrayOf("coord" to it.coord)) }
                save()
            } catch (error: Exception) {
                if (error is CancellationException) throw error
                if (replayPage.value === running) {
                    replayPage.value = running.copy(busy = false, error = "复盘分析失败：${error.message}")
                }
            }
        }
    }

    fun poke() {
        if (whale.value.pending != null || !ready) return
        if (game.value.busy || replayPage.value?.busy == true) {
            // 思考中戳小鲸不覆盖 THINK 动作与思考气泡，仅给轻微弹跳反馈
            bounce()
            return
        }
        if (++pokeCount == 4) {
            pokeCount = 0
            speak(Lines.pokeAngry, PetMood.PANIC, 3600)
        } else if (level.number >= 4) speak(Lines.pokeHigh, duration = 3400)
        else speak(Lines.pokeLow, PetMood.SMUG, 3400)
        bounce()
        save()
    }

    fun shake() {
        if (!ready || game.value.busy || replayPage.value?.busy == true) return
        affinity(-1)
        speak(Lines.shake, PetMood.DIZZY)
        bounce()
        save()
    }

    fun openAssist() {
        if (game.value.busy || replayPage.value?.busy == true) return
        val local = (replayPage.value?.record?.mode ?: game.value.mode) != "ai"
        speak(when {
            local -> Lines.assistOpenLocal
            level.number >= 4 -> Lines.assistOpenHigh
            else -> Lines.assistOpenLow
        }, PetMood.SMUG, if (local) 4000 else 4500)
        bounce()
        save()
    }

    private fun greet() {
        val day = today()
        if (greetingDay == day) return
        greetingDay = day
        affinity(1)
        speak(when (Calendar.getInstance().get(Calendar.HOUR_OF_DAY)) {
            in 5..10 -> Lines.morning
            in 11..17 -> Lines.afternoon
            in 18..22 -> Lines.evening
            else -> Lines.night
        }, duration = 4600)
    }

    private fun today(): String = SimpleDateFormat("yyyy-MM-dd", Locale.ROOT).format(Date())

    private fun affinity(delta: Int) {
        if (delta == 0) return
        var applied = delta
        if (delta > 0) {
            val day = today()
            if (gainDay != day) {
                gainDay = day
                dailyGain = 0
            }
            applied = delta.coerceAtMost((Rules.DAILY_AFFINITY_CAP - dailyGain).coerceAtLeast(0))
            dailyGain += applied
        }
        whale.value = whale.value.copy(points = (whale.value.points + applied).coerceIn(0, 100))
    }

    private fun mood(value: PetMood) {
        speech?.cancel()
        whale.value = whale.value.copy(mood = value, speech = "")
    }

    private fun speak(
        lines: List<String>, mood: PetMood = PetMood.IDLE, duration: Long = 4200,
        values: Array<Pair<String, Any>> = emptyArray(),
    ) {
        val line = dialogue.pick(lines, *values)
        speech?.cancel()
        whale.value = whale.value.copy(mood = mood, speech = if (prefs.value.banter) line else "")
        speech = viewModelScope.launch {
            delay(duration)
            val current = whale.value
            whale.value = current.copy(speech = "", mood = if (current.mood == PetMood.THINK) PetMood.THINK else PetMood.IDLE)
        }
    }

    private fun bounce() {
        whale.value = whale.value.copy(bounce = whale.value.bounce + 1)
    }

    fun clearError() {
        game.value = game.value.copy(error = null)
    }

    private fun actionAllowed() = canPlay() && game.value.moves.isNotEmpty()

    private fun act(label: String, operation: suspend () -> Unit) {
        if (game.value.busy || replayPage.value?.busy == true) return
        val gen = generation
        game.value = game.value.copy(busy = true, thinkingSeconds = 0, error = null)
        activeJob = viewModelScope.launch {
            try {
                operation()
            } catch (error: Exception) {
                if (error is CancellationException) throw error
                if (gen == generation) {
                    game.value = game.value.copy(error = "$label：${error.message ?: "未知错误"}")
                }
            } finally {
                if (gen == generation) {
                    game.value = game.value.copy(busy = false, thinkingSeconds = 0)
                    save()
                }
            }
        }
    }

    private fun aiTurn(): Boolean = game.value.let {
        it.mode == "ai" && it.winner == null && it.current != it.human
    }

    private suspend fun native(operation: () -> JSONObject): JSONObject = withContext(Dispatchers.Default) {
        operation().also { check(it.optBoolean("ok")) { it.optString("error", "原生引擎请求失败") } }
    }

    private suspend fun reset(session: String, human: Int) {
        native { NativeBridge.request(session, "reset") { put("human", human) } }
    }

    private suspend fun restore(session: String, moves: List<Move>) {
        if (moves.isEmpty() && session != main) return
        native { NativeBridge.rebuild(session, moves.toJson()) }
    }

    private suspend fun commit(move: Move) {
        applyBoard(native {
            NativeBridge.request(main, "move") { put("r", move.r).put("c", move.c).put("player", move.player) }
        })
        if (prefs.value.sound) playStoneSound()
    }

    private fun playStoneSound() {
        viewModelScope.launch(Dispatchers.Default) {
            runCatching {
                val sampleRate = 22050
                val samples = (sampleRate * 0.042).toInt()
                val pcm = ShortArray(samples) { i ->
                    val t = i.toDouble() / sampleRate
                    val env = exp(-t * 95.0)
                    val tone = kotlin.math.sin(2.0 * Math.PI * 520.0 * t) * 0.65 +
                        kotlin.math.sin(2.0 * Math.PI * 1180.0 * t) * 0.35
                    (tone * env * 14000.0).toInt().coerceIn(Short.MIN_VALUE.toInt(), Short.MAX_VALUE.toInt()).toShort()
                }
                val track = AudioTrack.Builder()
                    .setAudioAttributes(
                        AudioAttributes.Builder()
                            .setUsage(AudioAttributes.USAGE_GAME)
                            .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION)
                            .build()
                    )
                    .setAudioFormat(
                        AudioFormat.Builder()
                            .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                            .setSampleRate(sampleRate)
                            .setChannelMask(AudioFormat.CHANNEL_OUT_MONO)
                            .build()
                    )
                    .setBufferSizeInBytes(pcm.size * 2)
                    .setTransferMode(AudioTrack.MODE_STATIC)
                    .build()
                track.write(pcm, 0, pcm.size)
                track.play()
                delay(70)
                track.stop()
                track.release()
            }
        }
    }

    private fun applyBoard(response: JSONObject) {
        val moves = response.getJSONArray("moves").toMoves()
        game.value = game.value.copy(moves = moves, current = moves.size % 2 + 1,
            winner = response.winner(), suggestion = null)
    }

    private suspend fun evaluate(
        session: String, player: Int, forbidden: Pair<Int, Int>? = null, scale: Double = 1.0,
    ): PositionEvaluation {
        val gen = generation
        val startedAt = System.currentTimeMillis()
        val timer = viewModelScope.launch {
            delay(Rules.THINK_DELAY_MS)
            if (gen == generation) {
                speech?.cancel()
                whale.value = whale.value.copy(mood = PetMood.THINK, speech = "")
            }
            while (gen == generation) {
                val elapsedSec = ((System.currentTimeMillis() - startedAt) / 1000L).toInt()
                if (elapsedSec >= Rules.THINK_TIMER_THRESHOLD_SEC && game.value.thinkingSeconds != elapsedSec) {
                    game.value = game.value.copy(thinkingSeconds = elapsedSec)
                }
                delay(250L)
            }
        }
        val response = try {
            native { NativeBridge.analyze(session, player, forbidden, scale) }
        } finally {
            timer.cancel()
            if (gen == generation) {
                game.value = game.value.copy(thinkingSeconds = 0)
                if (whale.value.mood == PetMood.THINK) whale.value = whale.value.copy(mood = PetMood.IDLE)
            }
        }
        if (gen != generation) throw CancellationException("对局已重置，丢弃旧思考结果")
        return response.toEvaluation(player, game.value.human)
    }

    private fun load() {
        if (!file.baseFile.isFile) return
        val root = JSONObject(file.readFully().toString(Charsets.UTF_8))
        history.value = root.optJSONArray("records").objects().map { record ->
            GameRecord(record.getString("id"), record.getLong("at"), record.getString("mode"),
                record.getInt("humanPlayer"), record.getInt("winner"), record.getJSONArray("moves").toMoves())
        }
        val appearance = root.optJSONObject("preferences") ?: JSONObject()
        prefs.value = GamePreferences(
            dark = appearance.optBoolean("dark"),
            boardTheme = appearance.optString("boardTheme", "wood").ifBlank { "wood" },
            showNumbers = appearance.optBoolean("showNumbers"),
            showCoords = appearance.optBoolean("showCoords"),
            sound = appearance.optBoolean("sound", true),
            showPet = appearance.optBoolean("showPet", true),
            banter = appearance.optBoolean("banter", true),
            proactive = appearance.optBoolean("proactive", true),
        )
        val affinity = root.optJSONObject("affinity") ?: JSONObject()
        whale.value = whale.value.copy(points = affinity.optInt("points", Rules.INITIAL_AFFINITY).coerceIn(0, 100))
        dailyGain = affinity.optInt("dailyGain")
        gainDay = affinity.optString("gainDay")
        greetingDay = affinity.optString("greetingDay")
        replayDay = affinity.optString("replayDay")
        replayRewards = affinity.optInt("replayRewards")
        dialogue = DialogueHistory(root.optJSONArray("dialogue").strings())
        val saved = root.optJSONObject("game") ?: return
        val moves = saved.getJSONArray("moves").toMoves()
        game.value = GameUiState(moves = moves, current = moves.size % 2 + 1, human = saved.optInt("human", 1),
            mode = saved.optString("mode", "ai"), winner = saved.winner(), busy = true)
        undoCount = saved.optInt("undoCount")
        drawOffers = saved.optInt("drawOffers")
        flatStreak = saved.optInt("flatStreak")
        usedAssist = saved.optBoolean("usedAssist")
        zone = saved.optInt("zone")
        stage = saved.optInt("stage")
        lastBanter = saved.optInt("lastBanter", -10)
        rolled.addAll(saved.optJSONArray("rolled").strings())
        previousAi = saved.optJSONObject("previousAi")?.storedEvaluation()
        saved.optJSONObject("pending")?.let {
            val type = PetRequestType.valueOf(it.getString("type"))
            whale.value = whale.value.copy(
                pending = PetRequest(type, it.getJSONObject("evaluation").storedEvaluation(), it.getString("text")),
                mood = if (type == PetRequestType.UNDO) PetMood.PANIC else PetMood.IDLE,
            )
        }
    }

    private fun save() {
        if (!ready) return
        val appearance = prefs.value
        val current = game.value
        val pending = whale.value.pending?.let {
            JSONObject().put("type", it.type.name).put("evaluation", it.evaluation.toJson()).put("text", it.text)
        }
        val root = JSONObject()
            .put("game", JSONObject().put("moves", current.moves.toJson()).put("human", current.human)
                .put("mode", current.mode).put("winner", current.winner ?: JSONObject.NULL)
                .put("undoCount", undoCount).put("drawOffers", drawOffers).put("flatStreak", flatStreak)
                .put("usedAssist", usedAssist).put("rolled", JSONArray(rolled.toList()))
                .put("zone", zone).put("stage", stage).put("lastBanter", lastBanter)
                .put("previousAi", previousAi?.toJson()).put("pending", pending))
            .put("records", JSONArray().apply { history.value.forEach { record ->
                put(JSONObject().put("id", record.id).put("at", record.at).put("mode", record.mode)
                    .put("humanPlayer", record.humanPlayer).put("winner", record.winner).put("moves", record.moves.toJson()))
            } })
            .put("preferences", JSONObject()
                .put("dark", appearance.dark)
                .put("boardTheme", appearance.boardTheme)
                .put("showNumbers", appearance.showNumbers)
                .put("showCoords", appearance.showCoords)
                .put("sound", appearance.sound)
                .put("showPet", appearance.showPet)
                .put("banter", appearance.banter)
                .put("proactive", appearance.proactive))
            .put("affinity", JSONObject().put("points", whale.value.points).put("dailyGain", dailyGain)
                .put("gainDay", gainDay).put("greetingDay", greetingDay)
                .put("replayDay", replayDay).put("replayRewards", replayRewards))
            .put("dialogue", JSONArray(dialogue.snapshot()))
        try {
            val output = file.startWrite()
            try {
                output.write(root.toString().toByteArray(Charsets.UTF_8))
                file.finishWrite(output)
            } catch (error: Exception) {
                file.failWrite(output)
                throw error
            }
        } catch (error: Exception) {
            game.value = game.value.copy(error = "保存棋谱失败：${error.message}")
        }
    }
}

private fun JSONArray?.objects(): List<JSONObject> =
    if (this == null) emptyList() else List(length()) { getJSONObject(it) }

private fun JSONArray?.strings(): List<String> =
    if (this == null) emptyList() else List(length()) { getString(it) }

private fun List<Move>.toJson(): JSONArray = JSONArray().apply {
    this@toJson.forEach { put(JSONObject().put("r", it.r).put("c", it.c).put("player", it.player)) }
}

private fun JSONArray.toMoves(): List<Move> = objects().map {
    Move(it.getInt("r"), it.getInt("c"), it.getInt("player"))
}

private fun JSONObject.winner(): Int? = if (isNull("winner")) null else getInt("winner")

private fun point(value: Any?, player: Int): Move? {
    val move = when (value) {
        is JSONObject -> Move(value.optInt("r", -1), value.optInt("c", -1), player)
        is JSONArray -> Move(value.optInt(0, -1), value.optInt(1, -1), player)
        else -> return null
    }
    return move.takeIf { it.r in 0..14 && it.c in 0..14 }
}

private fun JSONObject.toEvaluation(player: Int, human: Int): PositionEvaluation {
    val move = point(opt("move"), player)
    val ranked = optJSONArray("ranked").objects()
    val top = ranked.firstOrNull()
    val score = (top?.opt("score") as? Number)?.toDouble()?.takeIf(Double::isFinite)
    val state = top?.optInt("state") ?: 0
    val sign = if (player == 1) 1 else -1
    val blackScore = floor((score ?: 0.0) * sign + 0.5).toInt()
    val estimate = 1 / (1 + exp(-blackScore / 260.0))
    val blackProbability = when (state * sign) {
        1 -> 0.98
        -1 -> 0.02
        2 -> estimate.coerceAtLeast(0.78)
        -2 -> estimate.coerceAtMost(0.22)
        else -> estimate
    }
    val occupied = optJSONArray("moves").objects().mapNotNull { point(it, player) }.toSet()
    val other = move != null && optString("opening_source") != "book" &&
        ranked.size >= 2 && ranked.any { row ->
            val candidate = point(row.opt("move") ?: row, player)
            candidate != null && candidate != move && candidate !in occupied && row.optInt("state") != -1
        }
    return PositionEvaluation(move, blackScore,
        floor(blackProbability * 100 + 0.5).toInt().coerceIn(1, 99),
        if (human == 1) -blackScore else blackScore, if (player == human) -state else state,
        score != null, optBoolean("all_candidates_checked"),
        ranked.isNotEmpty() && ranked.all { it.optInt("state") == -1 }, other, optBoolean("no_alternative"))
}

private fun PositionEvaluation.toJson(): JSONObject = JSONObject()
    .put("move", move?.let { JSONObject().put("r", it.r).put("c", it.c).put("player", it.player) })
    .put("blackScore", blackScore).put("blackWinRate", blackWinRate)
    .put("aiAdvantage", aiAdvantage).put("aiState", aiState).put("hasValidScore", hasValidScore)
    .put("allCandidatesChecked", allCandidatesChecked).put("allCandidatesLosing", allCandidatesLosing)
    .put("hasOtherNonLosingCandidate", hasOtherNonLosingCandidate).put("noAlternative", noAlternative)

private fun JSONObject.storedEvaluation(): PositionEvaluation {
    val move = optJSONObject("move")?.let { point(it, it.getInt("player")) }
    return PositionEvaluation(move, getInt("blackScore"), getInt("blackWinRate"), getInt("aiAdvantage"),
        getInt("aiState"), optBoolean("hasValidScore"), optBoolean("allCandidatesChecked"),
        optBoolean("allCandidatesLosing"), optBoolean("hasOtherNonLosingCandidate"), optBoolean("noAlternative"))
}
