import test from "node:test";
import assert from "node:assert/strict";

import {
  BOARD_SIZE,
  MEMORY_SCHEMA_VERSION,
  alphaForGameCount,
  bookExploreProbability,
  canBookExploreCompare,
  canRequestProactiveResign,
  canonicalOpeningKey,
  clampPToS,
  clearPersistedMemory,
  createMemoryState,
  createOpeningEntry,
  createSustainedTracking,
  ageEntry,
  decayOpeningEntries,
  d4TransformPoints,
  effectiveStrength,
  evaluateHumanTurnEvent,
  evaluateSustainedLossRound,
  immediateFivePoints,
  loadMemoryState,
  lossAttribution,
  memoryInfluencesPly,
  normalizeMemoryState,
  openingEntryBias,
  openingGameWeight,
  openingStepCoefficient,
  openingWindowWeight,
  pruneEntries,
  rerankCandidatesByMemory,
  resignRequiredRounds,
  rollbackTrackerEvents,
  saveMemoryState,
  settleMemoryGame,
  settleSkillGame,
  shouldAttemptBookExplore,
  shouldProtectMemoryChoice,
  transformPoint,
  truncateOpeningSnapshots,
  updateOpeningEntry,
} from "../src/memory.js";

const point = (r, c) => ({ r, c });

test("D4 八对称最小键同时变换棋盘与落点并保留颜色", () => {
  const seen = new Set(d4TransformPoints(point(2, 5), BOARD_SIZE).map((p) => `${p.r},${p.c}`));
  assert.equal(seen.size, 8);

  const prefix = [
    { r: 7, c: 7, player: 1 },
    { r: 6, c: 8, player: 2 },
    { r: 8, c: 6, player: 1 },
  ];
  const move = { r: 5, c: 9, player: 2 };
  const baseKey = canonicalOpeningKey(prefix, move, BOARD_SIZE);
  for (let sym = 0; sym < 8; sym += 1) {
    const transformedPrefix = prefix.map((m) => ({ ...transformPoint(m, sym, BOARD_SIZE), player: m.player }));
    const transformedMove = { ...transformPoint(move, sym, BOARD_SIZE), player: move.player };
    assert.equal(canonicalOpeningKey(transformedPrefix, transformedMove, BOARD_SIZE), baseKey);
  }
  const colorChanged = canonicalOpeningKey(prefix, { ...move, player: 1 }, BOARD_SIZE);
  assert.notEqual(colorChanged, baseKey);
  const boardChanged = canonicalOpeningKey([...prefix, { r: 9, c: 9, player: 2 }], move, BOARD_SIZE);
  assert.notEqual(boardChanged, baseKey);
});

test("开局归因 12/56 = 0.37 与窗口/步系数/局权重", () => {
  assert.equal(openingWindowWeight(12), 1);
  assert.equal(openingWindowWeight(18), 0.85);
  assert.equal(openingWindowWeight(23), 0.7);
  assert.equal(openingWindowWeight(28), 0.55);
  assert.equal(openingWindowWeight(35), 0.35);
  assert.equal(openingWindowWeight(45), 0.2);
  assert.equal(openingWindowWeight(56), 0.1);
  assert.equal(openingWindowWeight(undefined), 0.1);
  assert.ok(Math.abs(lossAttribution(12, 56) - 0.37) < 1e-12);
  assert.equal(openingStepCoefficient(1), 0);
  assert.equal(openingStepCoefficient(2), 0.35);
  assert.equal(openingStepCoefficient(10), 1);
  assert.equal(openingStepCoefficient(11), 0);
  assert.equal(openingGameWeight({}), 1);
  assert.equal(openingGameWeight({ hadUndo: true }), 0.5);
  assert.equal(openingGameWeight({ endedByResign: true }), 0.5);
  assert.equal(openingGameWeight({ hadUndo: true, endedByResign: true }), 0.25);
});

