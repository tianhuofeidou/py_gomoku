package com.example.gomoku

import kotlin.math.abs
import android.content.Context
import org.json.JSONArray
import org.json.JSONObject

// Preserve move order under a single rotation/reflection of the whole opening.
private fun openingPrefix(moves: List<Move>, size: Int): String {
    if (moves.size < size) return ""
    val points = moves.take(size).map { d4Points(it.r, it.c) }
    return (0..7).minOf { i ->
        buildString { for (p in points) append((33 + p[i].r * 15 + p[i].c).toChar()) }
    }
}

private val flower = openingPrefix(listOf(Move(7,7,1), Move(6,7,2), Move(6,8,1)), 3)
private val moon = openingPrefix(listOf(Move(7,7,1), Move(6,8,2), Move(8,8,1)), 3)
internal fun openingKind(moves: List<Move>): String? {
    if (moves.take(3).map { it.player } != listOf(1,2,1)) return null
    return when (openingPrefix(moves, 3)) {
        flower -> "H01"
        moon -> "H02"
        else -> null
    }
}

internal fun openingScene(moves: List<Move>, human: Int, history: List<GameRecord>): String? {
    val size = moves.size
    val last = moves.lastOrNull() ?: return null
    if (size > 8 || last.player != human) return null
    if (size <= 2 && maxOf(abs(last.r-7),abs(last.c-7)) >= 6) return "A01"
    val recent = history.asSequence().filter { it.mode == "ai" }.take(100).toList()
    if (size == 3 && human == 1) {
        val kind = openingKind(moves) ?: return null
        val types = recent.take(4).map { if (it.humanPlayer == 1) openingKind(it.moves) else null }
        if (types.firstOrNull() != null && types.first() != kind && types.getOrNull(1) == kind) return "H04"
        if (types.firstOrNull() != kind) return kind
        if (types.size == 4 && types.all { it == kind }) return "H03B"
        if (moves != recent.first().moves.take(3)) return "H05"
        return "H03A"
    }
    if (size < 5) return null
    val ref = openingPrefix(moves,size)
    val same = recent.filter { it.humanPlayer == human }
    if (size >= 7) {
        val base = openingPrefix(moves,size-1)
        return if (same.any { it.moves.size >= size && openingPrefix(it.moves,size-1) == base } &&
            same.none { openingPrefix(it.moves,size) == ref }) "A05" else null
    }
    if (recent.any { it.humanPlayer != human && it.winner == human && openingPrefix(it.moves,size) == ref }) return "A08"
    val line = openingPrefix(moves,5)
    val old = same.filter { openingPrefix(it.moves,5) == line }
    if (old.isEmpty()) return null
    if (recent.indexOf(old.first()) >= 10) return "A04"
    if (old.count { it.winner == human } >= 2 && old.none { it.winner == 3-human }) return "A03A"
    if (old.count { it.winner == 3-human } >= 2 && old.none { it.winner == human }) return "A03B"
    return if (old.first() == recent.first()) "A02" else null
}

private data class Turn(val ms: Long, val defense: Boolean, val attack: Boolean, val zone: Int, val changed: Boolean)
private data class Advice(val ms: Long, val key: String, val asked: Boolean, val followed: Boolean)

internal class MatchScenes {
    private val turns = sortedMapOf<Int, Turn>()
    private val assists = sortedMapOf<Int, Advice>()
    private val said = mutableSetOf<String>()
    private var lastPly = -10
    private var taps = 0
    private var busyTap = false
    private var tapAt = 0L
    private var done = false

    fun rewind(n: Int) {
        turns.keys.removeAll { it > n }
        assists.keys.removeAll { it > n }
        lastPly = minOf(lastPly,n)
    }

    fun human(moves: List<Move>, ms: Long, advice: Move?) {
        val last = moves.lastOrNull() ?: return
        rewind(moves.size - 1)
        val key = if (moves.size <= 10) canonicalOpeningKey(moves.dropLast(1),last.r,last.c) else ""
        assists[moves.size] = Advice(ms,key,advice != null,advice == last)
    }

    fun tap(busy: Boolean, now: Long = System.currentTimeMillis()): String? {
        if (busyTap != busy || now-tapAt > 1800) taps = 0
        tapAt = now
        busyTap = busy
        if (++taps < 3) return null
        taps = 0
        return if (busy) "C10B" else "C10A"
    }

