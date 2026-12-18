package com.example.gomoku

import android.util.Log
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.util.UUID
import java.util.concurrent.locks.ReentrantLock
import kotlin.concurrent.withLock
import kotlin.math.roundToInt

/**
 * 原生引擎的 Kotlin 适配入口。
 *
 * JNI 侧只调用 gomoku::handle_json；
 * 交互协议严格使用公共契约里的 reset/move/analyze/undo/rebuild/close、session、player、
 * r/c 和 moves。analyze 只取落点，不改变真实棋盘；人类和 AI 的实际落子都通过 move 发送。
 *
 * 存档/记忆页面/认输/求和属于客户端状态，存储到应用私有目录的 native-bridge-*.json；
 * 不读写 legacy Python 的 games.json/global-memory.json，也不声称与旧 Python 实现等价。
 */
object NativeBridge {
    private const val TAG = "GomokuNativeBridge"
    private const val SIZE = 15
    private const val BLACK = 1
    private const val WHITE = 2
    private const val SESSION = "android-local"
    private const val GAME_FILE = "native-bridge-game.json"
    private const val MEMORY_FILE = "native-bridge-memory.json"
    private val LOSS_TYPES = listOf("活四", "冲四", "跳四", "双活三", "其他")

    private val lock = Any()
    private val sessionGate = ReentrantLock()
    private val sessionChanged = sessionGate.newCondition()
    private val pendingCancels = mutableMapOf<String, Int>()

    init {
        System.loadLibrary("gomoku_native")
    }

    private external fun nativeHandleJson(request: String): String

    private data class Move(val r: Int, val c: Int, val player: Int)

    private data class HistoryRecord(
        val recordId: String,
        val result: String?,
        val movesCount: Int,
        val at: Long,
        val humanPlayer: Int,
        val killType: String?,
        val moves: List<Move>? = null,
    )

    private data class LineRecord(
        val recordId: String,
        val killType: String,
        val movesCount: Int,
        val at: Long,
    )

    private class MemoryState {
        var wins: Int = 0
        var losses: Int = 0
        var draws: Int = 0
        val lossByType: MutableMap<String, Int> = LOSS_TYPES.associateWith { 0 }.toMutableMap()
        val history: MutableList<HistoryRecord> = mutableListOf()
        val goodLines: MutableList<LineRecord> = mutableListOf()
        val badLines: MutableList<LineRecord> = mutableListOf()
    }

    private var initialized = false
    private var homeDir: File? = null
    private var human = BLACK
    private var winner: Int? = null
    private var moves: MutableList<Move> = mutableListOf()
    private var startedAt: Long? = null
    private var archived = false
    private var currentRecordId: String? = null
    private var memory = MemoryState()

    /** 直接转发一行 UTF-8 JSON 到 gomoku::handle_json；供适配层内部或诊断调用。 */
    fun handleJson(request: String): String = synchronized(lock) {
        nativeHandleJson(request)
    }

    fun init(home: String): JSONObject = synchronized(lock) {
        val dir = File(home)
        if (!dir.exists() && !dir.mkdirs()) {
            throw IllegalStateException("无法创建数据目录: ${dir.absolutePath}")
        }
        homeDir = dir
        memory = loadMemory(File(dir, MEMORY_FILE))
        resetLocalGame()
        loadGame(File(dir, GAME_FILE))

        val reset = callNative(resetRequest())
        if (!reset.optBoolean("ok", false)) {
            throw IllegalStateException("初始化原生引擎失败: ${reset.optString("error", "unknown")}")
        }
        if (moves.isNotEmpty()) {
            val rebuild = callNative(rebuildRequest(moves))
            if (!rebuild.optBoolean("ok", false)) {
                throw IllegalStateException("恢复棋局失败: ${rebuild.optString("error", "unknown")}")
            }
        }
        initialized = true
        saveGame()
        okState()
    }