test("开局条目原始/加权 WLD、至少两条历史与 B 降权", () => {
  const one = updateOpeningEntry(createOpeningEntry(), {
    result: "loss",
    gameWeight: 0.5,
    attribution: 0.37,
    step: 4,
    gameId: 3,
    source: "human",
  });
  assert.equal(one.rawCount, 1);
  assert.equal(one.rawLosses, 1);
  assert.ok(Math.abs(one.weightedL - 0.5 * 0.37 * 0.55) < 1e-12);
  assert.equal(openingEntryBias(one), 0);
  assert.equal(one.lastGameId, 3);
  assert.equal(one.lastSource, "human");

  const two = updateOpeningEntry(one, { result: "win", gameWeight: 1, attribution: 0.37, step: 4, gameId: 4, source: "ai" });
  assert.equal(two.rawCount, 2);
  assert.equal(two.rawWins, 1);
  assert.equal(two.weightedW, 1);
  assert.ok(Math.abs(two.weightedL - one.weightedL * 0.5 ** (1 / 50)) < 1e-12);
  const expectedBias = Math.max(0, (two.weightedL - two.weightedW) / (two.weightedW + two.weightedL + two.weightedD + 4));
  assert.ok(Math.abs(openingEntryBias(two) - expectedBias) < 1e-12);
  assert.equal(openingEntryBias({ ...two, weightedL: 0 }), 0);
});

test("候选按原分-60B 重排、同五态/分差<=40/平局保留原与战术保护", () => {
  const bias = { "8,8": 0.4, "9,9": 0.05, "7,7": 0.2, "6,6": 0 };
  const biasForPoint = (p) => bias[`${p.r},${p.c}`] || 0;
  const candidates = [
    { ...point(8, 8), score: 100, state: 0 },
    { ...point(9, 9), score: 90, state: 0 },
    { ...point(7, 7), score: 110, state: 1 },
    { ...point(6, 6), score: 55, state: 0 },
  ];
  const result = rerankCandidatesByMemory({
    candidates,
    originalPoint: point(8, 8),
    biasForPoint,
    allCandidatesChecked: true,
  });
  assert.equal(result.changed, true);
  assert.deepEqual(result.move, point(9, 9)); // 100-24=76 < 90-3=87

  const tie = rerankCandidatesByMemory({
    candidates: [
      { ...point(8, 8), score: 100, state: 0 },
      { ...point(9, 9), score: 100, state: 0 },
    ],
    originalPoint: point(8, 8),
    biasForPoint: () => 0,
    allCandidatesChecked: true,
  });
  assert.equal(tie.changed, false);
  assert.deepEqual(tie.move, point(8, 8));

  const tooFar = rerankCandidatesByMemory({
    candidates: [
      { ...point(8, 8), score: 100, state: 0 },
      { ...point(9, 9), score: 59, state: 0 },
    ],
    originalPoint: point(8, 8),
    biasForPoint,
    allCandidatesChecked: true,
  });
  assert.equal(tooFar.changed, false);

  const diffState = rerankCandidatesByMemory({
    candidates: [
      { ...point(8, 8), score: 100, state: 0 },
      { ...point(9, 9), score: 95, state: 2 },
    ],
    originalPoint: point(8, 8),
    biasForPoint,
    allCandidatesChecked: true,
  });
  assert.equal(diffState.changed, false);

  const protectedRerank = rerankCandidatesByMemory({
    candidates,
    originalPoint: point(8, 8),
    biasForPoint,
    allCandidatesChecked: false,
  });
  assert.equal(protectedRerank.changed, false);

  // 己方成五战术点保护
  const threatPrev = [
    { r: 7, c: 3, player: 1 },
    { r: 7, c: 4, player: 1 },
    { r: 7, c: 5, player: 1 },
    { r: 7, c: 6, player: 1 },
  ];
  assert.equal(shouldProtectMemoryChoice({
    move: point(7, 2),
    hasValidScore: true,
    noAlternative: false,
    allCandidatesChecked: true,
    ranked: [{ move: point(7, 2), score: 500, state: 0 }],
    previousMoves: threatPrev,
    moverPlayer: 1,
  }), true);
  assert.equal(shouldProtectMemoryChoice({
    move: point(8, 8),
    hasValidScore: true,
    noAlternative: false,
    allCandidatesChecked: true,
    ranked: [{ move: point(8, 8), score: 100, state: 0 }],
    previousMoves: [],
    moverPlayer: 1,
  }), false);
  assert.equal(shouldProtectMemoryChoice({
    move: point(8, 8),
    hasValidScore: false,
    noAlternative: false,
    allCandidatesChecked: true,
    ranked: [{ move: point(8, 8), score: 100, state: 0 }],
    previousMoves: [],
    moverPlayer: 1,
  }), true);
  assert.equal(shouldProtectMemoryChoice({
    move: point(8, 8),
    hasValidScore: true,
    noAlternative: true,
    allCandidatesChecked: true,
    ranked: [{ move: point(8, 8), score: 100, state: 0 }],
    previousMoves: [],
    moverPlayer: 1,
  }), true);
});

