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
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.asCoroutineDispatcher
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
import java.util.concurrent.Executors
import kotlin.math.abs
import kotlin.math.exp
import kotlin.math.floor
import kotlin.random.Random

class GomokuViewModel(application: Application) : AndroidViewModel(application) {
    private val file = AtomicFile(File(application.filesDir, "gomoku-v2-state.json"))
    private val memoryFile = AtomicFile(File(application.filesDir, "xiaojing-hidden-memory-v1.dat"))
    private val memoryIo = Executors.newSingleThreadExecutor().asCoroutineDispatcher()
    private var hiddenMemory = HiddenMemoryState()
    private var matchScenes = MatchScenes()

    private fun clearSceneForm() {
        matchScenes = MatchScenes()
        getApplication<Application>().getSharedPreferences("scene-form", android.content.Context.MODE_PRIVATE)
            .edit().clear().apply()
    }

    private fun matchMood(key: String) = when (key) {
        "H01", "H03A", "H03B", "H06A", "C07", "A07B" -> PetMood.PANIC
        "A03A", "A05", "B02B", "H02", "C02A", "C09A" -> PetMood.THINK
        "B03A", "B05A", "H06B", "H04", "H05", "A02", "A03B", "A06", "A07A", "A08", "A10", "C03B" -> PetMood.SMUG
        else -> PetMood.IDLE
    }

    private var memoryTracker = GameMemoryTracker()
    // Checkpoints contain only this game's observations, never a copy of the opening database.
    private val checkpoints = sortedMapOf<Int, Pair<GameMemoryTracker, Double>>()
    private var memoryEpoch = 0L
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
    private var replayAnalysisJob: Job? = null
    private val analysisStateLock = Any()
    private var nextAnalysisId = 0L
    private val activeAnalysisIds = mutableMapOf<String, Long>()
    private val cancelJobs = mutableMapOf<String, Job>()
    private val cancelScope = CoroutineScope(SupervisorJob() + Dispatchers.IO)
    private val mainCalls = BoardSessionCalls()
    private val reviewCalls = BoardSessionCalls()
    private var actionToken = 0L
    private var evaluationToken = 0L
    private var thinkTimerJob: Job? = null
    private var analysisActive = false
    private var generation = 0L
    private var needsNativeSync = false
    private var dialogue = DialogueHistory()
    private var speech: Job? = null
    private var idleReminder: Job? = null
    private var pokeCount = 0
    private var thinkPokeCount = 0
    private var thinkStartedAt = 0L
    private var thinkApologyShown = false
    private var thinkHarassedPoke = false
    private var thinkHarassedDizzy = false
    private var dizzyHoldUntil = 0L
    private var playerTurnStartedAt = 0L
    private var fastMoveStreak = 0
    private var fastMoveTeased = false
    private var offBookTeased = false
    private var marathonTeased = false
    private var assistAnalyzeCount = 0
    private var adoptedAssistCount = 0
    private var aiWasWinning = false
    private var humanWasWinning = false
    private var preserveSpeechOnce = false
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

    // ---- 小鲸新台词场景状态（全部本地、只读真实前端状态） ----
    private var sceneMemory = SceneMemory()
    private var speechUntil = 0L
    private var speechPriority = 0
    private var sceneCooldownUntil = 0L
    private var lastScenePly = -1
    private var deferredKey: String? = null
    private var deferredMood = PetMood.IDLE
    private var deferredValues: Array<Pair<String, Any>> = emptyArray()
    private var pendingG06Key: String? = null
    private var pendingG06Games = 0
    private var pendingG07A = false
    private var pendingG07B = false
    private var pendingG05A = false
    private var pendingG08Key: String? = null
    private var lastForegroundAt = 0L
    private var longIdleJob: Job? = null
    private var replaySeekJob: Job? = null
    private var lastUserActionAt = System.currentTimeMillis()
    private var analysisFailedOnce = false

    // 单局标记
    private var playerTurnsDone = 0
    private var currentTurnAssisted = false
    private val recentAssistTurns = ArrayDeque<Boolean>()
    private var lastD05Turn = -1
    private var lastAnalyzer = 0
    private var localAnalyzeAlt = 0
    private var lastAnalysisAdv: Int? = null
    private var lastAnalysisPly = -1
    private var suggestionDanger = false
    private var suggestionHumanAdv: Int? = null
    private var pendingNotAdoptedAdv: Int? = null
    private var pendingAdoptedAdv: Int? = null
    private var pendingD03: String? = null
    private var pendingD04 = false
    private var d02Streak = 0
    private var i08Armed = false
    private var i08Confirmed = false
    private var i07Adopted = false
    private var lastNormalAiHardWin = false
    private var humanUndone = false
    private var aiUndone = false
    private val localUndoPlayers = mutableSetOf<Int>()
    private var e01Active = false
    private var e02Active = false
    private var humanRefusedDraw = false
    private var aiRefusedDraw = false
    private var humanRefusedAiResign = false
    private var aiAskedResign = false
    private var refusedRequestTypes = mutableSetOf<PetRequestType>()
    private var undoneMove: Move? = null
    private var undonePrefix = -1
    private var undoneRepeat = 0
    private var i01Shown = false
    private var i01PendingClose = false
    private var i02Spoken = false
    private var i04Spoken = false
    private var i05Spoken = false
    private var e07Used = false
    private var dismissedAssistToggles = 0
    private var assistTouched = false
    private var lastBoastPly = -10
    private var lastBoastAt = 0L
    private var lastPraisePly = -10
    private var lastPraiseAt = 0L
    private var e12Armed = false
    private var e11Spoken = false
    private var reversalPly: Int? = null
    private var gameEndedByFive = false
    private var naturalWinner = 0
    private var f01Used = false
    private var lastFinishAt = 0L
    private var lastFinishWinner = 0
    private var lastFinishHuman = 1
    private var lastFinishMode = ""
    private var lastAiLossAt = 0L
    private var dizzyUntil = 0L
    private var dragDocks = ArrayDeque<Pair<Long, Int>>()
    private var jHiddenUsed = false
    private var jReleasedCount = 0
    private var jReleasedEver = false
    private var jReleasedRound = -1
    private var j04DueRound = -1
    private var j04ExpireRound = -1
    private var jCoverPlayed = false
    private var j04Spoken = false
    private var j05Spoken = false
    private var aiTurnCount = 0
    private val recentHumanGaps = ArrayDeque<Long>()
    private var abandonTimes = ArrayDeque<Long>()
    private var sideSwitchTimes = ArrayDeque<Long>()
    private var g10Shown = false
    private var replayOpenId = ""
    private var replayAnalyzedStep = -1
    private var replayAnalyzeRepeat = 0
    private var replayEndSeen = false
    private var replaySeekCount = 0
    private var replaySeekAt = 0L
    private var replayG15B = false
    private var replayReversalSeen = false
    private var pendingReplayG15A = false
    private var restartG11Key: String? = null
    private var restartG10 = false
    private var internalNewGame = false

    init {
        act("初始化失败") {
            load()
            hiddenMemory = withContext(Dispatchers.IO) { readHiddenMemory() }
            hiddenMemory = hiddenMemory.copy(performanceP = checkpoints.values.lastOrNull()?.second ?: hiddenMemory.strengthS)
            if (memoryTracker.gameId.isBlank()) memoryTracker = newMemoryTracker()
            memoryEpoch = maxOf(memoryEpoch, memoryTracker.epoch)
            if (memoryTracker.epoch != memoryEpoch) memoryTracker = memoryTracker.copy(epoch = memoryEpoch)
            if (game.value.moves.isNotEmpty() || game.value.winner != null) {
                game.value = game.value.copy(started = true)
            }
            reset(main, game.value.human)
            restore(main, game.value.moves)
            ready = true
            if (game.value.started && aiTurn() && whale.value.pending == null) ai()
            val launchSpoke = handleLaunchScenes()
            greet(launchSpoke)
            if (sceneMemory.downgradePending) pendingG07B = true
            scheduleLongIdle()
            drainPending()
            save()
        }
    }

    fun newGame(mode: String = game.value.mode, human: Int = game.value.human, silent: Boolean = false) {
        matchScenes = MatchScenes()
        val prev = game.value
        val now = System.currentTimeMillis()
        val abandoning = !internalNewGame && prev.mode == "ai" && prev.started && prev.winner == null && prev.moves.isNotEmpty()
        if (abandoning) {
            abandonTimes.addLast(now)
            while (abandonTimes.isNotEmpty() && now - abandonTimes.first() > 120_000L) abandonTimes.removeFirst()
        }
        val g10 = abandoning && abandonTimes.size >= 3 && !g10Shown
        if (g10) { g10Shown = true; abandonTimes.clear() }
        val streakOpening = history.value.takeWhile { it.mode == "ai" && it.winner != 0 }
            .map { if (it.winner == it.humanPlayer) 1 else -1 }
            .let { list -> list.takeWhile { it == list.firstOrNull() }.size >= 3 }
        val g11 = if (!silent && mode == "ai" && lastFinishMode == "ai" && lastFinishWinner != 0 &&
            now - lastFinishAt <= 120_000L && prev.winner != null && !streakOpening) {
            if (lastFinishWinner != lastFinishHuman) "G11A" else "G11B"
        } else null
        generation++
        stopReplayAnalysis()
        actionToken++
        evaluationToken++
        analysisActive = false
        thinkTimerJob?.cancel()
        thinkTimerJob = null
        activeJob?.cancel()
        activeJob = null
        cancelAnalysis(main)
        speech?.cancel()
        idleReminder?.cancel()
        longIdleJob?.cancel()
        longIdleJob = null
        needsNativeSync = true
        game.value = GameUiState(mode = mode, human = human, started = false, busy = false, analyzing = false, thinkingSeconds = 0, dizzyHolding = false)
        whale.value = whale.value.copy(pending = null, mood = PetMood.IDLE, speech = "")
        speechUntil = 0L
        speechPriority = 0
        deferredKey = null
        lastScenePly = -1
        resetGameScenes()
        previousAi = null
        rolled.clear()
        undoCount = 0
        drawOffers = 0
        flatStreak = 0
        usedAssist = false
        zone = 0
        stage = 0
        lastBanter = -10
        thinkPokeCount = 0
        thinkHarassedPoke = false
        thinkHarassedDizzy = false
        dizzyHoldUntil = 0L
        fastMoveStreak = 0
        fastMoveTeased = false
        offBookTeased = false
        marathonTeased = false
        assistAnalyzeCount = 0
        adoptedAssistCount = 0
        aiWasWinning = false
        humanWasWinning = false
        preserveSpeechOnce = false
        checkpoints.clear()
        hiddenMemory = hiddenMemory.copy(performanceP = hiddenMemory.strengthS)
        memoryTracker = newMemoryTracker()
        ready = true
        restartG10 = g10
        restartG11Key = g11
        save()
        scheduleLongIdle()
        // Only startGame resets the selected side. Rapid changes before Start are UI-only.
    }

    fun startGame() {
        val cur = game.value
        if (!ready || cur.busy || cur.started || cur.winner != null) return
        act("开局失败") {
            if (needsNativeSync) {
                reset(main, cur.human)
                needsNativeSync = false
            }
            if (memoryTracker.invalidated || memoryTracker.settled) memoryTracker = newMemoryTracker()
            hiddenMemory = hiddenMemory.copy(performanceP = hiddenMemory.strengthS)
            game.value = game.value.copy(started = true)
            longIdleJob?.cancel()
            lastUserActionAt = System.currentTimeMillis()
            var spoke = false
            if (restartG10) {
                restartG10 = false
                spoke = scene("G10", PetMood.THINK, duration = 3800)
            }
            val g11 = restartG11Key
            if (g11 != null) {
                restartG11Key = null
                if (!spoke) spoke = scene(g11, PetMood.SMUG, duration = 4200)
            }
            if (aiTurn()) ai()
            else {
                if (cur.mode == "ai" && !spoke) newGameLine()
                scheduleIdleReminder()
            }
        }
    }

    fun switchSide(human: Int) {
        if (game.value.mode != "ai" || game.value.busy) return
        val now = System.currentTimeMillis()
        sideSwitchTimes.addLast(now)
        while (sideSwitchTimes.isNotEmpty() && now - sideSwitchTimes.first() > 60_000L) sideSwitchTimes.removeFirst()
        val g10 = sideSwitchTimes.size >= 4 && !g10Shown
        if (g10) { g10Shown = true; sideSwitchTimes.clear() }
        internalNewGame = true
        newGame("ai", human, silent = true)
        internalNewGame = false
        speak(if (human == 2) Lines.switchToWhite else Lines.switchToBlack, PetMood.IDLE, 3400)
        if (g10) deferScene("G10", PetMood.THINK)
    }

    fun switchMode(mode: String) {
        if (game.value.busy) return
        internalNewGame = true
        newGame(mode, game.value.human, silent = true)
        internalNewGame = false
        speak(if (mode == "local") Lines.switchToLocal else Lines.switchToAi, PetMood.IDLE, 3400)
    }

