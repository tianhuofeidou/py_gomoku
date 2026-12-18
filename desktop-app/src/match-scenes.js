import { canonicalOpeningKey, immediateFivePoints } from "./memory.js";

// Keep order when comparing an opening. A move set alone cannot distinguish transpositions.
function prefix(moves, size) {
  if (moves.length < size) return "";
  return Array.from({ length: 8 }, (_, sym) => moves.slice(0, size).map(({r,c}) => {
    if (sym >= 4) c = 14 - c;
    for (let i=0; i<(sym & 3); i++) [r,c] = [c,14-r];
    return String.fromCharCode(33 + 15*r + c);
  }).join("")).sort()[0];
}
const flower = prefix([{r:7,c:7},{r:6,c:7},{r:6,c:8}], 3);
const moon = prefix([{r:7,c:7},{r:6,c:8},{r:8,c:8}], 3);
export function openingKind(moves) {
  if (moves.length < 3 || moves[0].player !== 1 || moves[1].player !== 2 || moves[2].player !== 1) return "";
  const key = prefix(moves, 3);
  return key === flower ? "H01" : key === moon ? "H02" : "";
}
export function openingScene(moves, human, history) {
  const size = moves.length;
  const last = moves.at(-1);
  if (!last || size > 8 || last.player !== human) return "";
  if (size <= 2 && Math.max(Math.abs(last.r-7),Math.abs(last.c-7)) >= 6) return "A01";
  const recent = history.filter(g => g.mode === "ai").slice(0, 100);
  if (size === 3 && human === 1) {
    const kind = openingKind(moves);
    if (!kind) return "";
    const types = recent.slice(0,4).map(g => g.humanPlayer === 1 ? openingKind(g.moves) : "");
    if (types[0] && types[0] !== kind && types[1] === kind) return "H04";
    if (types[0] !== kind) return kind;
    if (types.length === 4 && types.every(v => v === kind)) return "H03B";
    if (moves.some((m,i) => m.r !== recent[0].moves[i].r || m.c !== recent[0].moves[i].c)) return "H05";
    return "H03A";
  }
  if (size < 5) return "";
  const ref = prefix(moves,size);
  const same = recent.filter(g => g.humanPlayer === human);
  if (size >= 7) {
    const base = prefix(moves,size-1);
    return same.some(g => g.moves.length >= size && prefix(g.moves,size-1) === base) &&
      !same.some(g => prefix(g.moves,size) === ref) ? "A05" : "";
  }
  if (recent.some(g => g.humanPlayer !== human && g.winner === human && prefix(g.moves,size) === ref)) return "A08";
  const old = same.filter(g => prefix(g.moves,5) === prefix(moves,5));
  if (!old.length) return "";
  if (recent.indexOf(old[0]) >= 10) return "A04";
  if (old.filter(g => g.winner === human).length >= 2 && old.every(g => g.winner !== 3-human)) return "A03A";
  if (old.filter(g => g.winner === 3-human).length >= 2 && old.every(g => g.winner !== human)) return "A03B";
  return old[0] === recent[0] ? "A02" : "";
}

const storageKey = "qifeng-dialogue-form-v1";
function pastForm() {
  try {
    const data = JSON.parse(localStorage.getItem(storageKey));
    return Array.isArray(data) ? data.filter(g => g && Array.isArray(g.taught)).slice(-10) : [];
  } catch { return []; }
}
export function clearForm() {
  try { localStorage.removeItem(storageKey); } catch { /* Storage unavailable */ }
}