test("记忆只影响第2..10手，第11手起绝不影响落子；开局书探索概率与比较", () => {
  assert.equal(memoryInfluencesPly(1), false);
  assert.equal(memoryInfluencesPly(2), true);
  assert.equal(memoryInfluencesPly(10), true);
  assert.equal(memoryInfluencesPly(11), false);
  assert.equal(shouldAttemptBookExplore({ ply: 2, openingSource: "book", rankedCount: 1, bias: 0.4 }), true);
  assert.equal(shouldAttemptBookExplore({ ply: 5, openingSource: "book", rankedCount: 1, bias: 0.4 }), true);
  assert.equal(shouldAttemptBookExplore({ ply: 6, openingSource: "book", rankedCount: 1, bias: 0.4 }), false);
  assert.equal(shouldAttemptBookExplore({ ply: 3, openingSource: "deep", rankedCount: 1, bias: 0.4 }), false);
  assert.equal(shouldAttemptBookExplore({ ply: 3, openingSource: "book", rankedCount: 2, bias: 0.4 }), false);
  assert.equal(shouldAttemptBookExplore({ ply: 3, openingSource: "book", rankedCount: 1, bias: 0 }), false);
  assert.equal(bookExploreProbability(0.4), 0.4);
  assert.equal(bookExploreProbability(2), 0.85);
  assert.equal(canBookExploreCompare({
    originalState: 0,
    alternativeState: 0,
    originalScore: 100,
    alternativeScore: 90,
    originalBias: 0.4,
    alternativeBias: 0.05,
  }), true);
  assert.equal(canBookExploreCompare({
    originalState: 0,
    alternativeState: 2,
    originalScore: 100,
    alternativeScore: 95,
    originalBias: 0.4,
    alternativeBias: 0,
  }), false);
  assert.equal(canBookExploreCompare({
    originalState: 0,
    alternativeState: 0,
    originalScore: 100,
    alternativeScore: 59,
    originalBias: 0.4,
    alternativeBias: 0,
  }), false);
});

