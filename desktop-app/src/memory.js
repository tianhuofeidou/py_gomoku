// 本地隐藏对弈记忆：纯逻辑 + IndexedDB 持久化（独立 ES 模块，无外部依赖）。
// 所有会写盘的操作都异常安全回退，不向上抛出；Node 纯逻辑单测可直接导入。

export const BOARD_SIZE = 15;
export const MEMORY_SCHEMA_VERSION = 1;
export const MEMORY_DB_NAME = "qifeng-play-memory";
export const MEMORY_DB_VERSION = 1;
export const MEMORY_STORE_NAME = "kv";
export const MEMORY_STORE_KEY = "state";
export const MEMORY_LOCAL_KEY = "qifeng-play-memory-v1";
export const MEMORY_CAPACITY = 20000;
export const OPENING_PLY_LIMIT = 10;
export const BOOK_EXPLORE_MIN_PLY = 2;
export const BOOK_EXPLORE_MAX_PLY = 5;
export const BOOK_EXPLORE_MAX_PER_GAME = 2;
export const SKILL_INITIAL = 50;
export const RESIGN_MIN_ROUNDS_WHEN_DISABLED = 4;
export const EARLY_RESIGN_MIN_PLY = 8;

const D4_LAST = BOARD_SIZE - 1;
const OPENING_WINDOW_WEIGHTS = [
  [15, 1],
  [20, 0.85],
  [25, 0.7],
  [30, 0.55],
  [40, 0.35],
  [50, 0.2],
];
const OPENING_STEP_COEFFICIENTS = [0, 0.35, 0.45, 0.55, 0.65, 0.75, 0.85, 0.9, 0.95, 1];

const finite = (value, fallback = 0) => {
  const n = Number(value);
  return Number.isFinite(n) ? n : fallback;
};
const nonNegative = (value, fallback = 0) => Math.max(0, finite(value, fallback));
const clamp = (value, lo, hi) => Math.max(lo, Math.min(hi, value));
const samePoint = (a, b) => Boolean(a && b && a.r === b.r && a.c === b.c);

export function createMemoryState() {
  return {
    schemaVersion: MEMORY_SCHEMA_VERSION,
    entries: {},
    skill: { S: SKILL_INITIAL, P: SKILL_INITIAL, N: 0, missed: 0 },
    nextGameId: 1,
    lastGameId: 0,
    updatedAt: 0,
  };
}

export function createOpeningEntry() {
  return {
    rawWins: 0,
    rawLosses: 0,
    rawDraws: 0,
    rawCount: 0,
    weightedW: 0,
    weightedL: 0,
    weightedD: 0,
    lastGameId: 0,
    lastSource: "unknown",
  };
}

export function sanitizeOpeningEntry(raw) {
  const src = raw && typeof raw === "object" ? raw : {};
  const rawWins = Math.max(0, Math.floor(finite(src.rawWins ?? src.wins, 0)));
  const rawLosses = Math.max(0, Math.floor(finite(src.rawLosses ?? src.losses, 0)));
  const rawDraws = Math.max(0, Math.floor(finite(src.rawDraws ?? src.draws, 0)));
  const rawCount = Math.max(rawWins + rawLosses + rawDraws, Math.floor(finite(src.rawCount ?? src.count, 0)));
  return {
    rawWins,
    rawLosses,
    rawDraws,
    rawCount,
    weightedW: nonNegative(src.weightedW ?? src.w, 0),
    weightedL: nonNegative(src.weightedL ?? src.l, 0),
    weightedD: nonNegative(src.weightedD ?? src.d, 0),
    lastGameId: nonNegative(src.lastGameId, 0),
    lastSource: typeof src.lastSource === "string" ? src.lastSource : "unknown",
  };
}

export function normalizeMemoryState(raw) {
  if (!raw || typeof raw !== "object" || raw.schemaVersion !== MEMORY_SCHEMA_VERSION) {
    return createMemoryState();
  }
  const out = createMemoryState();
  const rawSkill = raw.skill && typeof raw.skill === "object" ? raw.skill : {};
  let S = clamp(finite(rawSkill.S, SKILL_INITIAL), 0, 100);
  let P = clamp(finite(rawSkill.P, S), 0, 100);
  P = clampPToS(P, S);
  out.skill = {
    S,
    P,
    N: nonNegative(rawSkill.N, 0),
    missed: Math.floor(nonNegative(rawSkill.missed, 0)),
  };
  if (raw.entries && typeof raw.entries === "object" && !Array.isArray(raw.entries)) {
    const entries = {};
    for (const [key, value] of Object.entries(raw.entries)) {
      if (typeof key !== "string" || !key || !value || typeof value !== "object") continue;
      entries[key] = sanitizeOpeningEntry(value);
    }
    out.entries = entries;
  }
  out.nextGameId = Math.max(1, Math.floor(finite(raw.nextGameId, 1)));
  out.lastGameId = Math.max(0, Math.floor(finite(raw.lastGameId, 0)));
  if (out.nextGameId <= out.lastGameId) out.nextGameId = out.lastGameId + 1;
  out.updatedAt = nonNegative(raw.updatedAt, 0);
  return out;
}

