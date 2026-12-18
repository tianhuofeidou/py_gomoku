package com.example.gomoku

import kotlin.math.abs
import kotlin.math.max
import kotlin.math.min
import kotlin.math.pow

const val HIDDEN_MEMORY_VERSION = 1
const val OPENING_BOOK_CAPACITY = 20_000
const val OPENING_MAX_PLY = 10
private const val BOARD_SIZE = 15
private const val BOARD_LAST = BOARD_SIZE - 1

data class GridPoint(val r: Int, val c: Int)

data class ScoredMove(val move: Move, val score: Double, val state: Int)

fun d4Points(r: Int, c: Int): List<GridPoint> = listOf(
    GridPoint(r, c),
    GridPoint(c, BOARD_LAST - r),
    GridPoint(BOARD_LAST - r, BOARD_LAST - c),
    GridPoint(BOARD_LAST - c, r),
    GridPoint(r, BOARD_LAST - c),
    GridPoint(BOARD_LAST - r, c),
    GridPoint(c, r),
    GridPoint(BOARD_LAST - c, BOARD_LAST - r),
)

/** 同时变换前局棋盘与落点，取八对称最小编码；颜色保持不变。 */
fun canonicalOpeningKey(board: List<Move>, landingRow: Int, landingCol: Int): String {
    var best: String? = null
    for (transform in 0 until 8) {
        val landing = transformPoint(transform, landingRow, landingCol)
        val stones = board
            .map { stone ->
                val p = transformPoint(transform, stone.r, stone.c)
                Triple(p.r, p.c, stone.player)
            }
            .sortedWith(compareBy<Triple<Int, Int, Int>>({ it.first }, { it.second }, { it.third }))
        val encoded = buildString {
            stones.forEachIndexed { index, stone ->
                if (index > 0) append(';')
                append(stone.first).append(',').append(stone.second).append(',').append(stone.third)
            }
            append('|')
            append(landing.r).append(',').append(landing.c)
        }
        val currentBest = best
        if (currentBest == null || encoded < currentBest) best = encoded
    }
    return best ?: "|$landingRow,$landingCol"
}

private fun transformPoint(transform: Int, r: Int, c: Int): GridPoint = when (transform) {
    0 -> GridPoint(r, c)
    1 -> GridPoint(c, BOARD_LAST - r)
    2 -> GridPoint(BOARD_LAST - r, BOARD_LAST - c)
    3 -> GridPoint(BOARD_LAST - c, r)
    4 -> GridPoint(r, BOARD_LAST - c)
    5 -> GridPoint(BOARD_LAST - r, c)
    6 -> GridPoint(c, r)
    else -> GridPoint(BOARD_LAST - c, BOARD_LAST - r)
}

internal fun buildBoard(moves: List<Move>): Array<IntArray> {
    val board = Array(BOARD_SIZE) { IntArray(BOARD_SIZE) }
    for (m in moves) {
        if (m.r in 0 until BOARD_SIZE && m.c in 0 until BOARD_SIZE) board[m.r][m.c] = m.player
    }
    return board
}

internal fun completesFive(board: Array<IntArray>, r: Int, c: Int, player: Int): Boolean {
    if (r !in 0 until BOARD_SIZE || c !in 0 until BOARD_SIZE || board[r][c] != 0) return false
    board[r][c] = player
    val directions = arrayOf(
        intArrayOf(1, 0),
        intArrayOf(0, 1),
        intArrayOf(1, 1),
        intArrayOf(1, -1),
    )
    var five = false
    for ((dr, dc) in directions) {
        var count = 1
        var rr = r + dr
        var cc = c + dc
        while (rr in 0 until BOARD_SIZE && cc in 0 until BOARD_SIZE && board[rr][cc] == player) {
            count++
            rr += dr
            cc += dc
        }
        rr = r - dr
        cc = c - dc
        while (rr in 0 until BOARD_SIZE && cc in 0 until BOARD_SIZE && board[rr][cc] == player) {
            count++
            rr -= dr
            cc -= dc
        }
        if (count >= 5) {
            five = true
            break
        }
    }
    board[r][c] = 0
    return five
}