test("实力 S/P/N 结算、有效实力与持续必败/人类主要事件", () => {
  assert.equal(alphaForGameCount(0), 0.3);
  assert.equal(alphaForGameCount(3), 0.3);
  assert.equal(alphaForGameCount(4), 0.2);
  assert.equal(alphaForGameCount(10), 0.2);
  assert.equal(alphaForGameCount(11), 0.12);
  assert.equal(alphaForGameCount(30), 0.12);
  assert.equal(alphaForGameCount(31), 0.08);

  const initial = { S: 50, P: 50, N: 0, missed: 0 };
  const after = settleSkillGame(initial, { pDelta: 0, outcome: "human_win", missedDelta: 1 });
  assert.equal(after.N, 1);
  assert.equal(after.missed, 1);
  assert.ok(Math.abs(after.P - 54) < 1e-12);
  assert.ok(Math.abs(after.S - 51.2) < 1e-12);
  assert.ok(clampPToS(100, 50) === 75);

  const effective = effectiveStrength({ S: 60, P: 65, N: 10 });
  assert.ok(Math.abs(effective - (0.6 * 60 + 0.4 * 65) * (0.5 + 0.5 * 10 / 20)) < 1e-12);

  let tracking = createSustainedTracking();
  const evidence = { allCandidatesChecked: true, rankedStates: [-1, -1], rankedCount: 2, openingSource: "deep" };
  let r1 = evaluateSustainedLossRound(tracking, evidence, { ply: 4, aiState: -1 });
  assert.equal(r1.delta, 0);
  assert.equal(r1.tracking.consecutiveLosing, 1);
  let r2 = evaluateSustainedLossRound(r1.tracking, evidence, { ply: 6, aiState: -1 });
  assert.equal(r2.delta, 4);
  assert.equal(r2.tracking.inSustained, true);
  assert.equal(r2.tracking.firstStartPly, 4);
  assert.equal(r2.tracking.finalStartPly, 4);
  let maintained = r2.tracking;
  let sumMaintain = 0;
  for (let i = 0; i < 5; i += 1) {
    const r = evaluateSustainedLossRound(maintained, evidence, { ply: 8 + i, aiState: -1 });
    sumMaintain += r.delta;
    maintained = r.tracking;
  }
  assert.equal(sumMaintain, 4);
  const resolved = evaluateSustainedLossRound(maintained, { allCandidatesChecked: true, rankedStates: [0, 0], rankedCount: 2, openingSource: "deep" }, { ply: 14, aiState: 0 });
  assert.equal(resolved.delta, -6);
  assert.equal(resolved.missedDelta, 1);
  assert.equal(resolved.tracking.inSustained, false);
  assert.equal(resolved.tracking.finalStartPly, null);
  assert.equal(resolved.tracking.firstStartPly, 4);
  const held = evaluateSustainedLossRound(r2.tracking, evidence, { ply: 10, aiState: -1 });
  const flipped = evaluateSustainedLossRound(held.tracking, { allCandidatesChecked: true, rankedStates: [1], rankedCount: 1, openingSource: "deep" }, { ply: 12, aiState: 1, directFlipToAiHardWin: true });
  assert.equal(flipped.delta, -10);
  assert.equal(flipped.missedDelta, 1);
  const heldHardWin = evaluateSustainedLossRound(held.tracking, { allCandidatesChecked: true, rankedStates: [1], rankedCount: 1, openingSource: "deep" }, { ply: 12, aiState: 1, directFlipToAiHardWin: false });
  assert.equal(heldHardWin.delta, -10);
  const escape = evaluateSustainedLossRound(heldHardWin.tracking, { allCandidatesChecked: true,
    rankedStates: [0], rankedCount: 1 }, {ply: 14, aiState: 0});
  assert.equal(escape.delta, 3);

  // 辅助建议回合排除实力评价
  assert.equal(evaluateSustainedLossRound(tracking, evidence, { ply: 4, assistExcluded: true }).delta, 0);

  const blackFour = [
    { r: 7, c: 0, player: 1 },
    { r: 7, c: 1, player: 1 },
    { r: 7, c: 2, player: 1 },
    { r: 7, c: 3, player: 1 },
  ];
  const whiteFour = [
    { r: 8, c: 0, player: 2 },
    { r: 8, c: 1, player: 2 },
    { r: 8, c: 2, player: 2 },
    { r: 8, c: 3, player: 2 },
  ];
  assert.equal(immediateFivePoints(blackFour, 1).length, 1);
  assert.equal(evaluateHumanTurnEvent({
    previousMoves: blackFour,
    playedPoint: point(9, 9),
    humanPlayer: 1,
    humanWon: false,
  }).delta, -12);
  assert.equal(evaluateHumanTurnEvent({
    previousMoves: whiteFour,
    playedPoint: point(9, 9),
    humanPlayer: 1,
    humanWon: false,
  }).delta, -10);
  assert.equal(evaluateHumanTurnEvent({
    previousMoves: whiteFour,
    playedPoint: point(8, 4),
    humanPlayer: 1,
    humanWon: false,
  }).delta, 0.2);
  assert.equal(evaluateHumanTurnEvent({
    previousMoves: whiteFour,
    playedPoint: point(9, 9),
    humanPlayer: 1,
    humanWon: false,
    assistExcluded: true,
  }).delta, 0);
});