    fun newGame(humanBlack: Boolean): JSONObject = synchronized(lock) {
        requireInitialized()
        val reset = callNative(resetRequest())
        if (!reset.optBoolean("ok", false)) {
            throw IllegalStateException("重置原生引擎失败: ${reset.optString("error", "unknown")}")
        }
        human = if (humanBlack) BLACK else WHITE
        winner = null
        moves = mutableListOf()
        startedAt = null
        archived = false
        currentRecordId = null
        saveGame()
        okState()
    }

    fun state(): JSONObject = synchronized(lock) {
        requireInitialized()
        buildState()
    }

    fun humanMove(r: Int, c: Int): JSONObject = synchronized(lock) {
        requireInitialized()
        val invalid = validatePlace(r, c, human)
        if (invalid != null) {
            return@synchronized JSONObject()
                .put("ok", false)
                .put("error", invalid)
                .put("state", buildState())
        }
        val request = JSONObject()
            .put("op", "move")
            .put("session", SESSION)
            .put("r", r)
            .put("c", c)
            .put("player", human)
        val response = callNative(request)
        if (!response.optBoolean("ok", false)) {
            return@synchronized JSONObject()
                .put("ok", false)
                .put("error", response.optString("error", "落子失败"))
                .put("state", buildState())
        }
        applyMoveResult(response, Move(r, c, human))
        saveGame()
        JSONObject()
            .put("ok", true)
            .put("error", JSONObject.NULL)
            .put("state", buildState())
    }

    fun analyze(forbiddenRow: Int = -1, forbiddenCol: Int = -1, tempScale: Double = 1.0): JSONObject =
        analyze(
            forbiddenRootMove = if (forbiddenRow >= 0 && forbiddenCol >= 0) forbiddenRow to forbiddenCol else null,
            tempScale = tempScale,
        )

    fun analyze(forbiddenRootMove: Pair<Int, Int>?, tempScale: Double = 1.0): JSONObject {
        val player = synchronized(lock) {
            requireInitialized()
            aiPlayer()
        }
        return analyze(SESSION, player, forbiddenRootMove, tempScale)
    }

    fun analyze(
        session: String,
        player: Int,
        forbiddenRootMove: Pair<Int, Int>? = null,
        tempScale: Double = 1.0,
    ): JSONObject = request(session, "analyze") {
        put("player", player)
        put("temp_scale", tempScale)
        forbiddenRootMove?.let { (r, c) -> put("forbidden_root_move", JSONArray().put(r).put(c)) }
    }

    fun request(session: String, op: String, fields: JSONObject.() -> Unit = {}): JSONObject {
        val payload = JSONObject().put("op", op).put("session", session).apply(fields)
        return when (op) {
            "analyze" -> executeAnalyze(session, payload)
            "cancel" -> cancel(session)
            else -> JSONObject(nativeHandleJson(payload.toString()))
        }
    }

    fun cancel(session: String): JSONObject {
        sessionGate.withLock { pendingCancels[session] = (pendingCancels[session] ?: 0) + 1 }
        return try {
            JSONObject(nativeHandleJson(JSONObject().put("op", "cancel").put("session", session).toString()))
        } finally {
            sessionGate.withLock {
                val left = (pendingCancels[session] ?: 1) - 1
                if (left <= 0) pendingCancels.remove(session) else pendingCancels[session] = left
                sessionChanged.signalAll()
            }
        }
    }

    private fun executeAnalyze(session: String, payload: JSONObject): JSONObject {
        sessionGate.withLock {
            while ((pendingCancels[session] ?: 0) > 0) {
                sessionChanged.awaitUninterruptibly()
            }
        }
        return try {
            JSONObject(nativeHandleJson(payload.toString()))
        } finally {
            sessionGate.withLock { sessionChanged.signalAll() }
        }
    }

    fun undo(session: String, humanPlayer: Int, by: String): JSONObject = request(session, "undo") {
        put("human", humanPlayer)
        put("by", by)
    }

    fun rebuild(session: String, moves: JSONArray): JSONObject = request(session, "rebuild") {
        put("moves", moves)
    }

