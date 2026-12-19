import {
  createMemoryState,
  loadMemoryState,
  saveMemoryState,
  clearPersistedMemory,
  canonicalOpeningKey,
  openingEntryBias,
  shouldProtectMemoryChoice,
  rerankCandidatesByMemory,
  effectiveStrength,
  canRequestProactiveResign,
  createSustainedTracking,
  evaluateSustainedLossRound,
  evaluateHumanTurnEvent,
  immediateFivePoints,
  settleMemoryGame,
  memoryInfluencesPly,
  shouldAttemptBookExplore,
  bookExploreProbability,
  canBookExploreCompare,
  truncateOpeningSnapshots,
  rollbackTrackerEvents,
} from "./memory.js";
import { createPetEvents, maySpeak } from "./pet-events.js";

import { desktopPrompt } from "./controls.js";
import { MatchScenes, clearForm } from "./match-scenes.js";

let matchScenes = new MatchScenes();
function matchMood(key) {
  if (["H01","H03A","H03B","H06A","C07","A07B"].includes(key)) return "panic";
  if (["A03A","A05","B02B","H02","C02A","C09A"].includes(key)) return "think";
  if (["B03A","B05A","H06B","H04","H05","A02","A03B","A06","A08","A07A","A10","C03B"].includes(key)) return "smug";
  return "idle";
}
const SIZE = 15;
const app = document.querySelector("#app");

function loadJson(key, fallback) {
  try {
    const raw = localStorage.getItem(key);
    return raw ? { ...fallback, ...JSON.parse(raw) } : fallback;
  } catch {
    return fallback;
  }
}

const savedPrefs = loadJson("qifeng-prefs-v2", {
  mode: "ai", // "ai" | "local"
  human: 1, // 1=black, 2=white
  dark: false,
  boardTheme: "wood", // "wood" | "walnut" | "bamboo"
  showCoords: false,
  showNumbers: false,
  soundEnabled: true,
  showPet: true,
  petBanter: true,
  petProactive: true,
  memoryEnabled: true,
});

const savedPet = loadJson("qifeng-pet-pos-v2", {
  x: null,
  y: null,
  dock: "right", // "none" | "left" | "right"
});

const XIAOJING_RULES = {
  initialAffinity: 12,
  dailyAffinityCap: 10,
  minPlyForDraw: 10,
  minPlyForProactiveUndo: 10,
  minPlyForProactiveResign: 10,
  minPlyForProactiveDraw: 40,
  undoDropThreshold: 500,
  undoLowScoreThreshold: -300,
  proactiveDrawMinScore: -100,
  proactiveDrawMaxScore: 100,
  proactiveDrawConsecutiveTurns: 3,
  proactiveUndoTempScale: 1.5,
  normalDrawAffinityMinPly: 20,
  shortResignThresholdPly: 8,
  longGameAffinityPly: 30,
};

const savedAffinity = loadJson("qifeng-affinity-v2", {
  points: XIAOJING_RULES.initialAffinity,
  lastGreetDay: "",
  replayRewardDay: "",
  replayRewardCount: 0,
  dailyGainDay: "",
  dailyGain: 0,
});

const AFFINITY_LEVELS = [
  { lv: 1, min: 0, name: "陌生对手", maxUndos: 2, drawThreshold: 100, proactiveUndoProb: 0.0, proactiveResignProb: 0.9, proactiveDrawProb: 0.2 },
  { lv: 2, min: 20, name: "棋盘熟人", maxUndos: 3, drawThreshold: 150, proactiveUndoProb: 0.1, proactiveResignProb: 0.8, proactiveDrawProb: 0.3 },
  { lv: 3, min: 40, name: "默契棋友", maxUndos: 5, drawThreshold: 200, proactiveUndoProb: 0.3, proactiveResignProb: 0.7, proactiveDrawProb: 0.5 },
  { lv: 4, min: 60, name: "偏心军师", maxUndos: 8, drawThreshold: 300, proactiveUndoProb: 0.6, proactiveResignProb: 0.5, proactiveDrawProb: 0.7 },
  { lv: 5, min: 80, name: "棋逢知己", maxUndos: 99, drawThreshold: 400, proactiveUndoProb: 0.9, proactiveResignProb: 0.3, proactiveDrawProb: 0.9 },
];

const state = {
  moves: [],
  current: 1,
  human: savedPrefs.human,
  mode: savedPrefs.mode,
  dark: savedPrefs.dark,
  boardTheme: savedPrefs.boardTheme,
  showCoords: savedPrefs.showCoords,
  showNumbers: savedPrefs.showNumbers,
  soundEnabled: savedPrefs.soundEnabled,
  showPet: savedPrefs.showPet,
  petBanter: savedPrefs.petBanter,
  petProactive: savedPrefs.petProactive,
  memoryEnabled: savedPrefs.memoryEnabled !== false,
  memory: createMemoryState(),
  memoryEpoch: 0,
  gameTracker: null,
  confirmAction: null,
  settingsNotice: "",
  winner: null,
  started: false,
  preStartClicks: 0,
  suggestion: null,
  lastEval: null,
  prevAiAdvantage: 0,
  prevAiTurn: null, // { move, aiAdvantage, aiState, hasOtherNonLosingCandidate }
  aiFlatStreak: 0,
  undoCount: 0,
  consecutiveDrawOffers: 0,
  usedAssistInPvE: false,
  endRewardSettled: false,
  proactiveRolled: { undo: false, resign: false, draw: false },
  proactiveUsed: { undo: false, draw: false },
  pendingRequest: null, // { type: "undo" | "draw", ev, text, mood }
  banterZone: "neutral", // "neutral" | "ai_lead" | "ai_win" | "human_lead" | "human_win"
  banterStage: 0,
  lastBanterPly: -10,
  usedLines: new Set(),
  records: [],
  page: "game", // "game" | "records" | "settings" | "replay"
  replay: null,
  busy: false,
  thinkingSeconds: 0,
  thinkElapsedTimer: null,
  thinkStartedAt: 0,
  thinkApologyShown: false,
  thinkHarassedPoke: false,
  thinkHarassedDizzy: false,
  thinkPokeCount: 0,
  dizzyHoldUntil: 0,
  playerTurnStartedAt: 0,
  idleReminderTimer: null,
  fastMoveStreak: 0,
  fastMoveTeased: false,
  offBookTeased: false,
  marathonTeased: false,
  assistAnalyzeCount: 0,
  adoptedAssistCount: 0,
  aiWasWinning: false,
  humanWasWinning: false,
  preserveSpeechOnce: false,
  gameGen: 0,
  analyzeInFlight: new Map(),
  analysisSeq: 0,
  analyzing: false,
  needsEngineReset: false,
  error: null,
  petMenuOpen: false,
  petMood: "idle", // "idle" | "think" | "smug" | "panic" | "dizzy"
  petMoodTimer: null,
  petThinkDelayTimer: null,
  petSpeech: "",
  petSpeechTimer: null,
  petSpeechPriority: 9,
  petSpeechUntil: 0,
  petSpeechKey: "",
  sceneGame: null,
  petLastActiveAt: Date.now(),
  petDizzyRecoveredAt: 0,
  lastInteractionLine: "",
  petPlayClockAt: 0,
  petMidnightDay: "",
  petG09Timers: [],
  petEndDay: "",
  petPos: savedPet,
  affinity: savedAffinity,
};

function freshSceneGame() {
  return {
    assistMissStreak: 0,
    pendingMissedSuggestion: null,
    adoptedSuggestion: null,
    d03Verdict: null,
    d04: false,
    assistTurnLog: [],
    localAssistLog: [],
    menuToggleCount: 0,
    menuHadAnalyze: false,
    aiResignRequested: false,
    aiResignRejected: false,
    aiUndoAccepted: false,
    humanUndid: false,
    aiUndid: false,
    undoLastRemoved: null,
    undoRepeatPly: 0,
    humanRejectedAiDraw: false,
    aiRejectedHumanDraw: false,
    recentAnalysisAdvantage: false,
    rejectedTypes: [],
    lastTauntPly: null,
    lastTauntKind: null,
    lastPraisePly: null,
    lossAt: 0,
    lossPokeDone: false,
    aiWon: false,
    lastDizzyAt: 0,
    i01Pending: false,
    i08Pending: null,
    i08Confirmed: false,
    firstLossSnapshot: true,
    maxLossStreak: 0,
    lastAiWasLosing: false,
    escapes: 0,
    j09Eligible: false,
    analysisError: false,
    endingSpecific: false,
    g12Opened: false,
    g13Done: false,
    playerMoveGaps: [],
    humanTurnRequested: {},
    lastHumanRequestTurn: null,
    localLastRequestPlayer: null,
    adoptedCoord: null,
    adoptedPly: null,
  };
}
state.sceneGame = freshSceneGame();

state.gameTracker = freshGameTracker(state.memoryEpoch, state.memoryEnabled);

const boardEl = () => document.querySelector("#board");
const playerName = (p) => (p === 1 ? "黑" : "白");
const coordText = (pt) => `${String.fromCharCode(65 + pt.c)}${15 - pt.r}`;
const spriteUrl = (name) => (document.querySelector('script[src*="/src/"]') ? `/src/${name}` : `/${name}`);
const todayStr = () => {
  const d = new Date();
  const pad = (n) => String(n).padStart(2, "0");
  return `${d.getFullYear()}-${pad(d.getMonth() + 1)}-${pad(d.getDate())}`;
};

function getAffinityTier() {
  const pts = Math.max(0, Math.min(100, state.affinity.points));
  let tier = AFFINITY_LEVELS[0];
  for (const t of AFFINITY_LEVELS) {
    if (pts >= t.min) tier = t;
  }
  return { ...tier, points: pts };
}

function addAffinity(delta) {
  const beforeTier = getAffinityTier();
  let applied = delta;
  if (delta > 0) {
    const day = todayStr();
    if (state.affinity.dailyGainDay !== day) {
      state.affinity.dailyGainDay = day;
      state.affinity.dailyGain = 0;
    }
    const remaining = Math.max(0, XIAOJING_RULES.dailyAffinityCap - state.affinity.dailyGain);
    applied = Math.min(delta, remaining);
    state.affinity.dailyGain += applied;
  }
  const next = Math.max(0, Math.min(100, state.affinity.points + applied));
  state.affinity.points = next;
  localStorage.setItem("qifeng-affinity-v2", JSON.stringify(state.affinity));
  const afterTier = getAffinityTier();
  const affinitySceneKey = petEvents.noteAffinityPoints(next, afterTier.lv, beforeTier.lv);
  if (affinitySceneKey) {
    setTimeout(() => {
      if (!state.busy && !state.pendingRequest) scene(affinitySceneKey, "idle");
    }, 500);
  }
  if (applied > 0 && afterTier.lv > beforeTier.lv) {
    const upgradeLines = {
      2: [
        "哼，居然跟你下熟了呢…晋升「棋盘熟人」，勉强多给一次悔棋额度！",
        "好感度升级到 Lv.2「棋盘熟人」啦！下次可别让我失望哦～",
        "从陌生对手变成「棋盘熟人」咯，以后小鲸会更认真陪你切磋！",
      ],
      3: [
        "好耶！好感度升到 Lv.3「默契棋友」啦～悔棋额度也变多了哦！",
        "不知不觉成了「默契棋友」呢，以后小鲸偶尔也会跟你撒娇悔棋哦～",
        "升级 Lv.3「默契棋友」！跟你下棋越来越有意思啦！",
      ],
      4: [
        "咦…不知不觉跟你下了好多盘呢！Lv.4「偏心军师」解锁，以后偷偷偏心你啦～",
        "好感度升到 Lv.4「偏心军师」！找小鲸开军师提示我都不会太毒舌啦～",
        "解锁「偏心军师」称号！能成为你的专属棋友真开心～",
      ],
      5: [
        "满级 Lv.5「棋逢知己」达成！！悔棋无限次，以后每一盘小鲸都陪你下到底～",
        "哇！我们已经是「棋逢知己」啦！棋盘很大，能遇到你真好～",
        "最高等级「棋逢知己」解锁！不管输赢，小鲸最喜欢跟你下棋啦！",
      ],
    };
    const pool = upgradeLines[afterTier.lv];
    if (pool) {
      setTimeout(() => {
        if (!state.busy && !state.pendingRequest) {
          speak(pickFresh(pool), "smug", 5200);
          triggerPetBounce();
        }
      }, 600);
    }
  }
  return applied;
}

function settleEndReward(delta) {
  if (state.endRewardSettled) return 0;
  state.endRewardSettled = true;
  return addAffinity(delta);
}

function savePrefs() {
  localStorage.setItem("qifeng-prefs-v2", JSON.stringify({
    mode: state.mode,
    human: state.human,
    dark: state.dark,
    boardTheme: state.boardTheme,
    showCoords: state.showCoords,
    showNumbers: state.showNumbers,
    soundEnabled: state.soundEnabled,
    showPet: state.showPet,
    petBanter: state.petBanter,
    petProactive: state.petProactive,
    memoryEnabled: state.memoryEnabled !== false,
  }));
}

let audioCtx = null;
function playStoneSound(isAi = false) {
  if (!state.soundEnabled) return;
  try {
    const Ctx = window.AudioContext || window.webkitAudioContext;
    if (!Ctx) return;
    if (!audioCtx) audioCtx = new Ctx();
    if (audioCtx.state === "suspended") audioCtx.resume();
    const now = audioCtx.currentTime;
    const osc = audioCtx.createOscillator();
    const gain = audioCtx.createGain();
    osc.type = "triangle";
    osc.frequency.setValueAtTime(isAi ? 260 : 320, now);
    osc.frequency.exponentialRampToValueAtTime(95, now + 0.055);
    gain.gain.setValueAtTime(0.18, now);
    gain.gain.exponentialRampToValueAtTime(0.001, now + 0.065);
    osc.connect(gain);
    gain.connect(audioCtx.destination);
    osc.start(now);
    osc.stop(now + 0.07);
  } catch (_) {}
}

function savePetPos() {
  localStorage.setItem("qifeng-pet-pos-v2", JSON.stringify(state.petPos));
}

// Keep native board mutations ordered even if the player leaves a game mid-command.
// Analysis is intentionally outside this queue so an assist never holds up a move.
let boardWrite = Promise.resolve();
async function call(command, args = {}) {
  if (!window.__TAURI__?.core?.invoke) {
    throw new Error("请在棋逢小鲸桌面应用中运行");
  }
  const invoke = () => window.__TAURI__.core.invoke(command, args);
  if (command === "cancel_search") {
    const result = boardWrite.then(() => invoke());
    boardWrite = result.catch(() => {});
    return result;
  }
  if (!["reset", "move_stone", "undo", "rebuild"].includes(command)) {
    if (command !== "analyze") return invoke();
    const gen = state.gameGen;
    state.analyzeInFlight.set(gen, (state.analyzeInFlight.get(gen) || 0) + 1);
    try {
      return await invoke();
    } catch (err) {
      const message = typeof err === "string" ? err : err?.message ?? String(err);
      if (state.gameGen !== gen && /search cancelled/i.test(message)) return null;
      throw err;
    } finally {
      const left = (state.analyzeInFlight.get(gen) || 1) - 1;
      if (left > 0) state.analyzeInFlight.set(gen, left);
      else state.analyzeInFlight.delete(gen);
    }
  }
  const gen = state.gameGen;
  const result = boardWrite.then(() => {
    if (state.gameGen !== gen) throw new Error("已切换对局");
    return invoke();
  });
  boardWrite = result.catch(() => {});
  return result;
}

function pick(list) {
  return list[Math.floor(Math.random() * list.length)];
}

function triggerPetBounce() {
  const el = document.querySelector("#whale-pet");
  if (!el) return;
  el.classList.remove("bouncing");
  void el.offsetWidth;
  el.classList.add("bouncing");
  setTimeout(() => el.classList.remove("bouncing"), 450);
}

function setPetMood(mood, revertMs = 0) {
  state.petMood = mood;
  if (state.petMoodTimer) {
    clearTimeout(state.petMoodTimer);
    state.petMoodTimer = null;
  }
  updatePetDom();
  if (revertMs > 0 && mood !== "idle") {
    state.petMoodTimer = setTimeout(() => {
      state.petMood = (state.busy || state.replay?.busy) ? "think" : "idle";
      updatePetDom();
    }, revertMs);
  }
}

function updateStatusSubDom() {
  const el = document.querySelector(".status-sub");
  if (el && state.page === "game") {
    el.textContent = gameResultText();
  }
}

function clearPlayerIdleReminder() {
  if (state.idleReminderTimer) {
    clearTimeout(state.idleReminderTimer);
    state.idleReminderTimer = null;
  }
}

function schedulePlayerIdleReminder() {
  clearPlayerIdleReminder();
  if (state.mode !== "ai" || !state.started || state.winner !== null || state.busy || state.pendingRequest) return;
  if (state.current !== state.human) return;
  state.playerTurnStartedAt = Date.now();
  const plySnapshot = state.moves.length;
  const genSnapshot = state.gameGen;
  state.idleReminderTimer = setTimeout(() => {
    state.idleReminderTimer = null;
    if (state.gameGen !== genSnapshot || state.moves.length !== plySnapshot) return;
    if (!state.started || state.winner !== null || state.busy || state.pendingRequest || state.page !== "game") return;
    const tier = getAffinityTier();
    if (tier.lv <= 2) {
      speak(pickFresh([
        "喂，盯棋盘盯出花来啦？快落子嘛！",
        "是不是被小鲸刚才那步吓到不敢下啦？",
        "都发呆半天了哦，再不落子小鲸要打瞌睡啦～",
      ]), "smug", 4000);
    } else if (tier.lv >= 4) {
      speak(pickFresh([
        "慢慢想不着急哦～小鲸托着腮陪你等！",
        "这一步很难抉择吗？需要军师提示的话右键喊我就好啦～",
        "没关系，好棋值得多想一会儿，小鲸乖乖等你落子～",
      ]), "idle", 4200);
    } else {
      speak(pickFresh([
        "思考这么久，是不是在憋什么大招呀？",
        "慢慢算慢慢算，小鲸先伸个懒腰等你～",
        "拿不准的话可以右键找小鲸参谋一下哦！",
      ]), "idle", 4000);
    }
    triggerPetBounce();
  }, 35000);
}

function scheduleThinkMood(delayMs = 450) {
  clearPlayerIdleReminder();
  if (state.petThinkDelayTimer) clearTimeout(state.petThinkDelayTimer);
  if (state.thinkElapsedTimer) clearInterval(state.thinkElapsedTimer);
  state.thinkingSeconds = 0;
  state.thinkApologyShown = false;
  const startedAt = Date.now();
  const speechAtStart = state.petSpeechTimer;
  state.petThinkDelayTimer = setTimeout(() => {
    state.petThinkDelayTimer = null;
    if (state.busy || state.replay?.busy) {
      if (state.petSpeechTimer === speechAtStart && !state.preserveSpeechOnce && state.petSpeechPriority > 1) clearSpeech();
      state.preserveSpeechOnce = false;
      if (state.petMood !== "dizzy") setPetMood("think");
    }
  }, delayMs);
  state.thinkElapsedTimer = setInterval(() => {
    if (!state.busy && !state.replay?.busy) {
      clearInterval(state.thinkElapsedTimer);
      state.thinkElapsedTimer = null;
      return;
    }
    const sec = Math.floor((Date.now() - startedAt) / 1000);
    if (sec >= 2 && sec !== state.thinkingSeconds) {
      state.thinkingSeconds = sec;
      updateStatusSubDom();
    }
    if (sec >= 8 && !state.thinkApologyShown && Date.now() >= state.dizzyHoldUntil && !state.petSpeech) {
      state.thinkApologyShown = true;
      const tier = getAffinityTier();
      speak(pickFresh(tier.lv <= 2
        ? [
            "哼，才不是卡住了，是这步变化太复杂了，再等一下嘛…",
            "稍等稍等！这一步牵一发而动全身，不许催哦！",
            "别急嘛，小鲸正在把你的每条陷阱都排干净呢…",
          ]
        : tier.lv >= 4
          ? [
              "对不起让你等这么久呀…小鲸想走一步配得上你的好棋嘛～",
              "呜哇脑子要冒烟啦…再等我一下下哦，马上就好！",
              "让你久等真不好意思呢，这步我想认真算清楚再落子～",
            ]
          : [
              "不好意思让你久等啦…这局面变化有点多，小鲸正在仔细核对呢！",
              "唔…稍微有点烧脑，再给我一点点时间就好～",
              "抱歉抱歉，这步关系太大，小鲸多算两层稳妥一点！",
            ]), "think", 3000);
    }
  }, 250);
}

function clearThinkMood() {
  if (state.petThinkDelayTimer) {
    clearTimeout(state.petThinkDelayTimer);
    state.petThinkDelayTimer = null;
  }
  if (state.thinkElapsedTimer) {
    clearInterval(state.thinkElapsedTimer);
    state.thinkElapsedTimer = null;
  }
  state.thinkingSeconds = 0;
  state.thinkApologyShown = false;
  if (state.petMood === "think") {
    setPetMood("idle");
  }
}

function cancelActiveAnalysis() {
  if (!state.analyzing) return;
  state.analysisSeq += 1;
  state.analyzing = false;
  state.busy = false;
  state.dizzyHoldUntil = 0;
  state.suggestion = null;
  state.lastEval = null;
  clearThinkMood();
  clearSpeech();
  if (state.petMood === "think" || state.petMood === "dizzy") setPetMood("idle");
  updateStatusSubDom();
}

function clearSpeech() {
  if (state.petSpeechTimer) {
    clearTimeout(state.petSpeechTimer);
    state.petSpeechTimer = null;
  }
  state.petSpeechUntil = 0;
  state.petSpeechPriority = 9;
  state.petSpeechKey = "";
  if (state.petSpeech) {
    state.petSpeech = "";
    updatePetDom();
  }
}

// End the old bubble only at a physical user action. Timers and commentary
// still use maySpeak, and an unanswered request always owns the bubble.
function beginPetInteraction() {
  if (state.pendingRequest) return false;
  if (state.petSpeech) state.lastInteractionLine = state.petSpeech;
  clearSpeech();
  return true;
}

function speak(text, mood = "idle", ms = 4200, priority = 3) {
  if (!state.showPet) return;
  const active = state.petSpeech && state.petSpeechUntil > Date.now();
  if (!maySpeak(priority, active ? state.petSpeechPriority : null, state.pendingRequest)) return;
  if (!state.petBanter) {
    if (mood) setPetMood(mood, mood === "think" && state.busy ? 0 : ms);
    return;
  }
  speakScene(text, mood, ms, priority, "");
}

function speakResult(text, mood, ms) {
  speak(text, mood, ms, 1);
}

function speakScene(text, mood, ms, priority, key) {
  if (!state.showPet || !state.petBanter) return;
  if (mood) setPetMood(mood, mood === "think" && state.busy ? 0 : ms);
  state.petSpeech = desktopPrompt(text);
  state.petSpeechPriority = priority;
  state.petSpeechUntil = Date.now() + ms;
  state.petSpeechKey = key;
  if (state.petSpeechTimer) clearTimeout(state.petSpeechTimer);
  updatePetDom();
  if (state.page === "settings" || (key && state.page === "records")) {
    state.settingsNotice = state.petSpeech;
    render();
    const notice = state.petSpeech;
    setTimeout(() => {
      if (state.settingsNotice === notice) {
        state.settingsNotice = "";
        if (state.page === "settings" || state.page === "records") render();
      }
    }, Math.min(ms, 3600));
  }
  state.petSpeechTimer = setTimeout(() => {
    state.petSpeech = "";
    state.petSpeechUntil = 0;
    state.petSpeechPriority = 9;
    state.petSpeechKey = "";
    updatePetDom();
  }, ms);
}

function evalFromAnalyze(res, moverPlayer) {
  const pt = parsePoint(res?.move);
  const ranked = Array.isArray(res?.ranked) ? res.ranked : [];
  const top = ranked.length ? ranked[0] : null;
  const hasValidScore = Boolean(top && typeof top.score === "number" && Number.isFinite(top.score));
  const rawScore = hasValidScore ? top.score : 0;
  const rawState = top && typeof top.state === "number" ? top.state : 0;

  const sign = moverPlayer === 1 ? 1 : -1;
  const blackScore = Math.round(rawScore * sign);
  let blackProb = 1 / (1 + Math.exp(-blackScore / 260));

  if (rawState === 1) blackProb = moverPlayer === 1 ? 0.98 : 0.02;
  else if (rawState === -1) blackProb = moverPlayer === 1 ? 0.02 : 0.98;
  else if (rawState === 2) blackProb = moverPlayer === 1 ? Math.max(blackProb, 0.78) : Math.min(blackProb, 0.22);
  else if (rawState === -2) blackProb = moverPlayer === 1 ? Math.min(blackProb, 0.22) : Math.max(blackProb, 0.78);

  const blackWinRate = Math.max(1, Math.min(99, Math.round(blackProb * 100)));
  let summary = "局势均衡";
  if (blackScore >= 120) summary = `黑方占优 +${blackScore}`;
  else if (blackScore <= -120) summary = `白方占优 +${Math.abs(blackScore)}`;
  else if (blackScore > 30) summary = `黑方略优 +${blackScore}`;
  else if (blackScore < -30) summary = `白方略优 +${Math.abs(blackScore)}`;

  const allCandidatesChecked = res?.all_candidates_checked === true;
  const noAlternative = res?.no_alternative === true;
  const openingSource = typeof res?.opening_source === "string" ? res.opening_source : null;
  const allCandidatesLosing = ranked.length > 0 && ranked.every((item) => item && item.state === -1);
  // 必须至少有 2 个候选、非开局库直出、且存在除原落点外未判硬必败的合法替代手，才允许发起主动悔棋
  const hasOtherNonLosingCandidate = Boolean(pt)
    && openingSource !== "book"
    && ranked.length >= 2
    && ranked.some((item) => {
      const cand = parsePoint(item?.move ?? item);
      return cand && (cand.r !== pt.r || cand.c !== pt.c) && item.state !== -1;
    });

  return {
    move: pt,
    coord: pt ? coordText(pt) : "--",
    hasValidScore,
    blackScore,
    aiAdvantage: state.human === 1 ? -blackScore : blackScore,
    aiState: moverPlayer === state.human ? -rawState : rawState,
    blackWinRate,
    whiteWinRate: 100 - blackWinRate,
    summary,
    ranked,
    allCandidatesChecked,
    allCandidatesLosing,
    hasOtherNonLosingCandidate,
    noAlternative,
    openingSource,
  };
}