test("认输门槛按实力 6/5/4/3/2 + min(3,错失)、关闭至少4轮与双立即胜点提前", () => {
  assert.equal(resignRequiredRounds(10, 0, true), 6);
  assert.equal(resignRequiredRounds(30, 0, true), 5);
  assert.equal(resignRequiredRounds(50, 0, true), 4);
  assert.equal(resignRequiredRounds(70, 0, true), 3);
  assert.equal(resignRequiredRounds(90, 0, true), 2);
  assert.equal(resignRequiredRounds(90, 10, true), 5);
  assert.equal(resignRequiredRounds(50, 0, false), 4);

  const base = {
    enabled: true,
    effective: 50,
    missed: 0,
    consecutiveLosing: 3,
    ply: 10,
    minPly: 10,
    allCandidatesChecked: true,
    allCandidatesLosing: true,
  };
  assert.equal(canRequestProactiveResign(base), false);
  assert.equal(canRequestProactiveResign({ ...base, consecutiveLosing: 4 }), true);
  assert.equal(canRequestProactiveResign({ ...base, consecutiveLosing: 4, alreadyRolled: true }), false);
  assert.equal(canRequestProactiveResign({ ...base, consecutiveLosing: 4, ply: 9 }), false);
  assert.equal(canRequestProactiveResign({ ...base, consecutiveLosing: 4, allCandidatesChecked: false }), false);
  assert.equal(canRequestProactiveResign({ ...base, consecutiveLosing: 0, doubleImmediateWin: true }), true);
  assert.equal(canRequestProactiveResign({ ...base, consecutiveLosing: 0, doubleImmediateWin: true, aiHasImmediateWin: true }), false);
  assert.equal(canRequestProactiveResign({ ...base, enabled: false, consecutiveLosing: 4 }), true);
  assert.equal(canRequestProactiveResign({ ...base, enabled: false, consecutiveLosing: 3 }), false);
});

test("悔棋回滚丢弃分支并恢复持续必败跟踪", () => {
  const snapshots = [
    { ply: 2, key: "a", source: "human", forced: false },
    { ply: 3, key: "b", source: "ai", forced: false },
    { ply: 4, key: "c", source: "human", forced: false },
  ];
  const truncated = truncateOpeningSnapshots(snapshots, 2);
  assert.deepEqual(truncated.map((s) => s.key), ["a"]);

  const emptyTracking = createSustainedTracking();
  const event1 = { kind: "ai", basePly: 2, delta: 0, missedDelta: 0, trackingAfter: { ...emptyTracking, consecutiveLosing: 1, streakStartPly: 2 } };
  const eventHuman = { kind: "human", basePly: 3, delta: -10, missedDelta: 0, trackingAfter: { ...event1.trackingAfter } };
  const eventAi2 = { kind: "ai", basePly: 3, delta: 4, missedDelta: 0, trackingAfter: { ...event1.trackingAfter, consecutiveLosing: 2, inSustained: true, firstStartPly: 2, finalStartPly: 3 } };
  const rollback = rollbackTrackerEvents([event1, eventHuman, eventAi2], emptyTracking, 3);
  assert.equal(rollback.events.length, 2);
  assert.equal(rollback.pDelta, -10);
  assert.equal(rollback.tracking.consecutiveLosing, 1);
  const rollbackAll = rollbackTrackerEvents([event1, eventHuman, eventAi2], emptyTracking, 1);
  assert.equal(rollbackAll.events.length, 0);
  assert.equal(rollbackAll.pDelta, 0);
  assert.equal(rollbackAll.tracking.consecutiveLosing, 0);
});

