import { sceneLines } from "./scene-bank.js";

// 台词场景调度：优先级、冷却、模板替换、跨局本地历史与单局标记。
// 只做展示层控制，不参与棋力、分析、概率、建议点或记忆计算。

const HISTORY_KEY = "qifeng-pet-history-v1";
const MAX_USED = 80;

const PRIORITY = { P0: 0, P1: 1, P2: 2, P3: 3, P4: 4 };

// Same tiers as Android PetEvents.kt. Coordinate results (including D06) are P1.
const sceneTiers = [
  "E07",
  "A07 A09 A10 H06 B01 B02 B03 B04 B05 B06 B08 D03 D04 D05 E01 E02 E05 E06 E08 E12 E13 I06 I07 I08 J08 J09 D06",
  "C10 D01 D07 D08 E03 E09 E10 F01 F02 F03 F04 F05 F06 F07 G16 G17 G18 I01 I03 I04 I05",
  "A01 A02 A03 A04 A05 A06 A08 H01 H02 H03 H04 H05 B07 C01 C02 C03 C04 C05 C07 C08 C09 D02 E04 E11 G01 G02 G03 G04 G06 G07 G10 G11 G12 G13 G14 G20",
  "C06 F08 G05 G08 G09 G15 G19 I02 J01 J02 J03 J04 J05 J06 J07",
].map(row => new Set(row.split(" ")));

export function priorityOf(key) {
  const tier = sceneTiers.findIndex(row => row.has(key.slice(0, 3)));
  return tier < 0 ? PRIORITY.P4 : tier;
}

// Never interrupt a peer. Passive dialogue waits for silence or is discarded.
export function maySpeak(priority, activePriority, pending) {
  return !pending && (activePriority == null || (priority <= 2 && priority < activePriority));
}

const REQUIRED_VARS = {
  D05: ["coord"],
  D06: ["coord"],
  I06: ["coord"],
  G06: ["games"],
};

function defaultHistory() {
  return {
    firstRunSeen: false,
    lastLaunchDay: "",
    lastLaunchAt: 0,
    consecutiveDays: 0,
    g08Day: "",
    gamesMilestones: {},
    playMsTotal: 0,
    g05Played: false,
    affinityMaxSeen: false,
    pendingAffinityDrop: null,
    recordsPageSeen: false,
    replaySeen: {},
    replayMarks: {},
    lastGameEnd: null,
    humanResignStreak: 0,
  };
}

function loadHistory() {
  try {
    const raw = localStorage.getItem(HISTORY_KEY);
    if (!raw) return defaultHistory();
    return { ...defaultHistory(), ...JSON.parse(raw) };
  } catch (_) {
    return defaultHistory();
  }
}

function dayStr(ts = Date.now()) {
  const d = new Date(ts);
  const pad = (n) => String(n).padStart(2, "0");
  return `${d.getFullYear()}-${pad(d.getMonth() + 1)}-${pad(d.getDate())}`;
}

function yesterdayOf(day) {
  const parts = String(day || "").split("-").map(Number);
  if (parts.length !== 3 || parts.some((n) => !Number.isFinite(n))) return "";
  const d = new Date(parts[0], parts[1] - 1, parts[2]);
  d.setDate(d.getDate() - 1);
  return dayStr(d.getTime());
}