// ---------- D4 八对称与开局键 ----------

export function transformPoint(point, sym, size = BOARD_SIZE) {
  const r = Number(point?.r);
  const c = Number(point?.c);
  const last = size - 1;
  const s = ((Math.floor(finite(sym, 0)) % 8) + 8) % 8;
  switch (s) {
    case 0: return { r, c };
    case 1: return { r: c, c: last - r };
    case 2: return { r: last - r, c: last - c };
    case 3: return { r: last - c, c: r };
    case 4: return { r, c: last - c };
    case 5: return { r: last - r, c };
    case 6: return { r: c, c: r };
    case 7: return { r: last - c, c: last - r };
    default: return { r, c };
  }
}

export function d4TransformPoints(point, size = BOARD_SIZE) {
  const out = [];
  for (let sym = 0; sym < 8; sym += 1) out.push(transformPoint(point, sym, size));
  return out;
}

export function canonicalOpeningKey(prefixMoves, move, size = BOARD_SIZE) {
  const prefix = Array.isArray(prefixMoves) ? prefixMoves : [];
  const normalizedPrefix = prefix
    .filter((m) => m && Number.isInteger(Number(m.r)) && Number.isInteger(Number(m.c)))
    .map((m, index) => ({
      r: Number(m.r),
      c: Number(m.c),
      player: finite(m.player, (index % 2 === 0 ? 1 : 2)),
    }));
  const defaultPlayer = normalizedPrefix.length % 2 === 0 ? 1 : 2;
  const marker = {
    r: Number(move?.r),
    c: Number(move?.c),
    player: finite(move?.player, defaultPlayer),
  };
  const last = size - 1;
  let best = null;
  for (let sym = 0; sym < 8; sym += 1) {
    const pointSym = (p) => {
      switch (sym) {
        case 0: return { r: p.r, c: p.c, player: p.player };
        case 1: return { r: p.c, c: last - p.r, player: p.player };
        case 2: return { r: last - p.r, c: last - p.c, player: p.player };
        case 3: return { r: last - p.c, c: p.r, player: p.player };
        case 4: return { r: p.r, c: last - p.c, player: p.player };
        case 5: return { r: last - p.r, c: p.c, player: p.player };
        case 6: return { r: p.c, c: p.r, player: p.player };
        case 7: return { r: last - p.c, c: last - p.r, player: p.player };
        default: return { r: p.r, c: p.c, player: p.player };
      }
    };
    const tm = pointSym(marker);
    const boardCode = normalizedPrefix
      .map((p) => {
        const tp = pointSym(p);
        return `${tp.r},${tp.c},${tp.player}`;
      })
      .sort()
      .join(";");
    const code = `${tm.r},${tm.c},${tm.player}|${boardCode}`;
    if (best === null || code < best) best = code;
  }
  return best || "";
}

// ---------- 开局记忆公式 ----------

export function openingWindowWeight(ply) {
  if (!Number.isFinite(Number(ply)) || Number(ply) <= 0) return 0.1;
  const n = Number(ply);
  for (const [limit, weight] of OPENING_WINDOW_WEIGHTS) {
    if (n <= limit) return weight;
  }
  return 0.1;
}

export function openingStepCoefficient(step) {
  const n = Number(step);
  if (!Number.isFinite(n)) return 0;
  const index = Math.floor(n);
  if (index < 1 || index > 10) return 0;
  return OPENING_STEP_COEFFICIENTS[index - 1];
}

export function lossAttribution(firstPly, lastPly) {
  return 0.3 * openingWindowWeight(firstPly) + 0.7 * openingWindowWeight(lastPly);
}

export function openingGameWeight({ hadUndo = false, endedByResign = false } = {}) {
  return (hadUndo ? 0.5 : 1) * (endedByResign ? 0.5 : 1);
}