test("终局结算一次写入口、50有效局半衰、容量淘汰弱旧与异常回退", async () => {
  const memory = createMemoryState();
  const key2 = canonicalOpeningKey([{ r: 7, c: 7, player: 1 }], { r: 7, c: 8, player: 2 });
  const key3 = canonicalOpeningKey([{ r: 7, c: 7, player: 1 }, { r: 7, c: 8, player: 2 }], { r: 8, c: 8, player: 1 });
  const game = {
    mode: "ai",
    outcome: "human_win",
    pDelta: 4,
    missedDelta: 1,
    firstPly: 12,
    lastPly: 56,
    hadUndo: true,
    endedByResign: true,
    adoptedAssist: false,
    moves: [
      { r: 7, c: 7, player: 1 },
      { r: 7, c: 8, player: 2 },
      { r: 8, c: 8, player: 1 },
      { r: 8, c: 9, player: 2 },
      { r: 9, c: 9, player: 1 },
      { r: 9, c: 10, player: 2 },
      { r: 10, c: 10, player: 1 },
      { r: 10, c: 11, player: 2 },
    ],
    snapshots: [
      { ply: 2, key: key2, source: "ai", forced: false },
      { ply: 3, key: key3, source: "human", forced: false },
      { ply: 2, key: "forced-key", source: "human", forced: true },
    ],
  };
  const settled = settleMemoryGame(memory, game);
  assert.equal(settled.skill.N, 1);
  assert.equal(settled.skill.missed, 1);
  assert.ok(Math.abs(settled.entries[key2].weightedL - 0.25 * 0.37 * 0.35) < 1e-12);
  assert.ok(Math.abs(settled.entries[key3].weightedL - 0.25 * 0.37 * 0.45) < 1e-12);
  assert.equal(settled.entries["forced-key"], undefined);
  assert.equal(settled.entries[key2].rawLosses, 1);
  assert.equal(settled.entries[key2].lastGameId, 1);
  assert.equal(settled.nextGameId, 2);

  // 采用建议局不开局结算
  const assisted = settleMemoryGame(memory, { ...game, adoptedAssist: true });
  assert.deepEqual(assisted.entries, {});
  assert.equal(assisted.skill.N, 1);

  // 过早认输不足8手不学习
  const earlyResign = settleMemoryGame(memory, { ...game, endedByResign: true, moves: game.moves.slice(0, 5) });
  assert.equal(earlyResign.skill.N, 0);
  assert.deepEqual(earlyResign.entries, {});

  // 每条记录按实际经过局数衰减，原始计数保留
  const oldEntry = updateOpeningEntry(createOpeningEntry(), { result: "win", gameWeight: 1, gameId: 1, source: "human" });
  oldEntry.rawCount = 2;
  const beforeDecay = {
    ...createMemoryState(),
    entries: { old: oldEntry },
    skill: { S: 50, P: 50, N: 49, missed: 0 },
  };
  const decayed = settleMemoryGame(beforeDecay, { mode: "ai", outcome: "draw", adoptedAssist: true });
  assert.equal(decayed.skill.N, 50);
  assert.equal(decayed.entries.old.weightedW, 1);
  assert.equal(ageEntry(decayed.entries.old, 51).weightedW, 0.5);
  assert.equal(decayed.entries.old.rawCount, 2);

  // 衰减工具
  const half = decayOpeningEntries({ k: oldEntry }, 2);
  assert.equal(half.k.weightedW, 0.25);
  assert.equal(half.k.rawCount, 2);

  // 容量淘汰弱旧
  const entries = {
    weakOld: { ...createOpeningEntry(), rawCount: 1, lastGameId: 1 },
    strong: { ...createOpeningEntry(), rawCount: 9, lastGameId: 2, weightedW: 4 },
    weakNewer: { ...createOpeningEntry(), rawCount: 1, lastGameId: 5 },
  };
  const pruned = pruneEntries(entries, 2);
  assert.deepEqual(Object.keys(pruned).sort(), ["strong", "weakNewer"]);

  // 版本/损坏回退
  assert.equal(normalizeMemoryState(null).schemaVersion, MEMORY_SCHEMA_VERSION);
  assert.equal(normalizeMemoryState({ schemaVersion: 99 }).skill.S, 50);
  const sanitized = normalizeMemoryState({
    schemaVersion: 1,
    entries: { bad: { rawLosses: -5, weightedL: "oops" }, skip: null },
    skill: { S: 150, P: -20, N: -3, missed: -1 },
  });
  assert.equal(sanitized.skill.S, 100);
  assert.equal(sanitized.skill.P, 75);
  assert.equal(sanitized.skill.N, 0);
  assert.equal(sanitized.entries.bad.rawLosses, 0);
  assert.equal(sanitized.entries.bad.weightedL, 0);
  assert.equal(sanitized.entries.skip, undefined);

  // Node 无 IndexedDB 时异常安全回退，不抛出
  const fallback = createMemoryState();
  fallback.skill.N = 7;
  await saveMemoryState(fallback);
  const loaded = await loadMemoryState();
  assert.equal(loaded.schemaVersion, MEMORY_SCHEMA_VERSION);
  await clearPersistedMemory();
});