/** 当前棋盘上某方下一手直接成五的全部空点。 */
fun immediateWinningPoints(moves: List<Move>, player: Int): List<GridPoint> {
    val board = buildBoard(moves)
    val result = mutableListOf<GridPoint>()
    for (r in 0 until BOARD_SIZE) {
        for (c in 0 until BOARD_SIZE) {
            if (board[r][c] == 0 && completesFive(board, r, c, player)) {
                result.add(GridPoint(r, c))
            }
        }
    }
    return result
}

enum class HumanMemoryEvent(val deltaP: Double) {
    NONE(0.0),
    MISSED_DIRECT_FIVE(-12.0),
    MISSED_BLOCK_UNIQUE_FIVE(-10.0),
    SIMPLE_DEFENSE(0.2),
}

/** 仅看小鲸正常 AI 回合前人类刚下的一手；每轮只归因一个主要事件。 */
fun classifyHumanMemoryEvent(moves: List<Move>, human: Int, ai: Int): HumanMemoryEvent {
    val last = moves.lastOrNull() ?: return HumanMemoryEvent.NONE
    if (last.player != human) return HumanMemoryEvent.NONE
    val before = moves.dropLast(1)
    val humanWinsBefore = immediateWinningPoints(before, human)
    val aiWinsBefore = immediateWinningPoints(before, ai)
    val played = GridPoint(last.r, last.c)
    if (humanWinsBefore.isNotEmpty() && humanWinsBefore.none { it == played }) {
        return HumanMemoryEvent.MISSED_DIRECT_FIVE
    }
    if (aiWinsBefore.size == 1 && aiWinsBefore.none { it == played }) {
        return HumanMemoryEvent.MISSED_BLOCK_UNIQUE_FIVE
    }
    if (aiWinsBefore.isNotEmpty() && aiWinsBefore.any { it == played }) {
        return HumanMemoryEvent.SIMPLE_DEFENSE
    }
    return HumanMemoryEvent.NONE
}

fun stepWeight(plies: Int?): Double = when {
    plies == null -> 0.1
    plies <= 15 -> 1.0
    plies <= 20 -> 0.85
    plies <= 25 -> 0.7
    plies <= 30 -> 0.55
    plies <= 40 -> 0.35
    plies <= 50 -> 0.2
    else -> 0.1
}

/** 败局归因：0.3*w(F) + 0.7*w(L)。例如 F=12, L=56 时为 0.37。 */
fun lossAttribution(firstLosingPly: Int?, lastLosingPly: Int?): Double =
    0.3 * stepWeight(firstLosingPly) + 0.7 * stepWeight(lastLosingPly)

fun moveCoefficient(moveNumber: Int): Double = when (moveNumber) {
    1 -> 0.0
    2 -> 0.35
    3 -> 0.45
    4 -> 0.55
    5 -> 0.65
    6 -> 0.75
    7 -> 0.85
    8 -> 0.9
    9 -> 0.95
    else -> 1.0
}

data class OpeningSnapshot(
    val key: String,
    val moveNumber: Int,
    val forced: Boolean = false,
    val source: String = "",
)

data class OpeningBookEntry(
    val rawWins: Int = 0,
    val rawLosses: Int = 0,
    val rawDraws: Int = 0,
    val weightedWins: Double = 0.0,
    val weightedLosses: Double = 0.0,
    val weightedDraws: Double = 0.0,
    val lastGameId: String = "",
    val lastSource: String = "",
    val lastTouched: Long = 0L,
    val lastGame: Int = 0,
) {
    val rawTotal: Int get() = rawWins + rawLosses + rawDraws

    fun bias(): Double {
        if (rawTotal < 2) return 0.0
        val denominator = weightedWins + weightedLosses + weightedDraws + 4.0
        if (denominator <= 0.0) return 0.0
        return max(0.0, (weightedLosses - weightedWins) / denominator)
    }

    fun aged(games: Int): OpeningBookEntry {
        val elapsed = games - lastGame
        if (elapsed <= 0) return this
        return halveWeights(0.5.pow(elapsed / 50.0)).copy(lastGame = games)
    }

    private fun halveWeights(factor: Double): OpeningBookEntry = copy(
        weightedWins = weightedWins * factor,
        weightedLosses = weightedLosses * factor,
        weightedDraws = weightedDraws * factor,
    )
}

enum class GameOutcome { HUMAN_WIN, HUMAN_LOSS, DRAW }