// Decay relative to this position's last appearance, not global 50-game boundaries.
export function ageEntry(entry, gameId) {
  if (!entry || !(gameId > entry.lastGameId)) return entry;
  const factor = 0.5 ** ((gameId - entry.lastGameId) / 50);
  return { ...entry, weightedW: entry.weightedW * factor, weightedL: entry.weightedL * factor,
    weightedD: entry.weightedD * factor, lastGameId: gameId };
}

export function openingEntryBias(entry, gameId) {
  entry = ageEntry(entry, gameId);
  if (!entry || typeof entry !== "object") return 0;
  const rawCount = Math.max(0, Math.floor(finite(entry.rawCount ?? entry.count, 0)));
  if (rawCount < 2) return 0;
  const W = nonNegative(entry.weightedW, 0);
  const L = nonNegative(entry.weightedL, 0);
  const D = nonNegative(entry.weightedD, 0);
  const denom = W + L + D + 4;
  if (!(denom > 0)) return 0;
  return Math.max(0, (L - W) / denom);
}

export function updateOpeningEntry(entry, { result, gameWeight = 1, attribution = 0, step = 2, gameId = 0, source = "unknown" } = {}) {
  const next = sanitizeOpeningEntry(ageEntry(entry, gameId) || createOpeningEntry());
  const weight = nonNegative(gameWeight, 1);
  next.rawCount += 1;
  if (result === "loss") {
    next.rawLosses += 1;
    next.weightedL += weight * Math.max(0, finite(attribution, 0)) * openingStepCoefficient(step);
  } else if (result === "win") {
    next.rawWins += 1;
    next.weightedW += weight;
  } else {
    next.rawDraws += 1;
    next.weightedD += weight;
  }
  next.lastGameId = Math.max(0, Math.floor(finite(gameId, 0)));
  next.lastSource = typeof source === "string" ? source : "unknown";
  return next;
}

export function decayOpeningEntries(entries, passes = 1) {
  const count = Math.max(0, Math.floor(finite(passes, 0)));
  if (!entries || typeof entries !== "object" || count <= 0) return entries || {};
  const factor = 0.5 ** count;
  const out = {};
  for (const [key, value] of Object.entries(entries)) {
    const entry = sanitizeOpeningEntry(value);
    entry.weightedW *= factor;
    entry.weightedL *= factor;
    entry.weightedD *= factor;
    out[key] = entry;
  }
  return out;
}

export function pruneEntries(entries, capacity = MEMORY_CAPACITY) {
  const src = entries && typeof entries === "object" ? entries : {};
  const keys = Object.keys(src);
  const limit = Math.max(0, Math.floor(finite(capacity, MEMORY_CAPACITY)));
  if (keys.length <= limit) return src;
  const strength = (entry) => {
    const e = sanitizeOpeningEntry(entry);
    return e.rawCount * 1e6 + (e.weightedW + e.weightedL + e.weightedD) * 1e3 + e.lastGameId;
  };
  const sorted = keys.slice().sort((a, b) => {
    const sa = strength(src[a]);
    const sb = strength(src[b]);
    if (sa !== sb) return sa - sb;
    return a < b ? -1 : a > b ? 1 : 0;
  });
  const removeCount = keys.length - limit;
  const out = { ...src };
  for (let i = 0; i < removeCount; i += 1) delete out[sorted[i]];
  return out;
}

// ---------- 实力评价 ----------

export function clampSkillS(value) {
  return clamp(finite(value, SKILL_INITIAL), 0, 100);
}

export function clampPToS(p, s) {
  const safeS = clamp(finite(s, SKILL_INITIAL), 0, 100);
  const safeP = clamp(finite(p, safeS), 0, 100);
  return clamp(safeP, Math.max(0, safeS - 25), Math.min(100, safeS + 25));
}

export function effectiveStrength(skill = {}) {
  const S = clampSkillS(skill?.S);
  const P = clampPToS(clamp(finite(skill?.P, S), 0, 100), S);
  const N = nonNegative(skill?.N, 0);
  const C = N / (N + 10);
  return (0.6 * S + 0.4 * P) * (0.5 + 0.5 * C);
}

export function alphaForGameCount(n) {
  const N = Math.max(0, finite(n, 0));
  if (N < 4) return 0.3;
  if (N <= 10) return 0.2;
  if (N <= 30) return 0.12;
  return 0.08;
}

