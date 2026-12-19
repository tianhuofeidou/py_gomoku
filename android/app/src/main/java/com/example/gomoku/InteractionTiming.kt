package com.example.gomoku

import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext

/** One queue per board. A cancelled caller must not let a reset overtake an in-flight call. */
internal class BoardSessionCalls {
    private val lock = Mutex()

    suspend fun <T> run(operation: () -> T): T = lock.withLock {
        withContext(Dispatchers.Default) { operation() }
    }
}

// Reopening the exact same record and step produces equal data, but a different analysis.
internal fun MutableStateFlow<ReplayState?>.releaseAnalysis(running: ReplayState) {
    if (value === running) value = running.copy(busy = false)
}

internal class PetHold(downTime: Long, timeout: Long) {
    private val deadline = downTime + timeout
    fun remaining(now: Long): Long = (deadline - now).coerceAtLeast(0L)
}

internal fun petDropDock(x: Float, travel: Float, limit: Float, thinking: Boolean): Int = when {
    thinking -> 0
    x <= limit -> -1
    x >= travel - limit -> 1
    else -> 0
}