    fun aiMove(): JSONObject = synchronized(lock) {
        requireInitialized()
        if (winner != null) {
            return@synchronized JSONObject()
                .put("ok", false)
                .put("error", "棋局已结束")
                .put("state", buildState())
        }
        val ai = aiPlayer()
        if (currentPlayer() != ai) {
            return@synchronized JSONObject()
                .put("ok", false)
                .put("move", JSONObject.NULL)
                .put("state", buildState())
        }

        val analyzeRequest = JSONObject()
            .put("op", "analyze")
            .put("session", SESSION)
            .put("player", ai)
        val analysis = callNative(analyzeRequest)
        if (!analysis.optBoolean("ok", false)) {
            return@synchronized JSONObject()
                .put("ok", false)
                .put("error", analysis.optString("error", "AI 分析失败"))
                .put("move", JSONObject.NULL)
                .put("state", buildState())
        }
        val chosen = parseMoveObject(analysis)
        if (chosen == null) {
            return@synchronized JSONObject()
                .put("ok", false)
                .put("error", "引擎未返回合法落点")
                .put("move", JSONObject.NULL)
                .put("state", buildState())
        }

        val moveRequest = JSONObject()
            .put("op", "move")
            .put("session", SESSION)
            .put("r", chosen.r)
            .put("c", chosen.c)
            .put("player", ai)
        val moveResponse = callNative(moveRequest)
        if (!moveResponse.optBoolean("ok", false)) {
            return@synchronized JSONObject()
                .put("ok", false)
                .put("error", moveResponse.optString("error", "落子失败"))
                .put("move", JSONObject.NULL)
                .put("state", buildState())
        }
        applyMoveResult(moveResponse, Move(chosen.r, chosen.c, ai))
        saveGame()

        val out = JSONObject()
            .put("ok", true)
            .put("move", JSONArray().put(chosen.r).put(chosen.c))
            .put("state", buildState())
        copyIfPresent(analysis, out, "ranked")
        copyIfPresent(analysis, out, "leaf_eval_stats")
        copyIfPresent(analysis, out, "opening_source")
        copyIfPresent(analysis, out, "all_candidates_checked")
        copyIfPresent(analysis, out, "no_alternative")
        out
    }

    fun undo(): JSONObject = undo("human")

    fun undo(by: String): JSONObject = synchronized(lock) {
        requireInitialized()
        val lastHumanIndex = when (by) {
            "human" -> moves.indexOfLast { it.player == human }
            "ai" -> moves.indexOfLast { it.player == aiPlayer() }
            "last" -> moves.lastIndex
            else -> return@synchronized JSONObject().put("ok", false).put("error", "无效的悔棋方式")
        }
        if (lastHumanIndex < 0) {
            return@synchronized okState()
        }
        val oldMoves = moves.toMutableList()
        val target = oldMoves.subList(0, lastHumanIndex).toMutableList()
        syncNativeUndo(oldMoves, target)
        rollbackArchive()
        moves = target.toMutableList()
        winner = null
        saveGame()
        okState()
    }

    fun resign(): JSONObject = synchronized(lock) {
        requireInitialized()
        if (winner == null) {
            winner = aiPlayer()
            archiveFinished()
            saveGame()
        }
        okState()
    }

    fun draw(): JSONObject = synchronized(lock) {
        requireInitialized()
        if (winner == null) {
            winner = 0
            archiveFinished()
            saveGame()
        }
        okState()
    }

    fun memory(): JSONObject = synchronized(lock) {
        requireInitialized()
        buildMemory()
    }

    fun close() {
        for (session in listOf(SESSION, "android-main", "android-replay")) {
            try {
                cancel(session)
            } catch (_: Exception) {
                // 退出时尽力唤醒同会话分析，随后仍执行 close。
            }
        }
        synchronized(lock) {
            try {
                for (session in listOf(SESSION, "android-main", "android-replay")) {
                    nativeHandleJson(JSONObject().put("op", "close").put("session", session).toString())
                }
            } finally {
                initialized = false
            }
        }
    }