export function settleSkillGame(skill = {}, { pDelta = 0, missedDelta = 0, outcome = "draw" } = {}) {
  let S = clampSkillS(skill?.S);
  let P = clampPToS(clamp(finite(skill?.P, S), 0, 100), S);
  const N = nonNegative(skill?.N, 0);
  const missed = Math.floor(nonNegative(skill?.missed, 0));
  const endDelta = outcome === "human_win" ? 4 : outcome === "human_loss" ? -3 : 0;
  P = clampPToS(clamp(P + finite(pDelta, 0) + endDelta, 0, 100), S);
  const alpha = alphaForGameCount(N);
  S = clampSkillS(S + alpha * (P - S));
  P = clampPToS(P, S);
  return {
    S,
    P,
    N: N + 1,
    missed: missed + Math.floor(nonNegative(missedDelta, 0)),
  };
}

export function resignRequiredRounds(effective, missed = 0, enabled = true) {
  if (!enabled) return RESIGN_MIN_ROUNDS_WHEN_DISABLED;
  const e = finite(effective, 0);
  let base;
  if (!Number.isFinite(Number(effective)) || e < 20) base = 6;
  else if (e < 40) base = 5;
  else if (e < 60) base = 4;
  else if (e < 80) base = 3;
  else base = 2;
  return base + Math.min(3, Math.floor(nonNegative(missed, 0)));
}

export function canRequestProactiveResign({
  enabled = true,
  effective = effectiveStrength({}),
  missed = 0,
  consecutiveLosing = 0,
  ply = 0,
  minPly = 10,
  allCandidatesChecked = false,
  allCandidatesLosing = false,
  doubleImmediateWin = false,
  aiHasImmediateWin = false,
  alreadyRolled = false,
} = {}) {
  if (alreadyRolled) return false;
  if (!(finite(ply, 0) >= finite(minPly, 10))) return false;
  if (!allCandidatesChecked || !allCandidatesLosing) return false;
  if (doubleImmediateWin && !aiHasImmediateWin) return true;
  const required = resignRequiredRounds(effective, missed, enabled);
  return Math.floor(nonNegative(consecutiveLosing, 0)) >= required;
}

// ---------- 持续必败与单轮人类事件 ----------

export function createSustainedTracking() {
  return {
    consecutiveLosing: 0,
    streakStartPly: null,
    inSustained: false,
    firstStartPly: null,
    finalStartPly: null,
    maintainedCount: 0,
  };
}

export function isSustainedLossEvidence({ allCandidatesChecked = false, rankedStates = [], rankedCount, openingSource = null } = {}) {
  if (allCandidatesChecked !== true) return false;
  if (openingSource === "book") return false;
  const states = Array.isArray(rankedStates) ? rankedStates : [];
  const count = rankedCount === undefined ? states.length : Math.floor(finite(rankedCount, 0));
  if (count <= 0 || states.length === 0) return false;
  if (states.length !== count) return false;
  return states.every((state) => state === -1);
}

export function evaluateSustainedLossRound(tracking, evidence, { ply = 0, aiState = 0, assistExcluded = false } = {}) {
  const t = { ...createSustainedTracking(), ...(tracking || {}) };
  const safePly = Math.max(0, Math.floor(finite(ply, 0)));
  if (assistExcluded) {
    return { tracking: t, delta: 0, missedDelta: 0, eventType: "assist_excluded" };
  }
  const escapedHardWin = t.aiHardWin && aiState !== 1;
  t.aiHardWin = aiState === 1;
  const losing = isSustainedLossEvidence(evidence || {});
  if (losing) {
    if (t.consecutiveLosing === 0) t.streakStartPly = safePly;
    t.consecutiveLosing += 1;
    if (!t.inSustained && t.consecutiveLosing >= 2) {
      t.inSustained = true;
      if (t.firstStartPly === null || t.firstStartPly === undefined) t.firstStartPly = t.streakStartPly ?? safePly;
      t.finalStartPly = t.streakStartPly ?? safePly;
      t.maintainedCount = 0;
      return { tracking: t, delta: 4, missedDelta: 0, eventType: "sustained_created" };
    }
    if (t.inSustained) {
      if (t.maintainedCount < 4) {
        t.maintainedCount += 1;
        return { tracking: t, delta: 1, missedDelta: 0, eventType: "sustained_maintained" };
      }
      return { tracking: t, delta: 0, missedDelta: 0, eventType: "sustained_held" };
    }
    return { tracking: t, delta: 0, missedDelta: 0, eventType: "losing_pending" };
  }
  if (t.inSustained) {
    const hardWin = aiState === 1;
    const delta = hardWin ? -10 : -6;
    const eventType = hardWin ? "resolved_direct_ai_hard_win" : "resolved";
    t.inSustained = false;
    t.maintainedCount = 0;
    t.finalStartPly = null;
    t.consecutiveLosing = 0;
    t.streakStartPly = null;
    return { tracking: t, delta, missedDelta: 1, eventType };
  }
  t.consecutiveLosing = 0;
  t.streakStartPly = null;
  if (escapedHardWin) return { tracking: t, delta: 3, missedDelta: 0, eventType: "escaped_ai_win" };
  return { tracking: t, delta: 0, missedDelta: 0, eventType: "not_losing" };
}