function pickFresh(list) {
  const fresh = list.filter((line) => !state.usedLines.has(line));
  const alternate = list.filter(line => line !== state.lastInteractionLine);
  const pool = fresh.length ? fresh : alternate.length ? alternate : list;
  const chosen = pool[Math.floor(Math.random() * pool.length)];
  state.usedLines.add(chosen);
  if (state.usedLines.size > 40) {
    const oldest = state.usedLines.values().next().value;
    state.usedLines.delete(oldest);
  }
  return chosen;
}

const petEvents = createPetEvents({
  lastInteractionLine: () => state.lastInteractionLine,
  hasRequest: () => Boolean(state.pendingRequest),
  random: () => Math.random(),
  isVoiceOn: () => Boolean(state.petBanter),
  isShown: () => Boolean(state.showPet),
  getLevel: () => getAffinityTier().lv,
  getSpeech: () => state.petSpeech,
  getSpeechUntil: () => state.petSpeechUntil,
  getSpeechPriority: () => state.petSpeechPriority,
  speakLine: (text, mood, ms, priority, key) => speakScene(text, mood, ms, priority, key),
});

// 供其他事件组（ABCH 等）复用：返回是否确实播出。
function scene(key, mood = "idle", opts = {}) {
  const options = { turnId: state.moves.length, ...opts };
  return petEvents.play(key, mood, options);
}

function sceneWithFallback(primary, fallback, mood = "idle", opts = {}) {
  const options = { turnId: state.moves.length, ...opts };
  return petEvents.play(primary, mood, options) || petEvents.play(fallback, mood, options);
}

function sceneMemoryAllowed() {
  return state.memoryEnabled !== false && state.gameTracker?.learningEligible !== false;
}

function sceneTurnId() {
  return state.moves.length;
}

function settingsReply(key) {
  if (beginPetInteraction()) scene(key, "idle", { direct: true });
}

function sceneRollback(newLen) {
  petEvents.rollback(newLen);
  const sg = state.sceneGame;
  if (!sg) return;
  if (sg.pendingMissedSuggestion && sg.pendingMissedSuggestion.ply > newLen) sg.pendingMissedSuggestion = null;
  if (sg.adoptedSuggestion && sg.adoptedSuggestion.ply > newLen) { sg.adoptedSuggestion = null; sg.adoptedCoord = null; sg.adoptedPly = null; }
  if (sg.i08Pending && sg.i08Pending.ply > newLen) sg.i08Pending = null;
  if (sg.aiResignRejected && newLen < (sg.aiResignRejectPly || 0)) sg.aiResignRejected = false;
  if (sg.j04 && sg.j04.ply > newLen) sg.j04 = null;
  sg.lastAiWasLosing = false;
}

function processAiRoundScenes(info) {
  const sg = state.sceneGame;
  if (!sg || !info || state.mode !== "ai") return;
  const round = info.round || {};
  const tracking = round.tracking || {};
  const eventType = round.eventType || "";
  const ev = info.ev || {};
  const memoryOn = sceneMemoryAllowed();
  const burning = eventType === "losing_pending" || eventType === "sustained_created" || eventType === "sustained_maintained" || eventType === "sustained_held";
  if (!memoryOn) {
    sg.j04 = null;
    sg.lastAiWasLosing = burning || (tracking.inSustained && tracking.consecutiveLosing > 0);
    return;
  }
  if (info.assistExcluded || !ev.allCandidatesChecked || ev.openingSource === "book" ||
      !ev.ranked?.length || ev.ranked.some(row => row.score_complete !== true)) {
    sg.j04 = null;
    sg.lastAiWasLosing = false;
    return;
  }
  const streak = tracking.consecutiveLosing || 0;
  if (streak > 0) sg.maxLossStreak = Math.max(sg.maxLossStreak || 0, streak);
  sg.lastAiWasLosing = burning || (tracking.inSustained && streak > 0);

  // I08：未采纳建议后，独立正常回合确认脱险（排除辅助回合）。
  if (sg.i08Pending && !info.assistExcluded && sg.i08Pending.actualPly && sg.i08Pending.actualPly > sg.i08Pending.ply && state.moves.length >= sg.i08Pending.actualPly) {
    if (ev.allCandidatesChecked === true && ev.openingSource !== "book" && ev.aiState !== -1 && !info.assistExcluded) {
      sg.i08Confirmed = true;
    }
  }

  // 持续全败刚解除：安排 1-3 个正常 AI 回合并复核后再播 J04/J06。
  if (eventType === "resolved" || eventType === "resolved_direct_ai_hard_win") {
    const hiddenOk = !sg.aiResignRequested && !sg.aiResignRejected && ev.aiState !== -1;
    if (hiddenOk) {
      sg.escapes = (sg.escapes || 0) + 1;
      sg.j09Eligible = true;
      sg.j04 = {
        gen: state.gameGen,
        dueIn: 1 + Math.floor(Math.random() * 3),
        roll: Math.random() < 0.4,
        ply: state.moves.length,
        escapes: sg.escapes,
      };
    } else {
      sg.j04 = null;
    }
    return;
  }
  // 刚解除又陷入：撤掉待播 J04/J06。
  if (eventType === "sustained_created" && (sg.escapes || 0) > 0) {
    sg.j04 = null;
    scene("J05", "idle", { hidden: true, prob: 0.35, chain: `j05-${state.gameGen}-${tracking.streakStartPly ?? state.moves.length}`, turnId: `j05-${state.moves.length}`, mood: "idle" });
    return;
  }
  const stillLosing = tracking.inSustained || burning || streak > 0;
  if (stillLosing) {
    sg.j04 = null;
    if (tracking.inSustained && streak >= 3 && !sg.aiResignRejected) {
      const gaps = sg.playerMoveGaps || [];
      const recent = gaps.slice(-3);
      let key = "J01";
      if (recent.length >= 3 && recent.every((g) => g <= 1500) && gaps[gaps.length - 1] <= 1500) key = "J02";
      else if (gaps.length && gaps[gaps.length - 1] >= 8000) key = "J03";
      const chain = `streak-${state.gameGen}-${tracking.streakStartPly ?? tracking.firstStartPly ?? "x"}`;
      scene(key, key === "J03" ? "think" : "idle", { hidden: true, prob: 0.14, chain, turnId: `j-${state.moves.length}` });
    } else if (sg.aiResignRejected && tracking.inSustained && (streak >= 3 || (tracking.maintainedCount || 0) >= 1)) {
      const chain = `streak-${state.gameGen}-${tracking.streakStartPly ?? "x"}`;
      scene("J07", "think", { hidden: true, prob: 0.35, chain, turnId: `j07-${state.moves.length}` });
    }
    return;
  }
  // 已取消公开认输请求的局不走隐瞒线。
  if (sg.aiResignRequested || sg.aiResignRejected) {
    sg.j04 = null;
    return;
  }
  // 偶尔在普通平稳回合也用相同语气，避免把气泡当成局势提示。
  if (!sg.j04 && state.moves.length >= 12 && !sg.coverPlayed && Math.random() < 0.04) {
    const key = !sg.reliefPlayed && Math.random() < 0.5 ? "J04" : "J01";
    sg.coverPlayed = scene(key, "idle");
    if (sg.coverPlayed && key === "J04") sg.reliefPlayed = true;
  }
  if (sg.j04 && sg.j04.gen === state.gameGen) {
    sg.j04.dueIn -= 1;
    if (sg.j04.dueIn <= 0) {
      const pending = sg.j04;
      sg.j04 = null;
      if (!sg.reliefPlayed && pending.roll && ev.aiState !== -1 && !petIsSustainedLosing() && state.winner === null && !state.pendingRequest && !state.analyzing) {
        const key = (sg.escapes || 0) >= 2 ? "J06" : "J04";
        sg.reliefPlayed = scene(key, "idle", { turnId: `j04-${state.moves.length}` });
      }
    }
  }
}

function clearPetG09Timers() {
  for (const t of state.petG09Timers || []) clearTimeout(t);
  state.petG09Timers = [];
}

function scheduleG09() {
  clearPetG09Timers();
  const gen = state.gameGen;
  if (!state.started) {
    state.petG09Timers.push(setTimeout(() => {
      if (state.gameGen !== gen || state.started || state.page !== "game") return;
      scene("G09A", "idle", { turnId: `g09-${gen}-a` });
    }, 90000));
  }
  if (state.winner !== null) {
    state.petG09Timers.push(setTimeout(() => {
      if (state.gameGen !== gen || state.winner === null || state.page !== "game") return;
      scene("G09B", "idle", { turnId: `g09-${gen}-b` });
    }, 60000));
  }
}

function petMaybeE10() {
  const sg = state.sceneGame;
  if (!sg) return;
  const types = Array.from(new Set(sg.rejectedTypes || []));
  if (types.length >= 2 && !sg.e10Played) {
    if (scene("E10", "panic", { turnId: `e10-${state.moves.length}` })) sg.e10Played = true;
  }
}

function petChurn(kind) {
  const now = Date.now();
  const h = petEvents.getHistory();
  const arr = (h.churnLog || []).filter((x) => x && now - x.at < 120000);
  arr.push({ at: now, kind });
  h.churnLog = arr;
  petEvents.saveHistory();
  if (arr.length >= 3) {
    h.churnLog = [];
    petEvents.saveHistory();
    return true;
  }
  return false;
}

function petIsSustainedLosing() {
  const t = state.gameTracker?.tracking;
  return Boolean(t && (t.inSustained || t.consecutiveLosing >= 2));
}

function petFindFive(player) {
  if (!player) return null;
  const board = new Map();
  for (const m of state.moves) board.set(`${m.r},${m.c}`, m.player);
  const dirs = [[0, 1], [1, 0], [1, 1], [1, -1]];
  for (const m of state.moves) {
    if (m.player !== player) continue;
    for (const [dr, dc] of dirs) {
      const pts = [m];
      for (const sign of [1, -1]) {
        let r = m.r + dr * sign, c = m.c + dc * sign;
        while (board.get(`${r},${c}`) === player) {
          pts.push({ r, c });
          r += dr * sign; c += dc * sign;
        }
      }
      if (pts.length >= 5) return pts.slice(0, 5);
    }
  }
  return null;
}

function petRectCoversPoint(rect, pt) {
  if (!rect || !pt) return false;
  const canvas = boardEl();
  if (!canvas) return false;
  const brect = canvas.getBoundingClientRect();
  if (brect.width <= 0) return false;
  const cell = brect.width / SIZE;
  const x = brect.left + cell / 2 + pt.c * cell;
  const y = brect.top + cell / 2 + pt.r * cell;
  return x >= rect.left && x <= rect.right && y >= rect.top && y <= rect.bottom;
}

function getDailyGreeting() {
  const h = new Date().getHours();
  if (h >= 5 && h < 11) {
    return pickFresh([
      "早安呀！刚睡醒脑袋还迷糊吧，正好给小鲸练手～",
      "早安！大清早就来找小鲸下棋，挺勤奋嘛～",
      "早上好呀，今天的第一盘棋可别走神哦！",
    ]);
  }
  if (h >= 11 && h < 18) {
    return pickFresh([
      "下午好！摸鱼时间到了，来和小鲸杀两盘吧～",
      "午后容易犯困哦，让小鲸用五连帮你提提神～",
      "来啦？正好小鲸闲着无聊，快开一局！",
    ]);
  }
  if (h >= 18 && h < 23) {
    return pickFresh([
      "晚上好呀！今天也来和小鲸切磋几盘吧～",
      "忙完一天啦？来下盘五子棋放松一下，输了不许气哦～",
      "夜场对弈开始！今晚小鲸可是状态拉满哒～",
    ]);
  }
  return pickFresh([
    "都这么晚了还不睡呀？熬夜下棋可下不过小鲸哦～",
    "深夜修仙局！赢了小鲸才准去睡觉，嘻嘻～",
    "大晚上的偷偷来找小鲸练棋，真拿你没办法～",
  ]);
}

function getAiStreak() {
  let streak = 0; // >0: human win streak, <0: human loss streak
  for (const r of state.records) {
    if (r.mode !== "ai" || r.winner === 0) break;
    const won = r.winner === r.humanPlayer;
    if (streak === 0) streak = won ? 1 : -1;
    else if (won && streak > 0) streak += 1;
    else if (!won && streak < 0) streak -= 1;
    else break;
  }
  return streak;
}

function banterOnAiMove(ev) {
  if (state.mode !== "ai" || !ev) return;
  const tier = getAffinityTier();
  const ply = state.moves.length;
  const prevZone = state.banterZone;
  const prevAdv = state.prevAiAdvantage;
  state.prevAiAdvantage = ev.aiAdvantage;
  const swing = ev.aiAdvantage - prevAdv;

  // High hysteresis thresholds: ignore normal +/-250 tempo oscillations
  let zone = "neutral";
  if (ev.aiState === 1 || ev.aiAdvantage >= 480) zone = "ai_win";
  else if (ev.aiAdvantage >= 280) zone = "ai_lead";
  else if (ev.aiState === -1 || ev.aiAdvantage <= -480) zone = "human_win";
  else if (ev.aiAdvantage <= -280) zone = "human_lead";
  if (zone === "ai_win") state.aiWasWinning = true;
  if (zone === "human_win") state.humanWasWinning = true;

  // Only treat as true dramatic reversal when swing is huge (>= 420) or hard forced-state flips
  const reversedToHuman = (prevZone === "ai_win" || prevZone === "ai_lead")
    && (zone === "human_lead" || zone === "human_win")
    && (swing <= -420 || ev.aiState === -1);
  const reversedToAi = (prevZone === "human_win" || prevZone === "human_lead")
    && (zone === "ai_lead" || zone === "ai_win")
    && (swing >= 420 || ev.aiState === 1);

  if (reversedToHuman) {
    state.banterZone = zone;
    state.banterStage = 1;
    state.lastBanterPly = ply;
    if (state.sceneGame) { state.sceneGame.hadReversal = true; state.sceneGame.reversalStep = ply; }
    const lines = tier.lv <= 2
      ? [
          "等等！！刚才明明是小鲸占优，你怎么突然掏出这一手？！",
          "唔哇！不可能！杂鱼居然把局势翻过来了？！",
          "喂！你刚才是在藏拙吗？！这步也太阴险了吧！",
          "可恶…刚才明明稳赢的，怎么一眨眼被你反将一军了！",
          "等、等一下！你是不是偷偷换人下棋了？！",
        ]
      : [
          "哎呀，居然被你一招翻盘了，真有一手嘛…",
          "等等，刚才明明是我占优的，你藏得够深呀！",
          "好家伙，这一手反击直接把天平掰过去了！",
          "呜哇，小鲸大意了，居然被你逮到机会逆转！",
          "这波翻盘太漂亮了，小鲸得收起轻敌的心态啦！",
        ];
    speak(pickFresh(lines), "panic");
    return;
  }

  if (reversedToAi) {
    state.banterZone = zone;
    state.banterStage = 1;
    state.lastBanterPly = ply;
    if (state.sceneGame) { state.sceneGame.hadReversal = true; state.sceneGame.reversalStep = ply; state.sceneGame.lastTauntPly = ply; state.sceneGame.lastTauntKind = "reverse"; }
    const lines = tier.lv <= 2
      ? [
          "哈哈，刚才那步漏防了吧？这波翻盘小鲸笑纳啦～",
          "哎呀呀，大好局面自己送掉咯，杂鱼就是杂鱼呢～",
          "这就叫乐极生悲呀～优势都能下飞，小鲸笑出声了！",
          "抓到致命破绽！谢谢你慷慨送上的大礼包～",
          "刚才还挺嚣张的嘛，现在轮到小鲸反杀咯！",
        ]
      : [
          "抓到破绽啦！这波反击小鲸就不客气收下了～",
          "嘿嘿，刚才你稍微大意了一下哦，局势又回到我这边啦！",
          "逆转成功！棋盘上可一刻都不能松懈呀～",
          "这手反扑够犀利吧？小鲸可不会轻易认输哒！",
          "机会来了！这波风向彻底倒向小鲸这边咯～",
        ];
    speak(pickFresh(lines), "smug");
    return;
  }

  // Cooldown: avoid chattering every move
  const cooldownOk = (ply - state.lastBanterPly) >= 4;

  if (zone !== prevZone) {
    state.banterZone = zone;
    state.banterStage = 1;
    if (zone === "neutral") {
      setPetMood("idle");
      return;
    }
    if (!cooldownOk && ply > 4) {
      return;
    }
  } else {
    // Same zone: advance progressive stage ONLY after cooldown, max 3 stages
    if (zone === "neutral" || state.banterStage >= 3 || (ply - state.lastBanterPly) < 6) {
      return;
    }
    state.banterStage += 1;
  }

  state.lastBanterPly = ply;
  const stg = state.banterStage;
  const low = tier.lv <= 2;
  const high = tier.lv >= 4;

  if (zone === "ai_win" || zone === "ai_lead") {
    const stages = low
      ? [
          [
            "杂鱼~这就顶不住啦？小鲸还没认真呢～",
            "哼哼，这步破绽也太明显了吧～",
            "哎呀，你的防线漏风咯，小鲸要钻进来啦～",
            "就这水平还想赢小鲸？再练两年吧～",
          ],
          [
            "还在挣扎呀？不如早点认输省省脑细胞？",
            "越下越歪了呢杂鱼~看清楚这边这条线没有？",
            "你的棋子全在各自为战哦，小鲸这边早就连成一片啦～",
            "东补西漏的样子好狼狈呀，小鲸都有点于心不忍了呢～",
          ],
          [
            "好啦，准备迎接小鲸的五连吧～",
            "这盘已经彻底没救咯，乖乖投降吧杂鱼~",
            "将军啦！不管堵哪边都是小鲸赢哦～",
            "胜局已定！可以开始想下一盘怎么复仇了～",
          ],
        ]
      : high
      ? [
          [
            "小鲸稍微占优啦，不过你认真看应该还能守住哦～",
            "这步我可要进攻咯，小心防守呀！",
            "嘿嘿，悄悄抢到一点先手，注意看斜线哦～",
            "小鲸找到一个好点，你可别漏防啦！",
          ],
          [
            "局势越来越偏向小鲸了呢，再仔细算算吧～",
            "这波连攻有点凶哦，快想想办法挡住！",
            "压力给到你这边啦，能化解这波攻势吗？",
            "小鲸可不会因为熟就放水哦，接招吧！",
          ],
          [
            "唔…再不防住的话小鲸真要五连啦！",
            "要分胜负了哦，小鲸可不会放水哒～",
            "这波攻势成型啦，准备迎接终局一击吧！",
            "马上就要拿下这盘咯，不过你下得已经很棒啦～",
          ],
        ]
      : [
          [
            "嘿嘿，这步开始小鲸要发力咯～",
            "这招有点犀利吧，看你怎么接！",
            "先手被小鲸抢到手啦，接下来可不好防哦～",
            "这一手落下去，节奏归我管咯！",
          ],
          [
            "局势越来越偏向小鲸啦，你可要顶住哦～",
            "步步紧逼哦，可别漏掉关键防点！",
            "这波攻势连绵不断，感觉你快招架不住了呢～",
            "防守越来越吃力了吧？小鲸还在加速哦！",
          ],
          [
            "这盘差不多要收官啦，准备接绝杀吧～",
            "胜负已分的感觉呢，还有招吗？",
            "四面楚歌啦！这波小鲸稳稳拿捏～",
            "再撑两步也挡不住咯，准备好下一局吧！",
          ],
        ];
    if (state.sceneGame) { state.sceneGame.lastTauntPly = ply; state.sceneGame.lastTauntKind = stg >= 2 ? "taunt" : "boast"; }
    speak(pickFresh(stages[Math.min(stg - 1, 2)]), "smug");
  } else if (zone === "human_win" || zone === "human_lead") {
    const stages = low
      ? [
          [
            "哼，蒙到一步好棋而已，别得意太早哦～",
            "切，居然没掉进陷阱，算你运气好～",
            "只是稍微让你占点便宜，可别飘起来了！",
            "啧，这手有点讨厌啊…你今天吃错药了？",
          ],
          [
            "喂喂！下手这么重真的好吗？小鲸得认真顶住了！",
            "可恶…你今天怎么突然开窍了啊！",
            "别步步紧逼啊！给小鲸留条活路行不行！",
            "呜…这盘怎么这么难缠，你偷偷背棋谱了吧！",
          ],
          [
            "呜哇！！怎么可能被逼到这步啊！刚才那手不算行不行！！",
            "不行不行，输给你太丢鲸脸了！！",
            "救命！防不胜防啊！你别这么凶嘛！！",
            "可恶可恶可恶…小鲸的绝对防线要裂开啦！！",
          ],
        ]
      : [
          [
            "哇，这步下得真漂亮，小鲸有点压力了！",
            "不愧是你，这手反击太犀利啦～",
            "好刁钻的落点！小鲸刚才差点没防住！",
            "你这波节奏带得真好，小鲸得打起十二分精神了！",
          ],
          [
            "呜…一直在被你压着打，小鲸快喘不过气了！",
            "下手好狠呀，我得拼命找防守点了！",
            "这攻势也太密不透风了吧，小鲸汗流浃背啦…",
            "每一步都踩在要害上，你今天状态好可怕！",
          ],
          [
            "要被你杀穿啦！你这家伙棋力什么时候涨这么快的！",
            "唔哇，防不住了防不住了，好厉害…",
            "彻底被你压制住了，小鲸好像找不到解药了呜…",
            "好强！这盘小鲸快要举白旗投降啦…",
          ],
        ];
    if (state.sceneGame && tier.lv >= 3) state.sceneGame.lastPraisePly = ply;
    speak(pickFresh(stages[Math.min(stg - 1, 2)]), "panic");
  }
}

function computeStats() {
  let wins = 0, losses = 0, draws = 0;
  for (const r of state.records) {
    if (r.mode !== "ai") continue;
    if (r.winner === 0) draws += 1;
    else if (r.winner === r.humanPlayer) wins += 1;
    else losses += 1;
  }
  const total = wins + losses + draws;
  const rate = total ? Math.round((wins / total) * 100) : 0;
  return { wins, losses, draws, total, rate };
}

function gameResultText() {
  if (state.winner === null) {
    if (!state.started) return "点击下方「开始」开局";
    if (state.pendingRequest) {
      if (state.pendingRequest.type === "undo") return "小鲸想悔棋，等你回应…";
      if (state.pendingRequest.type === "resign") return "小鲸想认输，等你回应…";
      return "小鲸提议和棋，等你回应…";
    }
    if (state.busy) {
      if (Date.now() < state.dizzyHoldUntil) return "小鲸被你甩晕了，缓神中…";
      const base = state.analyzing ? "小鲸正在分析…" : state.mode === "ai" ? "小鲸思考中…" : "分析中…";
      return state.thinkingSeconds >= 2 ? `${base} (${state.thinkingSeconds}s)` : base;
    }
    if (state.mode === "ai") return state.current === state.human ? "轮到你落子" : "小鲸思考中…";
    return `轮到${playerName(state.current)}方落子`;
  }
  if (state.winner === 0) return "和棋";
  if (state.mode === "ai") return state.winner === state.human ? "你赢了" : "你输了";
  return state.winner === 1 ? "黑方胜" : "白方胜";
}

function gameResultClass() {
  if (state.winner === null || state.winner === 0) return "";
  if (state.mode === "ai") return state.winner === state.human ? "is-win" : "is-loss";
  return "";
}

function recordOutcome(record) {
  if (record.winner === 0) return { tag: "和", cls: "draw" };
  if (record.mode === "ai") {
    return record.winner === record.humanPlayer ? { tag: "胜", cls: "win" } : { tag: "负", cls: "loss" };
  }
  return record.winner === 1 ? { tag: "黑", cls: "win" } : { tag: "白", cls: "draw" };
}

function formatShortTime(ts) {
  const d = new Date(ts);
  const pad = (n) => String(n).padStart(2, "0");
  return `${pad(d.getMonth() + 1)}-${pad(d.getDate())} ${pad(d.getHours())}:${pad(d.getMinutes())}`;
}

function escapeHtml(v) {
  return String(v).replace(/[&<>"']/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" })[c]);
}

function parseMoves(moves) {
  return Array.isArray(moves)
    ? moves.map((m) => ({ r: Number(m.r), c: Number(m.c), player: Number(m.player) }))
    : [];
}

function parsePoint(v) {
  if (Array.isArray(v) && v.length >= 2) return { r: Number(v[0]), c: Number(v[1]) };
  if (v && Number.isInteger(v.r) && Number.isInteger(v.c)) return { r: v.r, c: v.c };
  return null;
}

const samePointLocal = (a, b) => Boolean(a && b && a.r === b.r && a.c === b.c);

function freshGameTracker(epoch, enabled) {
  return {
    epoch,
    learningEligible: enabled !== false,
    hadUndo: false,
    endedByResign: false,
    abnormal: false,
    settled: false,
    assistAdvisedPly: null,
    assistRoundPending: false,
    bookExploreCount: 0,
    pDelta: 0,
    missedDelta: 0,
    events: [],
    tracking: createSustainedTracking(),
    snapshots: [],
  };
}

function memoryLearningActive() {
  const tracker = state.gameTracker;
  return Boolean(
    state.memoryEnabled
    && tracker
    && tracker.learningEligible
    && tracker.epoch === state.memoryEpoch
    && state.mode === "ai"
    && state.started
    && !tracker.abnormal
    && !tracker.settled
  );
}

function invalidateCurrentGameMemory() {
  matchScenes = new MatchScenes();
  state.memoryEpoch += 1;
  const tracker = state.gameTracker;
  if (!tracker) return;
  tracker.epoch = state.memoryEpoch;
  tracker.learningEligible = false;
  tracker.settled = true;
  tracker.pDelta = 0;
  tracker.missedDelta = 0;
  tracker.events = [];
  tracker.snapshots = [];
  tracker.tracking = createSustainedTracking();
  tracker.assistAdvisedPly = null;
  tracker.assistRoundPending = false;
}

function markGameMemoryAbnormal() {
  if (state.gameTracker) state.gameTracker.abnormal = true;
}

function rollbackGameMemory(newMovesLength) {
  matchScenes.rewind(newMovesLength);
  const tracker = state.gameTracker;
  if (!tracker) return;
  if (tracker.adoptedPly > newMovesLength) tracker.adoptedPly = null;
  tracker.snapshots = truncateOpeningSnapshots(tracker.snapshots, newMovesLength);
  const rolled = rollbackTrackerEvents(tracker.events, createSustainedTracking(), newMovesLength);
  tracker.events = rolled.events;
  tracker.pDelta = rolled.pDelta;
  tracker.missedDelta = rolled.missedDelta;
  tracker.tracking = rolled.tracking;
  tracker.assistAdvisedPly = null;
  tracker.assistRoundPending = false;
}

