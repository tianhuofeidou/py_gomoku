package com.example.gomoku

import org.junit.Assert.*
import org.junit.Test

class DialogueSceneTest {
    @Test fun touchInstructionsAndCoordinates() {
        val history = DialogueHistory()
        for (pool in listOf(XiaojingDialogue.pokeHigh, XiaojingDialogue.pokeLow,
            XiaojingDialogue.replayOpen, XiaojingDialogue.idleRemindHigh)) {
            for (s in pool) {
                val text = history.pick(listOf(s))
                assertFalse(text.contains("右键") || text.contains("左键"))
                if (s.contains("右键")) assertTrue(text.contains("长按"))
            }
        }
        assertEquals("长按小鲸打开辅助，轻点试试",touchPrompt("右键点击小鲸打开辅助，点左键试试"))
        for (level in 1..5) {
            for (id in listOf("I06","D05","D06")) {
                val pool = SceneBank.lines(id,level)
                assertTrue(pool.isNotEmpty())
                for (line in pool) assertTrue(history.pick(listOf(line),"coord" to "H8").contains("H8"))
            }
            for (n in listOf(10,50,100,500)) {
                val pool = SceneBank.lines("G06$n",level)
                assertTrue(pool.isNotEmpty())
                assertTrue(history.pick(pool,"games" to n).contains(n.toString()))
            }
        }
    }

    @Test fun specialOpeningsAndControls() {
        val flower = listOf(Move(7,7,1),Move(6,7,2),Move(6,8,1))
        val moon = listOf(Move(7,7,1),Move(6,8,2),Move(8,8,1))
        for ((key,board) in listOf("H01" to flower,"H02" to moon)) {
            repeat(8) { sym ->
                val rotated = board.map { m -> val p = d4Points(m.r,m.c)[sym]; Move(p.r,p.c,m.player) }
                assertEquals(key,openingScene(rotated,1,emptyList()))
                assertNull(openingScene(rotated,2,emptyList()))
            }
        }
        fun record(m:List<Move>) = GameRecord("id",1,"ai",1,2,m)
        assertEquals("H04",openingScene(flower,1,listOf(record(moon),record(flower))))
        assertEquals("H03B",openingScene(moon,1,List(4){record(moon)}))
        assertNull(openingKind(flower.take(2)+Move(7,8,1)))
    }

    @Test fun dialoguePriorityAndRequests() {
        for (next in 0..4) {
            assertFalse(maySpeak(next, null, true))
            assertTrue(maySpeak(next, null, false))
            for (active in 0..4) {
                assertEquals(next in 0..2 && next < active, maySpeak(next, active, false))
            }
        }
        for (result in listOf("I06", "D05", "D06", "E08", "J08B", "H06A")) {
            assertEquals(1, scenePriority(result))
            for (aside in listOf("F01", "F02A", "F06", "G20", "J04")) {
                assertFalse(maySpeak(scenePriority(aside), scenePriority(result), false))
            }
        }
    }

    @Test fun delayedAsideCannotDisplaceImportantFollowUp() {
        assertTrue(shouldDeferScene(null, "G15A"))
        assertTrue(shouldDeferScene("G15A", "G20"))
        assertFalse(shouldDeferScene("G20", "G15A"))
        assertFalse(shouldDeferScene("E10", "E04"))
        assertFalse(shouldDeferScene("E10", "E09B"))
    }
}