export function immediateFivePoints(moves, player, size = BOARD_SIZE) {
  const board = new Map();
  const target = Number(player);
  for (const move of Array.isArray(moves) ? moves : []) {
    const r = Number(move?.r);
    const c = Number(move?.c);
    const owner = Number(move?.player);
    if (!Number.isInteger(r) || !Number.isInteger(c) || r < 0 || r >= size || c < 0 || c >= size) continue;
    board.set(`${r},${c}`, owner);
  }
  const dirs = [[0, 1], [1, 0], [1, 1], [1, -1]];
  const out = [];
  for (let r = 0; r < size; r += 1) {
    for (let c = 0; c < size; c += 1) {
      if (board.has(`${r},${c}`)) continue;
      let winning = false;
      for (const [dr, dc] of dirs) {
        let count = 1;
        for (const sign of [1, -1]) {
          let rr = r + dr * sign;
          let cc = c + dc * sign;
          while (rr >= 0 && rr < size && cc >= 0 && cc < size && board.get(`${rr},${cc}`) === target) {
            count += 1;
            rr += dr * sign;
            cc += dc * sign;
          }
        }
        if (count >= 5) {
          winning = true;
          break;
        }
      }
      if (winning) out.push({ r, c });
    }
  }
  return out;
}

export function evaluateHumanTurnEvent({
  previousMoves,
  playedPoint,
  humanPlayer,
  humanWon = false,
  assistExcluded = false,
  size = BOARD_SIZE,
} = {}) {
  if (assistExcluded) return { event: null, delta: 0 };
  const opponent = Number(humanPlayer) === 1 ? 2 : 1;
  const ownWins = immediateFivePoints(previousMoves, humanPlayer, size);
  const oppWins = immediateFivePoints(previousMoves, opponent, size);
  const playedOwnWin = ownWins.some((p) => samePoint(p, playedPoint));
  const playedBlock = oppWins.some((p) => samePoint(p, playedPoint));
  if (ownWins.length > 0 && !playedOwnWin && !humanWon) {
    return { event: "miss_immediate_five", delta: -12 };
  }
  if (humanWon) return { event: null, delta: 0 };
  if (oppWins.length === 1) {
    if (playedBlock) return { event: "simple_defense", delta: 0.2 };
    return { event: "miss_block_unique_five", delta: -10 };
  }
  return { event: null, delta: 0 };
}

// ---------- 候选降权 / 战术保护 / 开局探索 ----------

export function candidatePoint(item) {
  if (!item) return null;
  if (Number.isInteger(item.r) && Number.isInteger(item.c)) return { r: item.r, c: item.c };
  const inner = item.move ?? item.point;
  if (Array.isArray(inner) && inner.length >= 2) return { r: Number(inner[0]), c: Number(inner[1]) };
  if (inner && Number.isInteger(inner.r) && Number.isInteger(inner.c)) return { r: inner.r, c: inner.c };
  if (Array.isArray(item) && item.length >= 2) return { r: Number(item[0]), c: Number(item[1]) };
  return null;
}

export function shouldProtectMemoryChoice({
  move,
  hasValidScore = false,
  noAlternative = false,
  allCandidatesChecked = false,
  ranked = [],
  previousMoves = [],
  moverPlayer = 1,
  requireComplete = true,
  size = BOARD_SIZE,
} = {}) {
  if (!move || !hasValidScore) return true;
  if (noAlternative) return true;
  if (requireComplete && allCandidatesChecked !== true) return true;
  if (!Array.isArray(ranked) || ranked.length === 0) return true;
  for (const item of ranked) {
    const pt = candidatePoint(item);
    if (!pt || item.score_complete === false || pt.r < 0 || pt.c < 0 ||
        pt.r >= size || pt.c >= size || previousMoves.some(p => samePoint(p, pt))) return true;
    if (typeof item.score !== "number" || !Number.isFinite(item.score)) return true;
    if (typeof item.state !== "number" || !Number.isFinite(item.state)) return true;
  }
  const top = ranked[0];
  if (top && top.state === 1) return true;
  if (ranked.some((item) => item && item.state === 1)) return true;
  const opponent = Number(moverPlayer) === 1 ? 2 : 1;
  const ownWins = immediateFivePoints(previousMoves, moverPlayer, size);
  const oppWins = immediateFivePoints(previousMoves, opponent, size);
  if (ownWins.length > 0 || oppWins.length > 0) return true;
  if (ownWins.some((p) => samePoint(p, move))) return true;
  return false;
}