data class HiddenMemoryState(
    val strengthS: Double = 50.0,
    val performanceP: Double = 50.0,
    val effectiveGames: Int = 0,
    val book: Map<String, OpeningBookEntry> = emptyMap(),
) {
    val confidence: Double get() = effectiveGames.toDouble() / (effectiveGames + 10.0)
    val effectiveStrength: Double get() = (0.6 * strengthS + 0.4 * performanceP) * (0.5 + 0.5 * confidence)

    fun requiredConsecutiveLossRounds(): Int = when {
        effectiveStrength < 20.0 -> 6
        effectiveStrength < 40.0 -> 5
        effectiveStrength < 60.0 -> 4
        effectiveStrength < 80.0 -> 3
        else -> 2
    }

    fun biasFor(key: String): Double = book[key]?.aged(effectiveGames)?.bias() ?: 0.0

    fun withPerformanceDelta(delta: Double): HiddenMemoryState {
        if (delta == 0.0) return this
        return copy(performanceP = clampP(performanceP + delta, strengthS))
    }

    fun settleEffectiveGame(outcome: GameOutcome?): HiddenMemoryState {
        if (outcome == null) return this
        var next = this
        val delta = when (outcome) {
            GameOutcome.HUMAN_WIN -> 4.0
            GameOutcome.HUMAN_LOSS -> -3.0
            GameOutcome.DRAW -> 0.0
        }
        if (delta != 0.0) next = next.withPerformanceDelta(delta)
        val alpha = when {
            effectiveGames < 4 -> 0.30
            effectiveGames in 4..10 -> 0.20
            effectiveGames in 11..30 -> 0.12
            else -> 0.08
        }
        val nextS = (next.strengthS + alpha * (next.performanceP - next.strengthS)).coerceIn(0.0, 100.0)
        val newGames = effectiveGames + 1
        return next.copy(
            strengthS = nextS,
            performanceP = clampP(next.performanceP, nextS),
            effectiveGames = newGames,

        )
    }
}

fun clampP(performance: Double, strength: Double): Double {
    val low = max(0.0, strength - 25.0)
    val high = min(100.0, strength + 25.0)
    return performance.coerceIn(low, high).coerceIn(0.0, 100.0)
}

fun evictOpeningEntries(book: Map<String, OpeningBookEntry>, capacity: Int): Map<String, OpeningBookEntry> {
    if (book.size <= capacity) return book
    val victims = book.entries
        .sortedWith(compareBy({ it.value.rawTotal }, { it.value.lastTouched }))
        .take(book.size - capacity)
        .map { it.key }
        .toSet()
    return book.filterKeys { it !in victims }
}

fun settleOpeningBook(
    state: HiddenMemoryState,
    snapshots: List<OpeningSnapshot>,
    outcome: GameOutcome,
    gameId: String,
    firstLosingPly: Int?,
    lastLosingPly: Int?,
    undoCount: Int,
    normalResigned: Boolean,
    source: String = "normal_ai",
    capacity: Int = OPENING_BOOK_CAPACITY,
): HiddenMemoryState {
    var gameWeight = 1.0
    if (undoCount > 0) gameWeight *= 0.5
    if (normalResigned) gameWeight *= 0.5
    val attribution = lossAttribution(firstLosingPly, lastLosingPly)
    var book = state.book
    var touch = book.values.maxOfOrNull { it.lastTouched } ?: 0L
    for (snapshot in snapshots) {
        if (snapshot.moveNumber !in 2..OPENING_MAX_PLY || snapshot.forced) continue
        if (snapshot.key.isBlank()) continue
        val existing = book[snapshot.key]
        if (existing == null && book.size >= capacity) {
            book = evictOpeningEntries(book, maxOf(0, capacity - 1))
        }
        if (existing?.lastGameId == gameId && gameId.isNotBlank()) continue
        val old = existing?.aged(state.effectiveGames) ?: OpeningBookEntry(lastGame = state.effectiveGames)
        touch++
        val next = when (outcome) {
            GameOutcome.HUMAN_LOSS -> old.copy(
                rawWins = old.rawWins + 1,
                weightedWins = old.weightedWins + gameWeight,
                lastGameId = gameId,
                lastSource = snapshot.source.ifBlank { source },
                lastTouched = touch,
            )
            GameOutcome.HUMAN_WIN -> old.copy(
                rawLosses = old.rawLosses + 1,
                weightedLosses = old.weightedLosses +
                    gameWeight * attribution * moveCoefficient(snapshot.moveNumber),
                lastGameId = gameId,
                lastSource = snapshot.source.ifBlank { source },
                lastTouched = touch,
            )
            GameOutcome.DRAW -> old.copy(
                rawDraws = old.rawDraws + 1,
                weightedDraws = old.weightedDraws + gameWeight,
                lastGameId = gameId,
                lastSource = snapshot.source.ifBlank { source },
                lastTouched = touch,
            )
        }
        book = book + (snapshot.key to next)
    }
    return state.copy(book = book)
}