function recordTrackerEvent(kind, basePly, delta, missedDelta, trackingAfter, label = "") {
  const tracker = state.gameTracker;
  if (!tracker) return;
  tracker.events = tracker.events.filter((event) => !(event && event.kind === kind && event.basePly === basePly));
  const event = {
    kind,
    basePly,
    delta: Number(delta) || 0,
    missedDelta: Math.max(0, Number(missedDelta) || 0),
    trackingAfter: { ...createSustainedTracking(), ...(trackingAfter || {}) },
    label,
  };
  tracker.events.push(event);
  let p = 0;
  let m = 0;
  for (const item of tracker.events) {
    p += Number(item.delta) || 0;
    m += Math.max(0, Number(item.missedDelta) || 0);
  }
  tracker.pDelta = p;
  tracker.missedDelta = m;
  tracker.tracking = { ...createSustainedTracking(), ...(trackingAfter || {}) };
}

function addOpeningSnapshot(ply, move, previousMoves, source, forced) {
  const tracker = state.gameTracker;
  if (forced || !tracker || !memoryLearningActive()) return;
  if (!Number.isInteger(ply) || ply < 2 || ply > 10) return;
  if (!move || !Number.isInteger(move.r) || !Number.isInteger(move.c)) return;
  const key = canonicalOpeningKey(previousMoves, { r: move.r, c: move.c, player: move.player }, SIZE);
  tracker.snapshots = tracker.snapshots.filter((snap) => snap && snap.ply !== ply && snap.ply < ply);
  tracker.snapshots.push({ ply, key, source, forced: Boolean(forced) });
  tracker.snapshots.sort((a, b) => a.ply - b.ply);
}

function isAiOpeningForced(ev, previousMoves, playedPoint, aiPlayer) {
  if (previousMoves.length >= 10 || ev?.noAlternative || !ev?.allCandidatesChecked || ev.ranked.some(row => !row.score_complete)) return true;
  if (ev.openingSource !== "book" && ev.ranked.length < 2) return true;
  const humanPlayer = aiPlayer === 1 ? 2 : 1;
  const ownWins = immediateFivePoints(previousMoves, aiPlayer, SIZE);
  if (ownWins.some((p) => samePointLocal(p, playedPoint))) return true;
  const oppWins = immediateFivePoints(previousMoves, humanPlayer, SIZE);
  if (oppWins.some((p) => samePointLocal(p, playedPoint))) return true;
  const top = ev?.ranked?.[0];
  if (top && top.state === 1) return true;
  return false;
}

function isMemoryChoiceProtected(ev, previousMoves, moverPlayer, requireComplete = true) {
  if (!ev.allCandidatesChecked || !samePointLocal(ev.move, parsePoint(ev.ranked[0]?.move ?? ev.ranked[0])) ||
      ev.ranked.some(row => row.score_complete !== true || ![-2,-1,0,1,2].includes(row.state))) return true;
  return shouldProtectMemoryChoice({
    move: ev?.move,
    hasValidScore: ev?.hasValidScore === true,
    noAlternative: ev?.noAlternative === true,
    allCandidatesChecked: ev?.allCandidatesChecked === true,
    ranked: ev?.ranked || [],
    previousMoves,
    moverPlayer,
    requireComplete,
    size: SIZE,
  });
}

function rerankEvWithMemory(ev, previousMoves, moverPlayer) {
  if (!ev?.move || !Array.isArray(ev.ranked) || ev.ranked.length < 2) return ev;
  const entries = state.memory?.entries || {};
  const candidates = [];
  for (const item of ev.ranked) {
    const pt = parsePoint(item?.move ?? item);
    if (!pt) return ev;
    candidates.push({
      r: pt.r,
      c: pt.c,
      score: item?.score,
      state: item?.state,
    });
  }
  const biasForPoint = (pt) => {
    const key = canonicalOpeningKey(previousMoves, { r: pt.r, c: pt.c, player: moverPlayer }, SIZE);
    return openingEntryBias(entries[key], state.memory.lastGameId);
  };
  const result = rerankCandidatesByMemory({
    candidates,
    originalPoint: ev.move,
    biasForPoint,
    allCandidatesChecked: ev.allCandidatesChecked === true,
    protectedChoice: false,
  });
  if (!result.changed || !result.move) return ev;
  return {
    ...ev,
    move: { r: result.move.r, c: result.move.c },
    coord: coordText(result.move),
    memoryAdjusted: true,
  };
}

async function exploreBookOpening(ev, gen, previousMoves, moverPlayer, ply) {
  const tracker = state.gameTracker;
  if (!tracker || !ev?.move || state.mode !== "ai") return ev;
  const entries = state.memory?.entries || {};
  const original = ev.move;
  const originalKey = canonicalOpeningKey(previousMoves, { r: original.r, c: original.c, player: moverPlayer }, SIZE);
  const originalBias = openingEntryBias(entries[originalKey], state.memory.lastGameId);
  const originalTop = ev.ranked && ev.ranked.length === 1 ? ev.ranked[0] : null;
  const originalScore = originalTop ? originalTop.score : NaN;
  const originalState = originalTop ? originalTop.state : undefined;
  if (!shouldAttemptBookExplore({
    ply,
    openingSource: ev.openingSource,
    rankedCount: Array.isArray(ev.ranked) ? ev.ranked.length : 0,
    bias: originalBias,
  })) return ev;
  if (tracker.bookExploreCount >= 2) return ev;
  const probability = bookExploreProbability(originalBias);
  if (!(Math.random() < probability)) return ev;
  tracker.bookExploreCount += 1;
  const epochAt = state.memoryEpoch;
  const movesLengthAt = state.moves.length;
  try {
    const altRes = await call("analyze", {
      player: moverPlayer,
      forbiddenRootMove: [original.r, original.c],
      tempScale: 1,
    });
    if (state.gameGen !== gen) return null;
    if (!state.memoryEnabled || state.memoryEpoch !== epochAt || state.gameTracker !== tracker || !tracker.learningEligible) return ev;
    if (state.moves.length !== movesLengthAt || state.winner !== null || state.current !== moverPlayer) return null;
    const altEv = evalFromAnalyze(altRes, moverPlayer);
    if (!altEv.move || isMemoryChoiceProtected(altEv, previousMoves, moverPlayer)) return ev;
    if (samePointLocal(altEv.move, original)) return ev;
    const altTop = altEv.ranked && altEv.ranked.length ? altEv.ranked[0] : null;
    const altScore = altTop ? altTop.score : NaN;
    const altState = altTop ? altTop.state : undefined;
    const altKey = canonicalOpeningKey(previousMoves, { r: altEv.move.r, c: altEv.move.c, player: moverPlayer }, SIZE);
    const altBias = openingEntryBias(entries[altKey], state.memory.lastGameId);
    if (!canBookExploreCompare({
      originalState,
      alternativeState: altState,
      originalScore,
      alternativeScore: altScore,
      originalBias,
      alternativeBias: altBias,
    })) return ev;
    return {
      ...ev,
      move: { r: altEv.move.r, c: altEv.move.c },
      coord: coordText(altEv.move),
      memoryAdjusted: true,
    };
  } catch (_) {
    return ev;
  }
}

function settleGameMemory({ outcome, endedByResign = false }) {
  const tracker = state.gameTracker;
  if (!tracker || tracker.settled) return;
  tracker.settled = true;
  if (!state.memoryEnabled || !tracker.learningEligible || tracker.epoch !== state.memoryEpoch) return;
  if (state.mode !== "ai" || !state.started) return;
  if (tracker.abnormal) return;
  if (endedByResign && state.moves.length < XIAOJING_RULES.shortResignThresholdPly) return;
  const moves = state.moves.map(({ r, c, player }) => ({ r, c, player }));
  const next = settleMemoryGame(state.memory, {
    mode: state.mode,
    valid: true,
    outcome,
    pDelta: tracker.pDelta,
    missedDelta: tracker.missedDelta,
    firstPly: tracker.tracking.firstStartPly,
    lastPly: tracker.tracking.finalStartPly,
    hadUndo: tracker.hadUndo,
    endedByResign,
    adoptedAssist: tracker.adoptedPly != null,
    snapshots: tracker.snapshots.map((snap) => ({ ...snap })),
    moves,
  });
  state.memory = next;
  saveMemoryState(next).catch(() => {});
}

async function start() {
  try {
    const [records, memory] = await Promise.all([
      call("read_records"),
      loadMemoryState().catch(() => createMemoryState()),
    ]);
    state.records = records;
    state.memory = memory;
    await resetMatch(true);
    state.petPlayClockAt = Date.now();
    state.petMidnightDay = todayStr();
    scheduleG09();
    const launchKey = petEvents.noteLaunch();
    const launchPlayed = launchKey ? scene(launchKey, "idle", { turnId: "launch" }) : false;
    const day = todayStr();
    if (state.affinity.lastGreetDay !== day) {
      state.affinity.lastGreetDay = day;
      addAffinity(1);
      if (!launchPlayed) speak(getDailyGreeting(), "idle", 4600);
    }
  } catch (err) {
    state.error = String(err);
    render();
  }
}

function petTick() {
  const now = Date.now();
  if (state.petPlayClockAt) {
    if (state.started && state.page === "game" && state.winner === null && !document.hidden && !state.replay) {
      const delta = now - state.petPlayClockAt;
      if (delta > 0 && delta < 120000) {
        if (petEvents.notePlayMs(delta)) {
          sceneWithFallback("G05A", "G05", "idle", { turnId: `g05-${Math.floor(now / 60000)}` });
        }
      }
    }
    state.petPlayClockAt = now;
  }
  const day = todayStr();
  if (state.started && state.mode === "ai" && state.winner === null && state.petMidnightDay && state.petMidnightDay !== day) {
    state.petMidnightDay = day;
    sceneWithFallback("G05B", "G05", "idle", { turnId: `g05-mid-${state.gameGen}` });
  } else if (!state.started) {
    state.petMidnightDay = day;
  }
}
setInterval(petTick, 30000);

async function resetMatch(silent = false, stayOnPage = false) {
  matchScenes = new MatchScenes();
  const cancelActiveSearch = (state.analyzeInFlight.get(state.gameGen) || 0) > 0;
  const gen = ++state.gameGen;
  if (cancelActiveSearch) call("cancel_search").catch(() => {});
  state.analysisSeq += 1;
  state.analyzing = false;
  state.busy = false;
  state.thinkingSeconds = 0;
  state.needsEngineReset = true;
  state.error = null;
  state.moves = [];
  state.current = 1;
  state.winner = null;
  state.started = false;
  state.preStartClicks = 0;
  state.suggestion = null;
  state.lastEval = null;
  state.prevAiAdvantage = 0;
  state.prevAiTurn = null;
  state.aiFlatStreak = 0;
  state.undoCount = 0;
  state.consecutiveDrawOffers = 0;
  state.usedAssistInPvE = false;
  state.endRewardSettled = false;
  state.proactiveRolled = { undo: false, resign: false, draw: false };
  state.proactiveUsed = { undo: false, draw: false };
  state.pendingRequest = null;
  state.gameTracker = freshGameTracker(state.memoryEpoch, state.memoryEnabled);
  state.banterZone = "neutral";
  state.banterStage = 0;
  state.lastBanterPly = -10;
  state.thinkHarassedPoke = false;
  state.thinkHarassedDizzy = false;
  state.thinkPokeCount = 0;
  state.dizzyHoldUntil = 0;
  state.fastMoveStreak = 0;
  state.fastMoveTeased = false;
  state.offBookTeased = false;
  state.marathonTeased = false;
  state.assistAnalyzeCount = 0;
  state.adoptedAssistCount = 0;
  state.aiWasWinning = false;
  state.humanWasWinning = false;
  state.preserveSpeechOnce = false;
  state.petMenuOpen = false;
  state.sceneGame = freshSceneGame();
  petEvents.resetGame(gen);
  clearPlayerIdleReminder();
  clearThinkMood();
  clearSpeech();
  setPetMood("idle");
  clearPetG09Timers();
  if (state.petPlayClockAt) {
    petEvents.notePlayMs(Date.now() - state.petPlayClockAt);
    state.petPlayClockAt = Date.now();
  }
  if (!stayOnPage) state.page = "game";
  render();
  if (!silent) scheduleG09();

}

async function startMatch() {
  if (state.busy || state.started || state.winner !== null) return;
  if (state.needsEngineReset) {
    const gen = state.gameGen;
    state.busy = true;
    render();
    await call("reset", { humanPlayer: state.human });
    if (state.gameGen !== gen) return;
    state.busy = false;
    state.needsEngineReset = false;
  }
  state.started = true;
  state.preStartClicks = 0;
  if (!state.gameTracker || state.gameTracker.epoch !== state.memoryEpoch || state.gameTracker.settled) {
    state.gameTracker = freshGameTracker(state.memoryEpoch, state.memoryEnabled);
  }
  render();
  if (state.mode === "ai" && state.human === 2) {
    await triggerAiMove();
    return;
  }
  if (state.mode === "ai") {
    const tier = getAffinityTier();
    const streak = getAiStreak();
    const hist = petEvents.getHistory();
    const prevEnd = hist.lastGameEnd;
    if (prevEnd && prevEnd.mode === "ai" && Date.now() - prevEnd.at < 30000 && Math.abs(streak) < 3) {
      const rematchKey = prevEnd.outcome === "human_loss" ? "G11A" : prevEnd.outcome === "human_win" ? "G11B" : null;
      hist.lastGameEnd = null;
      petEvents.saveHistory();
      if (rematchKey && scene(rematchKey, "smug", { turnId: `g11-${state.gameGen}` })) return;
    }
    if (streak <= -3) {
      const n = Math.abs(streak);
      speak(pickFresh(tier.lv <= 2
        ? [
            `都 ${n} 连败了还敢来找虐呀杂鱼~？勇气可嘉呢～`,
            `${n} 连败达成！这是要冲击十连跪吗？嘻嘻～`,
            `连输 ${n} 盘还不服气呢，来吧，小鲸继续陪你练！`,
          ]
        : [
            `已经 ${n} 连败啦，这局可要认真破冰哦！`,
            `连输 ${n} 局啦，深呼吸调整一下节奏，小鲸等你翻身！`,
            `别灰心呀，第 ${n + 1} 盘说不定就能拿下小鲸了呢～`,
          ]), "smug");
    } else if (streak >= 3) {
      speak(pickFresh([
        `连赢小鲸 ${streak} 局太嚣张了吧！这盘我绝对不留手！`,
        `可恶…都被你 ${streak} 连胜了，小鲸这次要开全功率！`,
        `再让你连胜下去小鲸面子往哪搁呀！这局必须终结你！`,
      ]), "panic");
    } else if (tier.lv <= 2) {
      speak(pickFresh([
        "新局开始！快落子吧，让小鲸看看你的水平～",
        "又来挑战小鲸啦？这次能撑过二十手吗杂鱼~？",
        "棋盘摆好咯，请先出招吧，别开局就送破绽哦～",
        "哼哼，新的一盘！做好被小鲸拿捏的准备了吗？",
      ]), "smug");
    } else if (tier.lv >= 4) {
      speak(pickFresh([
        "新局开始啦，这次小鲸也会全力陪你下哦～",
        "来吧！每次跟你下棋都特别有意思呢～",
        "棋盘清空咯，这盘我们好好大战三百回合！",
        "准备好啦，请先落子吧，小鲸随时奉陪～",
      ]), "idle");
    } else {
      speak(pickFresh([
        "新局开始，请先落子吧，小鲸奉陪到底！",
        "重新开盘！这次可别再用上一局的套路咯～",
        "来吧，让小鲸看看你这局准备怎么开局！",
        "棋盘已就位，输赢各凭本事哦～",
      ]), "idle");
    }
  }
}

function render() {
  document.documentElement.dataset.theme = state.dark ? "dark" : "light";
  if (state.page === "records") renderRecords();
  else if (state.page === "settings") renderSettings();
  else if (state.page === "replay") renderReplay();
  else renderGame();
  renderPet();
}

let mainBoardChromeHeight = null;

function syncBoardSize() {
  let side = null;
  if (state.page === "game") {
    const stage = app.querySelector(".board-stage");
    if (stage) {
      const rect = stage.getBoundingClientRect();
      const style = getComputedStyle(stage);
      const contentWidth = rect.width - parseFloat(style.paddingLeft) - parseFloat(style.paddingRight);
      const contentHeight = rect.height - parseFloat(style.paddingTop) - parseFloat(style.paddingBottom);
      if (contentWidth > 0 && contentHeight > 0) {
        mainBoardChromeHeight = window.innerHeight - contentHeight;
        side = Math.min(contentWidth, contentHeight);
      }
    }
  }
  if (side === null) {
    const mainContentWidth = Math.min(window.innerWidth, 720) - 48;
    const chromeHeight = mainBoardChromeHeight ?? 247;
    side = Math.min(mainContentWidth, window.innerHeight - chromeHeight);
  }
  side = Math.max(0, Math.round(side * 100) / 100);
  document.documentElement.style.setProperty("--game-board-size", `${side}px`);
}

function renderGame() {
  const stats = computeStats();
  const sideLabel = state.mode === "ai" ? `你执${playerName(state.human)}` : `${playerName(state.current)}方落子`;
  const modePill = state.mode === "ai" ? "人机对弈" : "人人对弈";
  const moveNum = state.winner !== null ? state.moves.length : state.moves.length + 1;
  const canPlay = state.started && (!state.busy || state.analyzing) && !state.pendingRequest && state.winner === null && (state.mode !== "ai" || state.current === state.human);

  app.innerHTML = `
    <div class="shell">
      <header class="topbar">
        <div class="topbar-left">
          <div class="app-title">棋逢小鲸</div>
        </div>
        <div class="topbar-actions">
          <button class="text-btn" data-action="records">记忆</button>
          <button class="text-btn" data-action="settings">设置</button>
        </div>
      </header>

      <div class="card status-card">
        <div class="status-main">
          <div class="move-count">第 ${moveNum} 手</div>
          <div class="status-sub ${gameResultClass()}">${gameResultText()}</div>
        </div>
        <div class="status-pills">
          ${state.mode === "ai"
            ? `<button class="pill pill-btn" data-action="toggle-side" title="点击切换执黑 / 执白（开新局）" ${state.busy ? "disabled" : ""}>${sideLabel} ⇄</button>`
            : `<span class="pill">${sideLabel}</span>`}
          <button class="pill pill-gold pill-btn" data-action="toggle-mode" title="点击切换人机 / 人人对弈（开新局）" ${state.busy ? "disabled" : ""}>${modePill} ⇄</button>
        </div>
      </div>

      <section class="board-stage">
        <div class="board-box">
          <canvas id="board" class="${canPlay ? "" : "readonly"}"></canvas>
        </div>
      </section>

      <footer class="bottom-dock">
        <div class="stats-line">你的战绩 ${stats.wins}胜 ${stats.losses}负 ${stats.draws}平 · 胜率 ${stats.rate}%</div>
        <div class="bottom-bar">
          <button class="bottom-btn" data-action="undo" ${!state.moves.length || state.busy || state.pendingRequest || state.winner !== null ? "disabled" : ""}>悔棋</button>
          <button class="bottom-btn" data-action="resign" ${!state.moves.length || state.busy || state.pendingRequest || state.winner !== null ? "disabled" : ""}>认输</button>
          <button class="bottom-btn bottom-btn-start" data-action="start" ${state.started || state.busy || state.winner !== null ? "disabled" : ""}>开始</button>
          <button class="bottom-btn" data-action="draw" ${!state.moves.length || state.busy || state.pendingRequest || state.winner !== null ? "disabled" : ""}>求和</button>
          <button class="bottom-btn" data-action="new">新局</button>
        </div>
      </footer>

      ${state.error ? `<div class="toast"><span>${escapeHtml(state.error)}</span><button data-action="dismiss">×</button></div>` : ""}
    </div>
  `;

  syncBoardSize();
  paintBoard(state.moves, state.suggestion, state.showNumbers);
  bindEvents();
}

function renderRecords() {
  const stats = computeStats();
  const tier = getAffinityTier();
  app.innerHTML = `
    <div class="shell">
      <header class="topbar">
        <div class="topbar-left">
          <button class="text-btn" data-action="back">返回</button>
          <div class="app-title">对局记忆</div>
        </div>
        <div class="topbar-actions">
          <button class="text-btn" data-action="settings">设置</button>
        </div>
      </header>

      <div class="page-scroll">
        <div class="card">
          <div class="card-title">你的战绩</div>
          <div class="stats-grid">
            <div><div class="stat-num win">${stats.wins}</div><div class="stat-label">胜</div></div>
            <div><div class="stat-num loss">${stats.losses}</div><div class="stat-label">负</div></div>
            <div><div class="stat-num draw">${stats.draws}</div><div class="stat-label">和</div></div>
          </div>
          <div class="stats-foot">共 ${stats.total} 局 · 胜率 ${stats.rate}%</div>
        </div>

        <div class="card">
          <div class="card-title">与小鲸的关系</div>
          <div class="affinity-strip">
            <div class="affinity-top">
              <span class="affinity-rank">Lv.${tier.lv} ${tier.name}</span>
              <span class="affinity-num">好感度 ${tier.points} / 100</span>
            </div>
            <div class="affinity-track">
              <div class="affinity-fill" style="width:${tier.points}%"></div>
            </div>
          </div>
        </div>

        <div class="card">
          <div class="card-title">最近对局（点击可看完整棋谱复盘）</div>
          ${state.records.length ? `
            <div class="record-list">
              ${state.records.map((rec) => {
                const out = recordOutcome(rec);
                const role = rec.mode === "ai" ? `你执${playerName(rec.humanPlayer)}` : "人人对弈";
                return `
                  <button class="record-row" data-record="${escapeHtml(rec.id)}">
                    <span class="record-left">
                      <span class="record-badge ${out.cls}">${out.tag}</span>
                      <span class="record-desc">${role} · ${rec.totalMoves} 手</span>
                    </span>
                    <span class="record-time">${formatShortTime(rec.at)}</span>
                  </button>
                `;
              }).join("")}
            </div>
          ` : `<div class="empty-hint">暂无对局记录，完成一局后会自动保存完整棋谱。</div>`}
        </div>
      </div>
      ${state.settingsNotice ? `<div class="toast"><span>${escapeHtml(state.settingsNotice)}</span><button data-action="dismiss">×</button></div>` : ""}
    </div>
  `;
  bindEvents();
}

