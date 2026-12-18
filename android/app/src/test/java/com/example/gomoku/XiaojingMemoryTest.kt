package com.example.gomoku

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class XiaojingMemoryTest {
    private fun memoryEntry(
        rawWins: Int = 0,
        rawLosses: Int = 0,
        rawDraws: Int = 0,
        weightedWins: Double = 0.0,
        weightedLosses: Double = 0.0,
        weightedDraws: Double = 0.0,
    ) = OpeningBookEntry(
        rawWins = rawWins,
        rawLosses = rawLosses,
        rawDraws = rawDraws,
        weightedWins = weightedWins,
        weightedLosses = weightedLosses,
        weightedDraws = weightedDraws,
        lastGameId = "old",
        lastSource = "normal_ai",
        lastTouched = 1L,
    )

    private fun stateWith(vararg entries: Pair<String, OpeningBookEntry>) =
        HiddenMemoryState(book = entries.toMap())

    @Test
    fun d4CanonicalKeyIsSymmetricAndKeepsColors() {
        val board = listOf(Move(7, 7, 1), Move(7, 8, 2), Move(8, 8, 1))
        val landingR = 6
        val landingC = 6
        val expected = canonicalOpeningKey(board, landingR, landingC)
        for (transform in 0 until 8) {
            val transformedBoard = board.map { move ->
                val p = d4Points(move.r, move.c)[transform]
                Move(p.r, p.c, move.player)
            }
            val landing = d4Points(landingR, landingC)[transform]
            assertEquals(expected, canonicalOpeningKey(transformedBoard, landing.r, landing.c))
        }
        val swapped = board.map { it.copy(player = 3 - it.player) }
        assertNotEquals(expected, canonicalOpeningKey(swapped, landingR, landingC))
    }

    @Test
    fun attributionAndCoefficientsMatchSpec() {
        assertEquals(0.37, lossAttribution(12, 56), 1e-9)
        assertEquals(0.1, lossAttribution(null, null), 1e-9)
        assertEquals(1.0, stepWeight(15), 0.0)
        assertEquals(0.85, stepWeight(20), 0.0)
        assertEquals(0.7, stepWeight(25), 0.0)
        assertEquals(0.55, stepWeight(30), 0.0)
        assertEquals(0.35, stepWeight(40), 0.0)
        assertEquals(0.2, stepWeight(50), 0.0)
        assertEquals(0.1, stepWeight(51), 0.0)
        assertEquals(0.0, moveCoefficient(1), 0.0)
        assertEquals(0.35, moveCoefficient(2), 0.0)
        assertEquals(0.9, moveCoefficient(8), 0.0)
        assertEquals(1.0, moveCoefficient(10), 0.0)
    }

    @Test
    fun openingSettlementHalvesForUndoAndResignAndSkipsForcedAndLateMoves() {
        val state = HiddenMemoryState()
        val snapshots = listOf(
            OpeningSnapshot("key2", 2),
            OpeningSnapshot("forced3", 3, forced = true),
            OpeningSnapshot("key11", 11),
        )
        val settled = settleOpeningBook(
            state = state,
            snapshots = snapshots,
            outcome = GameOutcome.HUMAN_WIN,
            gameId = "game-1",
            firstLosingPly = 12,
            lastLosingPly = 56,
            undoCount = 1,
            normalResigned = true,
        )
        val entry = settled.book.getValue("key2")
        assertEquals(1, entry.rawLosses)
        assertEquals(0.25 * 0.37 * 0.35, entry.weightedLosses, 1e-9)
        assertEquals("game-1", entry.lastGameId)
        assertEquals("normal_ai", entry.lastSource)
        assertFalse(settled.book.containsKey("forced3"))
        assertFalse(settled.book.containsKey("key11"))

        val winSettled = settleOpeningBook(
            state = state,
            snapshots = listOf(OpeningSnapshot("win2", 2)),
            outcome = GameOutcome.HUMAN_LOSS,
            gameId = "game-2",
            firstLosingPly = null,
            lastLosingPly = null,
            undoCount = 0,
            normalResigned = false,
        )
        val winEntry = winSettled.book.getValue("win2")
        assertEquals(1, winEntry.rawWins)
        assertEquals(1.0, winEntry.weightedWins, 1e-9)
    }

    @Test
    fun biasRequiresTwoRawGamesAndUsesWeightedWld() {
        assertEquals(0.0, memoryEntry(rawLosses = 1, weightedLosses = 5.0).bias(), 0.0)
        val entry = memoryEntry(
            rawWins = 1, rawLosses = 1,
            weightedWins = 1.0, weightedLosses = 5.0, weightedDraws = 2.0,
        )
        assertEquals((5.0 - 1.0) / (1.0 + 5.0 + 2.0 + 4.0), entry.bias(), 1e-9)
        assertEquals(0.0, memoryEntry(rawWins = 2, weightedWins = 4.0, weightedLosses = 1.0).bias(), 0.0)
    }

    @Test
    fun openingWeightsHalveEveryFiftyEffectiveGames() {
        val state = stateWith("k" to memoryEntry(rawWins = 2, weightedWins = 2.0))
            .copy(effectiveGames = 49)
        val next = state.settleEffectiveGame(GameOutcome.DRAW)
        assertEquals(50, next.effectiveGames)
        assertEquals(2.0, next.book.getValue("k").weightedWins, 1e-9)
        assertEquals(1.0, next.book.getValue("k").aged(50).weightedWins, 1e-9)
        assertEquals(2, next.book.getValue("k").rawWins)
    }

    @Test
    fun openingBookEvictsWeakestOldEntryAtCapacity() {
        val state = stateWith(
            "weak-old" to memoryEntry(rawWins = 1).copy(lastTouched = 1L),
            "strong" to memoryEntry(rawWins = 3).copy(lastTouched = 5L),
        )
        val settled = settleOpeningBook(
            state = state,
            snapshots = listOf(OpeningSnapshot("new", 2)),
            outcome = GameOutcome.HUMAN_WIN,
            gameId = "g",
            firstLosingPly = null,
            lastLosingPly = null,
            undoCount = 0,
            normalResigned = false,
            capacity = 2,
        )
        assertFalse(settled.book.containsKey("weak-old"))
        assertTrue(settled.book.containsKey("strong"))
        assertTrue(settled.book.containsKey("new"))
    }

    @Test
    fun memoryDowngradesOverweightedCandidateButTieKeepsOriginal() {
        val board = listOf(Move(3, 5, 1))
        val original = Move(4, 5, 2)
        val alternative = Move(6, 7, 2)
        val originalKey = canonicalOpeningKey(board, original.r, original.c)
        val alternativeKey = canonicalOpeningKey(board, alternative.r, alternative.c)
        val candidates = listOf(
            ScoredMove(original, 100.0, 0),
            ScoredMove(alternative, 75.0, 0),
        )
        val biased = stateWith(
            originalKey to memoryEntry(rawWins = 1, rawLosses = 1, weightedLosses = 4.0, weightedWins = 0.0),
        )
        assertEquals(0.5, biased.biasFor(originalKey), 1e-9)
        assertEquals(alternative, chooseMemoryAdjustedMove(
            board, human = 1, ai = 2, ply = 9, candidates = candidates, scoresComplete = true,
            originalMove = original, noAlternative = false, openingSource = "search",
            enabled = true, memory = biased,
        ))
        assertEquals(original, chooseMemoryAdjustedMove(
            board, human = 1, ai = 2, ply = 9, candidates = candidates, scoresComplete = true,
            originalMove = original, noAlternative = false, openingSource = "search",
            enabled = true, memory = HiddenMemoryState(),
        ))

        val tieCandidates = listOf(
            ScoredMove(original, 76.0, 0),
            ScoredMove(alternative, 88.0, 0),
        )
        val tieMemory = stateWith(
            alternativeKey to memoryEntry(rawWins = 1, rawLosses = 1, weightedLosses = 1.0, weightedWins = 0.0),
        )
        assertEquals(0.2, tieMemory.biasFor(alternativeKey), 1e-9)
        assertEquals(original, chooseMemoryAdjustedMove(
            board, human = 1, ai = 2, ply = 9, candidates = tieCandidates, scoresComplete = true,
            originalMove = original, noAlternative = false, openingSource = "search",
            enabled = true, memory = tieMemory,
        ))
    }

    @Test
    fun memoryNeverAffectsEleventhMoveOrProtectedTacticalPositions() {
        val board = listOf(Move(3, 5, 1))
        val original = Move(4, 5, 2)
        val alternative = Move(6, 7, 2)
        val key = canonicalOpeningKey(board, original.r, original.c)
        val biased = stateWith(
            key to memoryEntry(rawWins = 1, rawLosses = 1, weightedLosses = 4.0, weightedWins = 0.0),
        )
        val candidates = listOf(ScoredMove(original, 100.0, 0), ScoredMove(alternative, 75.0, 0))
        assertEquals(alternative, chooseMemoryAdjustedMove(
            board, 1, 2, 9, candidates, true, original, false, "search", true, biased,
        ))
        // 第 11 手（已下 10 子）起绝不影响落子。
        assertEquals(original, chooseMemoryAdjustedMove(
            board, 1, 2, 10, candidates, true, original, false, "search", true, biased,
        ))
        assertEquals(original, chooseMemoryAdjustedMove(
            board, 1, 2, 9, candidates, true, original, noAlternative = true,
            openingSource = "search", enabled = true, memory = biased,
        ))
        assertEquals(original, chooseMemoryAdjustedMove(
            board, 1, 2, 9, candidates, scoresComplete = false, originalMove = original,
            noAlternative = false, openingSource = "search", enabled = true, memory = biased,
        ))
        assertEquals(original, chooseMemoryAdjustedMove(
            board, 1, 2, 9, candidates, true, original, false, "book", true, biased,
        ))
        val far = listOf(ScoredMove(original, 100.0, 0), ScoredMove(alternative, 59.0, 0))
        assertEquals(original, chooseMemoryAdjustedMove(
            board, 1, 2, 9, far, true, original, false, "search", true, biased,
        ))

        // 人物四连：存在立即成五/堵五战术，必须保留原手。
        val fourBoard = listOf(
            Move(7, 4, 2), Move(7, 5, 2), Move(7, 6, 2), Move(7, 7, 2),
            Move(0, 0, 1), Move(0, 1, 1), Move(0, 2, 1), Move(0, 3, 1),
        )
        val winMove = Move(7, 3, 2)
        val otherMove = Move(3, 3, 2)
        val fourCandidates = listOf(ScoredMove(winMove, 100.0, 1), ScoredMove(otherMove, 75.0, 1))
        assertEquals(winMove, chooseMemoryAdjustedMove(
            fourBoard, 1, 2, 9, fourCandidates, true, winMove, false, "search", true, HiddenMemoryState(),
        ))

        val hardWinBoard = listOf(Move(0, 0, 1))
        val hardCandidates = listOf(ScoredMove(original, 100.0, 1), ScoredMove(alternative, 75.0, 1))
        assertEquals(original, chooseMemoryAdjustedMove(
            hardWinBoard, 1, 2, 9, hardCandidates, true, original, false, "search", true, biased,
        ))
    }

    @Test
    fun bookPerturbationOnlyAppliesToMovesTwoThroughFiveWithCaps() {
        val board = listOf(Move(3, 5, 1))
        val original = Move(4, 5, 2)
        val key = canonicalOpeningKey(board, original.r, original.c)
        val memory = stateWith(
            key to memoryEntry(rawWins = 1, rawLosses = 1, weightedLosses = 4.0, weightedWins = 0.0),
        )
        assertEquals(0.5, openingPerturbProbability(memory, board, original), 1e-9)
        assertTrue(shouldTryBookPerturbation(memory, board, original, true, 1, "book", true, 0, false, 0.49))
        assertFalse(shouldTryBookPerturbation(memory, board, original, true, 1, "book", true, 0, false, 0.5))
        for (ply in 1..4) {
            assertTrue(shouldTryBookPerturbation(memory, board, original, true, ply, "book", true, 0, false, 0.1))
        }
        assertFalse(shouldTryBookPerturbation(memory, board, original, true, 0, "book", true, 0, false, 0.1))
        assertFalse(shouldTryBookPerturbation(memory, board, original, true, 5, "book", true, 0, false, 0.1))
        assertFalse(shouldTryBookPerturbation(memory, board, original, true, 1, "search", true, 0, false, 0.1))
        assertFalse(shouldTryBookPerturbation(memory, board, original, true, 1, "book", false, 0, false, 0.1))
        assertFalse(shouldTryBookPerturbation(memory, board, original, true, 1, "book", true, 2, false, 0.1))
        assertFalse(shouldTryBookPerturbation(memory, board, original, true, 1, "book", true, 0, true, 0.1))
        assertFalse(shouldTryBookPerturbation(memory, board, original, false, 1, "book", true, 0, false, 0.1))

        val huge = stateWith(
            key to memoryEntry(rawWins = 0, rawLosses = 2, weightedLosses = 100.0, weightedWins = 0.0),
        )
        assertEquals(0.85, openingPerturbProbability(huge, board, original), 0.0)
    }

    @Test
    fun bookAlternativeRequiresSameTierSmallGapAndBetterComposite() {
        val board = listOf(Move(3, 5, 1))
        val original = Move(4, 5, 2)
        val alternative = Move(6, 7, 2)
        val originalKey = canonicalOpeningKey(board, original.r, original.c)
        val altKey = canonicalOpeningKey(board, alternative.r, alternative.c)
        val memory = stateWith(
            originalKey to memoryEntry(rawWins = 1, rawLosses = 1, weightedLosses = 4.0, weightedWins = 0.0),
            altKey to memoryEntry(rawWins = 2),
        )
        val originalScored = ScoredMove(original, 100.0, 0)
        val altScored = ScoredMove(alternative, 75.0, 0)
        assertEquals(alternative, chooseBookAlternativeMove(board, 1, 2, originalScored, altScored, true, memory))
        assertEquals(original, chooseBookAlternativeMove(
            board, 1, 2, originalScored, altScored.copy(score = 55.0), true, memory,
        ))
        assertEquals(original, chooseBookAlternativeMove(
            board, 1, 2, originalScored, altScored.copy(state = 1), true, memory,
        ))
        val tacticalBoard = listOf(
            Move(7, 4, 1), Move(7, 5, 1), Move(7, 6, 1), Move(7, 7, 1),
        )
        assertEquals(original, chooseBookAlternativeMove(tacticalBoard, 1, 2, originalScored, altScored, true, memory))
    }

    @Test
    fun strengthBucketsConfidenceAndClampWork() {
        fun strengthState(value: Double) = HiddenMemoryState(
            strengthS = value, performanceP = value, effectiveGames = 100_000,
        )
        assertEquals(6, strengthState(10.0).requiredConsecutiveLossRounds())
        assertEquals(5, strengthState(30.0).requiredConsecutiveLossRounds())
        assertEquals(4, strengthState(50.0).requiredConsecutiveLossRounds())
        assertEquals(3, strengthState(70.0).requiredConsecutiveLossRounds())
        assertEquals(2, strengthState(90.0).requiredConsecutiveLossRounds())

        val fresh = HiddenMemoryState()
        assertEquals(25.0, fresh.effectiveStrength, 1e-9)
        assertEquals(0.5, HiddenMemoryState(effectiveGames = 10).confidence, 1e-9)
        assertEquals(75.0, fresh.withPerformanceDelta(30.0).performanceP, 1e-9)
        assertEquals(25.0, fresh.withPerformanceDelta(-100.0).performanceP, 1e-9)

        val win = fresh.settleEffectiveGame(GameOutcome.HUMAN_WIN)
        assertEquals(54.0, win.performanceP, 1e-9)
        assertEquals(51.2, win.strengthS, 1e-9)
        assertEquals(1, win.effectiveGames)
        val loss = fresh.settleEffectiveGame(GameOutcome.HUMAN_LOSS)
        assertEquals(47.0, loss.performanceP, 1e-9)
        assertEquals(49.1, loss.strengthS, 1e-9)
        assertEquals(50.8, fresh.copy(effectiveGames = 4).settleEffectiveGame(GameOutcome.HUMAN_WIN).strengthS, 1e-9)
        assertEquals(50.48, fresh.copy(effectiveGames = 11).settleEffectiveGame(GameOutcome.HUMAN_WIN).strengthS, 1e-9)
        assertEquals(50.32, fresh.copy(effectiveGames = 31).settleEffectiveGame(GameOutcome.HUMAN_WIN).strengthS, 1e-9)
    }

    @Test
    fun resignGateRequiresThresholdPlusMissedAndKeepsOriginalMinimums() {
        val strong = HiddenMemoryState(strengthS = 90.0, performanceP = 90.0, effectiveGames = 100_000)
        assertEquals(2, requiredResignLossRounds(strong, 0, true))
        assertEquals(4, requiredResignLossRounds(strong, 2, true))
        assertEquals(5, requiredResignLossRounds(strong, 10, true))
        assertEquals(4, requiredResignLossRounds(strong, 10, false))

        val relaxed = HiddenMemoryState(strengthS = 10.0, performanceP = 10.0, effectiveGames = 100_000)
        assertTrue(canAllowResign(
            true, true, 10, 10, 6, 0, relaxed, true, 0, 0, false,
        ))
        assertFalse(canAllowResign(
            true, true, 10, 10, 5, 0, relaxed, true, 0, 0, false,
        ))
        assertFalse(canAllowResign(
            true, true, 9, 10, 6, 0, relaxed, true, 0, 0, false,
        ))
        assertFalse(canAllowResign(
            false, true, 10, 10, 6, 0, relaxed, true, 0, 0, false,
        ))
        assertFalse(canAllowResign(
            true, true, 10, 10, 6, 0, relaxed, true, 0, 0, true,
        ))
        // 关闭记忆时仍至少连续 4 轮全败。
        assertFalse(canAllowResign(true, true, 10, 10, 3, 0, strong, false, 0, 0, false))
        assertTrue(canAllowResign(true, true, 10, 10, 4, 0, strong, false, 0, 0, false))
        // 玩家双立即胜点且 AI 无成五可提前。
        assertTrue(canAllowResign(true, true, 10, 10, 0, 0, strong, true, 2, 0, false))
        assertFalse(canAllowResign(true, true, 10, 10, 0, 0, strong, true, 2, 1, false))
    }

    @Test
    fun persistentLosingConfirmationMaintenanceReleaseAndMissedCount() {
        var memory = HiddenMemoryState()
        var tracker = GameMemoryTracker(gameId = "g", epoch = 1L)
        fun observe(ply: Int, losing: Boolean, hardWin: Boolean = false, event: HumanMemoryEvent = HumanMemoryEvent.NONE):
            AiTurnMemoryResult {
            val result = processAiTurnMemory(
                memory, tracker, AiTurnMemoryObservation(ply, losing, hardWin, event), true,
            )
            memory = result.memory
            tracker = result.tracker
            return result
        }

        val first = observe(10, true)
        assertEquals(0.0, first.deltaP, 0.0)
        assertFalse(first.persistentConfirmedNow)
        assertEquals(1, tracker.consecutiveAllLosing)
        val second = observe(12, true)
        assertTrue(second.persistentConfirmedNow)
        assertEquals(4.0, second.deltaP, 0.0)
        assertEquals(54.0, memory.performanceP, 1e-9)
        assertEquals(10, tracker.firstLosingPly)
        assertEquals(10, tracker.lastLosingPly)

        var maintainSum = 0.0
        for (ply in listOf(14, 16, 18, 20, 22)) {
            maintainSum += observe(ply, true).deltaP
        }
        assertEquals(4.0, maintainSum, 1e-9)
        assertEquals(58.0, memory.performanceP, 1e-9)
        assertEquals(10, tracker.lastLosingPly)

        val release = observe(24, false)
        assertTrue(release.persistentReleasedNow)
        assertEquals(-6.0, release.deltaP, 0.0)
        assertEquals(1, tracker.missedCount)
        assertEquals(10, tracker.firstLosingPly)
        assertNull(tracker.lastLosingPly)
        assertFalse(tracker.persistentActive)

        // 解除时人类漏直接成五优先于普通 -6，但错失次数与 L 清理照常执行。
        var memory2 = HiddenMemoryState()
        var tracker2 = GameMemoryTracker(gameId = "g2", epoch = 1L)
        tracker2 = processAiTurnMemory(memory2, tracker2, AiTurnMemoryObservation(10, true, false, HumanMemoryEvent.NONE), true).let {
            memory2 = it.memory; it.tracker
        }
        tracker2 = processAiTurnMemory(memory2, tracker2, AiTurnMemoryObservation(12, true, false, HumanMemoryEvent.NONE), true).let {
            memory2 = it.memory; it.tracker
        }
        val missedRelease = processAiTurnMemory(
            memory2, tracker2, AiTurnMemoryObservation(14, false, false, HumanMemoryEvent.MISSED_DIRECT_FIVE), true,
        )
        assertEquals(-12.0, missedRelease.deltaP, 0.0)
        assertEquals(1, missedRelease.tracker.missedCount)
        assertNull(missedRelease.tracker.lastLosingPly)
        assertEquals(10, missedRelease.tracker.firstLosingPly)

        // 直接翻至 AI 硬胜 -10。
        var memory3 = HiddenMemoryState()
        var tracker3 = GameMemoryTracker(gameId = "g3", epoch = 1L)
        tracker3 = processAiTurnMemory(memory3, tracker3, AiTurnMemoryObservation(10, true, false, HumanMemoryEvent.NONE), true).let {
            memory3 = it.memory; it.tracker
        }
        tracker3 = processAiTurnMemory(memory3, tracker3, AiTurnMemoryObservation(12, true, false, HumanMemoryEvent.NONE), true).let {
            memory3 = it.memory; it.tracker
        }
        val flip = processAiTurnMemory(memory3, tracker3, AiTurnMemoryObservation(14, false, true, HumanMemoryEvent.NONE), true)
        assertEquals(-10.0, flip.deltaP, 0.0)
        assertEquals(1, flip.tracker.missedCount)
    }

    @Test
    fun primaryEventsAreSingleAndHumanDefenseAndHardWinReleaseReward() {
        val state = HiddenMemoryState()
        val tracker = GameMemoryTracker(gameId = "g", epoch = 1L)
        val missedBlock = processAiTurnMemory(
            state, tracker, AiTurnMemoryObservation(10, false, false, HumanMemoryEvent.MISSED_BLOCK_UNIQUE_FIVE), true,
        )
        assertEquals(-10.0, missedBlock.deltaP, 0.0)
        val defense = processAiTurnMemory(
            state, tracker, AiTurnMemoryObservation(10, false, false, HumanMemoryEvent.SIMPLE_DEFENSE), true,
        )
        assertEquals(0.2, defense.deltaP, 0.0)
        val hardWinRelease = processAiTurnMemory(
            state, tracker.copy(aiHardWinActive = true),
            AiTurnMemoryObservation(10, false, false, HumanMemoryEvent.NONE), true,
        )
        assertEquals(3.0, hardWinRelease.deltaP, 0.0)
        // 辅助建议后的一个 AI 回合不参与实力评价。
        val excluded = processAiTurnMemory(
            state, tracker.copy(excludeHumanTurn = true),
            AiTurnMemoryObservation(10, false, false, HumanMemoryEvent.MISSED_DIRECT_FIVE), true,
        )
        assertEquals(0.0, excluded.deltaP, 0.0)
        assertFalse(excluded.tracker.excludeHumanTurn)
        // 关闭记忆时停止学习。
        val disabled = processAiTurnMemory(
            state, tracker, AiTurnMemoryObservation(10, true, false, HumanMemoryEvent.MISSED_DIRECT_FIVE), false,
        )
        assertEquals(0.0, disabled.deltaP, 0.0)
        assertEquals(state, disabled.memory)
        assertEquals(1, disabled.tracker.consecutiveAllLosing)
    }

    @Test
    fun humanEventsClassifyDirectFiveBlockAndSimpleDefense() {
        val fours = listOf(
            Move(7, 4, 1), Move(7, 5, 1), Move(7, 6, 1), Move(7, 7, 1),
            Move(0, 0, 2), Move(0, 1, 2), Move(0, 2, 2), Move(0, 3, 2),
        )
        val missedFive = fours + Move(14, 14, 1)
        assertEquals(HumanMemoryEvent.MISSED_DIRECT_FIVE, classifyHumanMemoryEvent(missedFive, human = 1, ai = 2))

        val whiteFours = listOf(
            Move(7, 3, 1),
            Move(7, 4, 2), Move(7, 5, 2), Move(7, 6, 2), Move(7, 7, 2),
            Move(0, 0, 1), Move(0, 1, 1), Move(0, 2, 1),
        )
        val missedBlock = whiteFours + Move(14, 14, 1)
        assertEquals(HumanMemoryEvent.MISSED_BLOCK_UNIQUE_FIVE, classifyHumanMemoryEvent(missedBlock, 1, 2))
        val blocked = whiteFours + Move(7, 8, 1)
        assertEquals(HumanMemoryEvent.SIMPLE_DEFENSE, classifyHumanMemoryEvent(blocked, 1, 2))
    }

    @Test
    fun snapshotsRollbackDiscardBranchAndRespectForcedInvalidated() {
        var tracker = GameMemoryTracker(gameId = "g", epoch = 1L)
        val move1 = Move(7, 7, 1)
        val move2a = Move(7, 8, 2)
        val move3a = Move(8, 8, 1)
        val move4a = Move(6, 6, 2)
        tracker = recordOpeningSnapshot(tracker, emptyList(), move1, 1, false, true)
        assertTrue(tracker.snapshots.isEmpty())
        tracker = recordOpeningSnapshot(tracker, listOf(move1), move2a, 2, false, true)
        tracker = recordOpeningSnapshot(tracker, listOf(move1, move2a), move3a, 3, false, true)
        tracker = recordOpeningSnapshot(tracker, listOf(move1, move2a, move3a), move4a, 4, false, true)
        assertEquals(3, tracker.snapshots.size)

        tracker = rollbackOpeningSnapshots(tracker, 2)
        assertEquals(1, tracker.snapshots.size)
        assertEquals(2, tracker.snapshots[0].moveNumber)
        val oldMove3Key = canonicalOpeningKey(listOf(move1, move2a), move3a.r, move3a.c)

        val branchMove3 = Move(6, 7, 1)
        tracker = recordOpeningSnapshot(tracker, listOf(move1, move2a), branchMove3, 3, false, true)
        assertEquals(2, tracker.snapshots.size)
        assertNotEquals(oldMove3Key, tracker.snapshots[1].key)
        val forcedTracker = recordOpeningSnapshot(tracker, listOf(move1, move2a, branchMove3), Move(6, 6, 2), 4, true, true)
        assertEquals(2, forcedTracker.snapshots.size)
        val offTracker = recordOpeningSnapshot(tracker, listOf(move1, move2a, branchMove3), Move(6, 6, 2), 4, false, false)
        assertEquals(2, offTracker.snapshots.size)
        val invalidTracker = recordOpeningSnapshot(
            tracker.copy(invalidated = true), listOf(move1, move2a, branchMove3), Move(6, 6, 2), 4, false, true,
        )
        assertEquals(2, invalidTracker.snapshots.size)
    }

    @Test
    fun versionedSerializationRoundTripsAndCorruptDataFallsBack() {
        val state = HiddenMemoryState(
            strengthS = 61.5,
            performanceP = 58.0,
            effectiveGames = 17,
            book = mapOf(
                "k1" to OpeningBookEntry(
                    rawWins = 2, rawLosses = 3, rawDraws = 1,
                    weightedWins = 1.5, weightedLosses = 2.25, weightedDraws = 0.5,
                    lastGameId = "game-9", lastSource = "normal_ai", lastTouched = 9L,
                ),
            ),
        )
        val restored = deserializeHiddenMemory(serializeHiddenMemory(state))
        assertEquals(state, restored)
        assertEquals(HiddenMemoryState(), deserializeHiddenMemory("version\t999\ns\t10\n"))
        assertEquals(HiddenMemoryState(), deserializeHiddenMemory("not-a-valid-memory-file"))
        assertEquals(HiddenMemoryState(), deserializeHiddenMemory("version\t1\ns\tNaN\n"))
    }
}