private fun isLegalEmpty(board: List<Move>, move: Move): Boolean =
    move.r in 0 until BOARD_SIZE && move.c in 0 until BOARD_SIZE &&
        board.none { it.r == move.r && it.c == move.c }

private fun opponentImmediateThreatPreservesTactics(
    board: List<Move>, human: Int, ai: Int, original: ScoredMove, candidates: List<ScoredMove>,
): Boolean {
    if (original.state == 1) return true
    if (candidates.any { it.state == 1 }) return true
    if (candidates.any { candidate ->
            val grid = buildBoard(board)
            completesFive(grid, candidate.move.r, candidate.move.c, ai)
        }
    ) return true
    val aiWins = immediateWinningPoints(board, ai)
    val humanWins = immediateWinningPoints(board, human)
    if (aiWins.isNotEmpty()) return true
    if (humanWins.isNotEmpty()) return true
    return false
}

/**
 * 正常 AI 回合的记忆降权选点：只在第 2..10 手、原首选同五态且分差 <= 40 的多候选里，
 * 按原分 - 60*B 选择最高分；平局保留原首选。硬胜/成五堵五/唯一防/无替代/评分不全都跳过。
 */
fun chooseMemoryAdjustedMove(
    board: List<Move>,
    human: Int,
    ai: Int,
    ply: Int,
    candidates: List<ScoredMove>,
    scoresComplete: Boolean,
    originalMove: Move?,
    noAlternative: Boolean,
    openingSource: String,
    enabled: Boolean,
    memory: HiddenMemoryState,
): Move? {
    if (!enabled || originalMove == null || noAlternative) return originalMove
    if (ply !in 1..9) return originalMove
    if (openingSource == "book" || !scoresComplete || candidates.size < 2) return originalMove
    if (candidates.any { !it.score.isFinite() }) return originalMove
    val original = candidates.firstOrNull { it.move == originalMove } ?: return originalMove
    if (opponentImmediateThreatPreservesTactics(board, human, ai, original, candidates)) return originalMove
    val eligible = candidates.filter { candidate ->
        candidate.state == original.state &&
            abs(candidate.score - original.score) <= 40.0 + 1e-9 &&
            isLegalEmpty(board, candidate.move)
    }
    if (eligible.size < 2) return originalMove
    val originalComposite = original.score - 60.0 * memory.biasFor(
        canonicalOpeningKey(board, originalMove.r, originalMove.c)
    )
    var best = original
    var bestComposite = originalComposite
    for (candidate in eligible) {
        if (candidate.move == originalMove) continue
        val composite = candidate.score - 60.0 * memory.biasFor(
            canonicalOpeningKey(board, candidate.move.r, candidate.move.c)
        )
        if (composite > bestComposite + 1e-9) {
            best = candidate
            bestComposite = composite
        }
    }
    return if (best.move == originalMove) originalMove else best.move
}

fun openingPerturbProbability(memory: HiddenMemoryState, board: List<Move>, move: Move): Double {
    val bias = memory.biasFor(canonicalOpeningKey(board, move.r, move.c))
    return min(0.85, bias)
}

fun shouldTryBookPerturbation(
    memory: HiddenMemoryState,
    board: List<Move>,
    originalMove: Move?,
    enabled: Boolean,
    ply: Int,
    openingSource: String,
    singlePoint: Boolean,
    usedThisGame: Int,
    usedThisTurn: Boolean,
    random: Double,
): Boolean {
    if (!enabled || originalMove == null) return false
    if (ply !in 1..4) return false
    if (openingSource != "book" || !singlePoint) return false
    if (usedThisTurn || usedThisGame >= 2) return false
    val probability = openingPerturbProbability(memory, board, originalMove)
    return probability > 0.0 && random < probability
}