    fun afterAI(moves: List<Move>, human: Int, history: List<GameRecord>, ev: PositionEvaluation,
                ms: Long, changed: Boolean, remember: Boolean): String? {
        val n = moves.size
        val before = moves.dropLast(1)
        val last = moves.lastOrNull() ?: return null
        val defense = GridPoint(last.r,last.c) in immediateWinningPoints(before,human)
        val attack = before.lastOrNull()?.let { GridPoint(it.r,it.c) in immediateWinningPoints(before.dropLast(1),3-human) } == true
        val zone = when {
            abs(ev.aiState) == 1 -> ev.aiState
            ev.aiAdvantage >= 280 -> 1
            ev.aiAdvantage <= -280 -> -1
            else -> 0
        }
        turns[n] = Turn(ms,defense,attack,zone,changed)
        if (n-lastPly < 5) return null
        if (remember) {
            val opening = openingScene(before,human,history)
            if (opening != null && opening !in said) return opening
            if (changed && "A06" !in said) return "A06"
        }
        val a = turns.values.toList().takeLast(6)
        val h = assists.values.toList().takeLast(4).map { if (it.asked) 0L else it.ms }
        fun fast(t: Long?) = t != null && t in 1L..1499L
        fun long(t: Long?) = t != null && t in 15000L..179999L
        val three = a.takeLast(3)
        val zones = a.map { it.zone }.filter { it != 0 }
        return listOf(
            "C07" to (n >= 210),
            "C04" to (three.size == 3 && three.all { it.attack && it.defense }),
            "C03A" to (three.size == 3 && three.all { it.defense }),
            "C03B" to (three.size == 3 && three.all { it.attack }),
            "C05" to (zones.zipWithNext().count { it.first != it.second } >= 3),
            "C06" to (a.size == 6 && zones.isEmpty()),
            "C01" to (h.size == 4 && h.take(3).all(::fast) && long(h.last())),
            "C02A" to (h.size >= 3 && h.takeLast(3).all(::long)),
            "C02B" to (long(h.getOrNull(h.size-2)) && fast(h.lastOrNull())),
            "C08" to (a.size >= 3 && a[a.size-3].ms >= 5000 && a[a.size-2].ms >= 5000 && h.size >= 2 && h.takeLast(2).all(::fast)),
            "C09A" to (three.size == 3 && three.all { it.ms >= 5000 }),
            "C09B" to (a.size >= 2 && a[a.size-2].ms >= 15000 && ms < 1000)
        ).firstOrNull { it.second && it.first !in said }?.first
    }

    fun mark(key: String, n: Int) { said.add(key); lastPly = n }

    fun finish(context: Context, current: GameUiState, winner: Int, history: List<GameRecord>,
               strength: Double, delta: Double, missed: Int, undos: Int): String? {
        if (done) return null
        done = true
        val human = current.human
        val moves = current.moves
        val ai = 3-human
        val won = winner == human
        val prior = history.filter { it.mode == "ai" }
        val prefs = context.getSharedPreferences("scene-form",Context.MODE_PRIVATE)
        val raw = runCatching { JSONArray(prefs.getString("recent","[]")) }.getOrDefault(JSONArray())
        val old = (0 until raw.length()).mapNotNull { raw.optJSONObject(it) }.takeLast(10)
        val turnsPlayed = assists.values
        val taught = turnsPlayed.filter { it.followed && it.key.isNotEmpty() }.map { it.key }
        val row = JSONObject().put("strength",strength).put("missed",missed).put("undos",undos)
            .put("asks",turnsPlayed.count { it.asked }).put("taught",JSONArray(taught))
        val forms = (old + row).takeLast(10)
        prefs.edit().putString("recent",JSONArray(forms).toString()).apply()
        if (winner == 0) return null
        if (human == 1 && openingKind(moves) != null) return if (won) "H06A" else "H06B"
        val taughtBefore = old.flatMap { entry ->
            val list = entry.optJSONArray("taught") ?: JSONArray()
            (0 until list.length()).map { list.optString(it) }
        }.toSet()
        if (won && turnsPlayed.any { !it.asked && it.key in taughtBefore }) return "A09"
        val line = openingPrefix(moves,5)
        val similar = prior.take(100).filter { line.isNotEmpty() && openingPrefix(it.moves,5) == line }
        if (!won && similar.any { it.humanPlayer == ai && it.winner == ai }) return "A10"
        if (turns.values.any { it.changed } && similar.count { it.humanPlayer == human && it.winner == human } >= 2)
            return if (won) "A07B" else "A07A"
        if (prior.size >= 3 && prior.take(3).all { it.winner != 0 && (it.winner == it.humanPlayer) != won })
            return if (won) "B03B" else "B03A"
        if (prior.none { it.winner != 0 && (it.winner == it.humanPlayer) == won }) return if (won) "B05B" else "B05A"
        val played = prior.filter { it.winner != 0 }
        if (played.size >= 19 && played.count { it.winner == it.humanPlayer } * 2 + (if (won) 2 else 0) == played.size+1) return "B04"
        if (forms.size == 10 && forms.takeLast(6).zipWithNext().all { it.first.optDouble("strength") < it.second.optDouble("strength") }
            && strength-forms[4].optDouble("strength") >= 2) return "B01"
        if (forms.size >= 4 && abs(delta) >= 15) return if (delta>0) "B02A" else "B02B"
        if (forms.size == 10 && forms.take(5).all { it.optInt("asks") >= 2 } && forms.takeLast(5).all { it.optInt("asks") == 0 }) return "B06"
        if (forms.size >= 6 && forms.takeLast(6).take(3).all { it.optInt("undos") > 0 } && forms.takeLast(3).all { it.optInt("undos") == 0 }) return "B07"
        if (won && missed == 0 && old.count { it.optInt("missed") > 0 } >= 2) return "B08"
        return null
    }
}