export function rerankCandidatesByMemory({
  candidates = [],
  originalPoint,
  biasForPoint = () => 0,
  allCandidatesChecked = true,
  protectedChoice = false,
} = {}) {
  const unchanged = { move: originalPoint, changed: false };
  if (protectedChoice || allCandidatesChecked !== true) return unchanged;
  if (!originalPoint || !Array.isArray(candidates) || candidates.length < 2) return unchanged;
  const normalized = [];
  for (const item of candidates) {
    const pt = candidatePoint(item);
    if (!pt || item.score_complete === false || typeof item.score !== "number" || !Number.isFinite(item.score) || typeof item.state !== "number" || !Number.isFinite(item.state)) {
      return unchanged;
    }
    normalized.push({ r: pt.r, c: pt.c, score: item.score, state: item.state });
  }
  const origIndex = normalized.findIndex((c) => samePoint(c, originalPoint));
  if (origIndex < 0) return unchanged;
  const orig = normalized[origIndex];
  if (orig.state === 1) return unchanged;
  const biasOf = (pt) => {
    const value = Number(biasForPoint(pt));
    return Number.isFinite(value) && value > 0 ? value : 0;
  };
  const origComposite = orig.score - 60 * biasOf(orig);
  let best = orig;
  let bestComposite = origComposite;
  for (const cand of normalized) {
    if (cand === orig) continue;
    if (cand.state !== orig.state) continue;
    if (Math.abs(orig.score - cand.score) > 40 + 1e-9) continue;
    const composite = cand.score - 60 * biasOf(cand);
    if (composite > bestComposite + 1e-9) {
      best = cand;
      bestComposite = composite;
    }
  }
  if (best === orig) return unchanged;
  return { move: { r: best.r, c: best.c }, changed: true };
}

export function memoryInfluencesPly(ply) {
  const n = Math.floor(finite(ply, 0));
  return n >= 2 && n <= OPENING_PLY_LIMIT;
}

export function bookExploreProbability(bias) {
  const b = finite(bias, 0);
  return Math.max(0, Math.min(0.85, b));
}

export function shouldAttemptBookExplore({ ply, openingSource, rankedCount, bias } = {}) {
  const n = Math.floor(finite(ply, 0));
  if (n < BOOK_EXPLORE_MIN_PLY || n > BOOK_EXPLORE_MAX_PLY) return false;
  if (openingSource !== "book") return false;
  if (Math.floor(finite(rankedCount, 0)) > 1) return false;
  return bookExploreProbability(bias) > 0;
}

export function canBookExploreCompare({
  originalState,
  alternativeState,
  originalScore,
  alternativeScore,
  originalBias = 0,
  alternativeBias = 0,
} = {}) {
  if (originalState !== alternativeState) return false;
  if (typeof originalScore !== "number" || !Number.isFinite(originalScore)) return false;
  if (typeof alternativeScore !== "number" || !Number.isFinite(alternativeScore)) return false;
  if (Math.abs(originalScore - alternativeScore) > 40 + 1e-9) return false;
  const origComposite = originalScore - 60 * Math.max(0, finite(originalBias, 0));
  const altComposite = alternativeScore - 60 * Math.max(0, finite(alternativeBias, 0));
  return altComposite > origComposite + 1e-9;
}

// ---------- 悔棋回滚 ----------

export function truncateOpeningSnapshots(snapshots, newMovesLength) {
  const len = Math.max(0, Math.floor(finite(newMovesLength, 0)));
  return (Array.isArray(snapshots) ? snapshots : []).filter((snap) => snap && finite(snap.ply, 0) <= len);
}