    private fun requireInitialized() {
        check(initialized) { "NativeBridge 尚未初始化" }
    }

    private fun callNative(request: JSONObject): JSONObject {
        return JSONObject(nativeHandleJson(request.toString()))
    }

    private fun resetRequest(): JSONObject =
        JSONObject().put("op", "reset").put("session", SESSION)

    private fun rebuildRequest(target: List<Move>): JSONObject =
        JSONObject()
            .put("op", "rebuild")
            .put("session", SESSION)
            .put("moves", movesToJson(target))

    private fun resetLocalGame() {
        human = BLACK
        winner = null
        moves = mutableListOf()
        startedAt = null
        archived = false
        currentRecordId = null
    }

    private fun aiPlayer(): Int = if (human == BLACK) WHITE else BLACK

    private fun currentPlayer(): Int = if (moves.size % 2 == 0) BLACK else WHITE

    private fun validatePlace(r: Int, c: Int, player: Int): String? {
        if (winner != null) return "棋局已结束"
        if (r < 0 || r >= SIZE || c < 0 || c >= SIZE) return "坐标越界"
        if (currentPlayer() != player) return "还没轮到该方落子"
        if (moves.any { it.r == r && it.c == c }) return "该位置已有棋子"
        return null
    }

    private fun parseMoveObject(analysis: JSONObject): Move? {
        val obj = analysis.optJSONObject("move")
        if (obj != null) {
            if (!obj.has("r") || !obj.has("c")) return null
            val r = obj.optInt("r", -1)
            val c = obj.optInt("c", -1)
            if (r < 0 || r >= SIZE || c < 0 || c >= SIZE) return null
            if (moves.any { it.r == r && it.c == c }) return null
            return Move(r, c, aiPlayer())
        }
        val arr = analysis.optJSONArray("move")
        if (arr != null && arr.length() >= 2) {
            val r = arr.optInt(0, -1)
            val c = arr.optInt(1, -1)
            if (r >= 0 && r < SIZE && c >= 0 && c < SIZE && moves.none { it.r == r && it.c == c }) {
                return Move(r, c, aiPlayer())
            }
        }
        return null
    }

    private fun applyMoveResult(response: JSONObject, fallbackMove: Move) {
        val fromNative = parseMovesFromResponse(response)
        if (fromNative != null) {
            moves = fromNative.toMutableList()
        } else {
            moves.add(fallbackMove)
        }
        if (response.has("winner")) {
            winner = if (response.isNull("winner")) null else response.optInt("winner", 0)
        } else if (moves.size >= SIZE * SIZE) {
            winner = 0
        }
        if (startedAt == null && moves.isNotEmpty()) {
            startedAt = System.currentTimeMillis()
        }
        if (winner != null) {
            archiveFinished()
        }
    }

    private fun parseMovesFromResponse(response: JSONObject): List<Move>? {
        if (!response.has("moves") || response.isNull("moves")) return null
        val arr = response.optJSONArray("moves") ?: return null
        val out = ArrayList<Move>(arr.length())
        for (i in 0 until arr.length()) {
            val item = arr.optJSONObject(i) ?: return null
            if (!item.has("r") || !item.has("c") || !item.has("player")) return null
            out.add(Move(item.optInt("r", -1), item.optInt("c", -1), item.optInt("player", 0)))
        }
        return out
    }