function renderSettings() {
  app.innerHTML = `
    <div class="shell">
      <header class="topbar">
        <div class="topbar-left">
          <button class="text-btn" data-action="back">返回</button>
          <div class="app-title">设置</div>
        </div>
        <div class="topbar-actions">
          <button class="text-btn" data-action="records">记忆</button>
        </div>
      </header>

      <div class="page-scroll">
        <div class="card">
          <div class="card-title">对局设置（切换后自动开新局）</div>
          <div class="setting-row">
            <div class="setting-info">
              <div class="setting-name">对弈模式</div>
              <div class="setting-desc">人机默认与小鲸对弈；人人适合现实摆棋配合 AI 辅助</div>
            </div>
            <div class="seg-group">
              <button class="seg-opt ${state.mode === "ai" ? "active" : ""}" data-set-mode="ai">人机对弈</button>
              <button class="seg-opt ${state.mode === "local" ? "active" : ""}" data-set-mode="local">人人对弈</button>
            </div>
          </div>

          <div class="setting-row">
            <div class="setting-info">
              <div class="setting-name">人机执子</div>
              <div class="setting-desc">黑方先行，选白方时小鲸自动先落第一手</div>
            </div>
            <div class="seg-group">
              <button class="seg-opt ${state.human === 1 ? "active" : ""}" data-set-human="1">执黑</button>
              <button class="seg-opt ${state.human === 2 ? "active" : ""}" data-set-human="2">执白</button>
            </div>
          </div>
        </div>

        <div class="card">
          <div class="card-title">棋盘与音效</div>
          <div class="setting-row">
            <div class="setting-info">
              <div class="setting-name">界面主题</div>
              <div class="setting-desc">暖米白日间配色或深色护眼模式</div>
            </div>
            <div class="seg-group">
              <button class="seg-opt ${!state.dark ? "active" : ""}" data-set-dark="0">浅色</button>
              <button class="seg-opt ${state.dark ? "active" : ""}" data-set-dark="1">深色</button>
            </div>
          </div>

          <div class="setting-row">
            <div class="setting-info">
              <div class="setting-name">棋盘风格</div>
              <div class="setting-desc">切换棋盘木纹与配色氛围</div>
            </div>
            <div class="seg-group">
              <button class="seg-opt ${state.boardTheme === "wood" ? "active" : ""}" data-set-board="wood">暖木</button>
              <button class="seg-opt ${state.boardTheme === "walnut" ? "active" : ""}" data-set-board="walnut">胡桃</button>
              <button class="seg-opt ${state.boardTheme === "bamboo" ? "active" : ""}" data-set-board="bamboo">竹青</button>
            </div>
          </div>

          <div class="setting-row">
            <div class="setting-info">
              <div class="setting-name">棋盘坐标标尺</div>
              <div class="setting-desc">在棋盘边缘显示 A–O / 1–15 坐标，方便对照 AI 推荐点</div>
            </div>
            <div class="seg-group">
              <button class="seg-opt ${!state.showCoords ? "active" : ""}" data-set-coords="0">关闭</button>
              <button class="seg-opt ${state.showCoords ? "active" : ""}" data-set-coords="1">显示</button>
            </div>
          </div>

          <div class="setting-row">
            <div class="setting-info">
              <div class="setting-name">对局显示手数</div>
              <div class="setting-desc">关闭时棋盘更清爽，仅最后一手标红点（复盘始终显示手数）</div>
            </div>
            <div class="seg-group">
              <button class="seg-opt ${!state.showNumbers ? "active" : ""}" data-set-nums="0">关闭</button>
              <button class="seg-opt ${state.showNumbers ? "active" : ""}" data-set-nums="1">显示</button>
            </div>
          </div>

          <div class="setting-row">
            <div class="setting-info">
              <div class="setting-name">落子音效</div>
              <div class="setting-desc">落子时播放轻脆木质音效</div>
            </div>
            <div class="seg-group">
              <button class="seg-opt ${state.soundEnabled ? "active" : ""}" data-set-sound="1">开启</button>
              <button class="seg-opt ${!state.soundEnabled ? "active" : ""}" data-set-sound="0">静音</button>
            </div>
          </div>
        </div>

        <div class="card">
          <div class="card-title">小鲸互动桌宠</div>
          <div class="setting-row">
            <div class="setting-info">
              <div class="setting-name">显示小鲸桌宠</div>
              <div class="setting-desc">可自由拖拽或贴边收纳，左键戳小鲸，右键打开 AI 辅助菜单</div>
            </div>
            <div class="seg-group">
              <button class="seg-opt ${state.showPet ? "active" : ""}" data-set-pet="1">开启</button>
              <button class="seg-opt ${!state.showPet ? "active" : ""}" data-set-pet="0">隐藏</button>
            </div>
          </div>

          <div class="setting-row">
            <div class="setting-info">
              <div class="setting-name">小鲸对局台词</div>
              <div class="setting-desc">人机对弈中对局面、悔棋、求和给出反应与吐槽</div>
            </div>
            <div class="seg-group">
              <button class="seg-opt ${state.petBanter ? "active" : ""}" data-set-banter="1">开启</button>
              <button class="seg-opt ${!state.petBanter ? "active" : ""}" data-set-banter="0">静音</button>
            </div>
          </div>

          <div class="setting-row">
            <div class="setting-info">
              <div class="setting-name">小鲸主动请求</div>
              <div class="setting-desc">允许小鲸按好感度主动提出悔棋、认输或求和</div>
            </div>
            <div class="seg-group">
              <button class="seg-opt ${state.petProactive ? "active" : ""}" data-set-proactive="1">允许</button>
              <button class="seg-opt ${!state.petProactive ? "active" : ""}" data-set-proactive="0">关闭</button>
            </div>
          </div>

          <div class="setting-row">
            <div class="setting-info">
              <div class="setting-name">小鲸位置归位</div>
              <div class="setting-desc">把悬浮小鲸一键放回窗口右侧边缘</div>
            </div>
            <button class="btn-secondary" data-action="reset-pet-pos">右侧归位</button>
          </div>
        </div>

        <div class="card">
          <div class="card-title">对弈记忆</div>
          <div class="setting-row">
            <div class="setting-info">
              <div class="setting-name">允许小鲸记住我的棋风</div>
              <div class="setting-desc">小鲸会在本机记住人机对弈中的表现，调整前 10 手的选择和认输时机。</div>
            </div>
            <div class="seg-group">
              <button class="seg-opt ${state.memoryEnabled ? "active" : ""}" data-set-memory="1">开启</button>
              <button class="seg-opt ${!state.memoryEnabled ? "active" : ""}" data-set-memory="0">关闭</button>
            </div>
          </div>
          <div class="setting-row">
            <div class="setting-info">
              <div class="setting-name">清除对弈记忆</div>
              <div class="setting-desc">保留好感度和历史棋谱。本局结束后不会重新写入记忆。</div>
            </div>
            <button class="btn-danger ${state.confirmAction === "clear-memory" ? "confirming" : ""}" data-action="clear-memory">${state.confirmAction === "clear-memory" ? "再次点击确认" : "清除对弈记忆"}</button>
          </div>
        </div>

        <div class="card">
          <div class="card-title">数据管理</div>
          <div class="setting-row">
            <div class="setting-info">
              <div class="setting-name">清空历史棋谱</div>
              <div class="setting-desc">删除本地全部 ${state.records.length} 条对局记录与战绩统计（不可恢复）</div>
            </div>
            <button class="btn-danger ${state.confirmAction === "clear-records" ? "confirming" : ""}" data-action="clear-records" ${state.records.length === 0 ? "disabled" : ""}>${state.confirmAction === "clear-records" ? "再次点击确认" : "清空棋谱"}</button>
          </div>

          <div class="setting-row">
            <div class="setting-info">
              <div class="setting-name">重置小鲸好感度</div>
              <div class="setting-desc">将好感度重置为初始 Lv.1（12 分）并清空今日进度</div>
            </div>
            <button class="btn-danger ${state.confirmAction === "reset-affinity" ? "confirming" : ""}" data-action="reset-affinity">${state.confirmAction === "reset-affinity" ? "再次点击确认" : "重置好感"}</button>
          </div>

          <div class="setting-row">
            <div class="setting-info">
              <div class="setting-name">清除全部本地数据</div>
              <div class="setting-desc">同时清空棋谱、好感度与偏好设置，恢复出厂状态</div>
            </div>
            <button class="btn-danger ${state.confirmAction === "reset-all" ? "confirming" : ""}" data-action="reset-all">${state.confirmAction === "reset-all" ? "再次点击确认" : "全部清除"}</button>
          </div>
        </div>

        ${state.settingsNotice ? `<div class="toast"><span>${escapeHtml(state.settingsNotice)}</span><button data-action="dismiss">×</button></div>` : ""}
        <div class="about-foot">棋逢小鲸 v2.0.1 · C++20 纯算法引擎 · MIT 开源</div>
      </div>
    </div>
  `;
  bindEvents();
}

function renderReplay() {
  const rp = state.replay;
  const shown = rp.record.moves.slice(0, rp.step);
  const out = recordOutcome(rp.record);
  const role = rp.record.mode === "ai" ? `你执${playerName(rp.record.humanPlayer)}` : "人人对弈";

  app.innerHTML = `
    <div class="shell wide">
      <header class="topbar">
        <div class="topbar-left">
          <button class="text-btn" data-action="records">返回记忆</button>
          <div class="app-title">棋谱复盘</div>
        </div>
        <div class="topbar-actions">
          <button class="text-btn" data-action="back">回到对局</button>
        </div>
      </header>

      <section class="replay-workspace">
        <div class="board-stage">
          <div class="board-box">
            <canvas id="board" class="readonly"></canvas>
          </div>
        </div>

        <aside class="replay-side">
          <div class="card status-card" style="margin-bottom:0;">
            <div class="status-main">
              <div class="move-count">${rp.step} / ${rp.record.totalMoves} 手</div>
              <div class="status-sub">${role} · ${formatShortTime(rp.record.at)}</div>
            </div>
            <div class="status-pills">
              <span class="pill">${out.tag}</span>
            </div>
          </div>

          <div class="card">
            <input id="move-slider" class="replay-slider" type="range" min="0" max="${rp.record.totalMoves}" value="${rp.step}" />
            <div class="replay-steps">
              <button class="bottom-btn" data-action="first">首步</button>
              <button class="bottom-btn" data-action="prev">上步</button>
              <button class="bottom-btn" data-action="next">下步</button>
              <button class="bottom-btn" data-action="last">末步</button>
            </div>
          </div>

          <div class="card">
            <div class="card-title">着法记录</div>
            <div class="move-log">
              ${rp.record.moves.map((m, idx) => `
                <button class="move-row ${idx + 1 === rp.step ? "active" : ""}" data-step="${idx + 1}">
                  <span>第 ${idx + 1} 手 · ${playerName(m.player)}方</span>
                  <span>${coordText(m)}</span>
                </button>
              `).join("")}
            </div>
          </div>
        </aside>
      </section>

      ${rp.error ? `<div class="toast"><span>${escapeHtml(rp.error)}</span><button data-action="dismiss">×</button></div>` : ""}
    </div>
  `;

  syncBoardSize();
  paintBoard(shown, rp.suggestion, true);
  bindEvents();
}

/* =========================================================
   Whale-Girl Desktop Pet (CrossPet living animations + drag + dock)
   ========================================================= */
function ensurePetPosition() {
  const vw = window.innerWidth;
  const vh = window.innerHeight;
  const pw = 102, ph = 132;
  if (state.petPos.x === null || state.petPos.y === null) {
    state.petPos = { x: vw - pw, y: Math.max(80, Math.round(vh * 0.52)), dock: "right" };
  } else {
    state.petPos.x = Math.max(0, Math.min(vw - pw, state.petPos.x));
    state.petPos.y = Math.max(52, Math.min(vh - ph - 12, state.petPos.y));
    if (state.petPos.dock === "right") state.petPos.x = vw - pw;
    if (state.petPos.dock === "left") state.petPos.x = 0;
  }
}

const PRELOADED_SPRITES = ["whale_idle.png", "whale_think.png", "whale_smug.png", "whale_panic.png", "whale_dizzy.png", "whale_peek.png"].map((name) => {
  const im = new Image();
  im.src = spriteUrl(name);
  if (typeof im.decode === "function") im.decode().catch(() => {});
  return im;
});

function renderPet() {
  let el = document.querySelector("#whale-pet");
  if (!state.showPet || state.page === "records" || state.page === "settings") {
    el?.remove();
    return;
  }
  ensurePetPosition();
  if (!el) {
    el = document.createElement("div");
    el.id = "whale-pet";
    el.innerHTML = `
      <div class="pet-body">
        <div class="pet-shadow"></div>
        <img class="pet-img" alt="小鲸" draggable="false" />
        <div class="think-cloud" style="display:none;"><span class="think-dot"></span><span class="think-dot"></span><span class="think-dot"></span></div>
      </div>
      <div class="pet-overlay"></div>
    `;
    document.body.appendChild(el);
    attachPetDrag(el);
  }
  updatePetDom();
}

function petThinking() {
  return Boolean(state.busy || state.replay?.busy || state.petMood === "think");
}

function pickSpriteFile(isDocked) {
  if (isDocked && !petThinking() && !state.petMenuOpen && !state.pendingRequest && state.petMood === "idle") return "whale_peek.png";
  if (state.petMood === "think") return "whale_think.png";
  if (state.petMood === "smug") return "whale_smug.png";
  if (state.petMood === "panic") return "whale_panic.png";
  if (state.petMood === "dizzy") return "whale_dizzy.png";
  return "whale_idle.png";
}

function updatePetDom() {
  const el = document.querySelector("#whale-pet");
  if (!el) return;
  const vw = window.innerWidth;
  const vh = window.innerHeight;
  const isLeft = state.petPos.x < vw / 2;
  const isNearBottom = state.petPos.y > vh - 310;
  const isDocked = !petThinking() && state.petPos.dock !== "none";
  const spriteFile = pickSpriteFile(isDocked);
  const isPeekSprite = spriteFile === "whale_peek.png";

  const nextClass = "pet-wrap"
    + ` mood-${state.petMood}`
    + (isDocked && state.petPos.dock === "right" ? " docked-right" : "")
    + (isDocked && state.petPos.dock === "left" ? " docked-left" : "")
    + (isLeft ? " on-left" : "")
    + (isNearBottom ? " near-bottom" : "")
    + (state.petMenuOpen ? " menu-open" : "")
    + (el.classList.contains("dragging") ? " dragging" : "");
  if (el.className !== nextClass) el.className = nextClass;
  el.style.left = `${state.petPos.x}px`;
  el.style.top = `${state.petPos.y}px`;

  const img = el.querySelector(".pet-img");
  if (img) {
    img.classList.toggle("side-sprite", isPeekSprite);
    if (isPeekSprite) img.style.transform = "";
    if (img.dataset.sprite !== spriteFile) {
      img.dataset.sprite = spriteFile;
      img.src = spriteUrl(spriteFile);
    }
  }
  const cloud = el.querySelector(".think-cloud");
  if (cloud) {
    cloud.style.display = (state.petMood === "think" && !state.petSpeech && !state.pendingRequest) ? "flex" : "none";
  }

  const tier = getAffinityTier();
  const ev = state.page === "replay" ? state.replay?.evalInfo : state.lastEval;
  const sug = state.page === "replay" ? state.replay?.suggestion : state.suggestion;
  const isBusy = state.page === "replay" ? state.replay?.busy : state.busy;
  const canAccept = state.page === "game" && Boolean(sug) && !isBusy && state.winner === null;

  const overlay = el.querySelector(".pet-overlay");
  if (!overlay) return;
  const nextOverlayHtml = `
    ${state.pendingRequest ? `
      <div class="pet-request-card" id="pet-request-card">
        <span class="pet-request-badge">${state.pendingRequest.type === "undo" ? "小鲸请求悔棋" : state.pendingRequest.type === "resign" ? "小鲸请求认输" : "小鲸提议和棋"}</span>
        <div class="pet-request-text">${escapeHtml(state.pendingRequest.text)}</div>
        <div class="pet-request-actions">
          <button class="btn-primary" data-pet-action="req-accept">${state.pendingRequest.type === "undo" ? "同意悔棋" : state.pendingRequest.type === "resign" ? "接受认输" : "同意和棋"}</button>
          <button class="btn-secondary" data-pet-action="req-reject">${state.pendingRequest.type === "undo" ? "拒绝" : state.pendingRequest.type === "resign" ? "不许投降" : "继续下"}</button>
        </div>
      </div>
    ` : (state.petSpeech ? `<div class="pet-bubble">${escapeHtml(state.petSpeech)}</div>` : "")}
    ${state.petMenuOpen ? `
      <div class="pet-menu" id="pet-menu">
        <div class="pet-menu-head">
          <span class="pet-menu-title">小鲸 AI 辅助</span>
          <button class="pet-menu-close" data-pet-action="close">×</button>
        </div>
        <div class="affinity-strip">
          <div class="affinity-top">
            <span class="affinity-rank">Lv.${tier.lv} ${tier.name}</span>
            <span class="affinity-num">好感 ${tier.points}</span>
          </div>
          <div class="affinity-track">
            <div class="affinity-fill" style="width:${tier.points}%"></div>
          </div>
        </div>
        <div class="eval-box">
          <div class="eval-row">
            <span class="eval-label">AI 落子推荐</span>
            <span class="eval-val">${sug ? coordText(sug) : "未分析"}</span>
          </div>
          <div class="eval-row">
            <span class="eval-label">局面参考分</span>
            <span class="eval-val">${ev ? ev.summary : "--"}</span>
          </div>
          <div class="winbar-track">
            <div class="winbar-black" style="width:${ev ? ev.blackWinRate : 50}%"></div>
            <div class="winbar-white"></div>
          </div>
          <div class="winbar-labels">
            <span>黑方估计 ${ev ? ev.blackWinRate : 50}%</span>
            <span>白方估计 ${ev ? ev.whiteWinRate : 50}%</span>
          </div>
        </div>
        <div class="pet-menu-actions">
          <button class="btn-primary" data-pet-action="analyze" ${isBusy || (state.page === "game" && (!state.started || state.winner !== null)) ? "disabled" : ""}>${isBusy ? "分析中…" : "落子分析"}</button>
          ${state.page === "game" ? `<button class="btn-secondary" data-pet-action="accept" ${canAccept ? "" : "disabled"}>采纳落子</button>` : ""}
        </div>
      </div>
    ` : ""}
  `;
  if (overlay.dataset.html !== nextOverlayHtml) {
    overlay.dataset.html = nextOverlayHtml;
    overlay.innerHTML = nextOverlayHtml;
    overlay.querySelectorAll("[data-pet-action]").forEach((btn) => {
      btn.addEventListener("pointerdown", (e) => e.stopPropagation());
      btn.addEventListener("click", (e) => {
        e.stopPropagation();
        const act = btn.dataset.petAction;
        if (act === "close") { state.petMenuOpen = false; updatePetDom(); }
        else if (act === "analyze") { state.page === "replay" ? analyzeReplay() : analyzeCurrent(); }
        else if (act === "accept") { if (state.suggestion) { state.petMenuOpen = false; playMove(state.suggestion, true); } }
        else if (act === "req-accept") { respondProactiveRequest(true); }
        else if (act === "req-reject") { respondProactiveRequest(false); }
      });
    });
  }
}

function attachPetDrag(el) {
  let dragging = false;
  let moved = false;
  let startX = 0, startY = 0, origX = 0, origY = 0, lastX = 0, lastY = 0;
  let lastDir = 0;
  let dirDist = 0;
  let lastDirChangeAt = 0;
  let shakeCount = 0;
  let dizzyTriggered = false;
  let pokeCount = 0;

  // 60fps spring-pendulum physics state for dragging & settling
  let angle = 0;
  let angVel = 0;
  let stretch = 0;
  let stretchVel = 0;
  let rafId = null;

  function applyPhysicsTransform() {
    const img = el.querySelector(".pet-img");
    if (!img || img.classList.contains("side-sprite")) return;
    const sx = (1 - stretch * 0.55).toFixed(4);
    const sy = (1 + stretch).toFixed(4);
    img.style.transform = `rotate(${angle.toFixed(2)}deg) scale(${sx}, ${sy})`;
  }

  function stepPhysics() {
    // Damped spring pendulum toward upright (0 deg) and neutral scale (0)
    const stiffness = dragging ? 0.14 : 0.18;
    const damping = dragging ? 0.80 : 0.78;
    angVel = (angVel - angle * stiffness) * damping;
    angle = Math.max(-28, Math.min(28, angle + angVel));

    stretchVel = (stretchVel - stretch * 0.22) * 0.76;
    stretch = Math.max(-0.10, Math.min(0.12, stretch + stretchVel));

    applyPhysicsTransform();

    if (dragging || Math.abs(angle) > 0.15 || Math.abs(angVel) > 0.12 || Math.abs(stretch) > 0.003) {
      rafId = requestAnimationFrame(stepPhysics);
    } else {
      rafId = null;
      angle = 0;
      angVel = 0;
      stretch = 0;
      stretchVel = 0;
      const img = el.querySelector(".pet-img");
      if (img && !img.classList.contains("side-sprite")) img.style.transform = "";
    }
  }

  function startPhysics() {
    if (!rafId) rafId = requestAnimationFrame(stepPhysics);
  }

  // Right-click opens/toggles AI Assist menu with disdainful banter in PvE
  el.addEventListener("contextmenu", (e) => {
    if (e.target.closest("#pet-menu, #pet-request-card")) return;
    e.preventDefault();
    e.stopPropagation();
    if (state.pendingRequest) return;
    state.petMenuOpen = !state.petMenuOpen;
    if (state.petMenuOpen) beginPetInteraction();
    state.petLastActiveAt = Date.now();
    const sg = state.sceneGame;
    if (sg) {
      sg.menuToggleCount = (sg.menuToggleCount || 0) + 1;
      if (!state.petMenuOpen) {
        if (sg.i01Pending && !sg.menuHadAnalyze) scene("I02", "idle", { turnId: `i02-${Date.now()}` });
        sg.i01Pending = false;
        if (sg.menuToggleCount >= 4) {
          sg.menuToggleCount = 0;
          scene("D08", "smug", { turnId: `d08-${Date.now()}` });
        }
      }
    }
    updatePetDom();
    if (state.petMenuOpen && (state.busy || state.replay?.busy)) {
      speak(pickFresh(["军师在算啦，再等我一下～", "让我把这几手看完嘛！", "别急，马上就好啦。"]), "think", 2200);
    } else if (state.petMenuOpen) {
      const tier = getAffinityTier();
      let menuScenePlayed = false;
      if (sg && state.page === "game" && state.started && state.mode === "ai" && sceneMemoryAllowed() && !sg.i01Shown && Math.random() < (petIsSustainedLosing() ? 0.5 : 0.08)) {
        if (scene("I01", "idle", { turnId: `i01-${Date.now()}` })) {
          sg.i01Shown = true;
          sg.i01Pending = true;
          menuScenePlayed = true;
        }
      }
      if (menuScenePlayed) {
        // I01 已替换面板打开的普通问候，不叠播。
      } else if (state.page === "game" && !state.started) {
        speak(pickFresh(tier.lv <= 2
          ? [
              "还没开局呢就急着开外挂呀？先点下面「开始」再说啦～",
              "棋盘都是空的让我分析啥呀，快点下方「开始」开局吧！",
              "连第一手都还没下就想偷看答案，你也太心急了吧～",
            ]
          : [
              "还没开局呢，军师小鲸现在也没法算呀～先点下面「开始」吧！",
              "棋盘还是空的哦，点下方「开始」开局后再喊我当军师吧～",
              "嘿嘿这么早就找我呀？先点「开始」把第一手摆出来吧～",
            ]), tier.lv <= 2 ? "smug" : "idle", 3800);
      } else if (state.mode === "ai") {
        const lines = tier.lv >= 4
          ? [
              "哼，又要让小鲸自己打自己啊…看在交情份上勉强给你看看！",
              "找对手开小灶什么的，真拿你没办法～",
              "好啦好啦，偷偷给你瞄一眼，不许到处说哦～",
              "也就对你心软啦，换别人小鲸才不搭理呢！",
              "行吧，军师模式临时上线，不过赢了得请小鲸吃小鱼干！",
              "真是个爱偷看答案的家伙呢…呐，自己点分析吧～",
            ]
          : [
              "啧，打不过小鲸就想让小鲸帮着打自己？真是拿你没办法～",
              "让对手当外挂军师，你也真好意思开口哦，哼！",
              "左右互搏有什么意思嘛…行吧，自己看，输了别赖我！",
              "杂鱼~靠自己下不动了吗？这就来抱小鲸大腿啦？",
              "明明是在跟我对弈，还要偷看我的思路，真狡猾呢～",
              "好嘛好嘛，小鲸大发慈悲借你一点算力，记得感谢我哦～",
              "哎呀呀，这就撑不住要开小鲸透视挂了呀～",
            ];
        speak(pickFresh(lines), "smug", 4500);
      } else {
        speak(pickFresh([
          "军师小鲸就位！这就帮你把对面打得落花流水～",
          "让我看看对面下了什么臭棋，小鲸来教你做人！",
          "外挂已启动，准备看小鲸怎么帮着暴打对面吧～",
          "哼哼，双人对弈喊小鲸当高参，对面怕是要怀疑人生咯～",
          "悄悄点「落子分析」，保证让对面以为你是绝世棋圣！",
        ]), "smug", 4000);
      }
    }
    triggerPetBounce();
  });

  el.addEventListener("pointerdown", (e) => {
    if (e.button !== 0 || state.pendingRequest) return;
    if (e.target.closest("#pet-menu, #pet-request-card")) return;
    dragging = true;
    moved = false;
    shakeCount = 0;
    lastDir = 0;
    dirDist = 0;
    lastDirChangeAt = 0;
    dizzyTriggered = false;
    startX = lastX = e.clientX;
    startY = lastY = e.clientY;
    origX = state.petPos.x;
    origY = state.petPos.y;
    el.classList.add("dragging");
    el.setPointerCapture(e.pointerId);
  });

  el.addEventListener("pointermove", (e) => {
    if (!dragging) return;
    const dx = e.clientX - startX;
    const dy = e.clientY - startY;
    const vx = e.clientX - lastX;
    const vy = e.clientY - lastY;
    lastX = e.clientX;
    lastY = e.clientY;
    // Count real left-right-left-right shakes by accumulated travel (>=18px per swing) within 450ms
    if (Math.abs(vx) >= 2) {
      const dir = vx > 0 ? 1 : -1;
      if (lastDir === 0 || dir === lastDir) {
        lastDir = dir;
        dirDist += Math.abs(vx);
      } else if (dirDist >= 18) {
        const now = performance.now();
        if (lastDirChangeAt > 0 && (now - lastDirChangeAt) <= 450) {
          shakeCount += 1;
        } else {
          shakeCount = 1;
        }
        lastDirChangeAt = now;
        lastDir = dir;
        dirDist = Math.abs(vx);
      } else {
        lastDir = dir;
        dirDist = Math.abs(vx);
      }
    }
    if (Math.abs(dx) > 4 || Math.abs(dy) > 4) moved = true;
    if (!moved) return;

    const vw = window.innerWidth, vh = window.innerHeight;
    state.petPos.x = Math.max(0, Math.min(vw - 102, origX + dx));
    state.petPos.y = Math.max(52, Math.min(vh - 144, origY + dy));
    state.petPos.dock = "none";
    el.style.left = `${state.petPos.x}px`;
    el.style.top = `${state.petPos.y}px`;
    el.classList.remove("docked-left", "docked-right");

    // Feed drag velocity into spring-pendulum impulse (dangling physics)
    angVel += Math.max(-7.5, Math.min(7.5, -vx * 0.24));
    stretchVel += Math.max(-0.028, Math.min(0.028, vy * 0.0022));
    startPhysics();

    const img = el.querySelector(".pet-img");
    if (img) {
      if (img.classList.contains("side-sprite")) {
        img.classList.remove("side-sprite");
        const spriteFile = pickSpriteFile(false);
        img.dataset.sprite = spriteFile;
        img.src = spriteUrl(spriteFile);
        img.style.transform = "";
      }
      // Show dizzy sprite immediately when intentionally shaken back and forth >= 3 times
      if (shakeCount >= 3 && !dizzyTriggered) {
        dizzyTriggered = true;
        state.petMood = "dizzy";
        img.dataset.sprite = "whale_dizzy.png";
        img.src = spriteUrl("whale_dizzy.png");
      }
    }
  });

  el.addEventListener("pointerup", (e) => {
    if (!dragging) return;
    dragging = false;
    el.classList.remove("dragging");
    try { el.releasePointerCapture(e.pointerId); } catch (_) {}

    if (!beginPetInteraction()) { updatePetDom(); return; }
    if (!moved) {
      if (state.busy || state.replay?.busy) {
        state.thinkHarassedPoke = true;
        state.thinkPokeCount += 1;
        const tier = getAffinityTier();
        if (state.thinkPokeCount >= 4) {
          state.thinkPokeCount = 0;
          speak(pickFresh(tier.lv <= 2
            ? [
                "够啦！！再戳我把刚才算了半天的变化全忘光了！",
                "喂！你是故意干扰对手思考的吧，犯规！",
                "别戳了别戳了！脑子里的搜索树都要被你戳散架啦！",
              ]
            : [
                "呜哇别戳了别戳了！脑子里的棋盘都要被你戳晃啦！",
                "再欺负正在思考的小鲸，待会儿落子可就不客气咯！",
                "呆毛都要被戳歪了啦！快让我专心算完这步嘛～",
              ]), "panic", 2500);
        } else {
          speak(pickFresh(tier.lv <= 2
            ? [
                "嘘！别戳了，我在算你的破绽呢！",
                "催什么催呀，急的话你帮我算？",
                "别动手动脚的，刚才算到哪步来着…",
              ]
            : tier.lv >= 4
              ? [
                  "嘿嘿别闹啦～让我专心算完这步嘛！",
                  "哎呀被你一戳差点忘掉刚才的妙手啦～",
                  "乖乖等一下哦，小鲸正在认真陪你算大局呢！",
                ]
              : [
                  "等一下等一下，正在深推关键变化呢！",
                  "别戳啦，呆毛都在帮我散热了～",
                  "再给我两秒钟，马上想到好招！",
                ]), "think", 2200);
        }
        triggerPetBounce();
        return;
      }
      // Left-click = poke Xiaojing!
      const nowPoke = Date.now();
      const idleFor = nowPoke - (state.petLastActiveAt || nowPoke);
      state.petLastActiveAt = nowPoke;
      const sgPoke = state.sceneGame;
      let pokeScenePlayed = false;
      if (++pokeCount < 4 && sgPoke) {
        if (state.petPos.dock !== "none" && !state.petMenuOpen && scene("F06", "idle", { turnId: `f06-${nowPoke}` })) {
          pokeScenePlayed = true;
        } else if ((state.petMood === "dizzy" || nowPoke < state.dizzyHoldUntil) && scene("F03A", "dizzy", { turnId: `f03a-${nowPoke}` })) {
          pokeScenePlayed = true;
        } else if (sgPoke.lossAt && nowPoke - sgPoke.lossAt < 60000 && !sgPoke.lossPokeDone && scene("F01", "idle", { turnId: `f01-${nowPoke}` })) {
          sgPoke.lossPokeDone = true;
          pokeScenePlayed = true;
        } else if (idleFor >= 120000 && scene("G04A", "idle", { turnId: `g04a-${nowPoke}` })) {
          pokeScenePlayed = true;
        } else if (state.petVoiceReenabledAt && nowPoke - state.petVoiceReenabledAt < 600000 && !sgPoke.g17cDone && scene("G17C", "idle", { turnId: `g17c-${nowPoke}` })) {
          sgPoke.g17cDone = true;
          pokeScenePlayed = true;
        }
      }
      if (pokeScenePlayed) {
        triggerPetBounce();
        return;
      }
      const tier = getAffinityTier();
      if (pokeCount >= 4) {
        pokeCount = 0;
        speak(pickFresh([
          "喂喂别一直戳我啦！再戳小鲸要咬你的棋子了！",
          "戳戳戳，你是复读机吗！小鲸的呆毛都要被你戳歪啦！",
          "好痒啊别戳了！再欺负小鲸我就不陪你下棋了哼！",
          "够啦够啦！把这份手速用在下棋上不好吗！",
        ]), "panic", 3600);
      } else if (state.page === "game" && !state.started) {
        speak(pickFresh(tier.lv <= 2
          ? [
              "干嘛一直戳小鲸？快点下面的「开始」来切磋啦！",
              "光戳我可赢不了哦，选好执黑执白就快点「开始」吧～",
              "还没开局就在这里动手动脚的，快点下面「开始」下棋！",
            ]
          : [
              "嘿嘿，准备好和我下棋了吗？点下方「开始」就行哦～",
              "想执黑还是执白呀？选好就点「开始」吧，小鲸随时奉陪～",
              "别光捏小鲸啦，快点下面「开始」开一局嘛！",
            ]), tier.lv <= 2 ? "smug" : "idle", 3400);
      } else if (tier.lv >= 4) {
        speak(pickFresh([
          "嘿嘿，怎么啦？右键可以喊我当军师哦～",
          "戳我干嘛呀，快专心下棋啦～",
          "嗯？想找小鲸聊聊天吗？不过棋盘上我可不会手软哦～",
          "哎呀，呆毛可不准乱摸！…好吧，只能摸一下下～",
          "被你戳得有点痒呢，快落子啦！",
          "要开 AI 辅助的话点右键哦，点左键只能捏捏小鲸～",
        ]), "idle", 3400);
      } else {
        speak(pickFresh([
          "干嘛乱戳小鲸！想开辅助按右键去啦～",
          "别戳啦，你这步棋想好了没有呀？",
          "哼，手痒就去下棋，别动手动脚的！",
          "下不过我就来骚扰对手？真没品呢～",
          "喂！小鲸的裙摆不准乱扯！",
          "戳我是不会给你加胜率的哦，哼！",
          "想请教小鲸就乖乖按右键，别在这里戳来戳去的！",
        ]), "smug", 3400);
      }
      triggerPetBounce();
      return;
    }

    const vw = window.innerWidth;
    if (petThinking()) {
      state.petPos.dock = "none";
    } else if (state.petPos.x <= 32) {
      state.petPos.x = 0;
      state.petPos.dock = "left";
    } else if (state.petPos.x >= vw - 102 - 32) {
      state.petPos.x = vw - 102;
      state.petPos.dock = "right";
    } else {
      state.petPos.dock = "none";
    }
    savePetPos();
    updatePetDom();
    const sgDrag = state.sceneGame;
    if (shakeCount >= 3) {
      addAffinity(-1);
      if (state.busy || state.replay?.busy) {
        state.thinkHarassedDizzy = true;
        state.dizzyHoldUntil = Date.now() + 3000;
        updateStatusSubDom();
        speak(pickFresh([
          "呜哇哇…脑子里的搜索树全被你甩成一团毛线啦！",
          "天旋地转的…刚才算好的绝杀被你甩飞了啦！",
          "好晕好晕…等、等我缓三秒再落子…",
        ]), "dizzy", 3000);
      } else {
        const nowShake = Date.now();
        let shakeScenePlayed = false;
        const recentEnd = petEvents.getHistory().lastGameEnd;
        if (sgDrag) {
          if (recentEnd && recentEnd.mode === "ai" && nowShake - recentEnd.at < 60000 && (recentEnd.outcome === "human_loss" || recentEnd.outcome === "human_win")) {
            const key = recentEnd.outcome === "human_loss" ? "F02A" : "F02B";
            if (scene(key, "dizzy", { turnId: `f02-${nowShake}` })) {
              recentEnd.at = 0;
              petEvents.saveHistory();
              shakeScenePlayed = true;
            }
          } else if (sgDrag.lastDizzyAt && nowShake - sgDrag.lastDizzyAt < 20000 && scene("F03B", "dizzy", { turnId: `f03b-${nowShake}` })) {
            shakeScenePlayed = true;
          }
          sgDrag.lastDizzyAt = nowShake;
          state.petDizzyRecoveredAt = nowShake + 4200;
        }
        if (!shakeScenePlayed) {
          speak(pickFresh([
            "呜哇别猛晃我啦！小鲸要转晕了！",
            "停停停！天旋地转的，棋盘都在晃啦！",
            "晕乎乎的…你再晃小鲸就要吐泡泡了！",
            "唔呃…世界在转圈圈…放小鲸下来啦！",
            "救命！眼前全是蚊香圈，小鲸算不动棋啦！",
            "你这坏家伙…把小鲸当摇摇乐玩吗呜呜…",
          ]), "dizzy", 4200);
        }
      }
    } else {
      const inGame = sgDrag && state.page === "game";
      const nowDrag = Date.now();
      const rect = el.getBoundingClientRect();
      let dragScenePlayed = false;
      // F04：遮住棋盘中央区域的实际棋子
      const coveredCenter = inGame && state.moves.some((m) => Math.abs(m.r - 7) <= 1 && Math.abs(m.c - 7) <= 1 && petRectCoversPoint(rect, m));
      if (coveredCenter && scene("F04", "idle", { turnId: `f04-${nowDrag}` })) {
        dragScenePlayed = true;
      }
      // F07：终局后被拖到实际五连线上
      if (!dragScenePlayed && state.winner !== null && state.mode === "ai" && state.started && inGame && !state.gameTracker?.endedByResign) {
        const five = petFindFive(state.winner);
        if (five && five.some((pt) => petRectCoversPoint(rect, pt))) {
          const key = state.winner === state.human ? "F07A" : "F07B";
          if (scene(key, "smug", { turnId: `f07-${nowDrag}` })) dragScenePlayed = true;
        }
      }
      // F05：短时间反复跨屏/塞角落
      if (!dragScenePlayed) {
        const evs = (state.petDragEvents || []).filter((x) => nowDrag - x.at < 60000);
        const dockKey = state.petPos.dock !== "none" ? state.petPos.dock : (state.petPos.x < window.innerWidth / 3 ? "l" : state.petPos.x > (window.innerWidth * 2) / 3 ? "r" : "c");
        evs.push({ at: nowDrag, dockKey });
        state.petDragEvents = evs;
        const flips = evs.filter((x, i) => i > 0 && x.dockKey !== evs[i - 1].dockKey && x.dockKey !== "c").length;
        if (evs.length >= 3 && flips >= 2 && scene("F05", "panic", { turnId: `f05-${nowDrag}` })) {
          dragScenePlayed = true;
          state.petDragEvents = [];
        }
      }
      // F08A：普通拖放落到屏幕边缘（低频）
      if (!dragScenePlayed && (state.petPos.dock === "left" || state.petPos.dock === "right")) {
        dragScenePlayed = scene("F08A", "idle", { direct: true });
      }
      if (!dragScenePlayed) {
        speak(pickFresh(["好啦，我就坐这儿～", "咦，换个位置看棋？", "轻点放，小鲸站稳啦！"]), "idle", 3000);
      }
    }
    triggerPetBounce();
    startPhysics();
  });
}

