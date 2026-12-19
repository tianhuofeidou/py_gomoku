package com.example.gomoku

import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.async
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.runBlocking
import org.junit.Assert.*
import org.junit.Test

class InteractionTimingTest {
    @Test fun thinkingDisablesBothEdgesUntilReleased() {
        for (x in listOf(10f, 90f)) {
            assertEquals(0, petDropDock(x, 100f, 15f, true))
            assertEquals(if (x < 50f) -1 else 1, petDropDock(x, 100f, 15f, false))
        }
        assertEquals(0, petDropDock(50f, 100f, 15f, false))
    }

    @Test fun repeatedInteractionsAvoidTheLastReplyEvenAfterExhaustion() {
        val history = DialogueHistory()
        val replies = List(12) { history.pick(listOf("a", "b")) }
        assertTrue(replies.zipWithNext().all { (a, b) -> a != b })
        assertEquals("a", history.pick(listOf("a")))
    }

    @Test fun smallMovementsDoNotRestartLongPress() {
        val hold = PetHold(5000, 500)
        val moves = listOf(5000L, 5090L, 5250L, 5499L, 5500L, 5550L)
        assertEquals(listOf(500L, 410L, 250L, 1L, 0L, 0L), moves.map(hold::remaining))
    }

    @Test fun cancellationReleasesOnlyTheMatchingReplay() {
        val record = GameRecord("same", 1, "ai", 1, 1, listOf(Move(7, 7, 1)))
        val old = ReplayState(record, 1, busy = true)
        val page = MutableStateFlow<ReplayState?>(old)
        page.value = null
        page.releaseAnalysis(old)
        assertNull(page.value)
        val reopened = old.copy()
        page.value = reopened
        page.releaseAnalysis(old)
        assertSame(reopened, page.value)
        page.releaseAnalysis(reopened)
        assertFalse(page.value!!.busy)
    }

    @Test fun cancelledBoardCallFinishesBeforeLatestReset() = runBlocking {
        val session = BoardSessionCalls()
        val entered = CountDownLatch(1)
        val release = CountDownLatch(1)
        val events = java.util.Collections.synchronizedList(mutableListOf<String>())
        val first = async(start = CoroutineStart.UNDISPATCHED) {
            session.run {
                entered.countDown()
                check(release.await(5, TimeUnit.SECONDS))
                events.add("old")
            }
        }
        try {
            assertTrue(entered.await(5, TimeUnit.SECONDS))
            first.cancel()
            val obsolete = async(start = CoroutineStart.UNDISPATCHED) { session.run { events.add("obsolete") } }
            obsolete.cancel()
            val latest = async(start = CoroutineStart.UNDISPATCHED) { session.run { events.add("latest") } }
            assertTrue(events.isEmpty())
            release.countDown()
            latest.await()
            assertEquals(listOf("old", "latest"), events)
        } finally {
            release.countDown()
        }
    }
}