    private fun syncNativeUndo(oldMoves: List<Move>, target: List<Move>) {
        var nativeMoves = oldMoves.toList()
        var useUndo = true
        var guard = oldMoves.size + 1
        while (useUndo && nativeMoves.size > target.size && guard-- > 0) {
            val response = callNative(JSONObject().put("op", "undo").put("session", SESSION))
            if (!response.optBoolean("ok", false)) {
                useUndo = false
                break
            }
            val parsed = parseMovesFromResponse(response)
            if (parsed == null || parsed.size >= nativeMoves.size) {
                useUndo = false
                break
            }
            nativeMoves = parsed
        }
        if (nativeMoves != target) {
            val rebuilt = callNative(rebuildRequest(target))
            if (!rebuilt.optBoolean("ok", false)) {
                if (target.isEmpty()) {
                    val reset = callNative(resetRequest())
                    if (!reset.optBoolean("ok", false)) {
                        throw IllegalStateException("重置原生引擎失败: ${reset.optString("error", "unknown")}")
                    }
                } else {
                    throw IllegalStateException("重建原生棋局失败: ${rebuilt.optString("error", "unknown")}")
                }
            }
        }
    }

    private fun resultOf(value: Int?, humanPlayer: Int): String? {
        if (value == null) return null
        if (value == 0) return "draw"
        return if (value == humanPlayer) "human_win" else "ai_win"
    }

    private fun archiveFinished() {
        val currentWinner = winner ?: return
        if (moves.isEmpty() || archived) return
        val at = System.currentTimeMillis()
        val recordId = UUID.randomUUID().toString().replace("-", "")
        val result = resultOf(currentWinner, human) ?: return
        val killType: String? = when (result) {
            "human_win" -> {
                memory.wins += 1
                val lastHumanMove = moves.lastOrNull { it.player == human }
                val kt = if (lastHumanMove != null) {
                    classifyKillType(moves, lastHumanMove)
                } else {
                    "其他"
                }
                memory.lossByType[kt] = (memory.lossByType[kt] ?: 0) + 1
                memory.badLines.add(LineRecord(recordId, kt, moves.size, at))
                kt
            }
            "ai_win" -> {
                memory.losses += 1
                memory.goodLines.add(LineRecord(recordId, "胜局", moves.size, at))
                null
            }
            "draw" -> {
                memory.draws += 1
                null
            }
            else -> null
        }
        memory.history.add(HistoryRecord(recordId, result, moves.size, at, human, killType, moves.toList()))
        archived = true
        currentRecordId = recordId
        if (startedAt == null) {
            startedAt = at
        }
        saveMemory()
    }

    private fun rollbackArchive() {
        if (!archived) return
        val recordId = currentRecordId
        if (recordId != null) {
            val removed = memory.history.firstOrNull { it.recordId == recordId }
            memory.history.removeAll { it.recordId == recordId }
            memory.goodLines.removeAll { it.recordId == recordId }
            memory.badLines.removeAll { it.recordId == recordId }
            if (removed != null) {
                when (removed.result) {
                    "human_win" -> {
                        memory.wins = maxOf(0, memory.wins - 1)
                        removed.killType?.let { kt ->
                            memory.lossByType[kt] = maxOf(0, (memory.lossByType[kt] ?: 0) - 1)
                        }
                    }
                    "ai_win" -> memory.losses = maxOf(0, memory.losses - 1)
                    "draw" -> memory.draws = maxOf(0, memory.draws - 1)
                }
            }
            saveMemory()
        }
        archived = false
        currentRecordId = null
    }

    private fun buildState(): JSONObject {
        val board = Array(SIZE) { IntArray(SIZE) }
        for (m in moves) {
            if (m.r in 0 until SIZE && m.c in 0 until SIZE) {
                board[m.r][m.c] = m.player
            }
        }
        val boardArray = JSONArray()
        for (r in 0 until SIZE) {
            for (c in 0 until SIZE) {
                boardArray.put(board[r][c])
            }
        }
        val last = moves.lastOrNull()
        val current = currentPlayer()
        val result = resultOf(winner, human)
        return JSONObject()
            .put("board", boardArray)
            .put("moves", movesToJson(moves))
            .put("moveCount", moves.size)
            .put("current", current)
            .put("human", human)
            .put("ai", aiPlayer())
            .put("winner", winner ?: JSONObject.NULL)
            .put("over", winner != null)
            .put("last", last?.let {
                JSONObject().put("r", it.r).put("c", it.c).put("player", it.player)
            } ?: JSONObject.NULL)
            .put("canUndo", moves.any { it.player == human })
            .put("turn", if (current == human) "human" else "ai")
            .put("result", result ?: JSONObject.NULL)
            .put("summary", summaryText())
    }