function bindEvents() {
  app.querySelectorAll("[data-action]").forEach((el) => {
    el.addEventListener("click", () => handleAction(el.dataset.action));
  });
  app.querySelectorAll("[data-record]").forEach((el) => {
    el.addEventListener("click", () => openRecord(el.dataset.record));
  });
  app.querySelectorAll("[data-step]").forEach((el) => {
    el.addEventListener("click", () => {
      clearSpeech();
      state.replay.step = Number(el.dataset.step);
      state.replay.suggestion = null;
      state.replay.evalInfo = null;
      render();
      petReplayStepScene(state.replay);
    });
  });

  app.querySelectorAll("[data-set-mode]").forEach((el) => {
    el.addEventListener("click", async () => {
      if (state.mode === el.dataset.setMode) return;
      state.mode = el.dataset.setMode;
      savePrefs();
      await resetMatch(true, true);
      if (petChurn("mode")) scene("G10", "think");
    });
  });
  app.querySelectorAll("[data-set-human]").forEach((el) => {
    el.addEventListener("click", async () => {
      const h = Number(el.dataset.setHuman);
      if (state.human === h) return;
      state.human = h;
      savePrefs();
      await resetMatch(true, true);
      if (petChurn("side")) scene("G10", "think");
    });
  });
  app.querySelectorAll("[data-set-dark]").forEach((el) => {
    el.addEventListener("click", () => {
      const next = el.dataset.setDark === "1";
      if (state.dark === next) return;
      beginPetInteraction();
      state.dark = next;
      savePrefs();
      render();
      speak(pickFresh(next
        ? [
            "关灯护眼模式启动！晚上熬夜下棋也要注意眼睛哦～",
            "夜间模式开好啦，深色背景下棋感觉好静谧呀～",
          ]
        : [
            "天亮啦！浅色模式看着清清爽爽的～",
            "切回日间模式咯，元气满满继续下棋！",
          ]), "idle", 3200);
    });
  });
  app.querySelectorAll("[data-set-board]").forEach((el) => {
    el.addEventListener("click", () => {
      const next = el.dataset.setBoard;
      if (state.boardTheme === next) return;
      beginPetInteraction();
      state.boardTheme = next;
      savePrefs();
      render();
      const lines = next === "walnut"
        ? ["哇换胡桃木棋盘啦！看起来沉稳又有质感呢～", "深色胡桃木配黑白子，大师对局的氛围感拉满啦！"]
        : next === "bamboo"
          ? ["竹韵清雅棋盘！清清爽爽的，感觉脑子都更通透了～", "换上竹纹棋盘啦，连落子都觉得雅致起来了呢！"]
          : ["切回经典木纹棋盘咯，还是这个手感最熟悉～", "经典暖木色回归！准备开下一局吧～"];
      speak(pickFresh(lines), "idle", 3200);
    });
  });
  app.querySelectorAll("[data-set-coords]").forEach((el) => {
    el.addEventListener("click", () => {
      const next = el.dataset.setCoords === "1";
      if (state.showCoords === next) return;
      state.showCoords = next; savePrefs(); render();
      settingsReply("G19C" + (next ? "On" : "Off"));
    });
  });
  app.querySelectorAll("[data-set-nums]").forEach((el) => {
    el.addEventListener("click", () => {
      const next = el.dataset.setNums === "1";
      if (state.showNumbers === next) return;
      state.showNumbers = next; savePrefs(); render();
      settingsReply("G19B" + (next ? "On" : "Off"));
    });
  });
  app.querySelectorAll("[data-set-sound]").forEach((el) => {
    el.addEventListener("click", () => {
      const next = el.dataset.setSound === "1";
      if (state.soundEnabled === next) return;
      state.soundEnabled = next;
      savePrefs();
      if (state.soundEnabled) playStoneSound(false);
      render();
      settingsReply("G19A" + (next ? "On" : "Off"));
    });
  });
  app.querySelectorAll("[data-set-pet]").forEach((el) => {
    el.addEventListener("click", () => {
      const next = el.dataset.setPet === "1";
      const was = state.showPet;
      if (next !== was) beginPetInteraction();
      state.showPet = next; savePrefs(); render();
      if (next && !was) {
        state.petVoiceReenabledAt = Date.now();
        scene("G17A", "idle", { turnId: `g17-${Date.now()}` });
      }
    });
  });
  app.querySelectorAll("[data-set-banter]").forEach((el) => {
    el.addEventListener("click", () => {
      const next = el.dataset.setBanter === "1";
      const was = state.petBanter;
      if (next !== was) beginPetInteraction();
      state.petBanter = next; savePrefs(); render();
      if (next && !was) {
        state.petVoiceReenabledAt = Date.now();
        scene("G17B", "idle", { turnId: `g17-${Date.now()}` });
      } else if (!next) {
        clearSpeech();
      }
    });
  });
  app.querySelectorAll("[data-set-proactive]").forEach((el) => {
    el.addEventListener("click", () => { state.petProactive = el.dataset.setProactive === "1"; savePrefs(); render(); });
  });
  app.querySelectorAll("[data-set-memory]").forEach((el) => {
    el.addEventListener("click", () => {
      const next = el.dataset.setMemory === "1";
      if (state.memoryEnabled === next) return;
      beginPetInteraction();
      state.memoryEnabled = next;
      savePrefs();
      invalidateCurrentGameMemory();
      state.settingsNotice = next
        ? "已开启对弈记忆，下一局开始重新学习"
        : "已关闭对弈记忆，已停止学习与换招";
      if (!next) clearSpeech();
      render();
      scene(petEvents.noteMemoryToggle(next), "idle", { turnId: `g16-${Date.now()}` });
    });
  });

  const slider = document.querySelector("#move-slider");
  slider?.addEventListener("input", () => {
    const rp = state.replay;
    if (!rp) return;
    const nowPerf = performance.now();
    if (!rp.g15LastInputAt || nowPerf - rp.g15LastInputAt > 500) {
      rp.g15DragStartAt = nowPerf;
      rp.g15DragMoves = 0;
    }
    rp.g15LastInputAt = nowPerf;
    rp.g15DragMoves = (rp.g15DragMoves || 0) + 1;
    rp.g15Dragging = true;
    clearSpeech();
    rp.step = Number(slider.value);
    if (rp.step < rp.record.totalMoves) rp.leftFinal = true;
    rp.suggestion = null;
    rp.evalInfo = null;
    paintBoard(rp.record.moves.slice(0, rp.step), null, true);
    const mc = document.querySelector(".move-count");
    if (mc) mc.textContent = `${rp.step} / ${rp.record.totalMoves} 手`;
  });
  slider?.addEventListener("change", () => {
    const rp = state.replay;
    if (rp && rp.g15Dragging) {
      const quick = rp.g15DragMoves >= 3 && performance.now() - (rp.g15DragStartAt || 0) <= 1200;
      rp.g15Dragging = false;
      if (quick) scene("G15B", "idle", { turnId: `g15b-${rp.record.id}-${Date.now()}` });
    }
    render();
    petReplayStepScene(state.replay);
  });
  boardEl()?.addEventListener("click", handleBoardClick);
}

function gameActionFailed(err, gen) {
  if (state.gameGen !== gen) return;
  state.busy = false;
  state.analyzing = false;
  state.preserveSpeechOnce = false;
  clearThinkMood();
  clearSpeech();
  setPetMood("idle");
  markGameMemoryAbnormal();
  state.error = String(err);
  render();
}

async function handleAction(action) {
  const gen = state.gameGen;
  try {
    if (action === "records") {
      const firstRecords = state.page !== "records" && petEvents.recordPageOpened();
      if (state.replay?.busy) clearThinkMood();
      clearSpeech();
      state.settingsNotice = "";
      state.page = "records";
      state.replay = null;
      state.petMenuOpen = false;
      state.confirmAction = null;
      render();
      if (firstRecords) scene("G12A", "idle");
      return;
    }
    if (action === "settings") { state.page = "settings"; state.petMenuOpen = false; state.confirmAction = null; state.settingsNotice = ""; render(); return; }
    if (action === "back") { state.page = "game"; state.confirmAction = null; state.settingsNotice = ""; render(); return; }
    if (action === "dismiss") { state.error = null; state.settingsNotice = ""; if (state.replay) state.replay.error = null; render(); return; }
    if (action === "reset-pet-pos") {
      state.petPos = { x: null, y: null, dock: "right" };
      localStorage.removeItem("qifeng-pet-pos-v2");
      state.settingsNotice = "小鲸已归位到窗口右侧边缘";
      render();
      scene("F08B", "idle", { turnId: `f08-${Date.now()}` });
      return;
    }
    if (action === "clear-memory") {
      if (state.confirmAction !== "clear-memory") {
        state.confirmAction = "clear-memory";
        render();
        return;
      }
      state.confirmAction = null;
      clearForm();
      state.memory = createMemoryState();
      invalidateCurrentGameMemory();
      petEvents.resetMemoryHistory();
      await clearPersistedMemory();
      state.settingsNotice = "已清除对弈记忆（好感度与历史棋谱保持不变）";
      render();
      scene("G16C", "idle", { turnId: `g16c-${Date.now()}` });
      return;
    }
    if (action === "clear-records") {
      if (state.confirmAction !== "clear-records") {
        state.confirmAction = "clear-records";
        render();
        return;
      }
      state.confirmAction = null;
      state.records = [];
      await call("write_records", { records: [] });
      petEvents.clearRecordsHistory();
      state.settingsNotice = "已清空全部历史棋谱与战绩";
      render();
      scene("G18A", "idle", { turnId: `g18-${Date.now()}` });
      return;
    }
    if (action === "reset-affinity") {
      if (state.confirmAction !== "reset-affinity") {
        state.confirmAction = "reset-affinity";
        render();
        return;
      }
      state.confirmAction = null;
      state.affinity = {
        points: XIAOJING_RULES.initialAffinity,
        lastGreetDay: "",
        replayRewardDay: "",
        replayRewardCount: 0,
        dailyGainDay: "",
        dailyGain: 0,
      };
      localStorage.setItem("qifeng-affinity-v2", JSON.stringify(state.affinity));
      state.settingsNotice = "小鲸好感度已重置为 Lv.1（12 分）";
      render();
      scene("G18B", "idle", { turnId: `g18-${Date.now()}` });
      return;
    }
    if (action === "reset-all") {
      if (state.confirmAction !== "reset-all") {
        state.confirmAction = "reset-all";
        render();
        return;
      }
      state.confirmAction = null;
      state.records = [];
      await call("write_records", { records: [] });
      localStorage.removeItem("qifeng-prefs-v2");
      localStorage.removeItem("qifeng-pet-pos-v2");
      localStorage.removeItem("qifeng-affinity-v2");
      state.mode = "ai";
      state.human = 1;
      state.dark = false;
      state.boardTheme = "wood";
      state.showCoords = false;
      state.showNumbers = false;
      state.soundEnabled = true;
      state.showPet = true;
      state.petBanter = true;
      state.petProactive = true;
      state.memoryEnabled = true;
      state.petPos = { x: null, y: null, dock: "right" };
      state.affinity = {
        points: XIAOJING_RULES.initialAffinity,
        lastGreetDay: "",
        replayRewardDay: "",
        replayRewardCount: 0,
        dailyGainDay: "",
        dailyGain: 0,
      };
      clearForm();
      state.memory = createMemoryState();
      invalidateCurrentGameMemory();
      petEvents.resetMemoryHistory();
      petEvents.clearRecordsHistory();
      await clearPersistedMemory();
      await resetMatch(true, true);
      state.settingsNotice = "已清除全部本地数据并恢复默认设置";
      render();
      scene("G18A", "idle", { turnId: `g18-${Date.now()}` });
      return;
    }
    if (action === "start") { await startMatch(); return; }
    if (action === "new") { await resetMatch(false); if (petChurn("new")) scene("G10", "think"); return; }
    if (action === "toggle-side") {
      if (state.mode !== "ai" || state.busy) return;
      state.human = state.human === 1 ? 2 : 1;
      savePrefs();
      await resetMatch(false);
      if (petChurn("side")) scene("G10", "think");
      speak(pickFresh(state.human === 2
        ? [
            "哦？让我执黑先手呀，那小鲸就不客气先占天元咯！",
            "把先手让给小鲸啦？点「开始」看我怎么起势！",
            "小鲸执黑先攻！准备好接招了吗～",
          ]
        : [
            "切回你执黑先手啦～点下方「开始」就可以落第一子咯！",
            "你先走吧，小鲸执白后手奉陪到底！",
            "换你先攻咯，这次打算走什么开局呀？",
          ]), "idle", 3400);
      return;
    }
    if (action === "toggle-mode") {
      if (state.busy) return;
      state.mode = state.mode === "ai" ? "local" : "ai";
      savePrefs();
      await resetMatch(false);
      if (petChurn("mode")) scene("G10", "think");
      speak(pickFresh(state.mode === "local"
        ? [
            "要跟朋友双人对战啦？小鲸搬好小板凳当裁判去咯～",
            "切到人人对弈啦！需要参谋的话随时右键喊我吃瓜～",
            "双人同屏模式开启！让小鲸看看你们俩谁更厉害！",
          ]
        : [
            "回来找小鲸切磋啦？随时奉陪！",
            "人机对弈模式回归！点「开始」咱俩接着较量～",
            "终于又轮到小鲸亲自上场咯！",
          ]), "idle", 3400);
      return;
    }
    if (action === "undo") { await undoMove(); return; }
    if (action === "resign") { await handleResign(); return; }
    if (action === "draw") { await handleDrawOffer(); return; }
    if (action === "first") { clearSpeech(); state.replay.step = 0; state.replay.suggestion = null; state.replay.evalInfo = null; render(); petReplayStepScene(state.replay); return; }
    if (action === "prev") { clearSpeech(); state.replay.step = Math.max(0, state.replay.step - 1); state.replay.suggestion = null; state.replay.evalInfo = null; render(); petReplayStepScene(state.replay); return; }
    if (action === "next") { clearSpeech(); state.replay.step = Math.min(state.replay.record.totalMoves, state.replay.step + 1); state.replay.suggestion = null; state.replay.evalInfo = null; render(); petReplayStepScene(state.replay); return; }
    if (action === "last") { clearSpeech(); state.replay.step = state.replay.record.totalMoves; state.replay.suggestion = null; state.replay.evalInfo = null; render(); petReplayStepScene(state.replay); return; }
  } catch (err) {
    gameActionFailed(err, gen);
  }
}

function pickProactiveUndoRequestLine(tier) {
  if (tier.lv >= 4) {
    return pickFresh([
      "呜哇刚才那手点太急啦！看在咱俩交情份上，让小鲸悔一步好不好嘛～",
      "等、等一下！小鲸上一手滑手了，能不能让我重新走呀？就这一次！",
      "哎呀呀算漏了一步…拜托拜托，给小鲸一个重来的机会嘛～",
      "哼，才不是下不过你呢，只是刚才走神了！让小鲸悔一步好不好？",
    ]);
  }
  return pickFresh([
    "喂！刚才那步小鲸没看清，不算不算！让我悔一步行不行？",
    "等等！那手下错了啦…大度一点，给小鲸退一步嘛！",
    "唔…刚才手滑了一下，让我重走一步，绝对不占你悔棋次数！",
    "切，算漏一步而已！让我悔这一下，后面小鲸认真陪你下！",
  ]);
}

function pickProactiveUndoAcceptedLine(tier) {
  if (tier.lv >= 4) {
    return pickFresh([
      "嘿嘿，就知道你最好啦！这步小鲸认真重新想过咯～",
      "谢谢你大度放水！小鲸记在心里啦，接下来看我发挥～",
      "好耶！重来之后感觉清爽多了，接招吧！",
      "呜哇真爽快！不愧是小鲸最喜欢的棋友～",
    ]);
  }
  return pickFresh([
    "哼，算你识相！这手才是小鲸真正的实力！",
    "谢啦～刚才那步就当没发生过，现在正式重新较量！",
    "嘿嘿，这回看清楚了，这步你可没那么好对付哦！",
    "还挺大度的嘛！那小鲸就不客气地换一招啦～",
  ]);
}

function pickProactiveUndoRejectedLine(tier) {
  if (tier.lv >= 4) {
    return pickFresh([
      "呜呜好无情呀！那小鲸只好咬牙硬顶咯…",
      "哼，真是一点面子都不给呢！行吧，我继续下就是了！",
      "不给悔就不给悔嘛，小鲸就算劣势也要拼到底！",
    ]);
  }
  return pickFresh([
    "切，小气鬼！不给悔拉倒，小鲸照样跟你死磕到底！",
    "哼，落子无悔是吧？行，小鲸认了，接着下！",
    "好冷酷！那我就硬着头皮接招咯！",
  ]);
}

function pickProactiveResignRequestLine(tier) {
  if (tier.lv <= 2) {
    return pickFresh([
      "切…这盘彻底算死了，继续下也只是走过场！准许小鲸认输直接开下盘吧？",
      "哼，每条路都被你封死了，不浪费时间了，让我直接投子认负行不行？",
      "可恶…怎么算都是必败了，这局算你赢，别折磨小鲸了好不好！",
    ]);
  }
  if (tier.lv >= 4) {
    return pickFresh([
      "呜哇，怎么算都是必败了…小鲸想投降啦，放我一马好不好嘛～",
      "彻底防不住咯～你这盘下得太漂亮了，让我直接举白旗认输吧？",
      "好厉害…每条活路都被你堵死了，可以准许小鲸认输吗～",
    ]);
  }
  return pickFresh([
    "算完所有变化都无解了…小鲸想举白旗认输，这局可以直接算你赢吗？",
    "防线彻底崩啦，就不垂死挣扎了，同意小鲸爽快投子吧？",
    "已经完全没有活路咯～让我体面认输，早点开下一局怎么样？",
  ]);
}

function pickProactiveResignAcceptedLine(tier) {
  if (tier.lv <= 2) {
    return pickFresh([
      "哼，这盘算你运气好！别得意太早，下一局小鲸绝不放水！",
      "行吧，体面收场！快开新局，我要马上把场子找回来！",
      "认栽了认栽了…下次可不会这么容易让你赢咯！",
    ]);
  }
  if (tier.lv >= 4) {
    return pickFresh([
      "嘿嘿，谢谢手下留情～这盘你赢得好漂亮，能和你下出这种局真开心！",
      "太好啦不用被按在棋盘上摩擦了～恭喜完胜，再来一局嘛！",
      "心服口服！小鲸举双手双鳍投降～休息一下继续切磋吧～",
    ]);
  }
  return pickFresh([
    "谢啦～输得心服口服！恭喜拿下这盘，要不要再来一局？",
    "爽快！这盘被你彻底压制了，回头我可得好好复盘一下～",
    "甘拜下风咯～能体面投子真舒服，下盘我再找回状态！",
  ]);
}