export function rollbackTrackerEvents(events, initialTracking = createSustainedTracking(), newMovesLength = 0) {
  const len = Math.max(0, Math.floor(finite(newMovesLength, 0)));
  const kept = (Array.isArray(events) ? events : []).filter((event) => {
    if (!event) return false;
    const base = finite(event.basePly, 0);
    if (event.kind === "human") return base <= len;
    return base < len;
  });
  let pDelta = 0;
  let missedDelta = 0;
  for (const event of kept) {
    pDelta += finite(event.delta, 0);
    missedDelta += nonNegative(event.missedDelta, 0);
  }
  const last = kept.length ? kept[kept.length - 1] : null;
  const tracking = last && last.trackingAfter
    ? { ...createSustainedTracking(), ...last.trackingAfter }
    : { ...createSustainedTracking(), ...(initialTracking || {}) };
  return { events: kept, pDelta, missedDelta, tracking };
}

// ---------- 终局结算（纯逻辑） ----------

export function settleMemoryGame(memory, game = {}) {
  const base = memory && typeof memory === "object" && memory.schemaVersion === MEMORY_SCHEMA_VERSION
    ? memory
    : normalizeMemoryState(memory);
  if (!game || game.valid === false || game.mode !== "ai") return base;
  if (game.endedByResign && Array.isArray(game.moves) && game.moves.length < EARLY_RESIGN_MIN_PLY) return base;
  const outcome = game.outcome === "human_win" || game.outcome === "human_loss" ? game.outcome : "draw";
  const pDelta = finite(game.pDelta, 0);
  const missedDelta = Math.max(0, Math.floor(nonNegative(game.missedDelta, 0)));
  const skill = settleSkillGame({ ...base.skill, P: base.skill.S }, { pDelta, missedDelta, outcome });
  const gameId = Math.max(1, Math.floor(finite(base.nextGameId, 1)));
  const gameWeight = openingGameWeight({ hadUndo: Boolean(game.hadUndo), endedByResign: Boolean(game.endedByResign) });
  const aiOutcome = outcome === "human_win" ? "loss" : outcome === "human_loss" ? "win" : "draw";
  const attribution = lossAttribution(game.firstPly, game.lastPly);
  let entries = base.entries && typeof base.entries === "object" ? { ...base.entries } : {};
  if (!game.adoptedAssist) {
    const snapshots = Array.isArray(game.snapshots) ? game.snapshots : [];
    const moves = Array.isArray(game.moves) ? game.moves : [];
    for (const snap of snapshots) {
      if (!snap || snap.forced) continue;
      const ply = Math.floor(finite(snap.ply, 0));
      if (ply < 2 || ply > OPENING_PLY_LIMIT) continue;
      let key = typeof snap.key === "string" ? snap.key : "";
      if (!key && moves[ply - 1]) {
        key = canonicalOpeningKey(moves.slice(0, ply - 1), moves[ply - 1], BOARD_SIZE);
      }
      if (!key) continue;
      const current = entries[key] || createOpeningEntry();
      entries[key] = updateOpeningEntry(current, {
        result: aiOutcome,
        gameWeight,
        attribution,
        step: ply,
        gameId,
        source: snap.source || "unknown",
      });
    }
  }
  if (Object.keys(entries).length > MEMORY_CAPACITY) {
    entries = pruneEntries(entries, MEMORY_CAPACITY);
  }
  return {
    ...base,
    schemaVersion: MEMORY_SCHEMA_VERSION,
    entries,
    skill,
    nextGameId: gameId + 1,
    lastGameId: gameId,
  };
}

// ---------- IndexedDB 持久化与异常安全回退 ----------

let dbPromise = null;
let writeQueue = Promise.resolve();
let lastKnownState = null;

function enqueueWrite(task) {
  const run = writeQueue.then(task, task);
  writeQueue = run.catch(() => {});
  return run;
}

function openMemoryDb() {
  const idb = globalThis.indexedDB;
  if (!idb) return Promise.reject(new Error("indexeddb_unavailable"));
  if (dbPromise) return dbPromise;
  dbPromise = new Promise((resolve, reject) => {
    let request;
    try {
      request = idb.open(MEMORY_DB_NAME, MEMORY_DB_VERSION);
    } catch (err) {
      reject(err);
      return;
    }
    request.onupgradeneeded = () => {
      try {
        const db = request.result;
        if (!db.objectStoreNames.contains(MEMORY_STORE_NAME)) db.createObjectStore(MEMORY_STORE_NAME);
      } catch (_) {}
    };
    request.onsuccess = () => resolve(request.result);
    request.onerror = () => {
      dbPromise = null;
      reject(request.error || new Error("indexeddb_open_failed"));
    };
    request.onblocked = () => {
      dbPromise = null;
      reject(new Error("indexeddb_blocked"));
    };
  });
  return dbPromise;
}

