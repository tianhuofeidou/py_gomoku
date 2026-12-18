package com.example.gomoku

data class Move(val r: Int, val c: Int, val player: Int)

data class GameUiState(
    val moves: List<Move> = emptyList(),
    val current: Int = 1,
    val human: Int = 1,
    val mode: String = "ai",
    val started: Boolean = false,
    val winner: Int? = null,
    val busy: Boolean = false,
    val analyzing: Boolean = false,
    val thinkingSeconds: Int = 0,
    val dizzyHolding: Boolean = false,
    val error: String? = null,
    val suggestion: Move? = null,
    val evaluation: PositionEvaluation? = null,
)

val GameUiState.board: List<Int>
    get() = List(225) { index ->
        val r = index / 15
        val c = index % 15
        moves.lastOrNull { it.r == r && it.c == c }?.player ?: 0
    }

data class GameRecord(
    val id: String,
    val at: Long,
    val mode: String,
    val humanPlayer: Int,
    val winner: Int,
    val moves: List<Move>,
    val reversalPly: Int? = null,
)

data class RecentGame(val result: String?, val moves: Int, val at: Long, val humanPlayer: Int)
data class LineInfo(val killType: String, val moves: Int, val at: Long)
data class MemoryUiState(
    val wins: Int = 0,
    val losses: Int = 0,
    val draws: Int = 0,
    val lossByType: List<Pair<String, Int>> = emptyList(),
    val aiLossTotal: Int = 0,
    val recent: List<RecentGame> = emptyList(),
    val badLines: List<LineInfo> = emptyList(),
    val goodLines: List<LineInfo> = emptyList(),
    val hint: String = "",
)

data class ReplayState(
    val record: GameRecord,
    val step: Int,
    val suggestion: Move? = null,
    val evaluation: PositionEvaluation? = null,
    val busy: Boolean = false,
    val error: String? = null,
) {
    val visibleMoves: List<Move> get() = record.moves.take(step)
    val board: List<Int> get() = List(225) { index ->
        val r = index / 15
        val c = index % 15
        visibleMoves.lastOrNull { it.r == r && it.c == c }?.player ?: 0
    }
    val current: Int get() = if (step % 2 == 0) 1 else 2
}

val Move.coord: String get() = "${'A' + c}${15 - r}"

data class GamePreferences(
    val dark: Boolean = false,
    val boardTheme: String = "wood",
    val showNumbers: Boolean = false,
    val showCoords: Boolean = false,
    val sound: Boolean = true,
    val showPet: Boolean = true,
    val banter: Boolean = true,
    val proactive: Boolean = true,
    val memoryEnabled: Boolean = true,
)

data class PositionEvaluation(
    val move: Move?,
    val blackScore: Int,
    val blackWinRate: Int,
    val aiAdvantage: Int,
    val aiState: Int,
    val hasValidScore: Boolean,
    val allCandidatesChecked: Boolean,
    val allCandidatesLosing: Boolean,
    val hasOtherNonLosingCandidate: Boolean,
    val noAlternative: Boolean,
    val openingSource: String = "",
    val rankedMoves: List<ScoredMove> = emptyList(),
    val rawTopScore: Double? = null,
    val rankingComplete: Boolean = true,
) {
    val summary: String get() = when {
        !hasValidScore -> "—"
        blackScore >= 120 -> "黑方占优 +$blackScore"
        blackScore <= -120 -> "白方占优 +${-blackScore}"
        blackScore > 30 -> "黑方略优 +$blackScore"
        blackScore < -30 -> "白方略优 +${-blackScore}"
        else -> "局势均衡"
    }
}

data class AffinityLevel(
    val number: Int,
    val min: Int,
    val name: String,
    val maxUndos: Int,
    val drawThreshold: Int,
    val undoProbability: Double,
    val resignProbability: Double,
    val drawProbability: Double,
)

internal object XiaojingRules {
    const val INITIAL_AFFINITY = 12
    const val DAILY_AFFINITY_CAP = 10
    const val MIN_DRAW_PLY = 10
    const val MIN_AI_UNDO_PLY = 10
    const val MIN_AI_RESIGN_PLY = 10
    const val MIN_AI_DRAW_PLY = 40
    const val UNDO_DROP = 500
    const val UNDO_LOW = -300
    val DRAW_RANGE = -100..100
    const val DRAW_STREAK = 3
    const val UNDO_TEMP_SCALE = 1.5
    const val DRAW_REWARD_PLY = 20
    const val SHORT_RESIGN_PLY = 8
    const val LONG_GAME_PLY = 30
    const val THINK_DELAY_MS = 450L
    const val THINK_TIMER_THRESHOLD_SEC = 2

    val levels = listOf(
        AffinityLevel(1, 0, "陌生对手", 2, 100, 0.0, 0.9, 0.2),
        AffinityLevel(2, 20, "棋盘熟人", 3, 150, 0.1, 0.8, 0.3),
        AffinityLevel(3, 40, "默契棋友", 5, 200, 0.3, 0.7, 0.5),
        AffinityLevel(4, 60, "偏心军师", 8, 300, 0.6, 0.5, 0.7),
        AffinityLevel(5, 80, "棋逢知己", 99, 400, 0.9, 0.3, 0.9),
    )
}

enum class PetMood { IDLE, THINK, SMUG, PANIC, DIZZY }
enum class PetRequestType { UNDO, DRAW, RESIGN }

data class PetRequest(val type: PetRequestType, val evaluation: PositionEvaluation, val text: String)

data class PetState(
    val points: Int = XiaojingRules.INITIAL_AFFINITY,
    val mood: PetMood = PetMood.IDLE,
    val speech: String = "",
    val bounce: Int = 0,
    val resetDockSeq: Int = 0,
    val pending: PetRequest? = null,
) {
    val level: AffinityLevel get() = XiaojingRules.levels.last { points >= it.min }
}

data class GameStats(val wins: Int, val losses: Int, val draws: Int) {
    val rate: Int get() = (wins + losses + draws).let { total ->
        if (total == 0) 0 else (wins * 100.0 / total + 0.5).toInt()
    }
}

fun List<GameRecord>.gameStats(): GameStats {
    val games = filter { it.mode == "ai" }
    return GameStats(
        wins = games.count { it.winner == it.humanPlayer },
        losses = games.count { it.winner != 0 && it.winner != it.humanPlayer },
        draws = games.count { it.winner == 0 },
    )
}