    fun setDarkTheme(dark: Boolean) {
        if (prefs.value.dark == dark) return
        updatePreferences { it.copy(dark = dark) }
        speak(if (dark) Lines.themeDarkOn else Lines.themeDarkOff, PetMood.IDLE, 3200)
    }

    fun setBoardTheme(theme: String) {
        if (prefs.value.boardTheme == theme) return
        updatePreferences { it.copy(boardTheme = theme) }
        val lines = when (theme) {
            "walnut" -> Lines.boardThemeWalnut
            "bamboo" -> Lines.boardThemeBamboo
            else -> Lines.boardThemeWood
        }
        speak(lines, PetMood.IDLE, 3200)
    }

    fun resetPetPosition() {
        whale.value = whale.value.copy(resetDockSeq = whale.value.resetDockSeq + 1)
        if (ready) scene("F08B", PetMood.IDLE, duration = 3400)
    }

    fun clearRecords() {
        history.value = emptyList()
        sceneMemory = sceneMemory.copy(g06Tier = 0, openedRecordIds = emptyList(), resignStreak = 0)
        pendingG06Key = null
        save()
        scene("G18A", PetMood.IDLE)
    }

    fun setMemoryEnabled(enabled: Boolean) {
        if (prefs.value.memoryEnabled == enabled) return
        updatePreferences { it.copy(memoryEnabled = enabled) }
        checkpoints.clear()
        memoryEpoch++
        memoryTracker = newMemoryTracker().copy(invalidated = true, settled = true)
        if (!enabled) cancelMemoryPlots()
        save()
        scene(if (enabled) "G16B" else "G16A", PetMood.IDLE)
    }

    fun clearHiddenMemory() {
        clearSceneForm()
        checkpoints.clear()
        memoryEpoch++
        hiddenMemory = HiddenMemoryState()
        memoryTracker = newMemoryTracker().copy(invalidated = true, settled = true)
        cancelMemoryPlots()
        persistHiddenMemory()
        save()
        scene("G16C", PetMood.IDLE)
    }

    private fun cancelMemoryPlots() {
        pendingNotAdoptedAdv = null
        pendingAdoptedAdv = null
        suggestionDanger = false
        i08Armed = false
        i08Confirmed = false
        j04DueRound = -1
        jReleasedCount = 0
        jReleasedEver = false
        jCoverPlayed = false
        j04Spoken = false
        j05Spoken = false
        jHiddenUsed = false
    }

    private fun newMemoryTracker(): GameMemoryTracker =
        GameMemoryTracker(gameId = UUID.randomUUID().toString(), epoch = memoryEpoch)

    private fun readHiddenMemory(): HiddenMemoryState = try {
        if (!memoryFile.baseFile.isFile) HiddenMemoryState()
        else deserializeHiddenMemory(memoryFile.readFully().toString(Charsets.UTF_8))
    } catch (_: Exception) {
        HiddenMemoryState()
    }

    private fun persistHiddenMemory() {
        val snapshot = hiddenMemory
        viewModelScope.launch(memoryIo) {
            val text = serializeHiddenMemory(snapshot)
            try {
                val output = memoryFile.startWrite()
                try {
                    output.write(text.toByteArray(Charsets.UTF_8))
                    memoryFile.finishWrite(output)
                } catch (error: Exception) {
                    memoryFile.failWrite(output)
                    throw error
                }
            } catch (_: Exception) {
                // 异常安全：保留上一份完整存档，下次变更再重试。
            }
        }
    }

    override fun onCleared() {
        cancelAnalysis(main)
        cancelAnalysis(review)
        memoryIo.close()
        super.onCleared()
    }

    fun resetAffinity() {
        val beforeLv = whale.value.level.number
        dailyGain = 0
        gainDay = ""
        greetingDay = ""
        replayDay = ""
        replayRewards = 0
        dialogue = DialogueHistory()
        whale.value = whale.value.copy(points = Rules.INITIAL_AFFINITY)
        sceneMemory = sceneMemory.copy(capSeen = false, downgradePending = beforeLv > whale.value.level.number)
        pendingG07A = false
        save()
        scene("G18B", PetMood.IDLE)
    }

    fun resetAllData() {
        clearSceneForm()
        history.value = emptyList()
        checkpoints.clear()
        memoryEpoch++
        hiddenMemory = HiddenMemoryState()
        dailyGain = 0
        gainDay = ""
        greetingDay = ""
        replayDay = ""
        replayRewards = 0
        dialogue = DialogueHistory()
        prefs.value = GamePreferences()
        sceneMemory = SceneMemory(firstSeen = sceneMemory.firstSeen, lastLaunchDay = today(), launchStreak = 1)
        pendingG06Key = null
        pendingG07A = false
        pendingG07B = false
        pendingG05A = false
        speechUntil = 0L
        speechPriority = 0
        deferredKey = null
        whale.value = whale.value.copy(
            points = Rules.INITIAL_AFFINITY,
            resetDockSeq = whale.value.resetDockSeq + 1,
        )
        newGame("ai", 1, silent = true)
        persistHiddenMemory()
        save()
    }

    fun updatePreferences(change: (GamePreferences) -> GamePreferences) {
        val before = prefs.value
        val next = change(before)
        if (before != next) beginPetInteraction()
        prefs.value = next
        if (!next.banter || !next.showPet) invalidateDialogue()
        val petShown = !before.showPet && next.showPet
        val banterOn = !before.banter && next.banter
        if (petShown || banterOn) {
            sceneMemory = sceneMemory.copy(reengage = true)
            if (petShown) scene("G17A", PetMood.IDLE, duration = 3600)
            else scene("G17B", PetMood.IDLE, duration = 3600)
        }
        val g19Key = when {
            before.sound != next.sound -> if (next.sound) "G19AOn" else "G19AOff"
            before.showNumbers != next.showNumbers -> if (next.showNumbers) "G19BOn" else "G19BOff"
            before.showCoords != next.showCoords -> if (next.showCoords) "G19COn" else "G19COff"
            else -> null
        }
        if (g19Key != null) scene(g19Key, PetMood.IDLE, duration = 3400, direct = true)
        save()
    }

    fun canPlay(): Boolean = game.value.let {
        ready && it.started && !it.busy && it.winner == null && whale.value.pending == null && !aiTurn()
    }

    fun canPlaceNow(): Boolean = game.value.let {
        ready && it.started && it.winner == null && whale.value.pending == null && !aiTurn() &&
            (!it.busy || it.analyzing)
    }

    fun canBoardInput(): Boolean = canPlaceNow() || game.value.let {
        !it.started || it.winner != null ||
            (it.busy && it.mode == "ai" && it.current != it.human && whale.value.pending == null)
    }

    fun place(r: Int, c: Int) {
        val before = game.value
        if (before.winner != null && !before.busy && whale.value.pending == null) {
            if (!beginPetInteraction()) return
            speak(if (level.number <= 2) Lines.endedClickLow else Lines.endedClickHigh, PetMood.IDLE, 3400)
            bounce()
            return
        }
        if (!before.started && before.winner == null && !before.busy) {
            if (!beginPetInteraction()) return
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
        val placingDuringAnalysis = before.busy && before.analyzing
        if (!canPlaceNow()) {
            if (before.busy && before.mode == "ai" && before.current != before.human && whale.value.pending == null)
                matchScenes.tap(true)?.let { if (beginPetInteraction()) scene(it, direct = true) }
            return
        }
        if (before.moves.any { it.r == r && it.c == c }) {
            matchScenes.tap(false)?.let { if (beginPetInteraction()) scene(it, direct = true) }
            return
        }
        if (placingDuringAnalysis) cancelActiveAnalysis()
        idleReminder?.cancel()
        val nowMs = System.currentTimeMillis()
        val longAway = nowMs - lastUserActionAt >= 120_000L
        lastUserActionAt = nowMs
        val gapMs = if (playerTurnStartedAt > 0L) nowMs - playerTurnStartedAt else 9999L
        if (before.mode == "ai" && gapMs < 1500L) fastMoveStreak++ else fastMoveStreak = 0
        if (before.mode == "ai") {
            recentHumanGaps.addLast(gapMs)
            while (recentHumanGaps.size > 3) recentHumanGaps.removeFirst()
        }
        dismissedAssistToggles = 0
        assistTouched = false
        checkMidnight()
        act("落子失败") {
            if (needsNativeSync) {
                reset(main, before.human)
                restore(main, before.moves)
                needsNativeSync = false
            }
            val move = Move(r, c, before.current)
            val followed = before.mode == "ai" && before.suggestion == move
            val aiThreats = if (before.mode == "ai" && before.current == before.human)
                immediateWinningPoints(before.moves, 3 - before.human) else emptyList()
            e12Armed = before.mode == "ai" && aiThreats.isNotEmpty() && aiThreats.none { it.r == move.r && it.c == move.c } &&
                lastPraisePly >= 0 && before.moves.size - lastPraisePly in 0..2 &&
                System.currentTimeMillis() - lastPraiseAt <= 90_000L
            commit(move)
            if (before.mode == "ai") matchScenes.human(game.value.moves, gapMs, before.suggestion)
            var spoke = false
            if (placingDuringAnalysis) {
                spoke = scene("D01", PetMood.THINK, duration = 3600)
            }
            if (followed) {
                d02Streak = 0
                usedAssist = true
                adoptedAssistCount++
                i07Adopted = true
                pendingAdoptedAdv = suggestionHumanAdv
                memoryTracker = memoryTracker.copy(usedAssist = true, excludeHumanTurn = true)
                if (adoptedAssistCount <= 2 && !spoke) {
                    preserveSpeechOnce = true
                    val tier = level.number
                    spoke = speak(
                        when {
                            tier <= 2 -> Lines.adoptedLow
                            tier >= 4 -> Lines.adoptedHigh
                            else -> Lines.adoptedMid
                        },
                        if (tier >= 4) PetMood.IDLE else PetMood.SMUG,
                        3600,
                    )
                }
            } else {
                if (before.mode == "ai" && before.suggestion != null) {
                    d02Streak++
                    pendingNotAdoptedAdv = suggestionHumanAdv
                    if (suggestionDanger) i08Armed = true
                    if (!spoke) spoke = scene(if (d02Streak >= 3) "D02B" else "D02A",
                        if (d02Streak >= 3) PetMood.SMUG else PetMood.IDLE, duration = 3600)
                }
                if (before.mode == "ai" && fastMoveStreak >= 3 && !fastMoveTeased && !spoke) {
                    fastMoveTeased = true
                    preserveSpeechOnce = true
                    spoke = speak(
                        if (level.number <= 2) Lines.fastMoveLow else Lines.fastMoveHigh,
                        if (level.number <= 2) PetMood.SMUG else PetMood.IDLE,
                        3600,
                    )
                }
            }
            if (before.mode == "ai") {
                recentAssistTurns.addLast(currentTurnAssisted)
                while (recentAssistTurns.size > 4) recentAssistTurns.removeFirst()
                currentTurnAssisted = false
                playerTurnsDone++
            }
            if (E03Check(before, move)) spoke = true
            if (!spoke && longAway && game.value.winner == null) scene("G04B", PetMood.IDLE, duration = 3600)
            drawOffers = 0
            if (game.value.winner != null) naturalEnd(false)
            else if (aiTurn()) {
                save()
                ai()
            } else {
                scheduleIdleReminder()
            }
        }
    }

    fun acceptSuggestion() {
        game.value.suggestion?.let { place(it.r, it.c) }
    }

    fun analyze() {
        if (!canPlay() || !beginPetInteraction()) return
        val before = game.value
        lastUserActionAt = System.currentTimeMillis()
        dismissedAssistToggles = 0
        assistTouched = false
        if (before.mode == "ai") preAnalyzeScenes()
        if (whale.value.speech.isEmpty()) {
            preserveSpeechOnce = speak(listOf("让我瞧瞧这一步～", "我再往后算几手。", "好，我看看棋盘。"), PetMood.THINK, 2200)
        }
        i01PendingClose = false
        act("分析失败", analysis = true) {
            val ev = evaluate(main, game.value.current)
            if (!analysisActive) return@act
            invalidateDialogue()
            game.value = game.value.copy(suggestion = ev.move, evaluation = ev)
            val local = game.value.mode != "ai"
            val coord = ev.move?.coord
            var spoke = false
            if (local) {
                val player = before.current
                if (lastAnalyzer != 0 && lastAnalyzer != player) localAnalyzeAlt++ else localAnalyzeAlt = 0
                lastAnalyzer = player
                if (localAnalyzeAlt >= 3 && coord != null &&
                    scene("D06", PetMood.IDLE, values = arrayOf("coord" to coord))) {
                    spoke = true
                    localAnalyzeAlt = 0
                }
            } else {
                assistAnalyzeCount++
                memoryTracker = memoryTracker.copy(excludeHumanTurn = true)
                if (!currentTurnAssisted) currentTurnAssisted = true
                val humanAdv = -ev.aiAdvantage
                val safe = ev.hasValidScore && ev.rankingComplete
                if (safe) {
                    pendingNotAdoptedAdv?.let { base ->
                        val delta = humanAdv - base
                        if (delta >= 160) pendingD03 = "A" else if (delta <= -160) pendingD03 = "B"
                        pendingNotAdoptedAdv = null
                    }
                    pendingAdoptedAdv?.let { base ->
                        if (humanAdv - base >= 160) pendingD04 = true
                        pendingAdoptedAdv = null
                    }
                }
                lastAnalysisAdv = humanAdv
                lastAnalysisPly = before.moves.size
                lastNormalAiHardWin = false
                suggestionHumanAdv = humanAdv
                suggestionDanger = ev.hasValidScore && ev.aiState == -1 && ev.move != null
                if (coord != null && ev.hasValidScore && ev.aiState == -1 && Random.nextDouble() < 0.5 &&
                    scene("I06", PetMood.IDLE, values = arrayOf("coord" to coord))) {
                    spoke = true
                }
                val fiveHelp = recentAssistTurns.size >= 4 &&
                    (recentAssistTurns.count { it } + 1) >= 4 && lastD05Turn != playerTurnsDone
                if (!spoke && coord != null && fiveHelp &&
                    scene("D05", PetMood.SMUG, values = arrayOf("coord" to coord))) {
                    spoke = true
                    lastD05Turn = playerTurnsDone
                }
            }
            if (!spoke) {
                val lines = when {
                    local -> Lines.analyzeLocal
                    assistAnalyzeCount >= 3 -> if (level.number <= 2) Lines.assistManyLow else Lines.assistManyHigh
                    level.number >= 4 -> Lines.analyzeHigh
                    level.number <= 2 -> Lines.analyzeLow
                    else -> Lines.analyzeMid
                }
                speakResult(
                    lines,
                    if (!local && level.number >= 4) PetMood.IDLE else PetMood.SMUG,
                    values = arrayOf("coord" to (coord ?: "—"), "count" to assistAnalyzeCount),
                )
            }
            if (analysisFailedOnce) {
                analysisFailedOnce = false
                deferScene("G20", PetMood.IDLE)
            }
        }
    }

    private fun preAnalyzeScenes() {
        val tracker = memoryTracker
        val sustained = prefs.value.memoryEnabled && !tracker.invalidated && tracker.persistentActive
        var spoke = false
        if (sustained && tracker.consecutiveAllLosing >= 2 || prefs.value.memoryEnabled && !tracker.invalidated && Random.nextDouble() < 0.08) {
            spoke = if (humanRefusedAiResign && !i04Spoken && scene("I04", PetMood.THINK)) {
                i04Spoken = true; true
            } else if (lastNormalAiHardWin && !i05Spoken && scene("I05", PetMood.IDLE)) {
                i05Spoken = true; true
            } else {
                val key = if (tracker.consecutiveAllLosing >= 5) "I03B" else "I03A"
                scene(key, PetMood.THINK)
            }
        } else if (humanRefusedAiResign && !i04Spoken && scene("I04", PetMood.THINK)) {
            i04Spoken = true; spoke = true
        } else if (lastNormalAiHardWin && !i05Spoken && scene("I05", PetMood.IDLE)) {
            i05Spoken = true; spoke = true
        }
        if (spoke) preserveSpeechOnce = true
        lastNormalAiHardWin = false
    }

    fun undo() {
        if (!actionAllowed() || !beginPetInteraction()) return
        val before = game.value
        lastUserActionAt = System.currentTimeMillis()
        val hadSuggestion = before.mode == "ai" && (before.suggestion != null || pendingAdoptedAdv != null)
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
            invalidateDialogue()
            if (before.mode == "ai") rollbackMemorySnapshots(game.value.moves.size)
            if (previousAi?.move !in game.value.moves) previousAi = null
            val removed = before.moves.drop(game.value.moves.size)
            val removedHuman = removed.lastOrNull { it.player == before.human }
            if (removedHuman != null) {
                if (undoneMove == removedHuman && undonePrefix == game.value.moves.size) undoneRepeat++ else undoneRepeat = 1
                undoneMove = removedHuman
                undonePrefix = game.value.moves.size
            }
            if (before.mode == "ai") {
                humanUndone = true
                pendingNotAdoptedAdv = null
                pendingAdoptedAdv = null
                pendingD03 = null
                pendingD04 = false
                d02Streak = 0
                suggestionDanger = false
                i08Armed = false
                i08Confirmed = false
                j04DueRound = -1
                lastNormalAiHardWin = false
            } else {
                removed.forEach { localUndoPlayers.add(it.player) }
            }
            undoCount++
            game.value = game.value.copy(evaluation = null)
            if (before.mode == "ai") {
                if (undoCount >= 3) affinity(-1)
                val d07 = hadSuggestion && scene("D07", PetMood.THINK, duration = 3600)
                if (!d07) {
                    when {
                        level.number >= 4 -> speak(Lines.undoHigh)
                        undoCount == 1 -> speak(Lines.undoFirst, PetMood.SMUG)
                        else -> speak(Lines.undoAgain, PetMood.PANIC)
                    }
                }
                if (humanUndone && aiUndone) deferScene("E04", PetMood.SMUG)
            } else if (localUndoPlayers.size >= 2) {
                scene("E04", PetMood.SMUG, duration = 3600)
            }
        }
    }