    private fun okState(): JSONObject =
        JSONObject().put("ok", true).put("state", buildState())

    private fun summaryText(): String {
        val total = memory.wins + memory.losses + memory.draws
        if (total <= 0) return "暂无历史战绩"
        val rate = (memory.wins * 100.0 / total).roundToInt()
        return "你的战绩 ${memory.wins}胜 ${memory.losses}负 ${memory.draws}平 · 胜率 $rate%"
    }

    private fun buildMemory(): JSONObject {
        val totals = JSONObject()
            .put("wins", memory.wins)
            .put("losses", memory.losses)
            .put("draws", memory.draws)
        val lossByType = JSONObject()
        for ((key, value) in memory.lossByType) {
            lossByType.put(key, value)
        }
        val recent = JSONArray()
        for (item in memory.history.takeLast(12).asReversed()) {
            recent.put(
                JSONObject()
                    .put("result", item.result ?: JSONObject.NULL)
                    .put("moves", item.movesCount)
                    .put("at", item.at)
                    .put("humanPlayer", item.humanPlayer)
            )
        }
        val records = JSONArray()
        for (item in memory.history.asReversed()) {
            val replay = item.moves ?: continue
            val winningPlayer = when (item.result) {
                "human_win" -> item.humanPlayer
                "ai_win" -> 3 - item.humanPlayer
                else -> 0
            }
            records.put(JSONObject()
                .put("id", item.recordId).put("mode", "ai").put("at", item.at)
                .put("humanPlayer", item.humanPlayer).put("winner", winningPlayer)
                .put("moves", movesToJson(replay)))
        }
        return JSONObject()
            .put("totals", totals)
            .put("lossByType", lossByType)
            .put("aiLossTotal", memory.lossByType.values.sum())
            .put("recent", recent)
            .put("records", records)
            .put("badLines", linesJson(memory.badLines))
            .put("goodLines", linesJson(memory.goodLines))
            .put("hint", buildHint())
    }

    private fun linesJson(lines: List<LineRecord>): JSONArray {
        val out = JSONArray()
        for (line in lines.takeLast(12).asReversed()) {
            out.put(
                JSONObject()
                    .put("killType", line.killType)
                    .put("moves", line.movesCount)
                    .put("at", line.at)
            )
        }
        return out
    }

    private fun buildHint(): String {
        val lines = mutableListOf<String>()
        val total = memory.wins + memory.losses + memory.draws
        if (total > 0) {
            lines.add("📊 你的战绩：${memory.wins} 胜 ${memory.losses} 负 ${memory.draws} 平")
        }
        val typeParts = memory.lossByType
            .filter { it.value > 0 }
            .map { "${it.key}×${it.value}" }
        if (typeParts.isNotEmpty()) {
            lines.add("💀 历史败因：" + typeParts.joinToString("、"))
        }
        if (memory.goodLines.isNotEmpty() || memory.badLines.isNotEmpty()) {
            lines.add("棋谱经验：胜局 ${memory.goodLines.size} 局，败局 ${memory.badLines.size} 局")
        }
        return lines.joinToString("\n")
    }

    private fun movesToJson(items: List<Move>): JSONArray {
        val out = JSONArray()
        for (m in items) {
            out.put(JSONObject().put("r", m.r).put("c", m.c).put("player", m.player))
        }
        return out
    }

    private fun copyIfPresent(from: JSONObject, to: JSONObject, key: String) {
        if (from.has(key)) {
            to.put(key, from.opt(key) ?: JSONObject.NULL)
        }
    }

    private fun inBoard(r: Int, c: Int): Boolean =
        r >= 0 && r < SIZE && c >= 0 && c < SIZE