/** 第 2..5 手 book 单点替代比较：同档、分差 <= 40、复合分更高且不破坏战术才替换。 */
fun chooseBookAlternativeMove(
    board: List<Move>,
    human: Int,
    ai: Int,
    original: ScoredMove?,
    alternative: ScoredMove?,
    enabled: Boolean,
    memory: HiddenMemoryState,
): Move? {
    if (!enabled || original == null || alternative == null) return original?.move
    if (!original.score.isFinite() || !alternative.score.isFinite()) return original.move
    if (alternative.move == original.move || !isLegalEmpty(board, alternative.move)) return original.move
    if (original.state != alternative.state) return original.move
    if (abs(original.score - alternative.score) > 40.0 + 1e-9) return original.move
    if (opponentImmediateThreatPreservesTactics(board, human, ai, original, listOf(original, alternative))) {
        return original.move
    }
    val originalComposite = original.score - 60.0 * memory.biasFor(
        canonicalOpeningKey(board, original.move.r, original.move.c)
    )
    val alternativeComposite = alternative.score - 60.0 * memory.biasFor(
        canonicalOpeningKey(board, alternative.move.r, alternative.move.c)
    )
    return if (alternativeComposite > originalComposite + 1e-9) alternative.move else original.move
}

data class GameMemoryTracker(
    val gameId: String = "",
    val epoch: Long = 0L,
    val invalidated: Boolean = false,
    val snapshots: List<OpeningSnapshot> = emptyList(),
    val undoCount: Int = 0,
    val usedAssist: Boolean = false,
    val excludeHumanTurn: Boolean = false,
    val consecutiveAllLosing: Int = 0,
    val losingStreakStartPly: Int? = null,
    val persistentActive: Boolean = false,
    val maintainBonus: Int = 0,
    val firstLosingPly: Int? = null,
    val lastLosingPly: Int? = null,
    val missedCount: Int = 0,
    val aiHardWinActive: Boolean = false,
    val settled: Boolean = false,
    val bookPerturbUsed: Int = 0,
    val earlyResign: Boolean = false,
    val normalResigned: Boolean = false,
)

fun recordOpeningSnapshot(
    tracker: GameMemoryTracker,
    boardBefore: List<Move>,
    move: Move,
    moveNumber: Int,
    forced: Boolean,
    enabled: Boolean,
    source: String = "",
): GameMemoryTracker {
    if (!enabled || tracker.invalidated || tracker.settled) return tracker
    val kept = tracker.snapshots.filter { it.moveNumber < moveNumber }
    if (moveNumber !in 2..OPENING_MAX_PLY || forced) return tracker.copy(snapshots = kept)
    val key = canonicalOpeningKey(boardBefore, move.r, move.c)
    return tracker.copy(snapshots = kept + OpeningSnapshot(key, moveNumber, forced = false, source = source))
}

fun rollbackOpeningSnapshots(tracker: GameMemoryTracker, remainingMoves: Int): GameMemoryTracker {
    if (tracker.settled || tracker.invalidated) return tracker
    return tracker.copy(snapshots = tracker.snapshots.filter { it.moveNumber <= remainingMoves })
}

data class AiTurnMemoryObservation(
    val ply: Int,
    val allCandidatesLosing: Boolean,
    val aiHardWin: Boolean,
    val humanEvent: HumanMemoryEvent,
)

data class AiTurnMemoryResult(
    val memory: HiddenMemoryState,
    val tracker: GameMemoryTracker,
    val deltaP: Double,
    val persistentConfirmedNow: Boolean,
    val persistentReleasedNow: Boolean,
)