    private fun E03Check(before: GameUiState, move: Move): Boolean {
        if (before.mode != "ai") return false
        val same = undoneMove == move && undonePrefix == before.moves.size
        if (!same && undoneRepeat < 2) return false
        if (!scene("E03", PetMood.THINK, duration = 3600)) return false
        undoneMove = null
        undoneRepeat = 0
        return true
    }

    fun offerDraw() {
        if (!actionAllowed() || !beginPetInteraction()) return
        act("求和失败") {
            val before = game.value
            if (before.mode != "ai") {
                finish(0, 0, reason = "local")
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
            finish(0, if (before.moves.size >= Rules.DRAW_REWARD_PLY) 2 else 0, reason = "draw")
            if (ev.aiAdvantage < -80 || ev.aiState == -1) speakResult(Lines.drawRelief, PetMood.PANIC)
            else speakResult(Lines.drawEven)
            if (drawOffers >= 2) deferScene("E09B", PetMood.IDLE)
        }
    }

    private fun denyDraw(lines: List<String>) {
        if (drawOffers >= 2) affinity(-1)
        aiRefusedDraw = true
        speak(lines, PetMood.SMUG)
        bounce()
        if (drawOffers >= 2) deferScene("E09B", PetMood.IDLE)
    }

    fun resign() {
        if (!actionAllowed()) return
        lastUserActionAt = System.currentTimeMillis()
        act("认输失败") {
            val before = game.value
            val early = before.moves.size < Rules.SHORT_RESIGN_PLY
            val resigning = if (before.mode == "ai") before.human else before.current
            finish(3 - resigning, if (early) -1 else 1, reason = if (early) "early_resign" else "resign")
            if (before.mode == "ai") {
                val streak = if (early) sceneMemory.resignStreak else sceneMemory.resignStreak + 1
                sceneMemory = sceneMemory.copy(resignStreak = streak)
                val strongAnalysis = lastAnalysisAdv?.let { it >= 280 && lastAnalysisPly >= before.moves.size - 3 } == true
                val e08 = strongAnalysis && scene("E08", PetMood.THINK, duration = 4800)
                if (!e08) {
                    if (early) speakResult(Lines.resignEarly, PetMood.PANIC, 4800)
                    else speakResult(Lines.resignNormal, PetMood.SMUG, 4800)
                }
                if (streak >= 2) deferScene("E09A", PetMood.IDLE)
                save()
            }
        }
    }

    fun respond(accepted: Boolean) {
        val request = whale.value.pending ?: return
        act("处理小鲸请求失败") {
            // The request owns the bubble until the user's decision, including fast replies.
            whale.value = whale.value.copy(pending = null)
            invalidateDialogue()
            val tier = level.number
            val high = tier >= 4
            var refused = false
            when {
                request.type == PetRequestType.RESIGN && accepted -> {
                    finish(game.value.human, 4, reason = "ai_resign")
                    val lines = when {
                        tier <= 2 -> Lines.resignYesLow
                        tier >= 4 -> Lines.resignYesHigh
                        else -> Lines.resignYesMid
                    }
                    speakResult(lines, PetMood.PANIC, 5200)
                }
                request.type == PetRequestType.RESIGN -> {
                    refused = true
                    e01Active = true
                    aiAskedResign = true
                    humanRefusedAiResign = true
                    refusedRequestTypes.add(PetRequestType.RESIGN)
                    val lines = when {
                        tier <= 2 -> Lines.resignNoLow
                        tier >= 4 -> Lines.resignNoHigh
                        else -> Lines.resignNoMid
                    }
                    speak(lines, PetMood.PANIC, 4400)
                    commitAi(request.evaluation, false)
                    if (refusedRequestTypes.size >= 2) deferScene("E10", PetMood.PANIC)
                }
                request.type == PetRequestType.DRAW && accepted -> {
                    finish(0, 1, reason = "draw")
                    speakResult(if (high) Lines.drawYesHigh else Lines.drawYes, duration = 4800)
                    if (drawOffers >= 2) deferScene("E09B", PetMood.IDLE)
                }
                request.type == PetRequestType.DRAW -> {
                    refused = true
                    humanRefusedDraw = true
                    refusedRequestTypes.add(PetRequestType.DRAW)
                    commitAi(request.evaluation, false)
                    speak(if (high) Lines.drawNoHigh else Lines.drawNo, PetMood.SMUG)
                    if (refusedRequestTypes.size >= 2) deferScene("E10", PetMood.PANIC)
                }
                accepted -> retryAi(request.evaluation, high)
                else -> {
                    refused = true
                    refusedRequestTypes.add(PetRequestType.UNDO)
                    commitAi(request.evaluation, false)
                    speak(if (high) Lines.undoNoHigh else Lines.undoNo, PetMood.PANIC)
                    if (refusedRequestTypes.size >= 2) deferScene("E10", PetMood.PANIC)
                }
            }
            if (refused && j04DueRound > 0) j04DueRound = -1
        }
    }

    private suspend fun retryAi(original: PositionEvaluation, high: Boolean) {
        val snapshot = game.value
        val old = checkNotNull(previousAi?.move) { "缺少上一手落点" }
        val trackerBeforeUndo = memoryTracker
        val savedCheckpoints = checkpoints.toMap()
        val savedPerformance = hiddenMemory.performanceP
        var rolledBack = false
        val retry = try {
            val undone = native { NativeBridge.undo(main, snapshot.human, "ai") }
            check(undone.getJSONArray("moves").length() == snapshot.moves.size - 2) { "主动悔棋未退回两手" }
            rollbackMemorySnapshots(snapshot.moves.size - 2)
            rolledBack = true
            val targetMoves = undone.getJSONArray("moves").toMoves()
            evaluate(main, old.player, old.r to old.c, Rules.UNDO_TEMP_SCALE).also { ev ->
                val move = checkNotNull(ev.move) { "没有替代走法" }
                check(!ev.noAlternative && move != old) { "没有合法替代走法" }
                commit(move, boardBeforeOverride = targetMoves)
            }
        } catch (error: Exception) {
            if (error is CancellationException) throw error
            if (rolledBack) {
                checkpoints.putAll(savedCheckpoints)
                hiddenMemory = hiddenMemory.copy(performanceP = savedPerformance)
                memoryTracker = if (trackerBeforeUndo.settled || trackerBeforeUndo.invalidated) trackerBeforeUndo
                else trackerBeforeUndo.copy(undoCount = trackerBeforeUndo.undoCount + 1)
            }
            restore(main, snapshot.moves)
            game.value = snapshot
            commitAi(original, false)
            speak(Lines.undoFallback, PetMood.PANIC, 4400)
            return
        }
        previousAi = retry
        flatStreak = 0
        affinity(2)
        aiUndone = true
        e02Active = true
        game.value = game.value.copy(evaluation = retry)
        if (game.value.winner != null) naturalEnd(true)
        else {
            speak(if (high) Lines.undoYesHigh else Lines.undoYes, if (high) PetMood.IDLE else PetMood.SMUG, 4800)
            if (humanUndone && aiUndone) deferScene("E04", PetMood.SMUG)
            bounce()
        }
    }

    private suspend fun ai() {
        val gen = generation
        val before = game.value
        thinkStartedAt = System.currentTimeMillis()
        thinkHarassedPoke = false
        thinkHarassedDizzy = false
        thinkPokeCount = 0
        val ev = evaluate(main, before.current)
        val thinkDurationMs = System.currentTimeMillis() - thinkStartedAt
        val harassedPoke = thinkHarassedPoke
        val harassedDizzy = thinkHarassedDizzy
        val normalTurn = ++aiTurnCount
        val memoryTurn = observeAiTurnMemory(before, ev)
        val (actualEv, memoryChangedMove) = applyMemoryMoveSelection(before, ev, gen)
        game.value = game.value.copy(evaluation = ev)
        val tier = level
        val ply = before.moves.size
        if (prefs.value.proactive && ev.hasValidScore && ev.move != null) {
            val prev = previousAi
            if (!memoryChangedMove && ply >= Rules.MIN_AI_UNDO_PLY && prev?.hasOtherNonLosingCandidate == true &&
                prev.move == before.moves.getOrNull(ply - 2) &&
                ((prev.aiState == 1 || prev.aiAdvantage >= 0) && ev.aiState == -1 ||
                    prev.aiAdvantage - ev.aiAdvantage >= Rules.UNDO_DROP && ev.aiAdvantage <= Rules.UNDO_LOW) &&
                roll("undo", tier.undoProbability)
            ) {
                ask(PetRequestType.UNDO, actualEv, if (tier.number >= 4) Lines.undoAskHigh else Lines.undoAsk, PetMood.PANIC)
                return
            }
            val humanWins = immediateWinningPoints(before.moves, before.human).size
            val aiWins = immediateWinningPoints(before.moves, 3 - before.human).size
            val resignAllowed = canAllowResign(
                allCandidatesChecked = ev.allCandidatesChecked,
                allCandidatesLosing = ev.allCandidatesLosing && ev.rankingComplete,
                ply = ply,
                minimumPly = Rules.MIN_AI_RESIGN_PLY,
                consecutiveAllLosing = memoryTracker.consecutiveAllLosing,
                missedCount = memoryTracker.missedCount,
                memory = hiddenMemory,
                memoryEnabled = prefs.value.memoryEnabled && !memoryTracker.invalidated,
                humanImmediateWins = humanWins,
                aiImmediateWins = aiWins,
                alreadyRolledThisGame = "resign" in rolled,
            )
            if (resignAllowed && roll("resign", tier.resignProbability)) {
                val askLines = when {
                    tier.number <= 2 -> Lines.resignAskLow
                    tier.number >= 4 -> Lines.resignAskHigh
                    else -> Lines.resignAskMid
                }
                aiAskedResign = true
                j04DueRound = -1
                ask(PetRequestType.RESIGN, actualEv, askLines, PetMood.PANIC)
                return
            }
            flatStreak = if (ev.aiState == 0 && ev.aiAdvantage in Rules.DRAW_RANGE) flatStreak + 1 else 0
            if (ply >= Rules.MIN_AI_DRAW_PLY && flatStreak >= Rules.DRAW_STREAK && roll("draw", tier.drawProbability)) {
                val base = if (tier.number >= 4) Lines.drawAskHigh else Lines.drawAsk
                val custom = if (aiRefusedDraw && !e07Used) sceneLines("E07").also { if (it.isNotEmpty()) e07Used = true } else emptyList()
                ask(PetRequestType.DRAW, actualEv, custom.ifEmpty { base }, PetMood.IDLE)
                return
            }
        }
        commitAi(
            actualEv,
            banter = true,
            thinkDurationMs = thinkDurationMs,
            changed = memoryChangedMove,
            onPlayed = { handleHiddenTurn(before, ev, memoryTurn, normalTurn) },
            harassedPoke = harassedPoke,
            harassedDizzy = harassedDizzy,
            expectedGeneration = gen,
        )
        if (game.value.winner == null) {
            e12Armed = false
        }
    }

    private fun observeAiTurnMemory(before: GameUiState, ev: PositionEvaluation): AiTurnMemoryResult? {
        if (before.mode != "ai" || !before.started || before.winner != null) return null
        if (!ev.hasValidScore) return null
        val ai = 3 - before.human
        val allLosing = ev.openingSource != "book" && ev.allCandidatesChecked && ev.allCandidatesLosing &&
            ev.rankedMoves.isNotEmpty() && ev.rankingComplete && ev.hasValidScore
        val humanEvent = if (before.moves.lastOrNull()?.player == before.human) {
            classifyHumanMemoryEvent(before.moves, before.human, ai)
        } else {
            HumanMemoryEvent.NONE
        }
        val observation = AiTurnMemoryObservation(
            ply = before.moves.size,
            allCandidatesLosing = allLosing,
            aiHardWin = ev.aiState == 1,
            humanEvent = humanEvent,
        )
        val result = processAiTurnMemory(hiddenMemory, memoryTracker, observation, prefs.value.memoryEnabled)
        if (prefs.value.memoryEnabled) hiddenMemory = result.memory
        memoryTracker = result.tracker
        if (!memoryTracker.invalidated) checkpoints[before.moves.size] = memoryTracker to hiddenMemory.performanceP
        if (i08Armed && ev.allCandidatesChecked && ev.openingSource != "book" && ev.rankedMoves.isNotEmpty() && ev.hasValidScore && ev.rankingComplete && ev.aiState != -1) i08Confirmed = true
        return result
    }

    private fun handleHiddenTurn(
        before: GameUiState, ev: PositionEvaluation, result: AiTurnMemoryResult?, normalTurn: Int,
    ) {
        val enabled = prefs.value.memoryEnabled && !memoryTracker.invalidated
        if (!enabled || result == null || !ev.allCandidatesChecked || !ev.rankingComplete ||
            ev.openingSource == "book" || ev.rankedMoves.isEmpty() || !ev.hasValidScore) {
            j04DueRound = -1
            return
        }
        val tracker = memoryTracker
        if (tracker.consecutiveAllLosing == 0 && !tracker.persistentActive && !result.persistentReleasedNow &&
            !aiAskedResign && j04DueRound < 0 && before.moves.size >= 11 && !jCoverPlayed && Random.nextDouble() < 0.04) {
            val key = if (!j04Spoken && Random.nextBoolean()) "J04" else "J01"
            jCoverPlayed = scene(key, PetMood.IDLE)
            if (jCoverPlayed && key == "J04") j04Spoken = true
        }
        if (result.persistentReleasedNow && ev.aiState != -1) {
            jHiddenUsed = false
            if (!aiAskedResign) {
                jReleasedCount++
                jReleasedEver = true
                jReleasedRound = normalTurn
                if (!j04Spoken) {
                    j04DueRound = normalTurn + Random.nextInt(1, 4)
                    j04ExpireRound = j04DueRound
                }
            } else {
                j04DueRound = -1
            }
        }
        if (j04DueRound > 0 && !j04Spoken) {
            if (tracker.consecutiveAllLosing >= 2 || tracker.persistentActive) {
                j04DueRound = -1
                if (!j05Spoken && result.persistentReleasedNow != true && Random.nextDouble() < 0.4) {
                    if (scene("J05", PetMood.IDLE)) j05Spoken = true
                }
            } else if (normalTurn > j04ExpireRound) {
                j04DueRound = -1
            } else if (normalTurn >= j04DueRound && whale.value.pending == null && !aiAskedResign &&
                tracker.consecutiveAllLosing == 0 && !tracker.persistentActive && ev.aiState != -1) {
                if (Random.nextDouble() < 0.35) {
                    val key = if (jReleasedCount >= 2) "J06" else "J04"
                    if (scene(key, PetMood.IDLE)) {
                        j04Spoken = true
                        j04DueRound = -1
                    }
                }
            }
        }
        if (tracker.persistentActive && tracker.consecutiveAllLosing >= 3 && !jHiddenUsed && (!aiAskedResign || humanRefusedAiResign) &&
            Random.nextDouble() < 0.14) {
            val gaps = recentHumanGaps.toList()
            val key = when {
                humanRefusedAiResign && tracker.consecutiveAllLosing >= 4 -> "J07"
                gaps.size >= 3 && gaps.all { it < 1800L } -> "J02"
                gaps.isNotEmpty() && gaps.last() >= 5000L -> "J03"
                else -> "J01"
            }
            if (scene(key, if (key == "J03") PetMood.THINK else PetMood.IDLE)) {
                jHiddenUsed = true
                if (key == "J07") j05Spoken = false
            }
        }
        lastNormalAiHardWin = ev.aiState == 1
    }

    private suspend fun applyMemoryMoveSelection(
        before: GameUiState, ev: PositionEvaluation, gen: Long,
    ): Pair<PositionEvaluation, Boolean> {
        val enabled = prefs.value.memoryEnabled && !memoryTracker.invalidated && !memoryTracker.settled
        val originalMove = ev.move ?: return ev to false
        if (!enabled || ev.noAlternative || !ev.rankingComplete || ev.aiState == 1 ||
            before.moves.size !in 1..9) return ev to false
        val epoch = memoryEpoch
        val ai = 3 - before.human
        val ply = before.moves.size
        var chosenEv = ev
        var changed = false
        val distinctMoves = ev.rankedMoves.map { it.move }.distinct()
        val singlePoint = distinctMoves.size <= 1
        val tryPerturb = ev.rawTopScore?.isFinite() == true && shouldTryBookPerturbation(
            memory = hiddenMemory,
            board = before.moves,
            originalMove = originalMove,
            enabled = true,
            ply = ply,
            openingSource = ev.openingSource,
            singlePoint = singlePoint,
            usedThisGame = memoryTracker.bookPerturbUsed,
            usedThisTurn = false,
            random = Random.nextDouble(),
        )
        if (tryPerturb) {
            memoryTracker = memoryTracker.copy(bookPerturbUsed = memoryTracker.bookPerturbUsed + 1)
            val originalScored = ev.rankedMoves.singleOrNull { it.move == originalMove } ?: return ev to false
            try {
                val altEv = evaluate(main, before.current, originalMove.r to originalMove.c, 1.0)
                if (gen != generation) throw CancellationException()
                if (epoch != memoryEpoch || !altEv.rankingComplete || altEv.noAlternative) return ev to false
                val altScored = altEv.rankedMoves.firstOrNull { it.move == altEv.move } ?: return ev to false
                val picked = chooseBookAlternativeMove(
                    before.moves, before.human, ai, originalScored, altScored, enabled = true, memory = hiddenMemory,
                )
                if (picked != null && picked != originalMove) {
                    chosenEv = altEv.copy(move = picked)
                    changed = true
                }
            } catch (error: CancellationException) {
                throw error
            } catch (_: Exception) {
                // 重新分析失败时回退原首选，不触发悔棋。
            }
            if (gen != generation) throw CancellationException("对局已重置，丢弃旧思考结果")
        }
        if (!changed && ev.openingSource != "book") {
            val adjusted = chooseMemoryAdjustedMove(
                board = before.moves,
                human = before.human,
                ai = ai,
                ply = ply,
                candidates = ev.rankedMoves,
                scoresComplete = ev.rankingComplete,
                originalMove = originalMove,
                noAlternative = ev.noAlternative,
                openingSource = ev.openingSource,
                enabled = true,
                memory = hiddenMemory,
            )
            if (adjusted != null && adjusted != originalMove) {
                chosenEv = ev.copy(move = adjusted)
                changed = true
            }
        }
        return chosenEv to (changed || tryPerturb)
    }

    private fun roll(action: String, probability: Double) = rolled.add(action) && Random.nextDouble() < probability

    private fun ask(type: PetRequestType, ev: PositionEvaluation, lines: List<String>, mood: PetMood) {
        deferredKey = null
        mood(mood)
        whale.value = whale.value.copy(pending = PetRequest(type, ev, dialogue.pick(lines)))
        bounce()
    }

    private suspend fun commitAi(
        ev: PositionEvaluation,
        banter: Boolean = true,
        thinkDurationMs: Long = 0L,
        changed: Boolean = false,
        onPlayed: () -> Unit = {},
        harassedPoke: Boolean = false,
        harassedDizzy: Boolean = false,
        expectedGeneration: Long = generation,
        boardBeforeOverride: List<Move>? = null,
    ) {
        if (expectedGeneration != generation) throw CancellationException("对局已重置，丢弃旧落子")
        checkMidnight()
        commit(
            checkNotNull(ev.move) { "引擎未返回合法落点" },
            forced = ev.noAlternative || ev.aiState == 1 || !ev.rankingComplete ||
                (ev.openingSource != "book" && ev.rankedMoves.size < 2),
            boardBeforeOverride = boardBeforeOverride,
            source = ev.openingSource.ifBlank { "searched" },
        )
        val previous = previousAi?.aiAdvantage ?: 0
        previousAi = ev
        if (game.value.winner != null) {
            naturalEnd(true)
        } else if (banter) {
            val current = game.value
            val key = matchScenes.afterAI(current.moves, current.human, history.value, ev, thinkDurationMs,
                changed, prefs.value.memoryEnabled && !memoryTracker.invalidated)
            val previousScene = lastScenePly
            onPlayed()
            val tier = level.number
            val bigReverse = (zone > 0 && (ev.aiState == -1 || ev.aiAdvantage <= -280)) ||
                (zone < 0 && (ev.aiState == 1 || ev.aiAdvantage >= 280))
            when {
                lastScenePly != previousScene && lastScenePly == current.moves.size -> Unit
                key != null && scene(key, matchMood(key)) -> matchScenes.mark(key, current.moves.size)
                bigReverse -> banter(ev, previous)
                harassedDizzy -> speak(if (tier <= 2) Lines.thinkDoneDizzyLow else Lines.thinkDoneDizzyHigh, PetMood.DIZZY, 4200)
                harassedPoke -> speak(if (tier <= 2) Lines.thinkDonePokeLow else Lines.thinkDonePokeHigh, PetMood.SMUG, 4000)
                thinkDurationMs >= 5000L -> speak(
                    when {
                        tier <= 2 -> Lines.thinkLongDoneLow
                        tier >= 4 -> Lines.thinkLongDoneHigh
                        else -> Lines.thinkLongDoneMid
                    },
                    PetMood.IDLE,
                    4200,
                )
                game.value.mode == "ai" && game.value.moves.size <= 4 && ev.openingSource != "book" && !offBookTeased -> {
                    offBookTeased = true
                    speak(if (tier <= 2) Lines.offBookLow else Lines.offBookHigh, PetMood.IDLE, 4200)
                }
                game.value.moves.size >= 50 && !marathonTeased -> {
                    marathonTeased = true
                    speak(Lines.marathon, PetMood.IDLE, 4200)
                }
                else -> banter(ev, previous)
            }
            scheduleIdleReminder()
        } else {
            scheduleIdleReminder()
        }
    }

    private fun naturalEnd(aiMoved: Boolean) {
        idleReminder?.cancel()
        val current = game.value
        val winner = checkNotNull(current.winner)
        val ai = 3 - current.human
        val memoryOk = prefs.value.memoryEnabled && !memoryTracker.invalidated
        val summary = if (current.mode == "ai" && memoryOk && !memoryTracker.settled)
            matchScenes.finish(getApplication<Application>(), current, winner, history.value, hiddenMemory.strengthS,
                hiddenMemory.performanceP - hiddenMemory.strengthS, memoryTracker.missedCount, memoryTracker.undoCount)
            else null
        val lossRounds = memoryTracker.consecutiveAllLosing
        val independent = !usedAssist && assistAnalyzeCount == 0 && undoCount == 0
        finish(
            winner,
            if (winner == current.human || current.moves.size >= Rules.LONG_GAME_PLY) 4 else 2,
            reason = "natural",
        )
        if (current.mode != "ai") {
            if (winner == 0) speakResult(Lines.localEndDraw, PetMood.SMUG, 4800)
            else speakResult(Lines.localEndWin, PetMood.SMUG, 4800, values = arrayOf("side" to if (winner == 1) "黑" else "白"))
            return
        }
        val postKey: String? = when {
            e01Active && winner == ai -> "E01A"
            e01Active && winner == current.human -> "E01B"
            e02Active && winner == ai -> "E02A"
            e02Active && winner == current.human -> "E02B"
            humanRefusedDraw && winner == ai -> "E06A"
            aiRefusedDraw && winner == current.human -> "E06B"
            undoCount >= 2 && winner == current.human -> "E05A"
            undoCount >= 2 && winner == ai -> "E05B"
            i07Adopted && adoptedAssistCount > 0 && winner == current.human -> "I07"
            i08Confirmed && memoryOk && winner != current.human -> "I08"
            winner == current.human && lossRounds >= 3 && memoryOk -> if (independent) "J08B" else "J08A"
            jReleasedEver && winner == ai && memoryOk -> "J09"
            e12Armed && winner == ai -> "E12"
            pendingD03 != null -> "D03$pendingD03"
            pendingD04 -> "D04"
            else -> null
        }
        val postMood = when (postKey?.take(3)) {
            "E01", "E02", "E06" -> if (postKey.orEmpty().endsWith("A")) PetMood.SMUG else PetMood.PANIC
            "E05" -> if (postKey.orEmpty().endsWith("A")) PetMood.IDLE else PetMood.SMUG
            "D03" -> if (postKey.orEmpty().endsWith("A")) PetMood.IDLE else PetMood.THINK
            "J08" -> PetMood.IDLE
            "J09", "D04", "I07" -> PetMood.SMUG
            else -> PetMood.IDLE
        }
        var spoke = postKey != null && scene(postKey, postMood, duration = 5200)
        if (!spoke && summary != null) spoke = scene(summary, matchMood(summary), duration = 5000)
        if (!spoke) {
            val e13 = when {
                winner == current.human && !usedAssist && assistAnalyzeCount == 0 && undoCount == 0 -> "E13A"
                current.moves.size >= Rules.LONG_GAME_PLY && winner != 0 -> "E13B"
                else -> null
            }
            if (e13 != null) spoke = scene(e13, if (e13 == "E13A") PetMood.IDLE else PetMood.THINK, duration = 5000)
        }
        if (!spoke) {
            val low = level.number <= 2
            val isBlitz = current.moves.size <= 12
            when {
                winner == current.human && aiWasWinning -> speakResult(Lines.comebackHuman, PetMood.PANIC, 5200)
                winner == current.human && isBlitz -> speakResult(Lines.blitzHuman, PetMood.PANIC, 5200)
                winner == current.human && aiMoved -> speakResult(if (low) Lines.aiEndHumanLow else Lines.aiEndHuman, PetMood.PANIC, 5000)
                winner == current.human -> speakResult(if (low) Lines.humanWinLow else Lines.humanWin, PetMood.PANIC, 5000)
                !aiMoved -> speakResult(Lines.humanEndOther, PetMood.SMUG, 5000)
                usedAssist && winner != 0 -> speakResult(Lines.assistLoss, PetMood.SMUG, 5200)
                humanWasWinning && winner != 0 -> speakResult(Lines.comebackAi, PetMood.SMUG, 5200)
                isBlitz && winner != 0 -> speakResult(Lines.blitzAi, PetMood.SMUG, 5000)
                else -> speakResult(if (low) Lines.aiWinLow else Lines.aiWin, PetMood.SMUG, 5000)
            }
        }
        if (!e11Spoken && winner == current.human && lastBoastPly >= 0 &&
            current.moves.size - lastBoastPly <= 4) {
            e11Spoken = true
            deferScene("E11B", PetMood.THINK)
        }
        scheduleLongIdle()
    }

    private fun finish(winner: Int, reward: Int, reason: String = "natural") {
        val current = game.value
        val now = System.currentTimeMillis()
        invalidateDialogue()
        game.value = current.copy(winner = winner, suggestion = null)
        if (reason == "natural" && winner != 0) {
            gameEndedByFive = hasFive(current.moves, winner)
            naturalWinner = winner
        } else {
            gameEndedByFive = false
            naturalWinner = 0
        }
        settleMemoryAtFinish(current, winner, reason)
        history.value = listOf(GameRecord(UUID.randomUUID().toString(), now,
            current.mode, if (current.mode == "ai") current.human else 0, winner, current.moves,
            reversalPly = reversalPly)) + history.value
        g10Shown = false
        abandonTimes.clear()
        sideSwitchTimes.clear()
        lastScenePly = -1
        if (current.mode == "ai") {
            affinity(reward)
            if (reason != "resign") sceneMemory = sceneMemory.copy(resignStreak = 0)
            lastFinishAt = now
            lastFinishWinner = winner
            lastFinishHuman = current.human
            lastFinishMode = current.mode
            if (winner == current.human) lastAiLossAt = now
            val count = history.value.count { it.mode == "ai" }
            val tier = listOf(10, 50, 100, 500).lastOrNull { it <= count } ?: 0
            if (tier > sceneMemory.g06Tier) {
                sceneMemory = sceneMemory.copy(g06Tier = tier)
                pendingG06Key = "G06$tier"
                pendingG06Games = count
            }
        }
        scheduleLongIdle()
        save()
    }

    private fun settleMemoryAtFinish(current: GameUiState, winner: Int, reason: String) {
        if (current.mode != "ai") return
        val tracker = memoryTracker
        if (tracker.settled) return
        val invalid = reason == "early_resign" || reason == "local"
        if (invalid || tracker.invalidated || !prefs.value.memoryEnabled) {
            memoryTracker = tracker.copy(
                settled = true,
                earlyResign = reason == "early_resign" || tracker.earlyResign,
            )
            return
        }
        val outcome = when {
            winner == 0 -> GameOutcome.DRAW
            winner == current.human -> GameOutcome.HUMAN_WIN
            else -> GameOutcome.HUMAN_LOSS
        }
        val normalResigned = reason == "resign" || reason == "ai_resign"
        var next = hiddenMemory.settleEffectiveGame(outcome)
        if (!tracker.usedAssist) {
            next = settleOpeningBook(
                state = next,
                snapshots = tracker.snapshots,
                outcome = outcome,
                gameId = tracker.gameId,
                firstLosingPly = tracker.firstLosingPly,
                lastLosingPly = tracker.lastLosingPly,
                undoCount = tracker.undoCount,
                normalResigned = normalResigned,
            )
        }
        hiddenMemory = next.copy(performanceP = next.strengthS)
        checkpoints.clear()
        memoryTracker = tracker.copy(settled = true, normalResigned = normalResigned)
        persistHiddenMemory()
    }

    private fun rollbackMemorySnapshots(remainingMoves: Int) {
        matchScenes.rewind(remainingMoves)
        val tracker = memoryTracker
        if (tracker.settled || tracker.invalidated) return
        checkpoints.keys.removeAll { it > remainingMoves }
        val checkpoint = checkpoints.values.lastOrNull()
        hiddenMemory = hiddenMemory.copy(performanceP = checkpoint?.second ?: hiddenMemory.strengthS)
        val restored = checkpoint?.first ?: GameMemoryTracker(gameId = tracker.gameId, epoch = tracker.epoch)
        memoryTracker = restored.copy(
            snapshots = rollbackOpeningSnapshots(tracker, remainingMoves).snapshots,
            undoCount = tracker.undoCount + 1, bookPerturbUsed = tracker.bookPerturbUsed,
        )
    }

    private fun recordOpeningMove(boardBefore: List<Move>, move: Move, forced: Boolean, source: String) {
        val current = game.value
        if (current.mode != "ai" || !current.started || move.player == current.human || boardBefore.size !in 1..9) return
        val tactical = immediateWinningPoints(boardBefore, current.human).isNotEmpty() ||
            immediateWinningPoints(boardBefore, move.player).isNotEmpty()
        memoryTracker = recordOpeningSnapshot(
            tracker = memoryTracker,
            boardBefore = boardBefore,
            move = move,
            moveNumber = boardBefore.size + 1,
            forced = forced || tactical,
            source = source,
            enabled = prefs.value.memoryEnabled,
        )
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
        if (next == 2) aiWasWinning = true
        if (next == -2) humanWasWinning = true
        val low = level.number <= 2
        val swing = ev.aiAdvantage - previous
        if (old > 0 && next < 0 && (swing <= -420 || ev.aiState == -1)) {
            stage = 1
            lastBanter = ply
            reversalPly = reversalPly ?: ply
            speak(if (low) Lines.reverseHumanLow else Lines.reverseHuman, PetMood.PANIC)
            if (!e11Spoken && lastBoastPly >= 0 && ply - lastBoastPly in 1..4 &&
                System.currentTimeMillis() - lastBoastAt <= 90_000L) {
                e11Spoken = true
                deferScene("E11A", PetMood.THINK)
            }
            return
        }
        if (old < 0 && next > 0 && (swing >= 420 || ev.aiState == 1)) {
            stage = 1
            lastBanter = ply
            reversalPly = reversalPly ?: ply
            speak(if (low) Lines.reverseAiLow else Lines.reverseAi, PetMood.SMUG)
            return
        }
        if (old != next) {
            stage = 1
            if (next == 0) {
                if (whale.value.speech.isEmpty()) mood(PetMood.IDLE)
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
        if (next > 0) {
            lastBoastPly = ply
            lastBoastAt = System.currentTimeMillis()
        } else {
            lastPraisePly = ply
            lastPraiseAt = System.currentTimeMillis()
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

    fun openRecordsPage() {
        if (!ready) return
        if (!sceneMemory.recordsSeen) {
            sceneMemory = sceneMemory.copy(recordsSeen = true)
            save()
            scene("G12A", PetMood.IDLE)
        }
    }

    private fun stopReplayAnalysis() {
        replayAnalysisJob?.cancel()
        replayAnalysisJob = null
        cancelAnalysis(review)
        val running = replayPage.value ?: return
        if (!running.busy) return
        evaluationToken++
        thinkTimerJob?.cancel()
        thinkTimerJob = null
        dizzyHoldUntil = 0L
        game.value = game.value.copy(thinkingSeconds = 0, dizzyHolding = false)
        replayPage.value = running.copy(busy = false)
    }

    fun openReplay(record: GameRecord) {
        stopReplayAnalysis()
        lastUserActionAt = System.currentTimeMillis()
        val wasOpened = record.id in sceneMemory.openedRecordIds
        val ids = (sceneMemory.openedRecordIds + record.id).takeLast(60)
        sceneMemory = sceneMemory.copy(openedRecordIds = ids)
        replayOpenId = record.id
        replayAnalyzedStep = -1
        replayAnalyzeRepeat = 0
        replayEndSeen = false
        replaySeekCount = 0
        replaySeekAt = 0L
        replayG15B = false
        replayReversalSeen = false
        replaySeekJob?.cancel()
        invalidateDialogue()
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
        val first = history.value.lastOrNull()
        val longest = history.value.maxByOrNull { it.moves.size }
        val shortest = history.value.minByOrNull { it.moves.size }
        val key = when {
            record.reversalPly != null -> "G14A"
            record.id == first?.id -> "G13A"
            record.id == longest?.id -> "G13B"
            record.id == shortest?.id -> "G13C"
            wasOpened -> "G12B"
            else -> null
        }
        val spoke = key != null && scene(key, if (key.startsWith("G14")) PetMood.THINK else PetMood.IDLE)
        if (!spoke) {
            val replayLines = when {
                record.mode == "ai" && record.winner == record.humanPlayer -> Lines.replayOpenWin
                record.winner == 0 -> Lines.replayOpenDraw
                else -> Lines.replayOpen
            }
            speak(replayLines)
        }
        save()
    }

    fun closeReplay() {
        stopReplayAnalysis()
        replaySeekJob?.cancel()
        replaySeekJob = null
        invalidateDialogue()
        replayPage.value = null
    }

    fun replayTo(step: Int) {
        val current = replayPage.value ?: return
        if (current.busy) return
        val newStep = step.coerceIn(0, current.record.moves.size)
        val prev = current.step
        invalidateDialogue()
        replayPage.value = current.copy(step = newStep,
            suggestion = null, evaluation = null, error = null)
        if (newStep == prev) return
        lastUserActionAt = System.currentTimeMillis()
        val total = current.record.moves.size
        if (current.record.reversalPly != null && newStep == current.record.reversalPly && !replayReversalSeen) {
            replayReversalSeen = true
            scene("G14B", PetMood.THINK)
        }
        if (newStep == total && prev < total && !replayEndSeen) {
            replayEndSeen = true
            scene("G15C", PetMood.IDLE)
        }
        val now = System.currentTimeMillis()
        if (now - replaySeekAt <= 400L) replaySeekCount++ else replaySeekCount = 1
        replaySeekAt = now
        replaySeekJob?.cancel()
        if (replaySeekCount >= 3 && !replayG15B) {
            val opened = replayOpenId
            replaySeekJob = viewModelScope.launch {
                delay(320L)
                val page = replayPage.value ?: return@launch
                if (page.record.id == opened && page.step == newStep && !page.busy && !replayG15B) {
                    replayG15B = true
                    scene("G15B", PetMood.IDLE)
                }
            }
        }
    }

    fun analyzeReplay() {
        val current = replayPage.value ?: return
        if (current.busy || game.value.busy || !beginPetInteraction()) return
        lastUserActionAt = System.currentTimeMillis()
        if (replayAnalyzedStep == current.step) replayAnalyzeRepeat++ else {
            replayAnalyzedStep = current.step
            replayAnalyzeRepeat = 1
        }
        val running = current.copy(busy = true, suggestion = null, evaluation = null, error = null)
        replayPage.value = running
        replayAnalysisJob = viewModelScope.launch {
            try {
                reset(review, current.current)
                if (replayPage.value !== running) return@launch
                restore(review, current.visibleMoves)
                if (replayPage.value !== running) return@launch
                val ev = evaluate(review, current.current)
                if (replayPage.value !== running) return@launch
                replayPage.value = running.copy(busy = false, evaluation = ev, suggestion = ev.move,
                    error = if (ev.move == null) "这一局面已无可分析的落点" else null)
                invalidateDialogue()
                ev.move?.let { speakResult(Lines.replayAnalyzed, PetMood.SMUG, values = arrayOf("coord" to it.coord)) }
                if (replayAnalyzeRepeat >= 2) deferScene("G15A", PetMood.IDLE)
                if (analysisFailedOnce && ev.move != null) {
                    analysisFailedOnce = false
                    deferScene("G20", PetMood.IDLE)
                }
                save()
            } catch (error: Exception) {
                if (error is CancellationException) throw error
                if (replayPage.value === running) {
                    analysisFailedOnce = true
                    replayPage.value = running.copy(busy = false, error = "复盘分析失败：${error.message}")
                }
            } finally {
                replayPage.releaseAnalysis(running)
            }
        }
    }

    private fun beginPetInteraction(): Boolean {
        if (!ready || whale.value.pending != null) return false
        speech?.cancel()
        speechUntil = 0L
        speechPriority = 0
        deferredKey = null
        whale.value = whale.value.copy(speech = "", mood = if (game.value.busy || replayPage.value?.busy == true) PetMood.THINK else PetMood.IDLE)
        return true
    }

    fun poke(peek: Boolean = false) {
        if (!beginPetInteraction()) return
        val now = System.currentTimeMillis()
        if (game.value.busy || replayPage.value?.busy == true) {
            lastUserActionAt = now
            thinkHarassedPoke = true
            val tier = level.number
            if (++thinkPokeCount >= 4) {
                thinkPokeCount = 0
                speak(if (tier <= 2) Lines.thinkPokeAngryLow else Lines.thinkPokeAngryHigh, PetMood.PANIC, 2500)
            } else {
                speak(
                    when {
                        tier <= 2 -> Lines.thinkPokeLow
                        tier >= 4 -> Lines.thinkPokeHigh
                        else -> Lines.thinkPokeMid
                    },
                    PetMood.THINK,
                    2200,
                )
            }
            bounce()
            return
        }
        if (++pokeCount >= 4) {
            pokeCount = 0
            lastUserActionAt = now
            speak(Lines.pokeAngry, PetMood.PANIC, 3600)
            bounce()
            save()
            return
        }
        if (now < dizzyUntil && scene("F03A", PetMood.DIZZY, duration = 3400)) {
            lastUserActionAt = now; bounce(); save(); return
        }
        if (peek && scene("F06", PetMood.IDLE, duration = 3600)) {
            lastUserActionAt = now; bounce(); save(); return
        }
        if (lastAiLossAt > 0 && now - lastAiLossAt <= 120_000L && !f01Used &&
            game.value.winner != null && game.value.mode == "ai" && game.value.winner == game.value.human &&
            scene("F01", PetMood.IDLE, duration = 3800)) {
            f01Used = true
            lastUserActionAt = now; bounce(); save(); return
        }
        if (sceneMemory.reengage && scene("G17C", PetMood.IDLE, duration = 3600)) {
            sceneMemory = sceneMemory.copy(reengage = false)
            lastUserActionAt = now; bounce(); save(); return
        }
        val longAway = now - lastUserActionAt >= 120_000L
        lastUserActionAt = now
        if (longAway && scene("G04A", PetMood.IDLE, duration = 3800)) {
            bounce(); save(); return
        }
        if (level.number >= 4) speak(Lines.pokeHigh, duration = 3400)
        else speak(Lines.pokeLow, PetMood.SMUG, 3400)
        bounce()
        save()
    }

    fun shake() {
        if (!beginPetInteraction()) return
        val now = System.currentTimeMillis()
        affinity(-1)
        if (game.value.busy || replayPage.value?.busy == true) {
            thinkHarassedDizzy = true
            dizzyHoldUntil = now + 3000L
            dizzyUntil = now + 3000L
            game.value = game.value.copy(dizzyHolding = true)
            speak(Lines.thinkShake, PetMood.DIZZY, 3000)
            bounce()
            save()
            return
        }
        val previous = dizzyUntil
        if (previous > 0 && now - previous in 0..2500L && scene("F03B", PetMood.DIZZY, duration = 3600)) {
            dizzyUntil = now + 3000L
            bounce(); save(); return
        }
        if (lastFinishMode == "ai" && now - lastFinishAt <= 30_000L && lastFinishWinner != 0) {
            val key = if (lastFinishWinner != lastFinishHuman) "F02A" else "F02B"
            if (scene(key, PetMood.DIZZY, duration = 3800)) {
                dizzyUntil = now + 3000L
                bounce(); save(); return
            }
        }
        speak(Lines.shake, PetMood.DIZZY)
        dizzyUntil = now + 3000L
        bounce()
        save()
    }

    fun petDragEnd(drop: PetDrop, coveredCenter: Boolean, coveredWinLine: Boolean) {
        if (!ready) return
        val now = System.currentTimeMillis()
        if (drop.dizzy) {
            dragDocks.clear()
            return
        }
        if (!beginPetInteraction()) return
        dragDocks.addLast(now to drop.dock)
        while (dragDocks.isNotEmpty() && now - dragDocks.first().first > 20_000L) dragDocks.removeFirst()
        if (coveredCenter && scene("F04", PetMood.IDLE, duration = 3600)) return
        if (coveredWinLine && gameEndedByFive && naturalWinner != 0 && game.value.winner == naturalWinner) {
            val key = if (naturalWinner == game.value.human) "F07A" else "F07B"
            if (scene(key, if (key == "F07A") PetMood.PANIC else PetMood.SMUG, duration = 3800)) return
        }
        val recent = dragDocks.filter { it.second != 0 }
        val alternations = recent.zipWithNext().count { (a, b) -> a.second != b.second }
        if (recent.size >= 3 && (alternations >= 2 || recent.size >= 3) &&
            scene("F05", PetMood.PANIC, duration = 3600)) {
            dragDocks.clear()
            return
        }
        if (drop.dock != 0 && scene("F08A", PetMood.IDLE, duration = 3600, direct = true)) return
        speak(listOf("好啦，我就坐这儿～", "咦，换个位置看棋？", "轻点放，小鲸站稳啦！"), PetMood.IDLE, 3000)
    }

    fun openAssist() {
        if (!beginPetInteraction()) return
        if (game.value.busy || replayPage.value?.busy == true) {
            speak(listOf("军师在算啦，再等我一下～", "让我把这几手看完嘛！", "别急，马上就好啦。"), PetMood.THINK, 2200)
            return
        }
        lastUserActionAt = System.currentTimeMillis()
        val local = (replayPage.value?.record?.mode ?: game.value.mode) != "ai"
        val inReplay = replayPage.value != null
        dismissedAssistToggles++
        if (dismissedAssistToggles >= 4 && scene("D08", PetMood.SMUG, duration = 3400)) {
            dismissedAssistToggles = 0
            bounce(); save(); return
        }
        val tracker = memoryTracker
        if (!local && !inReplay && !i01Shown && prefs.value.memoryEnabled && !tracker.invalidated &&
            game.value.started && game.value.winner == null && (Random.nextDouble() < (if (tracker.persistentActive) 0.5 else 0.08)) &&
            scene("I01", PetMood.IDLE, duration = 4200)) {
            i01Shown = true
            i01PendingClose = true
            bounce(); save(); return
        }
        speak(when {
            local -> Lines.assistOpenLocal
            level.number >= 4 -> Lines.assistOpenHigh
            else -> Lines.assistOpenLow
        }, PetMood.SMUG, if (local) 4000 else 4500)
        bounce()
        save()
    }

    fun closeAssist() {
        if (!ready) return
        dismissedAssistToggles++
        if (dismissedAssistToggles >= 4 && scene("D08", PetMood.SMUG, duration = 3400)) {
            dismissedAssistToggles = 0
        } else if (i01PendingClose && !i02Spoken && scene("I02", PetMood.IDLE, duration = 3400)) {
            i02Spoken = true
        }
        i01PendingClose = false
    }

    private fun handleLaunchScenes(): Boolean {
        val day = today()
        val old = sceneMemory
        val yesterday = dayString(-86_400_000L)
        var spoke = false
        if (!old.firstSeen) {
            sceneMemory = old.copy(firstSeen = true, lastLaunchDay = day, launchStreak = 1)
            spoke = scene("G01", PetMood.IDLE, duration = 4400)
        } else {
            val sameDay = old.lastLaunchDay == day
            val streak = if (sameDay) old.launchStreak else if (old.lastLaunchDay == yesterday) old.launchStreak + 1 else 1
            val gap = dayGap(old.lastLaunchDay, day)
            sceneMemory = old.copy(lastLaunchDay = day, launchStreak = streak)
            spoke = when {
                sameDay -> scene("G02A", PetMood.SMUG, duration = 4200)
                streak >= 2 -> scene("G02B", PetMood.SMUG, duration = 4200)
                gap >= 7 -> scene("G03", PetMood.IDLE, duration = 4400)
                else -> false
            }
        }
        if (sceneMemory.g08Day != day) {
            val cal = Calendar.getInstance()
            val dow = cal.get(Calendar.DAY_OF_WEEK)
            val month = cal.get(Calendar.MONTH) + 1
            val dom = cal.get(Calendar.DAY_OF_MONTH)
            val g08 = when {
                month == 1 && dom == 1 -> "G08B"
                (month == 5 && dom == 1) || (month == 10 && dom == 1) -> "G08C"
                dow == Calendar.SATURDAY || dow == Calendar.SUNDAY -> "G08A"
                else -> null
            }
            sceneMemory = sceneMemory.copy(g08Day = day)
            if (g08 != null && Random.nextDouble() < 0.6) pendingG08Key = g08
        }
        if (sceneMemory.downgradePending) pendingG07B = true
        if (sceneMemory.activeDay.isBlank()) sceneMemory = sceneMemory.copy(activeDay = day)
        save()
        return spoke
    }

    private fun dayString(offsetMs: Long): String =
        SimpleDateFormat("yyyy-MM-dd", Locale.ROOT).format(Date(System.currentTimeMillis() + offsetMs))

    private fun dayGap(from: String, to: String): Int {
        if (from.isBlank()) return 0
        return try {
            val fmt = SimpleDateFormat("yyyy-MM-dd", Locale.ROOT)
            val a = fmt.parse(from) ?: return 0
            val b = fmt.parse(to) ?: return 0
            Math.round((b.time - a.time) / 86_400_000.0).toInt()
        } catch (_: Exception) {
            0
        }
    }

    private fun greet(skip: Boolean = false) {
        val day = today()
        if (greetingDay == day) return
        greetingDay = day
        affinity(1)
        if (skip) return
        speak(when (Calendar.getInstance().get(Calendar.HOUR_OF_DAY)) {
            in 5..10 -> Lines.morning
            in 11..17 -> Lines.afternoon
            in 18..22 -> Lines.evening
            else -> Lines.night
        }, duration = 4600)
    }

    private fun scheduleLongIdle() {
        longIdleJob?.cancel()
        longIdleJob = null
        if (!ready) return
        val cur = game.value
        if (cur.mode != "ai") return
        if (cur.winner == null && cur.busy) return
        val gen = generation
        if (!cur.started && cur.winner == null) {
            longIdleJob = viewModelScope.launch {
                delay(75_000L)
                val now = game.value
                if (gen != generation || now.started || now.winner != null || whale.value.pending != null) return@launch
                scene("G09A", PetMood.IDLE, duration = 3800)
            }
        } else if (cur.winner != null) {
            val w = cur.winner
            longIdleJob = viewModelScope.launch {
                delay(75_000L)
                val now = game.value
                if (gen != generation || now.winner != w || whale.value.pending != null) return@launch
                scene("G09B", PetMood.IDLE, duration = 3800)
            }
        }
    }

    private fun checkMidnight() {
        if (!ready) return
        val day = today()
        val sm = sceneMemory
        if (sm.activeDay == day) return
        val prev = sm.activeDay
        sceneMemory = sm.copy(activeDay = day)
        if (prev.isNotBlank() && sm.midnightDay != day && game.value.started && game.value.winner == null &&
            game.value.mode == "ai") {
            scene("G05B", PetMood.IDLE, duration = 3800)
            sceneMemory = sceneMemory.copy(midnightDay = day)
        }
        save()
    }

    fun setForeground(active: Boolean) {
        if (!ready) return
        val now = System.currentTimeMillis()
        if (active) {
            if (lastForegroundAt == 0L) lastForegroundAt = now
            checkMidnight()
            if (sceneMemory.playMillis >= 3_600_000L && !sceneMemory.hourSaid) {
                sceneMemory = sceneMemory.copy(hourSaid = true)
                pendingG05A = true
                save()
            }
            drainPending()
        } else if (lastForegroundAt > 0L) {
            val total = sceneMemory.playMillis + (now - lastForegroundAt).coerceAtLeast(0L)
            lastForegroundAt = 0L
            var sm = sceneMemory.copy(playMillis = total)
            if (total >= 3_600_000L && !sm.hourSaid) {
                sm = sm.copy(hourSaid = true)
                pendingG05A = true
            }
            sceneMemory = sm
            save()
        }
    }

    private fun today(): String = SimpleDateFormat("yyyy-MM-dd", Locale.ROOT).format(Date())

    private fun affinity(delta: Int) {
        if (delta == 0) return
        val beforeLv = whale.value.level.number
        val beforePts = whale.value.points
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
        val afterLv = whale.value.level.number
        if (beforePts < 100 && whale.value.points >= 100 && !sceneMemory.capSeen) {
            sceneMemory = sceneMemory.copy(capSeen = true)
            pendingG07A = true
        }
        if (afterLv < beforeLv) sceneMemory = sceneMemory.copy(downgradePending = true)
        if (applied > 0 && afterLv > beforeLv) {
            val upLines = when (afterLv) {
                2 -> Lines.levelUp2
                3 -> Lines.levelUp3
                4 -> Lines.levelUp4
                5 -> Lines.levelUp5
                else -> null
            }
            if (upLines != null) {
                viewModelScope.launch {
                    delay(600L)
                    if (!game.value.busy && whale.value.pending == null && speak(upLines, PetMood.SMUG, 5200)) {
                        bounce()
                    }
                }
            }
        }
    }

    private fun scheduleIdleReminder() {
        idleReminder?.cancel()
        val cur = game.value
        if (cur.mode != "ai" || !cur.started || cur.winner != null || cur.busy || whale.value.pending != null || aiTurn()) return
        playerTurnStartedAt = System.currentTimeMillis()
        val gen = generation
        val ply = cur.moves.size
        idleReminder = viewModelScope.launch {
            delay(35_000L)
            val now = game.value
            if (gen != generation || now.moves.size != ply || !now.started || now.winner != null || now.busy || whale.value.pending != null) return@launch
            val tier = level.number
            speak(
                when {
                    tier <= 2 -> Lines.idleRemindLow
                    tier >= 4 -> Lines.idleRemindHigh
                    else -> Lines.idleRemindMid
                },
                if (tier <= 2) PetMood.SMUG else PetMood.IDLE,
                4000,
            )
            bounce()
        }
    }

    private fun sceneLines(key: String): List<String> = SceneBank.lines(key, level.number)

    /** 新台词统一入口：组装真实数据后按优先级/气泡占用/冷却播放，无台词时返回 false 让旧池回退。 */
    private fun scene(
        key: String, mood: PetMood = PetMood.IDLE,
        values: Array<Pair<String, Any>> = emptyArray(), duration: Long = 4200,
        direct: Boolean = false,
    ): Boolean {
        if (!ready || !prefs.value.banter || !prefs.value.showPet) return false
        if (whale.value.pending != null) return false
        val lines = sceneLines(key)
        if (lines.isEmpty()) return false
        val priority = if (key == "B07" && game.value.winner != null) 1 else scenePriority(key)
        val now = System.currentTimeMillis()
        val ply = game.value.moves.size
        if (!direct && priority >= 3 && ply > 0 && lastScenePly == ply) return false
        if (!direct && priority >= 4 && now < sceneCooldownUntil) return false
        val ok = speak(lines, mood, duration, values, priority)
        if (!direct && ok && priority >= 3) {
            lastScenePly = ply
            if (priority >= 4) sceneCooldownUntil = now + 20_000L
        }
        return ok
    }

    private fun deferScene(key: String, mood: PetMood, values: Array<Pair<String, Any>> = emptyArray()) {
        // Retain at most one relevant follow-up. A later aside cannot replace it.
        if (!shouldDeferScene(deferredKey, key)) return
        deferredKey = key
        deferredMood = mood
        deferredValues = values
    }

    private fun drainPending() {
        if (!ready) return
        val now = System.currentTimeMillis()
        if (whale.value.pending != null) return
        if (whale.value.speech.isNotEmpty() && now < speechUntil) return
        val deferred = deferredKey
        if (deferred != null) {
            deferredKey = null
            if (scene(deferred, deferredMood, deferredValues)) return
        }
        val g06 = pendingG06Key
        if (g06 != null) {
            pendingG06Key = null
            if (scene(g06, PetMood.IDLE, arrayOf("games" to pendingG06Games), 4400)) return
        }
        if (pendingG07A) {
            pendingG07A = false
            if (scene("G07A", PetMood.IDLE, duration = 4200)) return
        }
        if (pendingG07B) {
            pendingG07B = false
            sceneMemory = sceneMemory.copy(downgradePending = false)
            if (scene("G07B", PetMood.IDLE, duration = 4200)) return
        }
        val g08 = pendingG08Key
        if (g08 != null) {
            pendingG08Key = null
            if (scene(g08, PetMood.IDLE, duration = 4000)) return
        }
        if (pendingG05A) {
            pendingG05A = false
            scene("G05A", PetMood.IDLE, duration = 4200)
        }
    }

    private fun resetGameScenes() {
        playerTurnsDone = 0
        currentTurnAssisted = false
        recentAssistTurns.clear()
        lastD05Turn = -1
        lastAnalyzer = 0
        localAnalyzeAlt = 0
        lastAnalysisAdv = null
        lastAnalysisPly = -1
        suggestionDanger = false
        suggestionHumanAdv = null
        pendingNotAdoptedAdv = null
        pendingAdoptedAdv = null
        pendingD03 = null
        pendingD04 = false
        d02Streak = 0
        i08Armed = false
        i08Confirmed = false
        i07Adopted = false
        lastNormalAiHardWin = false
        humanUndone = false
        aiUndone = false
        localUndoPlayers.clear()
        e01Active = false
        e02Active = false
        humanRefusedDraw = false
        aiRefusedDraw = false
        humanRefusedAiResign = false
        aiAskedResign = false
        refusedRequestTypes.clear()
        undoneMove = null
        undonePrefix = -1
        undoneRepeat = 0
        i01Shown = false
        i01PendingClose = false
        i02Spoken = false
        i04Spoken = false
        i05Spoken = false
        e07Used = false
        dismissedAssistToggles = 0
        assistTouched = false
        lastBoastPly = -10
        lastBoastAt = 0L
        lastPraisePly = -10
        lastPraiseAt = 0L
        e12Armed = false
        e11Spoken = false
        reversalPly = null
        gameEndedByFive = false
        naturalWinner = 0
        f01Used = false
        lastAiLossAt = 0L
        dragDocks.clear()
        jHiddenUsed = false
        jReleasedCount = 0
        jReleasedEver = false
        jReleasedRound = -1
        j04DueRound = -1
        j04ExpireRound = -1
        jCoverPlayed = false
        j04Spoken = false
        j05Spoken = false
        aiTurnCount = 0
        recentHumanGaps.clear()
    }

    private fun mood(value: PetMood) {
        speech?.cancel()
        speechUntil = 0L
        speechPriority = 0
        whale.value = whale.value.copy(mood = value, speech = "")
    }

    private fun invalidateDialogue() {
        deferredKey = null
        lastScenePly = -1
        preserveSpeechOnce = false
        mood(PetMood.IDLE)
    }

    private fun speakResult(
        lines: List<String>, mood: PetMood = PetMood.IDLE, duration: Long = 4200,
        values: Array<Pair<String, Any>> = emptyArray(),
    ) = speak(lines, mood, duration, values, priority = 1)

    private fun speak(
        lines: List<String>, mood: PetMood = PetMood.IDLE, duration: Long = 4200,
        values: Array<Pair<String, Any>> = emptyArray(), priority: Int = 3,
    ): Boolean {
        if (lines.isEmpty()) return false
        val now = System.currentTimeMillis()
        val active = speechPriority.takeIf { whale.value.speech.isNotEmpty() && now < speechUntil }
        if (!maySpeak(priority, active, whale.value.pending != null)) return false
        val line = dialogue.pick(lines, *values)
        speech?.cancel()
        speechUntil = now + duration
        speechPriority = priority
        whale.value = whale.value.copy(mood = mood, speech = if (prefs.value.banter) line else "")
        speech = viewModelScope.launch {
            delay(duration)
            val current = whale.value
            val busyNow = game.value.busy || replayPage.value?.busy == true
            speechUntil = 0L
            speechPriority = 0
            whale.value = current.copy(speech = "", mood = if (busyNow) PetMood.THINK else PetMood.IDLE)
            drainPending()
        }
        return prefs.value.banter
    }

    private fun bounce() {
        whale.value = whale.value.copy(bounce = whale.value.bounce + 1)
    }

    fun clearError() {
        game.value = game.value.copy(error = null)
    }

    private fun actionAllowed() = canPlay() && game.value.moves.isNotEmpty()

    private fun act(label: String, analysis: Boolean = false, operation: suspend () -> Unit) {
        if (game.value.busy || replayPage.value?.busy == true) return
        val gen = generation
        val token = ++actionToken
        val pendingBefore = whale.value.pending
        val movesBefore = game.value.moves
        if (analysis) analysisActive = true
        game.value = game.value.copy(
            busy = true, analyzing = analysis, thinkingSeconds = 0, dizzyHolding = false, error = null,
        )
        activeJob = viewModelScope.launch {
            try {
                operation()
            } catch (error: Exception) {
                if (error is CancellationException) throw error
                if (gen == generation && token == actionToken) {
                    if (pendingBefore != null && game.value.winner == null && game.value.moves == movesBefore) {
                        whale.value = whale.value.copy(pending = pendingBefore)
                    }
                    if (!analysis) memoryTracker = memoryTracker.copy(invalidated = true)
                    else analysisFailedOnce = true
                    game.value = game.value.copy(error = "$label：${error.message ?: "未知错误"}")
                }
            } finally {
                if (gen == generation && token == actionToken) {
                    if (analysis) analysisActive = false
                    game.value = game.value.copy(busy = false, analyzing = false, thinkingSeconds = 0)
                    save()
                }
            }
        }
    }

    private fun cancelActiveAnalysis() {
        if (!analysisActive) return
        analysisActive = false
        actionToken++
        evaluationToken++
        thinkTimerJob?.cancel()
        thinkTimerJob = null
        activeJob?.cancel()
        activeJob = null
        cancelAnalysis(main)
        speech?.cancel()
        speech = null
        dizzyHoldUntil = 0L
        thinkApologyShown = false
        thinkHarassedPoke = false
        thinkHarassedDizzy = false
        thinkPokeCount = 0
        speechUntil = 0L
        speechPriority = 0
        game.value = game.value.copy(
            busy = false, analyzing = false, thinkingSeconds = 0, dizzyHolding = false,
            suggestion = null, evaluation = null,
        )
        val mood = whale.value.mood
        whale.value = whale.value.copy(
            speech = "",
            mood = if (mood == PetMood.THINK || mood == PetMood.DIZZY) PetMood.IDLE else mood,
        )
    }

    private fun aiTurn(): Boolean = game.value.let {
        it.mode == "ai" && it.winner == null && it.current != it.human
    }

    private fun beginAnalysis(session: String): Long = synchronized(analysisStateLock) {
        val id = ++nextAnalysisId
        activeAnalysisIds[session] = id
        id
    }

    private fun endAnalysis(session: String, id: Long) {
        synchronized(analysisStateLock) {
            if (activeAnalysisIds[session] == id) activeAnalysisIds.remove(session)
        }
    }

    private fun isAnalysisActive(session: String, id: Long): Boolean =
        synchronized(analysisStateLock) { activeAnalysisIds[session] == id }

    private suspend fun awaitPendingCancel(session: String) {
        val job = synchronized(analysisStateLock) { cancelJobs[session] } ?: return
        job.join()
        synchronized(analysisStateLock) {
            if (cancelJobs[session] === job) cancelJobs.remove(session)
        }
    }

    private fun cancelAnalysis(session: String) {
        synchronized(analysisStateLock) {
            val activeId = activeAnalysisIds[session] ?: return
            val previous = cancelJobs[session]?.takeUnless { it.isCompleted }
            val job = cancelScope.launch {
                previous?.join()
                runCatching { NativeBridge.cancel(session) }
                while (isAnalysisActive(session, activeId)) {
                    delay(5L)
                    runCatching { NativeBridge.cancel(session) }
                }
            }
            cancelJobs[session] = job
        }
    }

    // Cancellation uses a separate cancel channel to interrupt an in-progress JNI search.
    // Native calls on the same session are serialized; a cancelled caller waits for the call before mutating, never on the UI thread.
    private suspend fun native(session: String = main, operation: () -> JSONObject): JSONObject {
        val calls = if (session == review) reviewCalls else mainCalls
        return calls.run {
            val response = operation()
            if (!response.optBoolean("ok")) {
                if (response.optBoolean("cancelled", false)) {
                    throw CancellationException(response.optString("error", "原生引擎搜索已取消"))
                }
                error(response.optString("error", "原生引擎请求失败"))
            }
            response
        }
    }

    private suspend fun reset(session: String, human: Int) {
        native(session) { NativeBridge.request(session, "reset") { put("human", human) } }
    }

    private suspend fun restore(session: String, moves: List<Move>) {
        if (moves.isEmpty() && session != main) return
        native(session) { NativeBridge.rebuild(session, moves.toJson()) }
    }

    private suspend fun commit(move: Move, forced: Boolean = false, boardBeforeOverride: List<Move>? = null, source: String = "searched") {
        val boardBefore = boardBeforeOverride ?: game.value.moves
        applyBoard(native {
            NativeBridge.request(main, "move") { put("r", move.r).put("c", move.c).put("player", move.player) }
        })
        // Clear obsolete recommendations only after the native move actually succeeded.
        if (move.player == game.value.human || game.value.mode != "ai" || speechPriority == 1) invalidateDialogue()
        else deferredKey = null
        recordOpeningMove(boardBefore, move, forced, source)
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
        awaitPendingCancel(session)
        val gen = generation
        val token = ++evaluationToken
        val startedAt = System.currentTimeMillis()
        thinkApologyShown = false
        thinkTimerJob?.cancel()
        val speechAtStart = speech
        val timer = viewModelScope.launch {
            delay(Rules.THINK_DELAY_MS)
            if (gen == generation && token == evaluationToken) {
                if (speech === speechAtStart && !preserveSpeechOnce && speechPriority > 1) {
                    speech?.cancel()
                    whale.value = whale.value.copy(speech = "")
                }
                preserveSpeechOnce = false
                if (whale.value.mood != PetMood.DIZZY) {
                    whale.value = whale.value.copy(mood = PetMood.THINK)
                }
            }
            while (gen == generation && token == evaluationToken) {
                val now = System.currentTimeMillis()
                val elapsedSec = ((now - startedAt) / 1000L).toInt()
                val holding = now < dizzyHoldUntil
                if (game.value.dizzyHolding != holding) {
                    game.value = game.value.copy(dizzyHolding = holding)
                }
                if (elapsedSec >= Rules.THINK_TIMER_THRESHOLD_SEC && game.value.thinkingSeconds != elapsedSec) {
                    game.value = game.value.copy(thinkingSeconds = elapsedSec)
                }
                if (elapsedSec >= 8 && !thinkApologyShown && !holding && whale.value.speech.isEmpty()) {
                    thinkApologyShown = true
                    val tier = level.number
                    speak(
                        when {
                            tier <= 2 -> Lines.thinkApologyLow
                            tier >= 4 -> Lines.thinkApologyHigh
                            else -> Lines.thinkApologyMid
                        },
                        PetMood.THINK,
                        3000,
                    )
                }
                delay(250L)
            }
        }
        thinkTimerJob = timer
        val analysisId = beginAnalysis(session)
        val response = try {
            val res = try {
                native(session) { NativeBridge.analyze(session, player, forbidden, scale) }
            } finally {
                endAnalysis(session, analysisId)
            }
            val holdRem = dizzyHoldUntil - System.currentTimeMillis()
            if (holdRem > 0L && gen == generation && token == evaluationToken) {
                delay(holdRem)
            }
            res
        } finally {
            timer.cancel()
            if (thinkTimerJob === timer) thinkTimerJob = null
            if (gen == generation && token == evaluationToken) {
                dizzyHoldUntil = 0L
                game.value = game.value.copy(thinkingSeconds = 0, dizzyHolding = false)
                if (whale.value.mood == PetMood.THINK) whale.value = whale.value.copy(mood = PetMood.IDLE)
            }
        }
        if (gen != generation || token != evaluationToken) {
            throw CancellationException("对局已重置或分析已中止，丢弃旧思考结果")
        }
        return response.toEvaluation(player, game.value.human)
    }

    private fun load() {
        if (!file.baseFile.isFile) return
        val root = JSONObject(file.readFully().toString(Charsets.UTF_8))
        history.value = root.optJSONArray("records").objects().map { record ->
            GameRecord(record.getString("id"), record.getLong("at"), record.getString("mode"),
                record.getInt("humanPlayer"), record.getInt("winner"), record.getJSONArray("moves").toMoves(),
                reversalPly = if (record.has("reversalPly") && !record.isNull("reversalPly")) record.optInt("reversalPly") else null)
        }
        sceneMemory = SceneMemory.fromJson(root.optJSONObject("scenes"))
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
            memoryEnabled = appearance.optBoolean("memoryEnabled", true),
        )
        val affinity = root.optJSONObject("affinity") ?: JSONObject()
        whale.value = whale.value.copy(points = affinity.optInt("points", Rules.INITIAL_AFFINITY).coerceIn(0, 100))
        dailyGain = affinity.optInt("dailyGain")
        gainDay = affinity.optString("gainDay")
        greetingDay = affinity.optString("greetingDay")
        replayDay = affinity.optString("replayDay")
        replayRewards = affinity.optInt("replayRewards")
        dialogue = DialogueHistory(root.optJSONArray("dialogue").strings())
        val savedMemory = root.optJSONObject("memoryGame")?.toMemoryTracker()
        root.optJSONArray("memoryHistory")?.objects()?.forEach { row ->
            val past = row.toMemoryTracker()
            if (past.gameId == savedMemory?.gameId) {
                checkpoints[row.getInt("ply")] = past to row.getDouble("performance")
            }
        }
        val saved = root.optJSONObject("game") ?: return
        val moves = saved.getJSONArray("moves").toMoves()
        memoryTracker = savedMemory ?: newMemoryTracker().copy(invalidated = moves.isNotEmpty(), settled = saved.winner() != null)
        memoryEpoch = maxOf(memoryEpoch, memoryTracker.epoch)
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
                    .put("humanPlayer", record.humanPlayer).put("winner", record.winner).put("moves", record.moves.toJson())
                    .put("reversalPly", record.reversalPly ?: JSONObject.NULL))
            } })
            .put("scenes", sceneMemory.toJson())
            .put("preferences", JSONObject()
                .put("dark", appearance.dark)
                .put("boardTheme", appearance.boardTheme)
                .put("showNumbers", appearance.showNumbers)
                .put("showCoords", appearance.showCoords)
                .put("sound", appearance.sound)
                .put("showPet", appearance.showPet)
                .put("banter", appearance.banter)
                .put("proactive", appearance.proactive)
                .put("memoryEnabled", appearance.memoryEnabled))
            .put("memoryGame", memoryTracker.toJson())
            .put("memoryHistory", JSONArray().apply {
                for ((ply, past) in checkpoints) {
                    put(past.first.copy(snapshots = emptyList()).toJson().put("ply", ply).put("performance", past.second))
                }
            })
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
    val rankedMoves = ranked.mapNotNull { row ->
        val candidate = point(row.opt("move") ?: row, player) ?: return@mapNotNull null
        val candidateScore = (row.opt("score") as? Number)?.toDouble()?.takeIf(Double::isFinite)
            ?: return@mapNotNull null
        ScoredMove(candidate, candidateScore, row.optInt("state"))
    }
    return PositionEvaluation(move, blackScore,
        floor(blackProbability * 100 + 0.5).toInt().coerceIn(1, 99),
        if (human == 1) -blackScore else blackScore, if (player == human) -state else state,
        score != null, optBoolean("all_candidates_checked"),
        ranked.isNotEmpty() && ranked.all { it.optInt("state") == -1 }, other, optBoolean("no_alternative"),
        optString("opening_source", ""), rankedMoves, score, optBoolean("all_candidates_checked") &&
            ranked.isNotEmpty() && rankedMoves.size == ranked.size && ranked.all {
                it.optBoolean("score_complete") && it.optInt("state", 9) in -2..2
            } && rankedMoves.first().move == move && rankedMoves.all {
                it.move.r in 0..14 && it.move.c in 0..14 && it.move !in occupied
            })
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

private fun GameMemoryTracker.toJson(): JSONObject = JSONObject()
    .put("gameId", gameId)
    .put("epoch", epoch)
    .put("invalidated", invalidated)
    .put("snapshots", JSONArray().apply {
        this@toJson.snapshots.forEach { snapshot ->
            put(JSONObject().put("key", snapshot.key).put("moveNumber", snapshot.moveNumber).put("forced", snapshot.forced).put("source", snapshot.source))
        }
    })
    .put("undoCount", undoCount)
    .put("usedAssist", usedAssist)
    .put("excludeHumanTurn", excludeHumanTurn)
    .put("consecutiveAllLosing", consecutiveAllLosing)
    .put("losingStreakStartPly", losingStreakStartPly ?: JSONObject.NULL)
    .put("persistentActive", persistentActive)
    .put("maintainBonus", maintainBonus)
    .put("firstLosingPly", firstLosingPly ?: JSONObject.NULL)
    .put("lastLosingPly", lastLosingPly ?: JSONObject.NULL)
    .put("missedCount", missedCount)
    .put("aiHardWinActive", aiHardWinActive)
    .put("settled", settled)
    .put("bookPerturbUsed", bookPerturbUsed)
    .put("earlyResign", earlyResign)
    .put("normalResigned", normalResigned)

private fun JSONObject.toMemoryTracker(): GameMemoryTracker = GameMemoryTracker(
    gameId = optString("gameId", ""),
    epoch = optLong("epoch", 0L),
    invalidated = optBoolean("invalidated", false),
    snapshots = optJSONArray("snapshots")?.objects()?.map {
        OpeningSnapshot(it.optString("key", ""), it.optInt("moveNumber", 0), it.optBoolean("forced", false), it.optString("source"))
    } ?: emptyList(),
    undoCount = optInt("undoCount", 0),
    usedAssist = optBoolean("usedAssist", false),
    excludeHumanTurn = optBoolean("excludeHumanTurn", false),
    consecutiveAllLosing = optInt("consecutiveAllLosing", 0),
    losingStreakStartPly = if (has("losingStreakStartPly") && !isNull("losingStreakStartPly")) optInt("losingStreakStartPly") else null,
    persistentActive = optBoolean("persistentActive", false),
    maintainBonus = optInt("maintainBonus", 0),
    firstLosingPly = if (has("firstLosingPly") && !isNull("firstLosingPly")) optInt("firstLosingPly") else null,
    lastLosingPly = if (has("lastLosingPly") && !isNull("lastLosingPly")) optInt("lastLosingPly") else null,
    missedCount = optInt("missedCount", 0),
    aiHardWinActive = optBoolean("aiHardWinActive", false),
    settled = optBoolean("settled", false),
    bookPerturbUsed = optInt("bookPerturbUsed", 0),
    earlyResign = optBoolean("earlyResign", false),
    normalResigned = optBoolean("normalResigned", false),
)