    // 仅用于记忆页的杀法展示分类，与引擎选点无关。
    private fun classifyKillType(allMoves: List<Move>, last: Move): String {
        val board = Array(SIZE) { IntArray(SIZE) }
        for (m in allMoves) {
            if (inBoard(m.r, m.c)) {
                board[m.r][m.c] = m.player
            }
        }
        val r = last.r
        val c = last.c
        val player = last.player
        if (!inBoard(r, c)) return "其他"
        board[r][c] = 0
        val directions = arrayOf(
            intArrayOf(1, 0),
            intArrayOf(0, 1),
            intArrayOf(1, 1),
            intArrayOf(1, -1),
        )
        for (direction in directions) {
            val dr = direction[0]
            val dc = direction[1]
            var count = 1
            var gap = 0
            var rr = r + dr
            var cc = c + dc
            while (inBoard(rr, cc) && board[rr][cc] == player) {
                count += 1
                rr += dr
                cc += dc
            }
            val end1 = inBoard(rr, cc) && board[rr][cc] == 0
            var gr = rr + dr
            var gc = cc + dc
            if (inBoard(rr, cc) && board[rr][cc] == 0 &&
                inBoard(gr, gc) && board[gr][gc] == player) {
                while (inBoard(gr, gc) && board[gr][gc] == player) {
                    gap += 1
                    gr += dr
                    gc += dc
                }
            }
            rr = r - dr
            cc = c - dc
            while (inBoard(rr, cc) && board[rr][cc] == player) {
                count += 1
                rr -= dr
                cc -= dc
            }
            val end2 = inBoard(rr, cc) && board[rr][cc] == 0
            gr = rr - dr
            gc = cc - dc
            if (inBoard(rr, cc) && board[rr][cc] == 0 &&
                inBoard(gr, gc) && board[gr][gc] == player) {
                while (inBoard(gr, gc) && board[gr][gc] == player) {
                    gap += 1
                    gr -= dr
                    gc -= dc
                }
            }
            if (count + gap >= 5) {
                if (gap > 0) return "跳四"
                if (count >= 5) {
                    if (end1 && end2) return "活四"
                    if (end1 || end2) return "冲四"
                }
                return "其他"
            }
        }
        return "其他"
    }

    private fun saveGame() {
        val dir = homeDir ?: return
        try {
            val obj = JSONObject()
                .put("human", human)
                .put("moves", movesToJson(moves))
                .put("winner", winner ?: JSONObject.NULL)
                .put("startedAt", startedAt ?: JSONObject.NULL)
                .put("archived", archived)
                .put("currentRecordId", currentRecordId ?: JSONObject.NULL)
            File(dir, GAME_FILE).writeText(obj.toString(2), Charsets.UTF_8)
        } catch (e: Exception) {
            Log.w(TAG, "保存棋局存档失败", e)
        }
    }

    private fun loadGame(file: File) {
        if (!file.isFile) return
        try {
            val obj = JSONObject(file.readText(Charsets.UTF_8))
            val loadedHuman = obj.optInt("human", BLACK)
            val loadedWinner = if (obj.has("winner") && !obj.isNull("winner")) {
                obj.optInt("winner", 0)
            } else {
                null
            }
            val loadedMoves: List<Move> = parseMovesFromResponse(obj) ?: emptyList()
            val loadedStartedAt = if (obj.has("startedAt") && !obj.isNull("startedAt")) {
                obj.optLong("startedAt", 0L)
            } else {
                null
            }
            human = if (loadedHuman == WHITE) WHITE else BLACK
            winner = loadedWinner
            moves = loadedMoves.toMutableList()
            startedAt = loadedStartedAt
            archived = obj.optBoolean("archived", false)
            currentRecordId = if (obj.has("currentRecordId") && !obj.isNull("currentRecordId")) {
                obj.optString("currentRecordId", "")
            } else {
                null
            }
        } catch (e: Exception) {
            Log.w(TAG, "读取棋局存档失败，使用新局", e)
            resetLocalGame()
        }
    }