fun processAiTurnMemory(
    memory: HiddenMemoryState,
    tracker: GameMemoryTracker,
    observation: AiTurnMemoryObservation,
    enabled: Boolean,
): AiTurnMemoryResult {
    val consecutive = if (observation.allCandidatesLosing) tracker.consecutiveAllLosing + 1 else 0
    var nextTracker = tracker.copy(consecutiveAllLosing = consecutive)
    nextTracker = if (observation.allCandidatesLosing) {
        if (consecutive == 1) nextTracker.copy(losingStreakStartPly = observation.ply)
        else nextTracker
    } else {
        nextTracker.copy(losingStreakStartPly = null)
    }
    var nextMemory = memory
    val learning = enabled && !tracker.invalidated && !tracker.settled
    if (!learning) {
        return AiTurnMemoryResult(
            memory = nextMemory,
            tracker = nextTracker.copy(excludeHumanTurn = false),
            deltaP = 0.0,
            persistentConfirmedNow = false,
            persistentReleasedNow = false,
        )
    }
    val excluded = tracker.excludeHumanTurn
    nextTracker = nextTracker.copy(excludeHumanTurn = false)
    if (excluded) {
        nextTracker = nextTracker.copy(consecutiveAllLosing = 0, losingStreakStartPly = null,
            persistentActive = false, lastLosingPly = null, maintainBonus = 0, aiHardWinActive = false)
        return AiTurnMemoryResult(nextMemory, nextTracker, 0.0, false, false)
    }

    var confirmedNow = false
    var releasedNow = false
    val events = mutableListOf<Pair<Int, Double>>()
    if (observation.allCandidatesLosing) {
        if (!nextTracker.persistentActive) {
            if (consecutive >= 2) {
                val first = nextTracker.firstLosingPly ?: nextTracker.losingStreakStartPly ?: observation.ply
                nextTracker = nextTracker.copy(
                    persistentActive = true,
                    maintainBonus = 0,
                    firstLosingPly = first,
                    lastLosingPly = nextTracker.losingStreakStartPly ?: observation.ply,
                )
                confirmedNow = true
                events.add(3 to 4.0)
            }
        } else {
            if (nextTracker.maintainBonus < 4) {
                nextTracker = nextTracker.copy(
                    maintainBonus = nextTracker.maintainBonus + 1,
                )
                events.add(3 to 1.0)
            }
        }
    } else {
        if (nextTracker.persistentActive) {
            val delta = if (observation.aiHardWin) -10.0 else -6.0
            nextTracker = nextTracker.copy(
                persistentActive = false,
                maintainBonus = 0,
                lastLosingPly = null,
                missedCount = nextTracker.missedCount + 1,
            )
            releasedNow = true
            events.add(2 to delta)
        } else if (nextTracker.aiHardWinActive && !observation.aiHardWin) {
            events.add(4 to 3.0)
        }
    }
    nextTracker = nextTracker.copy(aiHardWinActive = observation.aiHardWin)
    when (observation.humanEvent) {
        HumanMemoryEvent.NONE -> Unit
        HumanMemoryEvent.MISSED_DIRECT_FIVE -> events.add(0 to observation.humanEvent.deltaP)
        HumanMemoryEvent.MISSED_BLOCK_UNIQUE_FIVE -> events.add(1 to observation.humanEvent.deltaP)
        HumanMemoryEvent.SIMPLE_DEFENSE -> events.add(5 to observation.humanEvent.deltaP)
    }
    var deltaP = 0.0
    if (events.isNotEmpty()) {
        val chosen = events.minByOrNull { it.first }
        if (chosen != null) {
            deltaP = chosen.second
            nextMemory = nextMemory.withPerformanceDelta(deltaP)
        }
    }
    return AiTurnMemoryResult(nextMemory, nextTracker, deltaP, confirmedNow, releasedNow)
}

/** 关闭记忆时仍至少连续 4 轮全败；开启时按实力阈值 + min(3, 错失次数)。 */
fun requiredResignLossRounds(memory: HiddenMemoryState, missedCount: Int, memoryEnabled: Boolean): Int {
    if (!memoryEnabled) return 4
    return memory.requiredConsecutiveLossRounds() + min(3, max(0, missedCount))
}

fun canAllowResign(
    allCandidatesChecked: Boolean,
    allCandidatesLosing: Boolean,
    ply: Int,
    minimumPly: Int,
    consecutiveAllLosing: Int,
    missedCount: Int,
    memory: HiddenMemoryState,
    memoryEnabled: Boolean,
    humanImmediateWins: Int,
    aiImmediateWins: Int,
    alreadyRolledThisGame: Boolean,
): Boolean {
    if (alreadyRolledThisGame) return false
    if (ply < minimumPly) return false
    if (!allCandidatesChecked || !allCandidatesLosing) return false
    val earlyAdvance = humanImmediateWins >= 2 && aiImmediateWins == 0
    val needed = requiredResignLossRounds(memory, missedCount, memoryEnabled)
    return consecutiveAllLosing >= needed || earlyAdvance
}