function idbGet() {
  return openMemoryDb().then((db) => new Promise((resolve, reject) => {
    try {
      const tx = db.transaction(MEMORY_STORE_NAME, "readonly");
      const req = tx.objectStore(MEMORY_STORE_NAME).get(MEMORY_STORE_KEY);
      let result = null;
      req.onsuccess = () => { result = req.result ?? null; };
      req.onerror = () => reject(req.error || new Error("indexeddb_get_failed"));
      tx.onerror = () => reject(tx.error || new Error("indexeddb_tx_failed"));
      tx.onabort = () => reject(tx.error || new Error("indexeddb_tx_aborted"));
      tx.oncomplete = () => resolve(result);
    } catch (err) {
      reject(err);
    }
  }));
}

function idbPut(value) {
  return openMemoryDb().then((db) => new Promise((resolve, reject) => {
    try {
      const tx = db.transaction(MEMORY_STORE_NAME, "readwrite");
      tx.objectStore(MEMORY_STORE_NAME).put(value, MEMORY_STORE_KEY);
      tx.oncomplete = () => resolve(true);
      tx.onerror = () => reject(tx.error || new Error("indexeddb_put_failed"));
      tx.onabort = () => reject(tx.error || new Error("indexeddb_tx_aborted"));
    } catch (err) {
      reject(err);
    }
  }));
}

function idbClear() {
  return openMemoryDb().then((db) => new Promise((resolve, reject) => {
    try {
      const tx = db.transaction(MEMORY_STORE_NAME, "readwrite");
      tx.objectStore(MEMORY_STORE_NAME).clear();
      tx.oncomplete = () => resolve(true);
      tx.onerror = () => reject(tx.error || new Error("indexeddb_clear_failed"));
      tx.onabort = () => reject(tx.error || new Error("indexeddb_tx_aborted"));
    } catch (err) {
      reject(err);
    }
  }));
}

function parseStoredMemory(raw) {
  if (!raw || typeof raw !== "object" || raw.schemaVersion !== MEMORY_SCHEMA_VERSION) return null;
  try {
    return normalizeMemoryState(raw);
  } catch (_) {
    return null;
  }
}

function readLocalMemory() {
  try {
    const storage = globalThis.localStorage;
    if (!storage) return null;
    const raw = storage.getItem(MEMORY_LOCAL_KEY);
    if (!raw) return null;
    return parseStoredMemory(JSON.parse(raw));
  } catch (_) {
    return null;
  }
}

function writeLocalMemory(state) {
  try {
    const storage = globalThis.localStorage;
    if (!storage) return false;
    storage.setItem(MEMORY_LOCAL_KEY, JSON.stringify(state));
    return true;
  } catch (_) {
    return false;
  }
}

export async function loadMemoryState() {
  let fromDb = null;
  let fromLocal = null;
  try {
    fromDb = parseStoredMemory(await idbGet());
  } catch (_) {}
  fromLocal = readLocalMemory();
  let chosen = null;
  if (fromDb && fromLocal) {
    chosen = finite(fromLocal.updatedAt, 0) > finite(fromDb.updatedAt, 0) ? fromLocal : fromDb;
  } else {
    chosen = fromDb || fromLocal;
  }
  if (!chosen && lastKnownState) chosen = parseStoredMemory(lastKnownState);
  if (!chosen) chosen = createMemoryState();
  lastKnownState = chosen;
  return normalizeMemoryState(chosen);
}

export function saveMemoryState(state) {
  return enqueueWrite(async () => {
    let snapshot;
    try {
      snapshot = normalizeMemoryState(state);
      snapshot.updatedAt = Date.now();
    } catch (_) {
      return false;
    }
    lastKnownState = snapshot;
    let savedToDb = false;
    try {
      savedToDb = await idbPut(snapshot);
    } catch (_) {
      savedToDb = false;
    }
    if (savedToDb) return true;
    return writeLocalMemory(snapshot);
  });
}

export function clearPersistedMemory() {
  return enqueueWrite(async () => {
    lastKnownState = null;
    let clearedDb = false;
    try {
      clearedDb = await idbClear();
    } catch (_) {
      clearedDb = false;
    }
    try {
      globalThis.localStorage?.removeItem?.(MEMORY_LOCAL_KEY);
    } catch (_) {}
    try {
      writeLocalMemory(createMemoryState());
    } catch (_) {}
    return clearedDb;
  });
}
