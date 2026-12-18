package com.example.gomoku

import org.junit.Assert.assertEquals
import org.junit.Test

class StrategyMemoryTest {
    @Test fun sharedStrategyCases() {
        val cases = checkNotNull(javaClass.getResourceAsStream("/opening-memory.csv"))
        cases.bufferedReader().useLines { rows ->
            rows.filter { it.isNotBlank() && !it.startsWith("#") }.forEach { line ->
                val f = line.split(',')
                val actual = when (f.first()) {
                    "attribution" -> lossAttribution(f[1].toIntOrNull(), f[2].toIntOrNull())
                    "disadvantage" -> OpeningBookEntry(rawLosses = 10, weightedWins = f[1].toDouble(),
                        weightedLosses = f[2].toDouble(), weightedDraws = f[3].toDouble(), lastGame = 10)
                        .aged(10 + f[4].toInt()).bias()
                    "patience" -> requiredResignLossRounds(HiddenMemoryState(f[1].toDouble(),
                        f[2].toDouble(), f[3].toInt()), f[4].toInt(), true).toDouble()
                    else -> error(line)
                }
                assertEquals(line, f.last().toDouble(), actual, 1e-9)
            }
        }
    }

    @Test fun humanWinsDiscourageOnlyTheActualAiMove() {
        val board = listOf(Move(7,7,1), Move(5,6,2), Move(6,5,1), Move(9,8,2),
            Move(8,7,1), Move(4,4,2), Move(9,6,1), Move(8,9,2), Move(7,9,1))
        val first = Move(6,7,2)
        val other = Move(6,8,2)
        val key = canonicalOpeningKey(board, first.r, first.c)
        var memory = HiddenMemoryState()
        listOf(first, other).forEachIndexed { index, expected ->
            memory = settleOpeningBook(memory.settleEffectiveGame(GameOutcome.HUMAN_WIN),
                listOf(OpeningSnapshot(key, 10)), GameOutcome.HUMAN_WIN, index.toString(), 12, 12, 0, false)
            assertEquals(expected, chooseMemoryAdjustedMove(board, 1, 2, 9,
                listOf(ScoredMove(first, 125.0, 0), ScoredMove(other, 118.0, 0)),
                true, first, false, "candidate", true, memory))
        }
        assertEquals(2, memory.book.getValue(key).rawLosses)
    }
}