    private fun saveMemory() {
        val dir = homeDir ?: return
        try {
            val lossByType = JSONObject()
            for ((key, value) in memory.lossByType) {
                lossByType.put(key, value)
            }
            val history = JSONArray()
            for (item in memory.history) {
                history.put(
                    JSONObject()
                        .put("recordId", item.recordId)
                        .put("result", item.result ?: JSONObject.NULL)
                        .put("movesCount", item.movesCount)
                        .put("at", item.at)
                        .put("humanPlayer", item.humanPlayer)
                        .put("killType", item.killType ?: JSONObject.NULL)
                        .put("moves", item.moves?.let(::movesToJson))
                )
            }
            fun linesJsonForStorage(lines: List<LineRecord>): JSONArray {
                val arr = JSONArray()
                for (line in lines) {
                    arr.put(
                        JSONObject()
                            .put("recordId", line.recordId)
                            .put("killType", line.killType)
                            .put("movesCount", line.movesCount)
                            .put("at", line.at)
                    )
                }
                return arr
            }
            val obj = JSONObject()
                .put("wins", memory.wins)
                .put("losses", memory.losses)
                .put("draws", memory.draws)
                .put("lossByType", lossByType)
                .put("history", history)
                .put("goodLines", linesJsonForStorage(memory.goodLines))
                .put("badLines", linesJsonForStorage(memory.badLines))
            File(dir, MEMORY_FILE).writeText(obj.toString(2), Charsets.UTF_8)
        } catch (e: Exception) {
            Log.w(TAG, "保存对局记忆失败", e)
        }
    }

    private fun loadMemory(file: File): MemoryState {
        val state = MemoryState()
        if (!file.isFile) return state
        try {
            val obj = JSONObject(file.readText(Charsets.UTF_8))
            state.wins = obj.optInt("wins", 0)
            state.losses = obj.optInt("losses", 0)
            state.draws = obj.optInt("draws", 0)
            val lossByType = obj.optJSONObject("lossByType")
            if (lossByType != null) {
                val keys = lossByType.keys()
                while (keys.hasNext()) {
                    val key = keys.next()
                    state.lossByType[key] = lossByType.optInt(key, 0)
                }
            }
            val history = obj.optJSONArray("history")
            if (history != null) {
                for (i in 0 until history.length()) {
                    val item = history.optJSONObject(i) ?: continue
                    val result = if (item.has("result") && !item.isNull("result")) {
                        item.optString("result", "")
                    } else {
                        null
                    }
                    val killType = if (item.has("killType") && !item.isNull("killType")) {
                        item.optString("killType", "")
                    } else {
                        null
                    }
                    state.history.add(
                        HistoryRecord(
                            recordId = item.optString("recordId", ""),
                            result = result,
                            movesCount = item.optInt("movesCount", 0),
                            at = item.optLong("at", 0L),
                            humanPlayer = item.optInt("humanPlayer", BLACK),
                            killType = killType,
                            moves = parseMovesFromResponse(item),
                        )
                    )
                }
            }
            fun readLines(array: JSONArray?): MutableList<LineRecord> {
                val out = mutableListOf<LineRecord>()
                if (array == null) return out
                for (i in 0 until array.length()) {
                    val item = array.optJSONObject(i) ?: continue
                    out.add(
                        LineRecord(
                            recordId = item.optString("recordId", ""),
                            killType = item.optString("killType", "其他"),
                            movesCount = item.optInt("movesCount", 0),
                            at = item.optLong("at", 0L),
                        )
                    )
                }
                return out
            }
            state.goodLines.addAll(readLines(obj.optJSONArray("goodLines")))
            state.badLines.addAll(readLines(obj.optJSONArray("badLines")))
        } catch (e: Exception) {
            Log.w(TAG, "读取对局记忆失败，使用空记忆", e)
            return MemoryState()
        }
        return state
    }
}
