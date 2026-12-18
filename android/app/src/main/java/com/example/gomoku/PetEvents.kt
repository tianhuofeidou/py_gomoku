package com.example.gomoku

import org.json.JSONArray
import org.json.JSONObject

/** 跨局的小量本地记录，跟随状态文件一起本地保存；不含任何棋力或隐藏记忆信息。 */
data class SceneMemory(
    val firstSeen: Boolean = false,
    val lastLaunchDay: String = "",
    val launchStreak: Int = 0,
    val g06Tier: Int = 0,
    val capSeen: Boolean = false,
    val downgradePending: Boolean = false,
    val recordsSeen: Boolean = false,
    val openedRecordIds: List<String> = emptyList(),
    val resignStreak: Int = 0,
    val playMillis: Long = 0L,
    val hourSaid: Boolean = false,
    val midnightDay: String = "",
    val activeDay: String = "",
    val g08Day: String = "",
    val reengage: Boolean = false,
) {
    fun toJson(): JSONObject = JSONObject()
        .put("firstSeen", firstSeen)
        .put("lastLaunchDay", lastLaunchDay)
        .put("launchStreak", launchStreak)
        .put("g06Tier", g06Tier)
        .put("capSeen", capSeen)
        .put("downgradePending", downgradePending)
        .put("recordsSeen", recordsSeen)
        .put("openedRecordIds", JSONArray(openedRecordIds))
        .put("resignStreak", resignStreak)
        .put("playMillis", playMillis)
        .put("hourSaid", hourSaid)
        .put("midnightDay", midnightDay)
        .put("activeDay", activeDay)
        .put("g08Day", g08Day)
        .put("reengage", reengage)

    companion object {
        fun fromJson(json: JSONObject?): SceneMemory {
            if (json == null) return SceneMemory()
            val ids = json.optJSONArray("openedRecordIds")
            val list = if (ids == null) emptyList() else List(ids.length()) { ids.optString(it) }
            return SceneMemory(
                firstSeen = json.optBoolean("firstSeen"),
                lastLaunchDay = json.optString("lastLaunchDay"),
                launchStreak = json.optInt("launchStreak"),
                g06Tier = json.optInt("g06Tier"),
                capSeen = json.optBoolean("capSeen"),
                downgradePending = json.optBoolean("downgradePending"),
                recordsSeen = json.optBoolean("recordsSeen"),
                openedRecordIds = list,
                resignStreak = json.optInt("resignStreak"),
                playMillis = json.optLong("playMillis"),
                hourSaid = json.optBoolean("hourSaid"),
                midnightDay = json.optString("midnightDay"),
                activeDay = json.optString("activeDay"),
                g08Day = json.optString("g08Day"),
                reengage = json.optBoolean("reengage"),
            )
        }
    }
}

/** 拖动结束从 UI 回传的几何结果，统一使用屏幕根坐标像素。 */
data class PetDrop(
    val left: Float,
    val top: Float,
    val width: Float,
    val height: Float,
    val dock: Int,
    val dizzy: Boolean,
)

internal fun winningLineCells(moves: List<Move>, winner: Int): Set<Pair<Int, Int>> {
    if (winner == 0) return emptySet()
    val stones = moves.filter { it.player == winner }.map { it.r to it.c }.toSet()
    val dirs = listOf(0 to 1, 1 to 0, 1 to 1, 1 to -1)
    for ((r, c) in stones) {
        for ((dr, dc) in dirs) {
            val line = mutableListOf(r to c)
            var nr = r + dr
            var nc = c + dc
            while (nr in 0..14 && nc in 0..14 && (nr to nc) in stones) {
                line.add(nr to nc); nr += dr; nc += dc
            }
            nr = r - dr; nc = c - dc
            while (nr in 0..14 && nc in 0..14 && (nr to nc) in stones) {
                line.add(0, nr to nc); nr -= dr; nc -= dc
            }
            if (line.size >= 5) return line.take(5).toSet()
        }
    }
    return emptySet()
}

internal fun hasFive(moves: List<Move>, winner: Int): Boolean = winningLineCells(moves, winner).isNotEmpty()

// Same tiers as desktop pet-events.js. Coordinate results (including D06) are P1.
private val sceneTiers = listOf(
    "E07",
    "A07 A09 A10 H06 B01 B02 B03 B04 B05 B06 B08 D03 D04 D05 E01 E02 E05 E06 E08 E12 E13 I06 I07 I08 J08 J09 D06",
    "C10 D01 D07 D08 E03 E09 E10 F01 F02 F03 F04 F05 F06 F07 G16 G17 G18 I01 I03 I04 I05",
    "A01 A02 A03 A04 A05 A06 A08 H01 H02 H03 H04 H05 B07 C01 C02 C03 C04 C05 C07 C08 C09 D02 E04 E11 G01 G02 G03 G04 G06 G07 G10 G11 G12 G13 G14 G20",
    "C06 F08 G05 G08 G09 G15 G19 I02 J01 J02 J03 J04 J05 J06 J07",
).map { it.split(" ").toSet() }

internal fun scenePriority(key: String): Int =
    sceneTiers.indexOfFirst { key.take(3) in it }.takeIf { it >= 0 } ?: 4

internal fun maySpeak(priority: Int, activePriority: Int?, pending: Boolean): Boolean =
    !pending && (activePriority == null || (priority <= 2 && priority < activePriority))

internal fun shouldDeferScene(current: String?, next: String): Boolean =
    current == null || scenePriority(next) < scenePriority(current)