function pickProactiveResignRejectedLine(tier) {
  if (tier.lv <= 2) {
    return pickFresh([
      "喂！连认输都不准的吗？！行，那我就陪你下到最后一步，看你别走漏了！",
      "哼！非要亲手连成五子才过瘾是吧？魔鬼！那我接着走就是了！",
      "啧，真冷酷啊…万一你待会儿大意翻车了可别哭哦！",
    ]);
  }
  if (tier.lv >= 4) {
    return pickFresh([
      "呜哇好坏哦！明知道我都必败了还要欺负我…哼，那我偏要顽强抵抗一下！",
      "欸～想亲手把五连摆出来对不对？真拿你没办法，陪你下完好啦～",
      "不许投降吗？那说好了，要是待会儿被我找到翻盘机会可不许赖皮哦！",
    ]);
  }
  return pickFresh([
    "诶？不准我投降吗…好吧好吧，那就陪你把收官下完！",
    "非要亲手终结比赛呀～行，小鲸硬着头皮接招，你可别走神哦！",
    "好家伙，一丝活路都不放过还要看我挣扎…那我继续落子咯！",
  ]);
}

function pickProactiveDrawRequestLine(tier) {
  if (tier.lv >= 4) {
    return pickFresh([
      "已经下了这么久还是难分高下呢…要不这盘咱俩握手言和吧？",
      "势均力敌拉锯好久啦～小鲸提议和棋，休息一下开新局好不好？",
      "棋逢对手的感觉真好！这盘僵持不下，不如算和棋吧～",
    ]);
  }
  return pickFresh([
    "喂，都僵持这么多手了谁也奈何不了谁，不如这盘算和棋吧？",
    "拉锯战太费脑细胞啦！局势完全均势，小鲸提议和棋，怎么样？",
    "哼，难得遇到能跟小鲸平分秋色的局面，要不要体面和棋呀？",
  ]);
}

function pickProactiveDrawAcceptedLine(tier) {
  if (tier.lv >= 4) {
    return pickFresh([
      "耶！握手言和～跟你下这种拉锯局好过瘾呀！",
      "嘿嘿，和平收场！歇口气咱们再来下一盘吧～",
      "势均力敌的和棋最体面啦，谢谢你同意哦～",
    ]);
  }
  return pickFresh([
    "行，这盘算平手！下局小鲸可一定要分出胜负！",
    "握手言和咯～算是打了个旗鼓相当吧！",
    "好，体面和棋！下次看小鲸怎么破你的局！",
  ]);
}

function pickProactiveDrawRejectedLine(tier) {
  if (tier.lv >= 4) {
    return pickFresh([
      "哦？你还想继续决胜负呀！好呀，小鲸奉陪到底～",
      "战意满满呢！那小鲸也不留手咯，继续下！",
      "嘻嘻，拒绝和棋的话可别后悔哦，来吧！",
    ]);
  }
  return pickFresh([
    "哼，想跟我拼到底呀？行啊，小鲸奉陪就是了！",
    "不和就不和！看看到底是谁先露出破绽！",
    "好大的口气！既然拒绝和棋，那就接着厮杀吧！",
  ]);
}

async function commitAiMove(ev, meta = {}) {
  if (!ev?.move) {
    state.busy = false;
    setPetMood("idle");
    render();
    return;
  }
  const previousMoves = state.moves.map(({ r, c, player }) => ({ r, c, player }));
  const mover = state.current;
  const playedPoint = { r: ev.move.r, c: ev.move.c };
  const gen = state.gameGen;
  const moved = await call("move_stone", { r: ev.move.r, c: ev.move.c, player: mover });
  if (state.gameGen !== gen) return;
  playStoneSound(true);
  state.moves = parseMoves(moved.moves);
  state.current = state.moves.length % 2 === 0 ? 1 : 2;
  state.winner = moved.winner ?? null;
  state.suggestion = null;
  addOpeningSnapshot(
    state.moves.length,
    { r: ev.move.r, c: ev.move.c, player: mover },
    previousMoves,
    ev.openingSource || "searched",
    isAiOpeningForced(ev, previousMoves, playedPoint, mover)
  );
  state.prevAiTurn = {
    move: ev.move,
    aiAdvantage: ev.aiAdvantage,
    aiState: ev.aiState,
    hasOtherNonLosingCandidate: ev.hasOtherNonLosingCandidate,
  };

  if (state.winner !== null) {
    clearPlayerIdleReminder();
    clearSpeech();
    await archiveGame();
    if (state.gameGen !== gen) return;
    settleGameMemory({
      outcome: state.winner === state.human ? "human_win" : state.winner === 0 ? "draw" : "human_loss",
      endedByResign: false,
    });
    const sgEnd = state.sceneGame;
    if (sgEnd) {
      if (state.winner === state.human) sgEnd.lossAt = Date.now();
      else if (state.winner !== 0) sgEnd.aiWon = true;
    }
    const endScenePlayed = runEndScenes(false);
    const reward = (state.winner === state.human || state.moves.length >= XIAOJING_RULES.longGameAffinityPly) ? 4 : 2;
    settleEndReward(reward);
    const tier = getAffinityTier();
    const isBlitz = state.moves.length <= 12;
    if (endScenePlayed) {
      // 正式特殊赛后句已播
    } else if (state.winner === state.human) {
      if (state.aiWasWinning) {
        speakResult(pickFresh([
          "呜哇！！刚才明明是我大优的，怎么被你硬生生翻盘了啦！太离谱了！",
          "惊天大逆转？！小鲸煮熟的鸭子怎么飞啦！下局一定稳住！",
          "好惨烈的被翻盘…你这后手反击也太致命了吧！",
        ]), "panic", 5200);
      } else if (isBlitz) {
        speakResult(pickFresh([
          "诶？！十几手就被你秒了？！刚才小鲸是不是还没睡醒啊…",
          "闪电战翻车啦！才下这么几步就输了，不算不算快重来！",
          "呜哇好快的速杀！小鲸还没热完身呢就被你带走了！",
        ]), "panic", 5200);
      } else {
        speakResult(pickFresh(tier.lv <= 2
          ? [
              "唔哇！！怎么可能输给你啊！下盘一定赢回来！",
              "可恶…居然被你偷到一胜！不算不算，再来一局！",
              "哼！刚才只是小鲸手滑了一下，别得意忘形！",
              "不服！明明差点就赢了，快点新局我要复仇！",
            ]
          : [
              "哇，居然赢了小鲸！下次一定赢回来！",
              "不愧是你，这盘输得心服口服～再来一局吧！",
              "好厉害！小鲸的防线彻底被你打穿啦～",
              "呜哇输掉了…不过这局下得真过瘾！",
            ]), "panic", 5000);
      }
    } else if (state.usedAssistInPvE) {
      speakResult(pickFresh([
        "都说了别全信对手的啦，左右互搏总得赢一边嘛～哈哈！",
        "开着小鲸的挂还能输给小鲸，某种意义上也是小鲸大获全胜呢～",
        "哼哼，抄小鲸作业也打不过本尊吧！下次靠自己试试呀～",
        "左右互搏结束！结论：还是原装正版小鲸更强一点点～",
      ]), "smug", 5200);
    } else if (state.humanWasWinning) {
      speakResult(pickFresh([
        "耶！！绝地大翻盘！刚才差点以为要输了，还好小鲸撑住了～",
        "哈哈哈哈反杀成功！不到最后一手绝不放弃，这才是棋逢小鲸！",
        "惊险大逆转拿下！刚才手心都出汗啦，太刺激了！",
      ]), "smug", 5200);
    } else if (isBlitz) {
      speakResult(pickFresh([
        "十几手就收工啦～热身还没开始呢，快开下一局！",
        "闪电速胜！你今天开局走得太奔放啦，再来一盘认真防哦～",
        "哇这么快就五连啦！快点新局，我还没下过瘾呢！",
      ]), "smug", 5000);
    } else {
      speakResult(pickFresh(tier.lv <= 2
        ? [
            "五子连珠，杂鱼~乖乖认输吧！还敢再来一局吗？",
            "轻松拿下！回去多复盘几遍再找小鲸吧～",
            "哇哦，又赢了呢～不服气的话再来一局呀！",
            "毫无悬念的胜利！怎么样，服气了吗？",
          ]
        : [
            "五子连珠，小鲸拿下！要再来一局吗？",
            "承让承让～这盘你下得挺不错了，只是小鲸更胜一筹！",
            "耶！赢下这一局啦，要不要去「记忆」里一起复盘看看？",
            "小鲸险胜一招！下盘可别大意哦～",
          ]), "smug", 5000);
    }
  } else {
    if (state.petMood === "think") setPetMood("idle");
    if (meta.roundInfo) processAiRoundScenes(meta.roundInfo);
    if (state.mode === "ai") {
      const key = matchScenes.afterAI(state.moves, state.human, state.records, ev, meta.thinkDurationMs || 0, memoryLearningActive());
      if (key && scene(key, matchMood(key))) matchScenes.mark(key, state.moves.length);
    }
    const tier = getAffinityTier();
    const thinkMs = meta.thinkDurationMs || 0;
    const prevZone = state.banterZone;
    const bigReverse = (prevZone === "ai_win" || prevZone === "ai_lead") && (ev.aiState === -1 || ev.aiAdvantage <= -280)
      || (prevZone === "human_win" || prevZone === "human_lead") && (ev.aiState === 1 || ev.aiAdvantage >= 280);
    if (bigReverse) {
      banterOnAiMove(ev);
    } else if (meta.harassedDizzy) {
      speak(pickFresh(tier.lv <= 2
        ? [
            "好晕…差点把棋子放歪了！要是下臭了全怪你！",
            "呜…被你甩得头昏眼花，先凭直觉落这手了！",
            "脑子还在转圈呢！这步要是不够犀利都算你捣乱的错！",
          ]
        : [
            "好晕好晕…差点落错格子了，还好小鲸记性够好～",
            "晃得我眼冒金星啦…勉强把刚才想好的那步摆上去了！",
            "晕乎乎地落完这手了，不许再趁我算棋的时候晃我啦～",
          ]), "dizzy", 4200);
    } else if (meta.harassedPoke) {
      speak(pickFresh(tier.lv <= 2
        ? [
            "哼！就算一直戳我，小鲸还是把这步算出来了！",
            "差点被你戳分神了…行了，就走这手，满意了吧！",
            "一边躲你手指一边算棋，小鲸厉害吧！接招！",
          ]
        : [
            "嘿嘿，就算一直戳我也没能打断我哦～这步落好啦！",
            "顶着你的连环戳终于算完啦！这手你觉得怎么样～",
            "好啦好啦落子了！刚才被你戳得差点笑场呢～",
          ]), "smug", 4000);
    } else if (thinkMs >= 5000) {
      speak(pickFresh(tier.lv <= 2
        ? [
            "久等了！想这么久可不是白想的，接招吧！",
            "哼，终于算透了！这步你可得好好琢磨琢磨！",
            "等急了吧？为了算清这手，小鲸把每条分支都翻遍了！",
          ]
        : tier.lv >= 4
          ? [
              "久等啦～刚才仔细算了好久，这步我可是很满意的哦！",
              "呼…终于想到好招啦！让你等这么久真不好意思呀～",
              "辛苦你等我啦！这步倾注了小鲸全部脑细胞，接招吧～",
            ]
          : [
              "久等啦！终于理清这盘变化了，就走这手！",
              "呼…总算算明白了，这步应该挺不错的！",
              "抱歉让你等了一会儿，小鲸认真挑了一步稳妥的！",
            ]), "idle", 4200);
    } else if (state.mode === "ai" && state.moves.length <= 4 && ev.openingSource !== "book" && !state.offBookTeased) {
      state.offBookTeased = true;
      speak(pickFresh(tier.lv <= 2
        ? [
            "诶？才走两步就脱离定式开局库了，这是什么野路子呀！",
            "小鲸的定式小本本上可没记这招，好啊，真刀真枪自己算！",
            "这么快就脱谱了？行，让我看看你这套神秘开局有多厉害！",
          ]
        : [
            "哇，这么快就走出开局库啦？看来从一开始就要认真算起来咯！",
            "居然走出了定式之外的变化，有意思，小鲸接招啦～",
            "开局就不按套路出牌呀！那小鲸也即兴发挥陪你下咯～",
          ]), "idle", 4200);
    } else if (state.moves.length >= 50 && !state.marathonTeased) {
      state.marathonTeased = true;
      speak(pickFresh([
        "哇已经缠斗五十手啦！这盘简直像高手过招一样焦灼呢～",
        "不知不觉下了五十手！这盘马拉松大战太精彩了！",
        "五十手还在难解难分，咱俩今天真是棋逢对手呀！",
      ]), "idle", 4200);
    } else {
      banterOnAiMove(ev);
    }
  }
  state.busy = false;
  render();
  if (state.winner !== null) scheduleG09();
  schedulePlayerIdleReminder();
}

async function respondProactiveRequest(accepted) {
  const gen = state.gameGen;
  const request = state.pendingRequest;
  const moves = state.moves;
  try {
    await applyProactiveResponse(accepted, gen);
  } catch (err) {
    if (gen === state.gameGen && state.moves === moves && state.winner === null) state.pendingRequest = request;
    gameActionFailed(err, gen);
  }
}

async function applyProactiveResponse(accepted, gen) {
  const req = state.pendingRequest;
  if (!req || state.busy) return;
  const tier = getAffinityTier();
  const sgR = state.sceneGame;
  state.pendingRequest = null;
  clearSpeech();

  if (req.type === "resign") {
    if (accepted) {
      state.winner = state.human;
      state.suggestion = null;
      if (state.gameTracker) state.gameTracker.endedByResign = true;
      clearPlayerIdleReminder();
      clearSpeech();
      await archiveGame();
      if (state.gameGen !== gen) return;
      settleGameMemory({ outcome: "human_win", endedByResign: true });
      settleEndReward(4);
      const playedEnd = runEndScenes(true);
      if (sgR) sgR.lossAt = Date.now();
      if (!playedEnd) speakResult(pickProactiveResignAcceptedLine(tier), "panic", 5200);
      render();
      return;
    }
    if (sgR) {
      sgR.aiResignRejected = true;
      sgR.aiResignRejectPly = state.moves.length;
      sgR.rejectedTypes = Array.from(new Set([...(sgR.rejectedTypes || []), "resign"]));
    }
    state.busy = true;
    render();
    speak(pickProactiveResignRejectedLine(tier), "panic", 4400);
    await commitAiMove(req.ev);
    if (state.gameGen !== gen) return;
    petMaybeE10();
    return;
  }

  if (req.type === "draw") {
    if (accepted) {
      state.winner = 0;
      state.suggestion = null;
      clearSpeech();
      await archiveGame();
      if (state.gameGen !== gen) return;
      settleGameMemory({ outcome: "draw", endedByResign: false });
      settleEndReward(1);
      runEndScenes(false);
      speakResult(pickProactiveDrawAcceptedLine(tier), "idle", 4800);
      render();
      return;
    }
    if (sgR) {
      sgR.humanRejectedAiDraw = true;
      sgR.rejectedTypes = Array.from(new Set([...(sgR.rejectedTypes || []), "draw"]));
    }
    state.busy = true;
    render();
    speak(pickProactiveDrawRejectedLine(tier), "smug", 4200);
    await commitAiMove(req.ev);
    if (state.gameGen !== gen) return;
    petMaybeE10();
    return;
  }

  if (req.type === "undo") {
    if (!accepted) {
      if (sgR) sgR.rejectedTypes = Array.from(new Set([...(sgR.rejectedTypes || []), "undo"]));
      state.busy = true;
      render();
      speak(pickProactiveUndoRejectedLine(tier), "panic", 4200);
      await commitAiMove(req.ev);
      if (state.gameGen !== gen) return;
      petMaybeE10();
      return;
    }

    const snapshotMoves = state.moves.map(({ r, c, player }) => ({ r, c, player }));
    const memoryBeforeUndo = state.gameTracker && { ...state.gameTracker };
    const prevAi = state.prevAiTurn;
    const aiPlayer = state.human === 1 ? 2 : 1;
    state.busy = true;
    scheduleThinkMood();
    render();

    try {
      if (!prevAi?.move || snapshotMoves.length < 2) {
        throw new Error("no_prev_ai_move");
      }
      const undone = await call("undo", { humanPlayer: state.human, by: "ai" });
      if (state.gameGen !== gen) return;
      state.moves = parseMoves(undone.moves);
      state.current = state.moves.length % 2 === 0 ? 1 : 2;
      state.winner = undone.winner ?? null;
      if (state.gameTracker) state.gameTracker.hadUndo = true;
      rollbackGameMemory(state.moves.length);

      const res = await call("analyze", {
        player: aiPlayer,
        forbiddenRootMove: [prevAi.move.r, prevAi.move.c],
        tempScale: XIAOJING_RULES.proactiveUndoTempScale,
      });
      if (state.gameGen !== gen) return;
      clearThinkMood();
      const retryEv = evalFromAnalyze(res, aiPlayer);
      if (retryEv.noAlternative || !retryEv.move) {
        throw new Error("no_alternative");
      }
      state.lastEval = retryEv;
      state.prevAiAdvantage = retryEv.aiAdvantage;
      state.aiFlatStreak = 0;
      addAffinity(2);
      await commitAiMove(retryEv);
      if (state.gameGen !== gen) return;
      const sgUndo = state.sceneGame;
      if (sgUndo) {
        sgUndo.aiUndoAccepted = true;
        sgUndo.aiUndid = true;
      }
      const e04Played = sgUndo && sgUndo.humanUndid && sgUndo.aiUndid && !sgUndo.e04Played
        ? scene("E04", "smug", { turnId: `e04-${state.moves.length}` })
        : false;
      if (e04Played && sgUndo) sgUndo.e04Played = true;
      if (!e04Played) speak(pickProactiveUndoAcceptedLine(tier), tier.lv >= 4 ? "idle" : "smug", 4800);
      triggerPetBounce();
    } catch (_) {
      if (state.gameGen !== gen) return;
      try {
        await call("reset", { humanPlayer: state.human });
        if (state.gameGen !== gen) return;
        if (snapshotMoves.length) await call("rebuild", { moves: snapshotMoves });
        if (state.gameGen !== gen) return;
        if (memoryBeforeUndo?.epoch === state.memoryEpoch) state.gameTracker = memoryBeforeUndo;
        state.moves = snapshotMoves;
        state.current = state.moves.length % 2 === 0 ? 1 : 2;
        state.winner = null;
      } catch (restoreError) {
        if (state.gameGen !== gen) return;
        throw restoreError;
      }
      speak("唔…算了一圈好像没有更好的替代走法，那还是按原计划下吧！", "panic", 4400);
      await commitAiMove(req.ev);
    }
  }
}

async function triggerAiMove() {
  if (state.winner !== null) {
    state.busy = false;
    clearThinkMood();
    render();
    return;
  }
  const gen = state.gameGen;
  state.analyzing = false;
  state.busy = true;
  state.thinkStartedAt = Date.now();
  state.thinkHarassedPoke = false;
  state.thinkHarassedDizzy = false;
  state.thinkPokeCount = 0;
  scheduleThinkMood();
  render();
  const res = await call("analyze", { player: state.current });
  if (state.gameGen !== gen) return;
  const holdRem = state.dizzyHoldUntil - Date.now();
  if (holdRem > 0) {
    await new Promise((resolve) => setTimeout(resolve, holdRem));
    if (state.gameGen !== gen) return;
  }
  const thinkDurationMs = Date.now() - state.thinkStartedAt;
  const harassedPoke = state.thinkHarassedPoke;
  const harassedDizzy = state.thinkHarassedDizzy;
  state.dizzyHoldUntil = 0;
  clearThinkMood();
  const ev = evalFromAnalyze(res, state.current);
  state.lastEval = ev;
  let aiRoundInfo = null;

  if (state.mode === "ai" && state.gameTracker) {
    const tracker = state.gameTracker;
    const assistExcluded = Boolean(tracker.assistRoundPending);
    tracker.assistRoundPending = false;
    if (assistExcluded) {
      // A hint interrupts a run of independent observations.
      const tracking = { ...createSustainedTracking(), firstStartPly: tracker.tracking.firstStartPly };
      recordTrackerEvent("ai", state.moves.length, 0, 0, tracking, "assist_excluded");
      aiRoundInfo = { ev, assistExcluded: true, round: { tracking, eventType: "assist_excluded" } };
    } else {
      const round = evaluateSustainedLossRound(
        tracker.tracking,
        {
          allCandidatesChecked: ev.allCandidatesChecked && ev.ranked.every(row => row.score_complete === true),
          rankedStates: (ev.ranked || []).map((item) => item?.state),
          rankedCount: (ev.ranked || []).length,
          openingSource: ev.openingSource,
        },
        {
          ply: state.moves.length,
          aiState: ev.aiState,
          assistExcluded: false,
        }
      );
      const learning = memoryLearningActive();
      // One event per human move. A missed immediate win/block outranks search-derived evidence.
      const last = tracker.events.at(-1);
      const humanEvent = last?.kind === "human" && last.basePly === state.moves.length ? tracker.events.pop() : null;
      const delta = humanEvent?.delta < 0 ? humanEvent.delta : round.delta || humanEvent?.delta || 0;
      recordTrackerEvent(
        "ai",
        state.moves.length,
        learning ? delta : 0,
        learning ? round.missedDelta : 0,
        round.tracking,
        round.eventType
      );
      aiRoundInfo = { ev, assistExcluded: false, round };
    }
  }

  if (state.mode === "ai" && state.petProactive && ev.hasValidScore && ev.move) {
    const tier = getAffinityTier();
    const ply = state.moves.length;

    // 1. Proactive Undo Check
    const prev = state.prevAiTurn;
    const undoTriggered = ply >= XIAOJING_RULES.minPlyForProactiveUndo
      && !state.proactiveUsed.undo
      && !state.proactiveRolled.undo
      && prev
      && prev.hasOtherNonLosingCandidate
      && (
        (prev.aiState === 1 && ev.aiState === -1)
        || (prev.aiAdvantage >= 0 && ev.aiState === -1)
        || ((prev.aiAdvantage - ev.aiAdvantage) >= XIAOJING_RULES.undoDropThreshold && ev.aiAdvantage <= XIAOJING_RULES.undoLowScoreThreshold)
      );

    if (undoTriggered) {
      state.proactiveRolled.undo = true;
      if (Math.random() < tier.proactiveUndoProb) {
        state.proactiveUsed.undo = true;
        state.busy = false;
        clearSpeech();
        state.pendingRequest = {
          type: "undo",
          ev,
          text: pickProactiveUndoRequestLine(tier),
          mood: "panic",
        };
        setPetMood("panic", 0);
        render();
        triggerPetBounce();
        return;
      }
    }

    // 2. Proactive Resign Check（原门槛保留，叠加持续全败轮数与实力/错失门槛）
    const tracker = state.gameTracker;
    const humanThreatCount = immediateFivePoints(state.moves, state.human, SIZE).length;
    const aiThreatCount = immediateFivePoints(state.moves, state.current, SIZE).length;
    const missedTotal = tracker?.missedDelta || 0;
    const resignGateOpen = canRequestProactiveResign({
      enabled: memoryLearningActive(),
      effective: effectiveStrength({ ...state.memory.skill, P: state.memory.skill.S + (tracker?.pDelta || 0) }),
      missed: missedTotal,
      consecutiveLosing: tracker?.tracking?.consecutiveLosing || 0,
      ply,
      minPly: XIAOJING_RULES.minPlyForProactiveResign,
      allCandidatesChecked: ev.allCandidatesChecked === true,
      allCandidatesLosing: ev.allCandidatesLosing && ev.ranked.every(row => row.score_complete === true),
      doubleImmediateWin: humanThreatCount >= 2,
      aiHasImmediateWin: aiThreatCount > 0,
      alreadyRolled: state.proactiveRolled.resign,
    });
    const resignTriggered = resignGateOpen
      && !state.pendingRequest
      && !state.proactiveRolled.resign;

    if (resignTriggered) {
      state.proactiveRolled.resign = true;
      if (Math.random() < tier.proactiveResignProb) {
        if (state.sceneGame) {
          state.sceneGame.aiResignRequested = true;
          state.sceneGame.j04 = null;
          state.sceneGame.j09Eligible = false;
        }
        clearSpeech();
        state.pendingRequest = {
          type: "resign",
          ev,
          text: pickProactiveResignRequestLine(tier),
          mood: "panic",
        };
        state.busy = false;
        setPetMood("panic");
        triggerPetBounce();
        render();
        return;
      }
    }

    // 3. Proactive Draw Check
    const isFlat = ev.aiState === 0
      && ev.aiAdvantage >= XIAOJING_RULES.proactiveDrawMinScore
      && ev.aiAdvantage <= XIAOJING_RULES.proactiveDrawMaxScore;
    state.aiFlatStreak = isFlat ? state.aiFlatStreak + 1 : 0;

    const drawTriggered = ply >= XIAOJING_RULES.minPlyForProactiveDraw
      && !state.proactiveUsed.draw
      && !state.proactiveRolled.draw
      && state.aiFlatStreak >= XIAOJING_RULES.proactiveDrawConsecutiveTurns;

    if (drawTriggered) {
      state.proactiveRolled.draw = true;
      if (Math.random() < tier.proactiveDrawProb) {
        state.proactiveUsed.draw = true;
        state.busy = false;
        let drawText = pickProactiveDrawRequestLine(tier);
        if (state.sceneGame?.aiRejectedHumanDraw) {
          const e07 = petEvents.text("E07", {});
          if (e07) {
            drawText = e07;
            state.sceneGame.aiRejectedHumanDraw = false;
          }
        }
        clearSpeech();
        state.pendingRequest = {
          type: "draw",
          ev,
          text: drawText,
          mood: "idle",
        };
        setPetMood("idle", 0);
        render();
        triggerPetBounce();
        return;
      }
    }
  }

  // 4. Normal AI Move（隐藏记忆只影响第 2..10 手，第 1 手与第 11 手起绝不改动）
  let chosenEv = ev;
  if (memoryLearningActive() && state.mode === "ai" && chosenEv.move) {
    const resultPly = state.moves.length + 1;
    const aiPlayer = state.current;
    if (memoryInfluencesPly(resultPly)) {
      const multi = Array.isArray(chosenEv.ranked) && chosenEv.ranked.length >= 2;
      if (!isMemoryChoiceProtected(chosenEv, state.moves, aiPlayer, multi)) {
        if (multi) {
          chosenEv = rerankEvWithMemory(chosenEv, state.moves, aiPlayer);
        } else {
          const explored = await exploreBookOpening(chosenEv, gen, state.moves, aiPlayer, resultPly);
          if (explored === null) return;
          chosenEv = explored;
        }
      }
    }
  }
  if (state.gameGen !== gen) return;
  state.lastEval = chosenEv;
  await commitAiMove(chosenEv, { thinkDurationMs, harassedPoke, harassedDizzy, roundInfo: aiRoundInfo });
}