export class MatchScenes {
  constructor() {
    this.turns = new Map();
    this.assists = new Map();
    this.said = new Set();
    this.lastPly = -10;
    this.taps = 0;
  }
  rewind(n) {
    for (const map of [this.turns,this.assists]) for (const k of map.keys()) if (k>n) map.delete(k);
    this.lastPly = Math.min(this.lastPly,n);
  }
  human(moves, ms, advice) {
    const last = moves.at(-1);
    if (!last) return;
    this.rewind(moves.length-1);
    const key = moves.length <= 10 ? canonicalOpeningKey(moves.slice(0,-1),last) : "";
    this.assists.set(moves.length,{ms, key, asked:!!advice, followed: advice?.r===last.r && advice?.c===last.c});
  }
  tap(busy, now=Date.now()) {
    if (this.busyTap !== busy || !this.tapAt || now-this.tapAt>1800) this.taps=0;
    this.tapAt=now;
    this.busyTap=busy;
    if (++this.taps<3) return "";
    this.taps=0;
    return busy ? "C10B" : "C10A";
  }
  // Called after a successful AI move. Only public, already played threats count.
  afterAI(moves,human,history,ev,ms,remember) {
    const n=moves.length, before=moves.slice(0,-1);
    const last=moves.at(-1);
    const defense = immediateFivePoints(before,human).some(p => p.r===last.r && p.c===last.c);
    const h=before.at(-1);
    const attack = h && immediateFivePoints(before.slice(0,-1),3-human).some(p => p.r===h.r && p.c===h.c);
    const score=ev.aiAdvantage;
    const zone=ev.aiState===1?1:ev.aiState===-1?-1:Math.abs(score)>=280?Math.sign(score):0;
    this.turns.set(n,{ms,defense,attack,zone,changed:!!ev.memoryAdjusted});
    if (n-this.lastPly<5) return "";
    if (remember) {
      const opening=openingScene(before,human,history);
      if (opening && !this.said.has(opening)) return opening;
      if (ev.memoryAdjusted && !this.said.has("A06")) return "A06";
    }
    const a=Array.from(this.turns.values()).slice(-6);
    const hms=Array.from(this.assists.values()).slice(-4).map(v => v.asked ? 0 : v.ms);
    const fast=t => t>0 && t<1500;
    const long=t => t>=15000 && t<180000;
    const three=a.slice(-3);
    const zones=a.map(t=>t.zone).filter(Boolean);
    const choices=[
      [n>=210,"C07"],
      [three.length===3 && three.every(t=>t.attack && t.defense),"C04"],
      [three.length===3 && three.every(t=>t.defense),"C03A"],
      [three.length===3 && three.every(t=>t.attack),"C03B"],
      [zones.filter((z,i)=>i && z!==zones[i-1]).length>=3,"C05"],
      [a.length===6 && !zones.length,"C06"],
      [hms.length===4 && hms.slice(0,3).every(fast) && long(hms[3]),"C01"],
      [hms.length>=3 && hms.slice(-3).every(long),"C02A"],
      [long(hms.at(-2)) && fast(hms.at(-1)),"C02B"],
      [a.length>=3 && a.at(-3).ms>=5000 && a.at(-2).ms>=5000 && fast(hms.at(-1)) && fast(hms.at(-2)),"C08"],
      [three.length===3 && three.every(t=>t.ms>=5000),"C09A"],
      [a.at(-2)?.ms>=15000 && ms<1000,"C09B"],
    ];
    return choices.find(([ok,key])=>ok&&!this.said.has(key))?.[1] || "";
  }
  mark(key,n) { this.said.add(key); this.lastPly=n; }
  finish(moves,human,winner,history,strength,delta,missed,undos) {
    if (this.done) return "";
    this.done=true;
    const prior=history.filter(g=>g.mode==="ai");
    const won=winner===human, ai=3-human;
    const old=pastForm();
    const turns=Array.from(this.assists.values());
    const row={strength,missed,undos,asks:turns.filter(t=>t.asked).length,
      taught:turns.filter(t=>t.followed&&t.key).map(t=>t.key)};
    const forms=[...old,row].slice(-10);
    try { localStorage.setItem(storageKey,JSON.stringify(forms)); } catch {}
    if (!winner) return "";
    if (human===1 && openingKind(moves)) return won?"H06A":"H06B";
    if (won && turns.some(t=>t.key&&!t.asked&&old.some(g=>g.taught.includes(t.key)))) return "A09";
    const line=prefix(moves,5);
    const similar=prior.slice(0,100).filter(g=>line && prefix(g.moves,5)===line);
    if (!won && similar.some(g=>g.humanPlayer===ai && g.winner===ai)) return "A10";
    if (Array.from(this.turns.values()).some(t=>t.changed) &&
        similar.filter(g=>g.humanPlayer===human&&g.winner===human).length>=2) return won?"A07B":"A07A";
    if (prior.length>=3 && prior.slice(0,3).every(g=>g.winner && (g.winner===g.humanPlayer)!==won)) return won?"B03B":"B03A";
    if (!prior.some(g=>g.winner && (g.winner===g.humanPlayer)===won)) return won?"B05B":"B05A";
    const played=prior.filter(g=>g.winner);
    if (played.length>=19 && played.filter(g=>g.winner===g.humanPlayer).length*2+(won?2:0)===played.length+1) return "B04";
    if (forms.length===10 && forms.slice(-5).every((g,i)=>g.strength>forms[4+i].strength) && strength-forms[4].strength>=2) return "B01";
    if (forms.length>=4 && Math.abs(delta)>=15) return delta>0?"B02A":"B02B";
    if (forms.length===10 && forms.slice(0,5).every(g=>g.asks>=2) && forms.slice(5).every(g=>!g.asks)) return "B06";
    if (forms.length>=6 && forms.slice(-6,-3).every(g=>g.undos) && forms.slice(-3).every(g=>!g.undos)) return "B07";
    if (won && !missed && old.filter(g=>g.missed).length>=2) return "B08";
    return "";
  }
}