fun serializeHiddenMemory(state: HiddenMemoryState): String = buildString {
    append("version\t").append(HIDDEN_MEMORY_VERSION).append('\n')
    append("s\t").append(state.strengthS).append('\n')
    append("p\t").append(state.performanceP).append('\n')
    append("n\t").append(state.effectiveGames).append('\n')
    append("count\t").append(state.book.size).append('\n')
    for ((key, entry) in state.book) {
        append("entry\t")
        append(key).append('\t')
        append(entry.rawWins).append('\t')
        append(entry.rawLosses).append('\t')
        append(entry.rawDraws).append('\t')
        append(entry.weightedWins).append('\t')
        append(entry.weightedLosses).append('\t')
        append(entry.weightedDraws).append('\t')
        append(entry.lastGameId.replace('\t', ' ').replace('\n', ' ')).append('\t')
        append(entry.lastSource.replace('\t', ' ').replace('\n', ' ')).append('\t')
        append(entry.lastTouched).append('\t').append(entry.lastGame).append('\n')
    }
}

/** 版本不匹配、字段损坏或任意解析异常都安全回退为空记忆。 */
fun deserializeHiddenMemory(text: String): HiddenMemoryState {
    if (text.isBlank()) return HiddenMemoryState()
    return try {
        val lines = text.split('\n').filter { it.isNotBlank() }
        if (lines.isEmpty()) return HiddenMemoryState()
        val header = lines[0].split('\t')
        if (header.size != 2 || header[0] != "version" || header[1].toIntOrNull() != HIDDEN_MEMORY_VERSION) {
            return HiddenMemoryState()
        }
        var s = 50.0
        var p = 50.0
        var n = 0
        val book = LinkedHashMap<String, OpeningBookEntry>()
        for (index in 1 until lines.size) {
            val parts = lines[index].split('\t')
            when (parts[0]) {
                "s" -> s = parts[1].toDouble().takeIf { it.isFinite() } ?: return HiddenMemoryState()
                "p" -> p = parts[1].toDouble().takeIf { it.isFinite() } ?: return HiddenMemoryState()
                "n" -> n = parts[1].toIntOrNull()?.takeIf { it >= 0 } ?: return HiddenMemoryState()
                "count" -> Unit
                "entry" -> {
                    if (parts.size != 12) return HiddenMemoryState()
                    val key = parts[1]
                    if (key.isBlank()) return HiddenMemoryState()
                    book[key] = OpeningBookEntry(
                        rawWins = parts[2].toIntOrNull()?.coerceAtLeast(0) ?: return HiddenMemoryState(),
                        rawLosses = parts[3].toIntOrNull()?.coerceAtLeast(0) ?: return HiddenMemoryState(),
                        rawDraws = parts[4].toIntOrNull()?.coerceAtLeast(0) ?: return HiddenMemoryState(),
                        weightedWins = parts[5].toDoubleOrNull()?.takeIf { it.isFinite() } ?: return HiddenMemoryState(),
                        weightedLosses = parts[6].toDoubleOrNull()?.takeIf { it.isFinite() } ?: return HiddenMemoryState(),
                        weightedDraws = parts[7].toDoubleOrNull()?.takeIf { it.isFinite() } ?: return HiddenMemoryState(),
                        lastGameId = parts[8],
                        lastGame = parts[11].toInt().coerceIn(0, n),
                        lastSource = parts[9],
                        lastTouched = parts[10].toLongOrNull() ?: return HiddenMemoryState(),
                    )
                }
                else -> return HiddenMemoryState()
            }
        }
        val safeS = s.coerceIn(0.0, 100.0)
        HiddenMemoryState(
            strengthS = safeS,
            performanceP = clampP(p, safeS),
            effectiveGames = n,
            book = if (book.size > OPENING_BOOK_CAPACITY) evictOpeningEntries(book, OPENING_BOOK_CAPACITY) else book,
        )
    } catch (_: Exception) {
        HiddenMemoryState()
    }
}