async function handleBoardClick(event) {
  if (state.replay || state.pendingRequest) return;
  if (state.busy && !state.analyzing) {
    if (state.mode === "ai" && state.current !== state.human && state.winner === null) {
      const key = matchScenes.tap(true);
      if (key && beginPetInteraction()) scene(key, "idle", { direct: true });
    }
    return;
  }
  if (state.winner !== null || !state.started) beginPetInteraction();
  if (state.winner !== null) {
    const tier = getAffinityTier();
    speak(pickFresh(tier.lv <= 2
      ? [
          "这盘已经结束啦！还想切磋的话点右下角「新局」嘛～",
          "喂，胜负都分出来了还点棋盘干嘛？快开「新局」啦！",
          "已经终局咯！不服气就点右下角「新局」再来一战！",
        ]
      : [
          "这盘已经分出胜负啦～想再来一局的话点右下角「新局」哦！",
          "终局棋盘只能欣赏不能落子啦，点「新局」我们继续下吧～",
          "意犹未尽吗？点右下角「新局」，小鲸马上陪你开下一盘！",
        ]), "idle", 3400);
    triggerPetBounce();
    return;
  }
  if (!state.started) {
    state.preStartClicks += 1;
    const tier = getAffinityTier();
    if (state.preStartClicks >= 3) {
      speak(pickFresh(tier.lv <= 2
        ? [
            "别狂点棋盘啦！！点下面正中间那个「开始」按钮啊喂！！",
            "棋盘都要被你戳穿了！先点下方「开始」才能落子啦～",
            "喂！急什么急，眼睛看下面，点那个「开始」键！！",
          ]
        : [
            "呜哇别猛戳棋盘啦～点一下下面正中的「开始」就能下啦！",
            "好啦好啦知道你很急，快点底部那个「开始」按钮嘛～",
            "棋盘都在抖啦！先点下面的「开始」键，小鲸马上陪你下！",
          ]), "panic", 3600);
    } else if (tier.lv <= 2) {
      speak(pickFresh([
        "还没点下面「开始」就想偷跑落子呀？",
        "喂喂，先点底下的「开始」按钮啦，急什么呢～",
        "还没开局呢，点一下下方正中的「开始」再落子哦～",
      ]), "smug", 3200);
    } else {
      speak(pickFresh([
        "还没点「开始」哦～先点下面正中的按钮开局吧！",
        "别急别急，点一下底部的「开始」就可以落子啦～",
        "先点下面的「开始」键呀，小鲸已经准备好等你了！",
      ]), "idle", 3200);
    }
    triggerPetBounce();
    return;
  }
  if (state.mode === "ai" && state.current !== state.human) return;
  const canvas = boardEl();
  const rect = canvas.getBoundingClientRect();
  const pt = canvasPoint(event.clientX - rect.left, event.clientY - rect.top, rect.width);
  if (pt && state.moves.some(m => m.r === pt.r && m.c === pt.c)) {
    const key = matchScenes.tap(false);
    if (key && beginPetInteraction()) scene(key, "idle", { direct: true });
    return;
  }
  if (pt) await playMove(pt, false);
}

function canvasPoint(x, y, size) {
  const cell = size / SIZE;
  const pad = cell / 2;
  const c = Math.round((x - pad) / cell);
  const r = Math.round((y - pad) / cell);
  if (r < 0 || r >= SIZE || c < 0 || c >= SIZE) return null;
  return { r, c };
}

async function playMove(pt, fromAssist) {
  const gen = state.gameGen;
  try {
    await placeStone(pt, fromAssist, gen);
  } catch (err) {
    gameActionFailed(err, gen);
  }
}

async function placeStone(pt, fromAssist, gen) {
  if (state.pendingRequest || state.winner !== null) return;
  if (!fromAssist && state.mode === "ai" && state.current !== state.human) return;
  if (state.busy && !state.analyzing) return;
  const sg = state.sceneGame;
  const nowMove = Date.now();
  const idleBeforeMove = nowMove - (state.petLastActiveAt || nowMove);
  state.petLastActiveAt = nowMove;
  const interruptedAnalysis = Boolean(state.analyzing);
  const suggestedBefore = state.suggestion;
  const suggestedEvalBefore = state.lastEval;
  if (state.analyzing) cancelActiveAnalysis();
  state.busy = true;
  state.error = null;
  state.consecutiveDrawOffers = 0;
  if (sg) { sg.menuToggleCount = 0; sg.menuHadAnalyze = false; sg.i01Pending = false; }
  clearSpeech();
  render();

  clearPlayerIdleReminder();
  const moveGapMs = state.playerTurnStartedAt ? (Date.now() - state.playerTurnStartedAt) : 9999;
  const previousMoves = state.moves.map(({ r, c, player }) => ({ r, c, player }));
  const mover = state.current;
  const plyBefore = previousMoves.length;
  const followedSuggestion = state.mode === "ai" && (
    fromAssist
    || (suggestedBefore && pt.r === suggestedBefore.r && pt.c === suggestedBefore.c)
  );
  const assistRound = state.mode === "ai" && (
    fromAssist
    || followedSuggestion
    || state.gameTracker?.assistAdvisedPly === plyBefore
  );
  const moved = await call("move_stone", { r: pt.r, c: pt.c, player: mover });
  if (state.gameGen !== gen) return;
  if (sg && state.playerTurnStartedAt && moveGapMs < 180000) {
    sg.playerMoveGaps.push(moveGapMs);
    if (sg.playerMoveGaps.length > 8) sg.playerMoveGaps.shift();
  }
  if (state.mode === "ai" && moveGapMs < 1500) {
    state.fastMoveStreak += 1;
  } else {
    state.fastMoveStreak = 0;
  }

  if (followedSuggestion) {
    if (state.gameTracker) state.gameTracker.adoptedPly = state.gameTracker.adoptedPly ?? state.moves.length + 1;
    state.usedAssistInPvE = true;
    state.adoptedAssistCount += 1;
    if (sg) {
      sg.assistMissStreak = 0;
      sg.adoptedCoord = suggestedBefore ? coordText(suggestedBefore) : null;
      sg.adoptedPly = state.moves.length;
      sg.adoptedSuggestion = { ply: state.moves.length, blackScore: suggestedEvalBefore?.blackScore, human: suggestedEvalBefore?.humanPerspective };
      sg.i08Pending = null;
    }
    if (state.adoptedAssistCount <= 2) {
      const tier = getAffinityTier();
      state.preserveSpeechOnce = true;
      speak(pickFresh(tier.lv <= 2
        ? [
            "哼，居然真的照抄小鲸的作业了！",
            "用小鲸的思路来打小鲸，你也真有意思呢～",
            "乖乖照着推荐点落子啦？接下来看我怎么破自己这招！",
          ]
        : tier.lv >= 4
          ? [
              "嘿嘿，听军师的准没错吧～",
              "采纳我的建议啦？那接下来我可得认真应付自己设的局咯！",
              "选了小鲸推荐的这手呢～感觉咱俩越来越有默契啦！",
            ]
          : [
              "直接照着我标的点下呀，挺信任小鲸的嘛～",
              "采纳军师建议咯！那现在换对手小鲸来接招！",
              "哼哼，偷师成功，不过下一手可别全靠我哦～",
            ]), tier.lv >= 4 ? "idle" : "smug", 3600);
    }
  } else if (state.mode === "ai" && state.fastMoveStreak >= 3 && !state.fastMoveTeased) {
    state.fastMoveTeased = true;
    state.preserveSpeechOnce = true;
    const tier = getAffinityTier();
    speak(pickFresh(tier.lv <= 2
      ? [
          "喂喂你落这么快真的看清了吗？待会儿可别又喊悔棋哦！",
          "连着三手秒下？！你是在比手速还是在下五子棋呀！",
          "手速这么快，小心一不留神踩进小鲸的陷阱里哦～",
        ]
      : [
          "哇好果断的手速！看来你对这盘早就胸有成竹啦～",
          "啪啪啪连落三子好干脆呀！节奏带得飞起呢～",
          "下得好快！小鲸得集中注意力跟上你的节奏才行～",
        ]), tier.lv <= 2 ? "smug" : "idle", 3600);
  }

  playStoneSound(false);
  state.moves = parseMoves(moved.moves);
  state.current = state.moves.length % 2 === 0 ? 1 : 2;
  state.winner = moved.winner ?? null;
  state.suggestion = null;

  // 玩家落子成功后的主动/半主动台词：不伪造未完成分析结果。
  if (sg) {
    const landed = state.moves[state.moves.length - 1];
    if (interruptedAnalysis) scene("D01", "think", { turnId: `d01-${plyBefore}` });
    if (state.mode === "ai" && suggestedBefore && !followedSuggestion) {
      sg.assistMissStreak = (sg.assistMissStreak || 0) + 1;
      const d02Key = sg.assistMissStreak >= 3 ? "D02B" : "D02A";
      scene(d02Key, sg.assistMissStreak >= 3 ? "smug" : "idle", { turnId: `d02-${plyBefore}` });
      sg.pendingMissedSuggestion = {
        ply: plyBefore + 1,
        coord: coordText(suggestedBefore),
        blackScore: suggestedEvalBefore?.blackScore,
        human: state.human,
      };
      if (sg.i08Pending && !(landed.r === sg.i08Pending.r && landed.c === sg.i08Pending.c)) {
        sg.i08Pending.actualPly = plyBefore + 1;
      }
    }
    if (sg.undoLastRemoved && landed && landed.r === sg.undoLastRemoved.r && landed.c === sg.undoLastRemoved.c && state.moves.length === sg.undoLastRemoved.ply) {
      scene("E03", "think", { turnId: `e03-${plyBefore}` });
      sg.undoLastRemoved = null;
    } else if (sg.undoRepeatPly >= 2) {
      scene("E03", "think", { turnId: `e03r-${plyBefore}` });
      sg.undoRepeatPly = 0;
    }
    if (idleBeforeMove >= 120000) scene("G04B", "idle", { turnId: `g04b-${plyBefore}` });
  }

  if (state.mode === "ai" && mover === state.human) {
    matchScenes.human(state.moves, moveGapMs, suggestedBefore);
    if (sg) sg.humanTurnCount = (sg.humanTurnCount || 0) + 1;
    const playedPoint = { r: pt.r, c: pt.c };
    if (memoryLearningActive()) {
      const humanEvent = evaluateHumanTurnEvent({
        previousMoves,
        playedPoint,
        humanPlayer: state.human,
        humanWon: state.winner === state.human,
        assistExcluded: assistRound,
        size: SIZE,
      });
      if (humanEvent.event && (humanEvent.delta || humanEvent.event)) {
        recordTrackerEvent(
          "human",
          state.moves.length,
          humanEvent.delta,
          0,
          { ...state.gameTracker.tracking },
          humanEvent.event
        );
      }
    }
    if (state.gameTracker) {
      state.gameTracker.assistRoundPending = assistRound;
      if (state.gameTracker.assistAdvisedPly === plyBefore) state.gameTracker.assistAdvisedPly = null;
    }
  }

  if (state.winner !== null) {
    clearSpeech();
    await archiveGame();
    if (state.gameGen !== gen) return;
    settleGameMemory({
      outcome: state.winner === state.human ? "human_win" : state.winner === 0 ? "draw" : "human_loss",
      endedByResign: false,
    });
    state.busy = false;
    const sgEnd2 = state.sceneGame;
    if (state.mode === "ai" && sgEnd2) {
      if (state.winner === state.human) sgEnd2.lossAt = Date.now();
      else if (state.winner !== 0) sgEnd2.aiWon = true;
    }
    const endScenePlayed = state.mode === "ai" ? runEndScenes(false) : false;
    if (state.mode === "ai") {
      const reward = (state.winner === state.human || state.moves.length >= XIAOJING_RULES.longGameAffinityPly) ? 4 : 2;
      settleEndReward(reward);
      const tier = getAffinityTier();
      const isBlitz = state.moves.length <= 12;
      if (endScenePlayed) {
        // 正式特殊赛后句已播
      } else if (state.winner === state.human && state.aiWasWinning) {
        speakResult(pickFresh([
          "呜哇！！刚才明明是我大优的，怎么被你硬生生翻盘了啦！",
          "惊天大逆转？！小鲸刚才明明占尽上风的说…服气了服气了！",
          "居然从绝境翻盘反杀我了！你这盘韧性太强啦！",
        ]), "panic", 5200);
      } else if (state.winner === state.human && isBlitz) {
        speakResult(pickFresh([
          "诶？！十几手就被你秒了？！小鲸刚才是不是还没睡醒啊…",
          "闪电战翻车啦！才下这么几步就被五连了，快重开一局！",
          "呜哇好快的速杀！热身都还没结束就被你赢走啦！",
        ]), "panic", 5200);
      } else {
        speakResult(
          state.winner === state.human
            ? pickFresh(tier.lv <= 2
                ? [
                    "哼，这次算你厉害，居然赢了小鲸！下盘等着瞧！",
                    "唔哇！被五连了…肯定是你运气好，再来一局！",
                    "可恶，输掉了！小鲸记仇了哦，快开新局！",
                    "切…这手确实防不住，算你蒙对了！",
                  ]
                : [
                    "哇，漂亮的五连！这次是你赢啦～",
                    "服气啦！你这盘下得太稳了，小鲸甘拜下风～",
                    "居然真的赢了小鲸，好厉害呀！再来一盘嘛～",
                    "呜哇输掉了，但跟你对弈好开心！",
                  ])
            : pickFresh([
                "承让啦，棋逢小鲸可没那么好赢哦～",
                "五子连珠！小鲸今天手感火热呢～",
              ]),
          state.winner === state.human ? "panic" : "smug",
          5000
        );
      }
    } else {
      const winLabel = state.winner === 0 ? "和棋" : `${playerName(state.winner)}方`;
      speakResult(pickFresh(state.winner === 0
        ? [
            "双方握手言和！小鲸搬小板凳看得好过瘾～",
            "势均力敌的一盘好棋！要不要换小鲸上场来一局？",
            "平局收场！你们俩旗鼓相当呢～",
          ]
        : [
            `${winLabel}拿下！小鲸鼓掌～赢家要不要跟我切磋一局？`,
            `精彩的五连！${winLabel}获胜，小鲸围观得很开心哦～`,
            `裁判小鲸宣布：本局${winLabel}胜出！要不要再来一盘？`,
          ]), "smug", 4800);
    }
    scheduleG09();
    render();
    return;
  }

  if (state.mode === "ai" && state.current !== state.human) {
    await triggerAiMove();
  } else {
    state.busy = false;
    setPetMood("idle");
    render();
  }
}

async function analyzeCurrent() {
  if (state.page !== "game" || state.replay || state.pendingRequest || !state.started || state.winner !== null) return;
  if (state.busy) return;
  if (state.mode === "ai" && state.current !== state.human) return;
  const gen = state.gameGen;
  beginPetInteraction();
  const seq = ++state.analysisSeq;
  const player = state.current;
  state.analyzing = true;
  state.busy = true;
  state.error = null;
  const sgA = state.sceneGame;
  if (sgA) { sgA.menuHadAnalyze = true; sgA.i01Pending = false; sgA.menuToggleCount = 0; }
  // 请求时提示（P2），正式结果到来时由 P1 让位。
  if (state.mode === "ai" && sceneMemoryAllowed() && sgA) {
    let reqScenePlayed = false;
    if (sgA.aiResignRejected) {
      reqScenePlayed = scene("I04", "think", { turnId: `i04-${state.moves.length}-${seq}` });
    } else if (petIsSustainedLosing() || Math.random() < 0.08) {
      const tr = state.gameTracker?.tracking;
      const longer = (tr?.consecutiveLosing || 0) >= 4 || (tr?.maintainedCount || 0) >= 1;
      reqScenePlayed = scene(longer ? "I03B" : "I03A", "think", { turnId: `i03-${state.moves.length}-${seq}` });
    } else if (state.prevAiTurn?.aiState === 1) {
      reqScenePlayed = scene("I05", "idle", { turnId: `i05-${state.moves.length}-${seq}` });
    }
    if (reqScenePlayed) state.preserveSpeechOnce = true;
    sgA.humanTurnRequested = { ...(sgA.humanTurnRequested || {}), [(sgA.humanTurnCount || 0) + 1]: true };
  } else if (state.mode === "local" && sgA) {
    sgA.localAssistLog = [...(sgA.localAssistLog || []), player].slice(-4);
  }
  if (!state.petSpeech) {
    speak(pickFresh(["让我瞧瞧这一步～", "我再往后算几手。", "好，我看看棋盘。"]), "think", 2200);
    state.preserveSpeechOnce = true;
  }
  scheduleThinkMood();
  render();
  let hadAnalysisError = false;
  try {
    const res = await call("analyze", { player, assist: true });
    if (state.analysisSeq !== seq || state.gameGen !== gen || !state.analyzing) return;
    const ev = evalFromAnalyze(res, player);
    // 结果必须替换面板寒暄，即使引擎比思考动效更快返回。
    clearSpeech();
    state.preserveSpeechOnce = false;
    state.lastEval = ev;
    state.suggestion = ev.move;
    if (state.mode === "ai" && state.gameTracker) {
      state.gameTracker.assistAdvisedPly = state.moves.length;
    }
    if (sgA) {
      const humanPersp = (score) => (state.human === 1 ? score : -score);
      const newP = ev.hasValidScore ? humanPersp(ev.blackScore) : null;
      if (sgA.pendingMissedSuggestion && newP !== null && Number.isFinite(sgA.pendingMissedSuggestion.blackScore)) {
        const oldP = humanPersp(sgA.pendingMissedSuggestion.blackScore);
        const diff = newP - oldP;
        if (Math.abs(diff) >= 150) sgA.d03Verdict = diff >= 0 ? "improved" : "worse";
        sgA.pendingMissedSuggestion = null;
      }
      if (sgA.adoptedSuggestion && newP !== null && Number.isFinite(sgA.adoptedSuggestion.blackScore)) {
        const oldP = humanPersp(sgA.adoptedSuggestion.blackScore);
        if (newP - oldP >= 150) sgA.d04 = true;
        sgA.adoptedSuggestion = null;
      }
      const humanAdv = ev.hasValidScore ? newP : -9999;
      sgA.recentAnalysisAdvantage = humanAdv >= 280;
      sgA.recentAnalysisPly = state.moves.length;
      if (state.mode === "ai" && ev.move && ev.coord !== "--") {
        sgA.i08Pending = ev.aiState === -1 && ev.hasValidScore ? { ply: state.moves.length, r: ev.move.r, c: ev.move.c, coord: ev.coord, actualPly: null } : null;
      }
      hadAnalysisError = Boolean(sgA.analysisError);
      sgA.analysisError = false;
    }
    if (state.mode === "ai") {
      state.assistAnalyzeCount += 1;
      const tier = getAffinityTier();
      let formalAssistPlayed = false;
      if (sgA && ev.move && ev.coord !== "--") {
        // I06：本次辅助实际返回玩家视角硬胜且有合法建议点。
        if (ev.hasValidScore && ev.aiState === -1 && Math.random() < 0.5) {
          if (scene("I06", "idle", { coord: ev.coord, turnId: `i06-${state.moves.length}-${seq}` })) {
            formalAssistPlayed = true;
          }
        }
        // D05：连续五个玩家回合中至少四回合求助（替换普通多次求助句）。
        if (!formalAssistPlayed && sgA) {
          const turnNow = (sgA.humanTurnCount || 0) + 1;
          const req = sgA.humanTurnRequested || {};
          let hits = 0;
          for (let t = turnNow - 4; t <= turnNow; t++) if (t >= 1 && req[t]) hits += 1;
          if (turnNow >= 5 && hits >= 4) {
            if (scene("D05", "smug", { coord: ev.coord, turnId: `d05-${state.moves.length}-${seq}` })) {
              formalAssistPlayed = true;
            }
          }
        }
      }
      let suppressAssistLine = formalAssistPlayed;
      if (!formalAssistPlayed && hadAnalysisError && sgA) {
        if (ev.move && scene("G20", "idle", { coord: ev.coord, turnId: `g20-${state.moves.length}-${seq}` })) suppressAssistLine = true;
      }
      if (suppressAssistLine) {
        // 正式结果/恢复提示优先，普通建议句让位。
      } else if (state.assistAnalyzeCount >= 3) {
        speakResult(pickFresh(tier.lv <= 2
          ? [
              `这局已经问我 ${state.assistAnalyzeCount} 次啦！${ev.coord} 标好了，干脆让小鲸自己跟自己下算了～`,
              `第 ${state.assistAnalyzeCount} 次借算力！走 ${ev.coord}，再问小鲸要收咨询费咯！`,
              `又来抄作业呀？${ev.coord} 给你，下盘试着自己多算两步嘛～`,
            ]
          : [
              `嘿嘿这局都喊军师 ${state.assistAnalyzeCount} 次咯，走 ${ev.coord}，下完记得请小鲸吃小鱼干呀～`,
              `第 ${state.assistAnalyzeCount} 次军师支援送达！试试 ${ev.coord}，小鲸随时罩着你～`,
              `虽然这局问了好几次，不过看在咱俩交情份上，${ev.coord} 依然倾囊相授！`,
            ]), tier.lv >= 4 ? "idle" : "smug");
      } else if (tier.lv >= 4) {
        speakResult(pickFresh([
          `才、才不是想帮你呢…${ev.coord} 标在棋盘上了，快下吧～`,
          `悄悄帮你算好啦，${ev.coord} 这步最稳哦～`,
          `帮着你打我自己什么的…好吧，试试 ${ev.coord} 吧！`,
          `只给你看这一次哦，${ev.coord} 是目前最优解～`,
          `小鲸偷偷把杀招写在 ${ev.coord} 了，接好咯！`,
          `嗯…如果我是你的话，这一手会走 ${ev.coord} 哦～`,
        ]), "idle");
      } else if (tier.lv <= 2) {
        speakResult(pickFresh([
          "杂鱼~打不过小鲸就找小鲸自己打自己？真不要脸呢～",
          `行吧行吧，${ev.coord} 给你标出来了，抄作业总行了吧～`,
          "每步都要问小鲸，那这盘到底是谁在下呀？",
          `喏，${ev.coord}！顺便提醒你，左右互搏输了可别哭哦～`,
          "脑袋已经彻底放弃思考了吗？真拿你没办法呢～",
          `连 ${ev.coord} 都看不出来呀，小鲸教你下好了！`,
          `算完啦，走 ${ev.coord}！别又手滑点歪了哦～`,
        ]), "smug");
      } else {
        speakResult(pickFresh([
          "居然找对手小鲸开外挂？左右互搏输了可别赖我哦～",
          `标在 ${ev.coord} 啦，抄完这手记得靠自己想想下一步！`,
          "又来找我借算力？下次赢了不许吹牛哦～",
          `帮你看了一眼，${ev.coord} 挺不错的，接好咯！`,
          `这一手推荐 ${ev.coord}，不过接下来的应对小鲸可不放水哦～`,
          `点在 ${ev.coord} 就能稳住节奏，谢礼待会再算！`,
        ]), "smug");
      }
    } else {
      let localScenePlayed = false;
      if (sgA && ev.move && ev.coord !== "--") {
        const log = sgA.localAssistLog || [];
        const last = log[log.length - 1], prev = log[log.length - 2];
        if (last && prev && last !== prev) {
          if (scene("D06", "idle", { coord: ev.coord, turnId: `d06-${state.moves.length}-${seq}` })) {
            localScenePlayed = true;
            sgA.localAssistLog = [];
          }
        }
      }
      if (!localScenePlayed && hadAnalysisError && sgA) {
        if (ev.move && scene("G20", "idle", { coord: ev.coord, turnId: `g20-${state.moves.length}-${seq}` })) localScenePlayed = true;
      }
      if (!localScenePlayed) {
        speakResult(pickFresh([
          `军师小鲸建议下在 ${ev.coord}，去把对面打哭吧！`,
          `这步下 ${ev.coord}，对面绝对头皮发麻～`,
          `听小鲸的，落子 ${ev.coord}，节奏直接拿捏！`,
          `算透啦！${ev.coord} 一手下去对面基本没戏～`,
          `看好了，${ev.coord} 就是这盘的胜负手，快落子！`,
          `对面防线漏在这儿啦——直接戳 ${ev.coord}！`,
        ]), "smug");
      }
    }
  } catch (err) {
    if (state.analysisSeq !== seq || state.gameGen !== gen || !state.analyzing) return;
    markGameMemoryAbnormal();
    if (state.sceneGame) state.sceneGame.analysisError = true;
    state.error = String(err);
  } finally {
    if (state.analysisSeq === seq && state.gameGen === gen && state.analyzing) {
      state.analyzing = false;
      state.busy = false;
      state.dizzyHoldUntil = 0;
      clearThinkMood();
      if (state.petMood === "think" || state.petMood === "dizzy") setPetMood("idle");
      render();
    }
  }
}