export function createPetEvents(host) {
  const random = host.random ?? Math.random;
  let history = loadHistory();
  const usedLines = new Set();
  const cooldowns = new Map();
  const game = {
    gen: -1,
    flags: {},
    hiddenChainPlayed: new Set(),
    pendingJ04: null,
    lastSceneAt: 0,
  };

  function saveHistory() {
    try {
      localStorage.setItem(HISTORY_KEY, JSON.stringify(history));
    } catch (_) {}
  }

  function resetGame(gen) {
    game.gen = gen;
    game.flags = {};
    game.hiddenChainPlayed = new Set();
    game.pendingJ04 = null;
    game.lastSceneAt = 0;
  }

  function resetMemoryHistory() {
    history.humanResignStreak = 0;
    history.lastGameEnd = null;
    history.replayMarks = {};
    saveHistory();
    game.pendingJ04 = null;
  }

  function clearRecordsHistory() {
    history.replaySeen = {};
    history.replayMarks = {};
    saveHistory();
  }

  function renderLine(key, opts = {}) {
    const level = Math.max(1, Math.min(5, Number(host.getLevel()) || 1));
    let lines = [];
    try {
      lines = sceneLines(key, level);
    } catch (_) {
      lines = [];
    }
    if (!Array.isArray(lines)) return null;
    lines = lines.filter((s) => typeof s === "string" && s.trim());
    if (!lines.length) return null;
    const vars = { ...(opts.vars || {}) };
    if (opts.coord) vars.coord = opts.coord;
    if (opts.games !== undefined) vars.games = opts.games;
    const needed = REQUIRED_VARS[key] || [];
    for (const name of needed) {
      if (vars[name] === undefined || vars[name] === null || vars[name] === "") return null;
    }
    const fresh = lines.filter((line) => !usedLines.has(line));
    const alternate = lines.filter(line => line !== host.lastInteractionLine?.());
    const pool = fresh.length ? fresh : alternate.length ? alternate : lines;
    let text = pool[Math.floor(random() * pool.length)];
    for (const [name, value] of Object.entries(vars)) {
      text = text.split(`{${name}}`).join(String(value));
    }
    // 必填模板未替换成功时宁可不说，也不把占位符或错误坐标播出去。
    if (/\{(coord|games)\}/.test(text)) return null;
    usedLines.add(text);
    if (usedLines.size > MAX_USED) {
      const oldest = usedLines.values().next().value;
      usedLines.delete(oldest);
    }
    return { text, lines };
  }

  function canPlay(key, mood, opts = {}) {
    if (!host.isVoiceOn() || !host.isShown()) return false;
    const priority = opts.result || opts.coord ? PRIORITY.P1 : priorityOf(key);
    if (opts.hidden) {
      const chain = opts.chain ?? "default";
      if (game.hiddenChainPlayed.has(chain)) return false;
    }
    const now = Date.now();
    if (!opts.direct && priority >= PRIORITY.P4 && now - (game.lastAsideAt || 0) < 20000) return false;
    const cooldownMs = opts.cooldownMs ?? 0;
    const last = cooldowns.get(key) || 0;
    if (cooldownMs > 0 && now - last < cooldownMs) return false;
    const active = host.getSpeechUntil() > now && Boolean(host.getSpeech());
    if (!maySpeak(priority, active ? host.getSpeechPriority() : null, host.hasRequest?.())) return false;
    if (!opts.direct && opts.turnId !== undefined && priority >= PRIORITY.P3) {
      if (game.flags.lastProactiveTurn === opts.turnId && !opts.allowSameTurn) return false;
    }
    return { priority, now };
  }

  function play(key, mood = "idle", opts = {}) {
    const gate = canPlay(key, mood, opts);
    if (!gate) return false;
    if (opts.hidden) {
      const prob = opts.prob ?? 0.35;
      if (!(random() < prob)) return false;
    }
    const rendered = renderLine(key, opts);
    if (!rendered) return false;
    const ms = opts.ms ?? 4200;
    if (key === "G20" && opts.coord) rendered.text += ` 建议落点 ${opts.coord}。`;
    host.speakLine(rendered.text, mood, ms, gate.priority, key);
    cooldowns.set(key, gate.now);
    game.lastSceneAt = gate.now;
    if (!opts.direct && gate.priority >= PRIORITY.P4) game.lastAsideAt = gate.now;
    if (opts.hidden) game.hiddenChainPlayed.add(opts.chain ?? "default");
    if (!opts.direct && opts.turnId !== undefined && gate.priority >= PRIORITY.P3) game.flags.lastProactiveTurn = opts.turnId;
    return true;
  }

  function text(key, opts = {}) {
    const rendered = renderLine(key, opts);
    return rendered ? rendered.text : null;
  }

  function flag(name, value) {
    if (value === undefined) return game.flags[name];
    game.flags[name] = value;
    return value;
  }

  function rollback(ply) {
    for (const [name, value] of Object.entries(game.flags)) {
      if (value && typeof value === "object" && Number.isFinite(value.ply) && value.ply > ply) {
        game.flags[name] = null;
      }
    }
    if (game.pendingJ04 && Number.isFinite(game.pendingJ04.ply) && game.pendingJ04.ply > ply) {
      game.pendingJ04 = null;
    }
    game.hiddenChainPlayed = new Set();
  }

  // 启动日/连续日/首次/节日判定，返回建议播出的 G 事件键。
  function noteLaunch(now = Date.now()) {
    const day = dayStr(now);
    let key = null;
    const prevDay = history.lastLaunchDay;
    const prevAt = history.lastLaunchAt || 0;
    if (!history.firstRunSeen) {
      history.firstRunSeen = true;
      key = "G01";
    } else if (prevAt && now - prevAt >= 7 * 24 * 3600 * 1000) {
      key = "G03";
    } else if (prevDay === day) {
      key = "G02A";
      if (!history.consecutiveDays) history.consecutiveDays = 1;
    } else if (prevDay && prevDay === yesterdayOf(day)) {
      history.consecutiveDays = (history.consecutiveDays || 1) + 1;
      if (history.consecutiveDays >= 2) key = "G02B";
    } else {
      history.consecutiveDays = 1;
    }
    if (!prevDay || prevDay !== day || prevAt <= 0) {
      // 首次或跨日保持连续天数；同一天重开不重复加。
    }
    history.lastLaunchDay = day;
    history.lastLaunchAt = now;
    if (history.g08Day !== day) {
      const d = new Date(now);
      const mm = d.getMonth() + 1;
      const dd = d.getDate();
      let festival = null;
      if (mm === 1 && dd === 1) festival = "G08B";
      else if ((mm === 5 && dd === 1) || (mm === 10 && dd === 1)) festival = "G08C";
      else if (d.getDay() === 0 || d.getDay() === 6) festival = "G08A";
      if (festival) {
        history.g08Day = day;
        if (!key) key = festival;
      }
    }
    // 实际降档后首次见面
    if (history.pendingAffinityDrop) {
      key = "G07B";
      history.pendingAffinityDrop = null;
    }
    saveHistory();
    return key;
  }

  function noteAffinityPoints(points, tierLv, beforeTierLv) {
    if (points >= 100 && tierLv >= 5 && !history.affinityMaxSeen) {
      history.affinityMaxSeen = true;
      saveHistory();
      return "G07A";
    }
    if (Number.isFinite(beforeTierLv) && tierLv < beforeTierLv) {
      history.pendingAffinityDrop = tierLv;
      saveHistory();
    }
    return null;
  }

  function notePlayMs(ms) {
    if (!(ms > 0)) return false;
    history.playMsTotal = (history.playMsTotal || 0) + ms;
    saveHistory();
    if (!history.g05Played && history.playMsTotal >= 3600 * 1000) {
      history.g05Played = true;
      saveHistory();
      return true;
    }
    return false;
  }

  function noteAiGamesCount(count) {
    const tiers = [10, 50, 100, 500];
    for (const t of tiers) {
      if (count === t && !history.gamesMilestones[t]) {
        history.gamesMilestones[t] = true;
        saveHistory();
        return `G06${t}`;
      }
    }
    return null;
  }

  function noteGameEnd({ mode, outcome, winner, humanPlayer, at = Date.now() }) {
    if (mode !== "ai") return;
    const prev = history.lastGameEnd;
    if (outcome === "human_loss" && prev && prev.at && at - prev.at < 30000) {
      // 立即再开判断由 noteImmediateRematch 读取 lastGameEnd。
    }
    history.lastGameEnd = { at, mode, outcome };
    if (outcome !== "human_loss") history.humanResignStreak = 0;
    saveHistory();
  }

  function noteHumanResign() {
    history.humanResignStreak = (history.humanResignStreak || 0) + 1;
    saveHistory();
    return history.humanResignStreak;
  }

  function noteMemoryToggle(enabled) {
    return enabled ? "G16B" : "G16A";
  }

  function markReplayOpen(id) {
    const seen = Boolean(history.replaySeen[id]);
    history.replaySeen[id] = true;
    saveHistory();
    return seen;
  }

  function saveReplayMark(id, mark) {
    if (!id || !mark) return;
    history.replayMarks[id] = { ...(history.replayMarks[id] || {}), ...mark };
    saveHistory();
  }

  function getReplayMark(id) {
    return history.replayMarks[id] || null;
  }

  function recordPageOpened() {
    const first = !history.recordsPageSeen;
    history.recordsPageSeen = true;
    saveHistory();
    return first;
  }

  return {
    PRIORITY,
    play,
    text,
    priorityOf,
    flag,
    resetGame,
    rollback,
    resetMemoryHistory,
    clearRecordsHistory,
    noteLaunch,
    noteAffinityPoints,
    notePlayMs,
    noteAiGamesCount,
    noteGameEnd,
    noteHumanResign,
    noteMemoryToggle,
    markReplayOpen,
    saveReplayMark,
    getReplayMark,
    recordPageOpened,
    getHistory: () => history,
    getGame: () => game,
    saveHistory,
  };
}