async function undoMove() {
  if (!beginPetInteraction()) return;
  const gen = state.gameGen;
  const tier = getAffinityTier();
  if (state.mode === "ai" && state.undoCount >= tier.maxUndos) {
    addAffinity(-1);
    speak(pickFresh([
      `本局已经悔棋 ${state.undoCount} 次啦！落子无悔，小鲸这次不给悔！`,
      `都悔了 ${state.undoCount} 回还想悔？棋品要掉光咯！`,
      "拒绝悔棋！这步你必须为自己的选择负责！",
      "不行不行，额度用完啦，再悔棋小鲸要掀棋盘了哦！",
    ]), "smug");
    triggerPetBounce();
    return;
  }

  state.busy = true;
  state.error = null;
  render();
  const by = state.mode === "ai" ? "human" : "last";
  const sgU = state.sceneGame;
  const prevMovesBeforeUndo = state.moves.map(({ r, c, player }) => ({ r, c, player }));
  const hadSuggestionBeforeUndo = Boolean(state.suggestion) || Boolean(sgU && sgU.adoptedPly != null && prevMovesBeforeUndo.length - sgU.adoptedPly <= 2);
  const res = await call("undo", { humanPlayer: state.human, by });
  if (state.gameGen !== gen) return;
  clearSpeech();
  state.moves = parseMoves(res.moves);
  state.current = state.moves.length % 2 === 0 ? 1 : 2;
  state.winner = res.winner ?? null;
  state.suggestion = null;
  if (state.gameTracker) state.gameTracker.hadUndo = true;
  rollbackGameMemory(state.moves.length);
  sceneRollback(state.moves.length);
  if (sgU && state.mode === "ai") {
    sgU.j04 = null;
    const wasHumanUndid = sgU.humanUndid;
    sgU.humanUndid = true;
    if (!wasHumanUndid && sgU.aiUndid && !sgU.e04Played) {
      if (scene("E04", "smug", { turnId: `e04-${state.moves.length}-${state.undoCount}` })) sgU.e04Played = true;
    }
    const removed = prevMovesBeforeUndo[state.moves.length];
    if (removed && removed.player === state.human) {
      const same = sgU.undoLastRemoved && sgU.undoLastRemoved.r === removed.r && sgU.undoLastRemoved.c === removed.c && sgU.undoLastRemoved.ply === state.moves.length + 1;
      sgU.undoRepeatPly = same ? (sgU.undoRepeatPly || 1) + 1 : 1;
      sgU.undoLastRemoved = { r: removed.r, c: removed.c, ply: state.moves.length + 1 };
    }
    if (hadSuggestionBeforeUndo) {
      scene("D07", "think", { turnId: `d07-${state.moves.length}-${state.undoCount}` });
    }
  }
  state.undoCount += 1;
  state.busy = false;
  render();

  if (state.mode === "ai") {
    if (state.undoCount >= 3) addAffinity(-1);
    if (tier.lv >= 4) {
      speak(pickFresh([
        "拿你没办法，就再让你悔一步吧～",
        "手滑了嘛？好啦，重新想清楚再落子哦～",
        "只此一次下不为例…好吧，对你可以稍微宽容一点点～",
      ]), "idle");
    } else if (state.undoCount === 1) {
      speak(pickFresh([
        "行吧行吧，让着你悔一步，别再手滑咯～",
        "才下完就后悔啦？勉强给你重来一次！",
        "好嘛，放你一马，这次可要看仔细点再下！",
      ]), "smug");
    } else {
      speak(pickFresh([
        "又悔棋？棋盘都要被你抠出坑啦！",
        "悔棋上瘾了是不是？小鲸快没耐心了哦！",
        "喂！一直时光倒流也太赖皮了吧！",
      ]), "panic");
    }
  }
}

async function handleDrawOffer() {
  if (!beginPetInteraction()) return;
  const gen = state.gameGen;
  if (state.mode !== "ai") {
    state.winner = 0;
    state.suggestion = null;
    clearSpeech();
    await archiveGame();
    if (state.gameGen !== gen) return;
    render();
    return;
  }
  state.consecutiveDrawOffers += 1;
  if (state.moves.length < XIAOJING_RULES.minPlyForDraw) {
    if (state.consecutiveDrawOffers >= 2) addAffinity(-1);
    speak(pickFresh([
      "才下不到 10 手就想求和？门都没有，认真下棋啦！",
      "刚开局就想和稀泥呀？至少下满 10 手再说！",
      "喂喂，棋盘都还没热呢就求和，小鲸可不答应！",
    ]), "smug");
    triggerPetBounce();
    return;
  }

  const tier = getAffinityTier();
  state.busy = true;
  scheduleThinkMood();
  render();
  const res = await call("analyze", { player: state.current });
  if (state.gameGen !== gen) return;
  const ev = evalFromAnalyze(res, state.current);
  state.lastEval = ev;
  state.busy = false;
  clearThinkMood();

  let accept = false;
  if (ev.aiState === 1) {
    accept = false;
  } else if (ev.aiState === -1) {
    accept = true;
  } else {
    let limit = tier.drawThreshold;
    if (ev.aiState === 2) limit = tier.drawThreshold * 0.5;
    else if (ev.aiState === -2) limit = tier.drawThreshold * 1.5;
    accept = ev.aiAdvantage <= limit;
  }

  if (!accept) {
    if (state.sceneGame) state.sceneGame.aiRejectedHumanDraw = true;
    if (state.consecutiveDrawOffers >= 2) addAffinity(-1);
    render();
    speak(pickFresh([
      "想求和？小鲸优势这么大才不上当呢，接着下！",
      "拒绝！眼看就要赢你了，休想糊弄过去～",
      "打不过就想和稀泥呀？门都没有！",
      "这局面跟我提和棋，你当小鲸看不懂棋盘吗？哼！",
    ]), "smug");
    const genE09 = state.gameGen;
    if (sceneMemoryAllowed() && state.consecutiveDrawOffers >= 3) {
      setTimeout(() => {
        if (state.gameGen === genE09 && state.mode === "ai" && state.winner === null && !state.busy && !state.pendingRequest) {
          sceneWithFallback("E09B", "E09", "idle", { turnId: `e09draw-${genE09}` });
        }
      }, 4600);
    }
    triggerPetBounce();
    return;
  }

  state.winner = 0;
  state.suggestion = null;
  clearSpeech();
  await archiveGame();
  if (state.gameGen !== gen) return;
  settleGameMemory({ outcome: "draw", endedByResign: false });
  runEndScenes(false);
  if (state.moves.length >= XIAOJING_RULES.normalDrawAffinityMinPly) {
    settleEndReward(2);
  } else {
    state.endRewardSettled = true;
  }
  render();
  speakResult(
    ev.aiAdvantage < -80 || ev.aiState === -1
      ? pickFresh([
          "算你识趣…咳，勉为其难同意和棋，下次可不让了！",
          "呜…好吧好吧，这盘算平手，绝对不是小鲸怕输哦！",
          "既然你诚心诚意求和，小鲸就大度答应啦～（呼，好险…）",
        ])
      : pickFresh([
          "旗鼓相当嘛，这局算和棋，再来一盘分胜负！",
          "难分高下呢，握手言和吧～下局再战！",
          "势均力敌的一盘，和棋也挺体面的嘛～",
        ]),
    ev.aiAdvantage < -80 || ev.aiState === -1 ? "panic" : "idle"
  );
}

async function handleResign() {
  const gen = state.gameGen;
  state.winner = state.mode === "ai" ? (state.human === 1 ? 2 : 1) : (state.current === 1 ? 2 : 1);
  state.suggestion = null;
  if (state.gameTracker) state.gameTracker.endedByResign = true;
  const sgResign = state.sceneGame;
  if (sgResign && state.mode === "ai" && sgResign.recentAnalysisPly != null) {
    sgResign.recentAnalysisAdvantage = Boolean(sgResign.recentAnalysisAdvantage && state.moves.length - sgResign.recentAnalysisPly <= 3);
  }
  clearSpeech();
  await archiveGame();
  if (state.gameGen !== gen) return;
  settleGameMemory({ outcome: "human_loss", endedByResign: true });
  if (state.mode === "ai") {
    const streak = petEvents.noteHumanResign();
    const endPlayed = runEndScenes(true);
    if (state.moves.length < XIAOJING_RULES.shortResignThresholdPly) settleEndReward(-1);
    else settleEndReward(1);
    let resignLinePlayed = endPlayed;
    if (!resignLinePlayed && sceneMemoryAllowed() && streak >= 3) {
      if (sceneWithFallback("E09A", "E09", "idle", { turnId: `e09-${state.gameGen}` })) resignLinePlayed = true;
    }
    if (!resignLinePlayed) {
      speakResult(
        state.moves.length < XIAOJING_RULES.shortResignThresholdPly
          ? pickFresh([
              "才下几步就认输啦？你也太敷衍小鲸了吧！",
              "喂！开局还没热身就投降，你逃跑得也太快了！",
              "几手就点认输，小鲸的棋艺还没来得及展示呢！",
            ])
          : pickFresh([
              "这就认输啦？早点投降省脑细胞嘛，再来一局？",
              "承让承让～小鲸又拿一胜！",
              "识时务者为俊杰呢～休息一下再来挑战小鲸吧！",
              "投子认负咯，记得去「记忆」里复盘看看哪步走漏了哦～",
            ]),
        state.moves.length < XIAOJING_RULES.shortResignThresholdPly ? "panic" : "smug",
        4800
      );
    }
  }
  scheduleG09();
  render();
}

async function archiveGame() {
  const record = {
    id: crypto.randomUUID(),
    at: Date.now(),
    mode: state.mode,
    humanPlayer: state.mode === "local" ? 0 : state.human,
    winner: state.winner,
    totalMoves: state.moves.length,
    moves: state.moves.map(({ r, c, player }) => ({ r, c, player })),
  };
  state.records = [record, ...state.records];
  const sg = state.sceneGame;
  if (sg && state.mode === "ai") {
    const hadReversal = Boolean(sg.hadReversal || state.aiWasWinning || state.humanWasWinning);
    petEvents.saveReplayMark(record.id, {
      hadReversal,
      reversalStep: sg.reversalStep || null,
      at: record.at,
    });
  }
  await call("write_records", { records: state.records });
}

function playEndScene(key, mood, vars = {}) {
  const ok = scene(key, mood, { result: true, vars, turnId: `end-${state.gameGen}` });
  if (ok && state.sceneGame) state.sceneGame.endingSpecific = true;
  return ok;
}

// 赛果确认后统一按优先级播放；返回是否已播正式特殊句（调用方据此跳过旧池赛果句）。
function runEndScenes(endedByResign = false) {
  if (state.mode !== "ai" || !state.started) return false;
  const sg = state.sceneGame;
  if (!sg) return false;
  const outcome = state.winner === 0 ? "draw" : state.winner === state.human ? "human_win" : "human_loss";
  petEvents.noteGameEnd({ mode: state.mode, outcome, winner: state.winner, humanPlayer: state.human });
  const aiCount = state.records.filter((r) => r.mode === "ai").length;
  const g06Key = petEvents.noteAiGamesCount(aiCount);
  if (g06Key) {
    const generation = state.gameGen;
    setTimeout(() => {
      if (generation === state.gameGen && state.winner !== null && !state.busy && !state.pendingRequest && state.gameTracker?.settled) {
        scene(g06Key, "idle", { vars: { games: aiCount }, turnId: `g06-${state.gameGen}` });
      }
    }, 5400);
  }
  const tracker = state.gameTracker;
  const summary = !endedByResign && state.memoryEnabled && tracker?.learningEligible && !tracker.abnormal
    ? matchScenes.finish(state.moves,state.human,state.winner,state.records.slice(1),state.memory.skill.S,tracker.pDelta,tracker.missedDelta,state.undoCount) : "";
  if (outcome === "draw") return false;
  const win = outcome === "human_win";
  const loss = outcome === "human_loss";
  if (win) {
    if (sg.aiResignRejected && playEndScene("E01B", "panic")) return true;
    if (sg.aiUndoAccepted && playEndScene("E02B", "panic")) return true;
    if (sg.aiRejectedHumanDraw && playEndScene("E06B", "panic")) return true;
    if (state.undoCount >= 2 && playEndScene("E05A", "idle")) return true;
    if (sg.lastTauntPly != null && state.moves.length - sg.lastTauntPly <= 8) {
      const key = state.aiWasWinning ? "E11A" : "E11B";
      if (playEndScene(key, "think")) return true;
    }
    if (sg.lastAiWasLosing && (tracker?.tracking?.consecutiveLosing || 0) >= 3 && !endedByResign) {
      const independent = !state.usedAssistInPvE && !state.assistAnalyzeCount && state.undoCount === 0 && state.gameTracker?.adoptedPly == null;
      if (playEndScene(independent ? "J08B" : "J08A", "idle")) return true;
    }
    if (state.gameTracker?.adoptedPly != null && playEndScene("I07", "smug")) return true;
    if (sg.i08Confirmed && playEndScene("I08", "idle")) return true;
    if (sg.d03Verdict && playEndScene(sg.d03Verdict === "improved" ? "D03A" : "D03B", sg.d03Verdict === "improved" ? "idle" : "think")) return true;
    if (sg.d04 && playEndScene("D04", "smug")) return true;
    if (summary && playEndScene(summary, matchMood(summary))) return true;
    if (!endedByResign && !state.usedAssistInPvE && !state.assistAnalyzeCount && state.undoCount === 0 && !sg.i08Confirmed && !sg.d03Verdict && playEndScene("E13A", "idle")) return true;
  } else if (loss) {
    if (endedByResign && sg.recentAnalysisAdvantage && playEndScene("E08", "think")) return true;
    if (sg.aiResignRejected && playEndScene("E01A", "smug")) return true;
    if (sg.aiUndoAccepted && playEndScene("E02A", "smug")) return true;
    if (sg.humanRejectedAiDraw && playEndScene("E06A", "smug")) return true;
    if (sg.lastPraisePly != null && state.moves.length - sg.lastPraisePly <= 2 && playEndScene("E12", "idle")) return true;
    if (sg.i08Confirmed && playEndScene("I08", "idle")) return true;
    if (sg.j09Eligible && !endedByResign && playEndScene("J09", "smug")) return true;
    if (sg.d03Verdict && playEndScene(sg.d03Verdict === "improved" ? "D03A" : "D03B", sg.d03Verdict === "improved" ? "idle" : "think")) return true;
    if (sg.d04 && playEndScene("D04", "smug")) return true;
    if (state.undoCount >= 2 && playEndScene("E05B", "smug")) return true;
    if (summary && playEndScene(summary, matchMood(summary))) return true;
    if (state.moves.length >= 50 && playEndScene("E13B", "think")) return true;
  }
  return false;
}

function openRecord(id) {
  const rec = state.records.find((x) => x.id === id);
  if (!rec) return;
  const day = todayStr();
  if (state.affinity.replayRewardDay !== day) {
    state.affinity.replayRewardDay = day;
    state.affinity.replayRewardCount = 0;
  }
  if (state.affinity.replayRewardCount < 3) {
    state.affinity.replayRewardCount += 1;
    addAffinity(1);
  }
  const seenReplay = petEvents.markReplayOpen(rec.id);
  clearSpeech();
  state.replay = {
    record: rec,
    step: rec.totalMoves,
    suggestion: null,
    evalInfo: null,
    busy: false,
    error: null,
    g15AnalyzeSteps: {},
    g15LastInputAt: 0,
    g15DragMoves: 0,
    g15DragStartAt: 0,
    leftFinal: false,
  };
  state.page = "replay";
  state.petMenuOpen = false;
  render();
  let replayScenePlayed = false;
  let mark = petEvents.getReplayMark(rec.id);
  if (!mark?.g12b && seenReplay) {
    mark && petEvents.saveReplayMark(rec.id, { g12b: true });
    if (scene("G12B", "idle", { turnId: `g12b-${Date.now()}` })) replayScenePlayed = true;
  }
  if (!mark?.g13 && !replayScenePlayed) {
    const all = state.records;
    const firstRec = all[all.length - 1];
    const longest = all.reduce((best, r) => (!best || r.totalMoves > best.totalMoves ? r : best), null);
    const decisive = all.filter((r) => r.winner !== 0);
    const shortest = decisive.length ? decisive.reduce((best, r) => (r.totalMoves < best.totalMoves ? r : best), decisive[0]) : null;
    let g13Key = null;
    if (firstRec && firstRec.id === rec.id) g13Key = "G13A";
    else if (longest && longest.id === rec.id && all.length > 1) g13Key = "G13B";
    else if (shortest && shortest.id === rec.id && decisive.length > 1) g13Key = "G13C";
    if (g13Key) {
      petEvents.saveReplayMark(rec.id, { g13: true });
      if (scene(g13Key, "idle", { turnId: `g13-${Date.now()}` })) replayScenePlayed = true;
    }
  }
  mark = petEvents.getReplayMark(rec.id);
  if (!mark?.g14a && mark?.hadReversal && !replayScenePlayed) {
    petEvents.saveReplayMark(rec.id, { g14a: true });
    if (scene("G14A", "think", { turnId: `g14a-${Date.now()}` })) replayScenePlayed = true;
  }
  const replayLines = rec.mode === "ai" && rec.winner === rec.humanPlayer
    ? [
        "哼，专门翻出赢我的这盘来回味是吧！那我也顺便研究一下当时哪步走漏了～",
        "点开你获胜的棋谱炫耀呀？行吧，这盘你确实下得挺漂亮～",
        "又来重温战胜小鲸的辉煌战绩啦？拖进度条看看关键手吧！",
      ]
    : rec.winner === 0
      ? [
          "这盘势均力敌的和棋确实值得细细回味呢～",
          "回来复盘这局拉锯和棋啦？看看哪一步原本能分出胜负吧！",
          "棋逢对手的和局最耐看了，拖进度条慢慢复盘吧～",
        ]
      : [
          "回来复盘这盘啦？别灰心，拖进度条看看哪步能逆转哦～",
          "认真复盘的好习惯值得表扬！右键可以让我帮你分析每一步哦～",
          "翻旧账时间到！让我带你找找当时在哪步走歪的～",
        ];
  if (!replayScenePlayed) speak(pickFresh(replayLines), "idle", 4200);
}

function petReplayStepScene(rp) {
  if (!rp || !rp.record) return;
  const total = rp.record.totalMoves;
  if (rp.step < total) rp.leftFinal = true;
  const mark = petEvents.getReplayMark(rp.record.id);
  if (rp.step === total && rp.leftFinal && !rp.g15cDone) {
    if (scene("G15C", "idle", { turnId: `g15c-${rp.record.id}` })) rp.g15cDone = true;
  }
  if (mark && mark.reversalStep != null && rp.step === mark.reversalStep && !mark.g14b && rp.evalInfo) {
    if (scene("G14B", "think", { turnId: `g14b-${rp.record.id}` })) {
      petEvents.saveReplayMark(rp.record.id, { g14b: true });
    }
  }
}

async function analyzeReplay() {
  if (!beginPetInteraction()) return;
  const rp = state.replay;
  rp.busy = true;
  rp.error = null;
  scheduleThinkMood();
  render();
  const step = rp.step;
  const prefix = rp.record.moves.slice(0, step);
  const player = rp.step % 2 === 0 ? 1 : 2;
  try {
    const res = await call("analyze_replay", { player, moves: prefix });
    if (state.replay !== rp || rp.step !== step) return;
    clearThinkMood();
    const ev = evalFromAnalyze(res, player);
    rp.evalInfo = ev;
    rp.suggestion = ev.move;
    clearSpeech();
    speakResult(pickFresh([
      `复盘来看，这手走 ${ev.coord} 才是最优解哦～`,
      `当时要是下在 ${ev.coord}，局势可能就完全不一样啦！`,
      `小鲸帮你算好了：这步推荐 ${ev.coord}，记下来下次别漏咯～`,
    ]), "smug", 4200);
    const stepCount = ((rp.g15AnalyzeSteps || {})[step] || 0) + 1;
    rp.g15AnalyzeSteps = { ...(rp.g15AnalyzeSteps || {}), [step]: stepCount };
    const hadErr = Boolean(state.sceneGame?.analysisError);
    if (!hadErr && stepCount >= 3 && !rp.g15aDone) {
      setTimeout(() => {
        if (state.replay === rp && rp.step === step && rp.g15AnalyzeSteps[step] === stepCount && !rp.busy) {
          if (scene("G15A", "think", { turnId: `g15a-${rp.record.id}-${step}-${stepCount}` })) rp.g15aDone = true;
        }
      }, 4400);
    }
    petReplayStepScene(rp);
    if (hadErr && state.sceneGame) {
      state.sceneGame.analysisError = false;
      setTimeout(() => {
        if (state.replay === rp && rp.step === step && rp.g15AnalyzeSteps[step] === stepCount && !rp.busy) scene("G20", "idle", { turnId: `g20r-${rp.record.id}-${step}` });
      }, 4400);
    }
  } catch (err) {
    if (state.replay !== rp || rp.step !== step) return;
    rp.error = String(err);
    if (state.sceneGame) state.sceneGame.analysisError = true;
  } finally {
    rp.busy = false;
    if (state.replay === rp) {
      clearThinkMood();
      setPetMood("idle");
      render();
    }
  }
}

function paintBoard(moves, suggestion, showNumbers) {
  const canvas = boardEl();
  if (!canvas) return;
  const rect = canvas.getBoundingClientRect();
  if (rect.width <= 0) return;
  const dpr = window.devicePixelRatio || 1;
  canvas.width = Math.round(rect.width * dpr);
  canvas.height = Math.round(rect.width * dpr);
  const ctx = canvas.getContext("2d");
  ctx.scale(dpr, dpr);

  const w = rect.width;
  const cell = w / SIZE;
  const pad = cell / 2;
  const right = w - pad;
  const bottom = w - pad;

  const bg = ctx.createLinearGradient(0, 0, w, w);
  let lineColor = "rgba(110,85,53,0.78)";
  let starColor = "#6e5535";
  if (state.dark) {
    if (state.boardTheme === "bamboo") {
      bg.addColorStop(0, "#384c3e");
      bg.addColorStop(1, "#2c3d31");
      lineColor = "rgba(195,222,198,0.68)";
      starColor = "#c3dec6";
    } else if (state.boardTheme === "walnut") {
      bg.addColorStop(0, "#4a3828");
      bg.addColorStop(1, "#3a2b1e");
      lineColor = "rgba(218,192,158,0.72)";
      starColor = "#dac09e";
    } else {
      bg.addColorStop(0, "#634e38");
      bg.addColorStop(1, "#53402c");
      lineColor = "rgba(225,199,157,0.75)";
      starColor = "#e1c79d";
    }
  } else {
    if (state.boardTheme === "bamboo") {
      bg.addColorStop(0, "#cde0be");
      bg.addColorStop(1, "#bbd2aa");
      lineColor = "rgba(58,86,58,0.74)";
      starColor = "#3a563a";
    } else if (state.boardTheme === "walnut") {
      bg.addColorStop(0, "#b68f67");
      bg.addColorStop(1, "#a27b53");
      lineColor = "rgba(62,40,22,0.78)";
      starColor = "#3e2816";
    } else {
      bg.addColorStop(0, "#dfc18b");
      bg.addColorStop(1, "#d5b378");
    }
  }
  ctx.fillStyle = bg;
  ctx.fillRect(0, 0, w, w);

  ctx.strokeStyle = lineColor;
  for (let i = 0; i < SIZE; i += 1) {
    const p = pad + i * cell;
    ctx.lineWidth = (i === 0 || i === SIZE - 1) ? 1.8 : 1;
    ctx.beginPath(); ctx.moveTo(pad, p); ctx.lineTo(right, p); ctx.stroke();
    ctx.beginPath(); ctx.moveTo(p, pad); ctx.lineTo(p, bottom); ctx.stroke();
  }

  ctx.fillStyle = starColor;
  for (const [r, c] of [[3, 3], [3, 11], [7, 7], [11, 3], [11, 11]]) {
    ctx.beginPath();
    ctx.arc(pad + c * cell, pad + r * cell, cell * 0.08, 0, Math.PI * 2);
    ctx.fill();
  }

  if (state.showCoords) {
    ctx.save();
    ctx.font = `500 ${Math.max(8, Math.round(cell * 0.28))}px "Microsoft YaHei UI", sans-serif`;
    ctx.fillStyle = lineColor;
    ctx.textAlign = "center";
    ctx.textBaseline = "middle";
    for (let i = 0; i < SIZE; i += 1) {
      const p = pad + i * cell;
      ctx.fillText(String.fromCharCode(65 + i), p, pad * 0.42);
      ctx.fillText(String(15 - i), pad * 0.42, p);
    }
    ctx.restore();
  }

  moves.forEach((m, idx) => {
    const x = pad + m.c * cell;
    const y = pad + m.r * cell;
    const rad = cell * 0.43;
    const isLast = idx === moves.length - 1;
    drawStone(ctx, x, y, rad, m.player, showNumbers ? idx + 1 : null, !showNumbers && isLast);
  });

  if (suggestion && suggestion.r >= 0 && suggestion.r < SIZE && suggestion.c >= 0 && suggestion.c < SIZE) {
    const x = pad + suggestion.c * cell;
    const y = pad + suggestion.r * cell;
    ctx.beginPath();
    ctx.arc(x, y, cell * 0.4, 0, Math.PI * 2);
    ctx.strokeStyle = "rgba(232, 92, 65, 0.88)";
    ctx.lineWidth = Math.max(2, cell * 0.075);
    ctx.stroke();
    ctx.beginPath();
    ctx.arc(x, y, cell * 0.11, 0, Math.PI * 2);
    ctx.fillStyle = "rgba(232, 92, 65, 0.88)";
    ctx.fill();
  }
}

function drawStone(ctx, x, y, r, player, moveNum, showLastDot) {
  ctx.save();
  ctx.beginPath();
  ctx.arc(x + r * 0.08, y + r * 0.14, r, 0, Math.PI * 2);
  ctx.fillStyle = "rgba(0, 0, 0, 0.28)";
  ctx.fill();

  const grad = ctx.createRadialGradient(x - r * 0.3, y - r * 0.35, r * 0.05, x, y, r * 1.3);
  if (player === 1) {
    grad.addColorStop(0, "#6e6e6e");
    grad.addColorStop(0.45, "#242424");
    grad.addColorStop(1, "#070707");
  } else {
    grad.addColorStop(0, "#ffffff");
    grad.addColorStop(0.65, "#f3f1ec");
    grad.addColorStop(1, "#c8c3ba");
  }
  ctx.beginPath();
  ctx.arc(x, y, r, 0, Math.PI * 2);
  ctx.fillStyle = grad;
  ctx.fill();

  if (player === 2) {
    ctx.strokeStyle = "rgba(70, 58, 45, 0.25)";
    ctx.lineWidth = 0.8;
    ctx.stroke();
  }

  if (moveNum !== null) {
    ctx.font = `500 ${Math.max(9, r * (moveNum > 99 ? 0.62 : 0.74))}px "Microsoft YaHei UI", sans-serif`;
    ctx.textAlign = "center";
    ctx.textBaseline = "middle";
    ctx.fillStyle = player === 1 ? "#f5f2ec" : "#3b2e28";
    ctx.fillText(String(moveNum), x, y + 0.5);
  } else if (showLastDot) {
    ctx.beginPath();
    ctx.arc(x, y, r * 0.2, 0, Math.PI * 2);
    ctx.fillStyle = "#e5483a";
    ctx.fill();
  }
  ctx.restore();
}

window.addEventListener("resize", () => {
  syncBoardSize();
  if (state.page === "game") paintBoard(state.moves, state.suggestion, state.showNumbers);
  else if (state.page === "replay" && state.replay) {
    paintBoard(state.replay.record.moves.slice(0, state.replay.step), state.replay.suggestion, true);
  }
  if (state.showPet) {
    ensurePetPosition();
    updatePetDom();
  }
});

start();
