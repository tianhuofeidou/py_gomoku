import { test } from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { runInNewContext } from 'node:vm';
import * as rules from '../src/memory.js';
import * as match from '../src/match-scenes.js';
import * as events from '../src/pet-events.js';
import * as controls from '../src/controls.js';
import * as bank from '../src/scene-bank.js';

// Run the actual turn controller and move command, with the WebView and engine stubbed.
const source = readFileSync(new URL('../src/main.js', import.meta.url), 'utf8')
  .replace(/^import[^;]+;/gm, '').replace(/start\(\);\s*$/, '');
const row = (c, score, state = 0) => ({r: 6, c, score, state, score_complete: true});
const response = (ranked, source = 'candidate') => ({
  ranked, move: [6, ranked[0].c], all_candidates_checked: true, opening_source: source,
});

async function play(ply, {failed = false, incomplete = false, enabled = true, used = 0} = {}) {
  const calls = [];
  const moves = [[7,7],[5,6],[6,5],[9,8],[8,7],[4,4],[9,6],[8,9],[7,9],[3,3]]
    .slice(0, ply - 1).map(([r,c], i) => ({r,c,player:i%2+1}));
  const current = moves.length % 2 + 1;
  const invoke = async (command, args) => {
    calls.push(command);
    if (command === 'move_stone') return {moves: [...moves, args]};
    assert.equal(command, 'analyze');
    if (args.forbiddenRootMove) {
      if (failed) throw Error('unavailable');
      return response([row(8,118)]);
    }
    const first = {...row(7,125), score_complete: !incomplete};
    return ply <= 5 ? response([first], 'book') : response([first, row(8,118)]);
  };
  const ctx = {...rules,...match,...events,...controls,...bank, window:{addEventListener(){}, __TAURI__:{core:{invoke}}},
    document:{querySelector(){return null;}}, Image:class {}, localStorage:{getItem(){return null;}},
    setTimeout(){}, clearTimeout(){}, clearInterval(){}, setInterval(){}};
  const {state, triggerAiMove} = runInNewContext(source + `
    render = scheduleThinkMood = clearThinkMood = schedulePlayerIdleReminder = () => {};
    Math.random = () => 0;
    ({state, triggerAiMove})`, ctx);
  Object.assign(state, {moves,current,human:3-current,started:true,mode:'ai',memoryEnabled:enabled,
    petBanter:false,petProactive:false,soundEnabled:false,showPet:false});
  state.gameTracker.bookExploreCount = used;
  const key = rules.canonicalOpeningKey(moves, {r:6,c:7,player:current});
  state.memory.entries[key] = {weightedW:0,weightedD:0,weightedL:10,rawCount:10,lastGameId:0};
  await triggerAiMove();
  return {calls, column: state.moves.at(-1).c, snapshots:state.gameTracker.snapshots};
}

for (const [ply, options, column, searches] of [
  [1, {}, 7, 1], [2, {}, 8, 2], [5, {failed:true}, 7, 2], [5, {used:2}, 7, 1],
  [5, {enabled:false}, 7, 1], [6, {}, 8, 1], [10, {}, 8, 1],
  [10, {incomplete:true}, 7, 1], [11, {}, 7, 1],
]) {
  test('AI turn ' + ply + ' ' + JSON.stringify(options), async () => {
    const {calls, column: actual, snapshots} = await play(ply,options);
    assert.deepEqual(calls, [...Array(searches).fill('analyze'), 'move_stone']);
    assert.equal(actual, column);
    if (ply === 1 || ply > 10 || options.enabled === false || options.incomplete) assert.equal(snapshots.length, 0);
  });
}

// Deterministic clock and draw to exercise the real dialogue scheduler without a WebView.
function dialogueGame() {
  const ctx = {...rules,...match,...events,...controls,...bank, window:{addEventListener(){}},
    document:{querySelector(){return null;}}, Image:class {}, localStorage:{getItem(){return null;},setItem(){}},
    setTimeout(){}, clearTimeout(){}, clearInterval(){}, setInterval(){}};
  return runInNewContext(source + `
    updatePetDom = setPetMood = () => {};
    Math.random = () => 0;
    Object.assign(state, {mode:"ai", human:1, started:true, showPet:true, petBanter:true, memoryEnabled:true});
    render = scheduleG09 = settleEndReward = triggerPetBounce = () => {};
    archiveGame = settleGameMemory = async () => {};
    call = async command => {
      if (command === "undo") return {moves:[]};
      throw Error(command);
    };
    ({state, scene, speak, speakResult, clearSpeech, processAiRoundScenes, runEndScenes, handleResign, undoMove})`, ctx);
}

const round = (eventType, n=0) => ({
  ev:{allCandidatesChecked:true, ranked:[row(4,100)], aiState:n ? -1 : 0},
  round:{eventType, tracking:{consecutiveLosing:n,inSustained:n>=2,streakStartPly:4}}
});

test("hidden streak does not announce first detection or repeat after refused resignation",()=>{
  const {state,processAiRoundScenes:tick,clearSpeech}=dialogueGame();
  tick(round("losing_pending",1));
  tick(round("sustained_created",2));
  assert.ok(!state.petSpeech);
  tick(round("sustained_maintained",3));
  assert.equal(state.petSpeechKey,"J01");
  clearSpeech();
  state.sceneGame.aiResignRejected=true;
  tick(round("sustained_maintained",4));
  assert.ok(!state.petSpeech);
});

test("relief waits for a verified turn and cancels on incomplete, book, assisted or losing turns",()=>{
  for (const reason of ["valid","incomplete","book","assist","danger"]) {
    const {state,processAiRoundScenes:tick}=dialogueGame();
    tick(round("resolved"));
    assert.ok(!state.petSpeech);
    const next=reason==="danger"?round("losing_pending",1):round("not_losing");
    if (reason==="incomplete") next.ev.ranked[0].score_complete=false;
    if (reason==="book") next.ev.openingSource="book";
    if (reason==="assist") next.assistExcluded=true;
    tick(next);
    assert.equal(state.sceneGame.j04,null);
    if(reason==="valid") assert.equal(state.petSpeechKey,"J04");
    else assert.ok(!state.petSpeech);
  }
});

test("formal advice replaces greetings and coordinates survive recovery",()=>{
  const {state,scene,clearSpeech}=dialogueGame();
  assert.ok(scene("I01"));
  assert.ok(scene("I06","idle",{coord:"H9"}));
  assert.match(state.petSpeech,/H9/);
  assert.equal(scene("J04"),false);
  clearSpeech();
  assert.ok(scene("G20","idle",{priority:1,coord:"I7"}));
  assert.match(state.petSpeech,/I7/);
});

test("assisted outcome never uses independent confession",()=>{
  for(const count of [0,1]) {
    const {state,runEndScenes}=dialogueGame();
    state.assistAnalyzeCount=count;
    state.winner=1;
    state.gameTracker.tracking.consecutiveLosing=3;
    state.sceneGame.lastAiWasLosing=true;
    assert.ok(runEndScenes());
    assert.equal(state.petSpeechKey,count?"J08A":"J08B");
  }
});

function suggestedPosition(key) {
  const g=dialogueGame();
  Object.assign(g.state,{moves:[{r:7,c:7,player:1},{r:6,c:7,player:2}],current:1,suggestion:{r:6,c:8}});
  assert.ok(g.scene(key,"idle",{coord:"I9"}));
  assert.match(g.state.petSpeech,/I9/);
  return g;
}

test("resignation removes the active I06 coordinate and protects the result",async()=>{
  const g=suggestedPosition("I06");
  Object.assign(g.state.sceneGame,{recentAnalysisPly:2,recentAnalysisAdvantage:true});
  await g.handleResign();
  assert.equal(g.state.winner,2);
  assert.equal(g.state.petSpeechKey,"E08");
  assert.doesNotMatch(g.state.petSpeech,/I9/);
  const result=g.state.petSpeech;
  g.speak("poke");
  assert.equal(g.scene("F02A"),false);
  assert.equal(g.state.petSpeech,result);
});

test("successful undo discards the old D05 recommendation before D07",async()=>{
  const g=suggestedPosition("D05");
  await g.undoMove();
  assert.equal(g.state.moves.length,0);
  assert.equal(g.state.suggestion,null);
  assert.equal(g.state.petSpeechKey,"D07");
  assert.doesNotMatch(g.state.petSpeech,/I9/);
});

test("legacy results and local coordinate scenes resist pokes, peer results and delayed chatter",()=>{
  const g=dialogueGame();
  for(const key of ["D06","legacy"]) {
    g.clearSpeech();
    if(key==="legacy") g.speakResult("H8"); else assert.ok(g.scene(key,"idle",{coord:"H8"}));
    const text=g.state.petSpeech;
    assert.equal(g.state.petSpeechPriority,1);
    g.speak("poke");
    assert.equal(g.scene("G20"),false);
    assert.equal(g.scene("D05","idle",{coord:"I9"}),false);
    assert.equal(g.state.petSpeech,text);
  }
});

test("a pending request owns the bubble until answered",()=>{
  const g=dialogueGame();
  for (const type of ["undo","draw","resign"]) {
    g.state.pendingRequest={type};
    g.speak("poke");
    assert.equal(g.scene("G19AOn"),false);
    assert.equal(g.scene("E08"),false);
    assert.ok(!g.state.petSpeech);
  }
  g.state.pendingRequest=null;
  assert.ok(g.scene("E08"));
});

// Real event handlers and IPC ordering, with delayed replies and no disk writes.
function interactiveGame(invoke) {
  const app = {};
  const board = {getBoundingClientRect:()=>({width:450,left:0,top:0})};
  const ctx = {...rules,...match,...events,...controls,...bank, window:{innerWidth:800,innerHeight:700,addEventListener(){},__TAURI__:{core:{invoke}}},
    performance:{now:()=>100},requestAnimationFrame:()=>1,
    document:{querySelector:q=>q==="#board"?board:q==="#app"?app:null}, Image:class {},
    crypto:{randomUUID:()=>"test"}, localStorage:{getItem(){return null;},setItem(){}},
    setTimeout(){}, clearTimeout(){}, clearInterval(){}, setInterval(){}};
  const g=runInNewContext(source + `
    bindEvents = updatePetDom = setPetMood = triggerPetBounce = scheduleG09 = () => {};
    scheduleThinkMood = clearThinkMood = schedulePlayerIdleReminder = () => {};
    render = () => { if(state.page === "records") renderRecords(); };
    Math.random = () => 0;
    ({state, handleAction, handleBoardClick, analyzeCurrent, playMove, app, attachPetDrag, pickSpriteFile, speakResult, settingsReply})`, ctx);
  Object.assign(g.state,{mode:"ai",human:1,current:1,started:true,page:"game",showPet:true,
    petBanter:true,soundEnabled:false,memoryEnabled:true,petProactive:false,
    moves:Array.from({length:12},(_,i)=>({r:4+i%3,c:i,player:i%2+1}))});
  return g;
}

for(const [action,cmd] of [["undo","undo"],["draw","analyze"],["start","reset"],["resign","write_records"],["assist","analyze"]]){
  test("new game ignores delayed "+action+" reply",async()=>{
    let reply,started;
    const sent=new Promise(r=>started=r);
    const calls=[];
    const g=interactiveGame(command=>{
      calls.push(command);
      if(calls.length>1) return {};
      return new Promise(r=>{reply=r;started();});
    });
    if(action==="start") Object.assign(g.state,{started:false,moves:[],needsEngineReset:true});
    const oldMoves=g.state.moves;
    const pending=action==="assist"?g.analyzeCurrent():g.handleAction(action);
    await sent;
    await g.handleAction("new");
    reply(action==="undo"?{moves:oldMoves.slice(0,10)}:response([row(10,400,1)]));
    await pending;
    const s=g.state;
    assert.deepEqual(calls,cmd==="analyze"?[cmd,"cancel_search"]:[cmd]);
    assert.equal(s.moves.length,0);
    assert.equal(s.winner,null);
    assert.equal(s.started,false);
    assert.equal(s.busy,false);
    assert.equal(s.undoCount,0);
    assert.equal(s.suggestion,null);
    assert.equal(s.gameTracker.settled,false);
    assert.equal(s.endRewardSettled,false);
    assert.equal(s.records.length,action==="resign"?1:0);
    assert.ok(!s.petSpeech);
  });
}

test("old undo rejection cannot release the next opening reset or report a stale error",async()=>{
  let fail,finish;
  const g=interactiveGame(cmd=>new Promise((resolve,reject)=>{
    if(cmd==="undo") fail=reject; else finish=resolve;
  }));
  const old=g.handleAction("undo");
  await Promise.resolve();
  await g.handleAction("new");
  const next=g.handleAction("start");
  assert.ok(g.state.busy);
  fail(Error("stale"));
  await old;
  assert.ok(g.state.busy);
  assert.equal(g.state.error,null);
  finish({});
  await next;
  assert.ok(g.state.started);
  assert.equal(g.state.busy,false);
});

test("stale analyze cancellation does not affect the new game and cancels before the next reset",async()=>{
  const calls=[];
  let rejectOld;
  const g=interactiveGame(cmd=>{
    calls.push(cmd);
    if(cmd==="analyze") return new Promise((resolve,reject)=>{rejectOld=reject;});
    return {};
  });
  const old=g.analyzeCurrent();
  await g.handleAction("new");
  await g.handleAction("start");
  assert.deepEqual(calls,["analyze","cancel_search","reset"]);
  rejectOld(Error("search cancelled"));
  await old;
  assert.deepEqual(calls,["analyze","cancel_search","reset"]);
  assert.equal(g.state.error,null);
  assert.equal(g.state.moves.length,0);
  assert.equal(g.state.started,true);
  assert.equal(g.state.busy,false);
});

test("board rejection is visible and the player can retry",async()=>{
  let failed=false;
  const g=interactiveGame((cmd,move)=>{
    assert.equal(cmd,"move_stone");
    if(!failed){failed=true;throw Error("move rejected");}
    return {moves:[...g.state.moves,move]};
  });
  const click={clientX:225,clientY:225};
  await g.handleBoardClick(click);
  assert.equal(g.state.busy,false);
  assert.match(g.state.error,/move rejected/);
  assert.equal(g.state.moves.length,12);
  g.state.mode="local";
  await g.handleBoardClick(click);
  assert.equal(g.state.error,null);
  assert.equal(g.state.moves.length,13);
});

test("occupied board taps reach C10A without sending any move",async()=>{
  const g=interactiveGame(()=>assert.fail("unexpected IPC"));
  for(let i=0;i<3;i++) await g.handleBoardClick({clientX:15,clientY:135});
  assert.equal(g.state.petSpeechKey,"C10A");
  assert.equal(g.state.moves.length,12);
});

test("first records greeting is rendered in the records page itself",async()=>{
  const g=interactiveGame(()=>assert.fail("unexpected IPC"));
  await g.handleAction("records");
  assert.equal(g.state.petSpeechKey,"G12A");
  assert.ok(g.state.settingsNotice && g.app.innerHTML.includes(g.state.settingsNotice));
  await g.handleAction("back");
  await g.handleAction("records");
  assert.equal(g.state.settingsNotice,"");
});

test("manual play interrupts a pending assistant without waiting for its answer",async()=>{
  let reply;
  const g=interactiveGame((cmd,move)=>{
    if(cmd==="analyze") return new Promise(r=>reply=r);
    assert.equal(cmd,"move_stone");
    return {moves:[...g.state.moves,move]};
  });
  g.state.mode="local";
  const analysis=g.analyzeCurrent();
  await g.handleBoardClick({clientX:225,clientY:225});
  assert.equal(g.state.moves.length,13);
  reply(response([row(10,400,1)]));
  await analysis;
  assert.equal(g.state.suggestion,null);
  assert.equal(g.state.busy,false);
});

test("a full human and AI turn still commits in order after reset",async()=>{
  let stones=[];
  const cmds=[];
  const g=interactiveGame((cmd,args)=>{
    cmds.push(cmd);
    if(cmd==="reset"){stones=[];return {};}
    if(cmd==="analyze") return response([row(8,100)],"book");
    assert.equal(cmd,"move_stone");
    stones.push({...args});
    return {moves:[...stones]};
  });
  g.state.memoryEnabled=false;
  await g.handleAction("new");
  await g.handleAction("start");
  await g.handleBoardClick({clientX:225,clientY:225});
  assert.equal(g.state.error,null);
  assert.deepEqual(cmds,["reset","move_stone","analyze","move_stone"]);
  assert.deepEqual(stones,[{r:7,c:7,player:1},{r:6,c:8,player:2}]);
  assert.equal(g.state.current,1);
  assert.equal(g.state.busy,false);
});

test("repeated start does not duplicate reset and an obsolete reset cannot start the next game",async()=>{
  const replies=[];
  const g=interactiveGame(cmd=>{
    assert.equal(cmd,"reset");
    return new Promise(resolve=>replies.push(resolve));
  });
  await g.handleAction("new");
  const old=g.handleAction("start");
  await g.handleAction("start");
  assert.equal(replies.length,1);
  await g.handleAction("new");
  const latest=g.handleAction("start");
  assert.equal(replies.length,1);
  replies[0]({});
  await old;
  assert.equal(g.state.started,false);
  assert.equal(g.state.busy,true);
  assert.equal(replies.length,2);
  replies[1]({});
  await latest;
  assert.equal(g.state.started,true);
  assert.equal(g.state.busy,false);
});

function petGestures() {
  const g = interactiveGame(()=>assert.fail("unexpected IPC"));
  const events = {};
  g.state.moves = [];
  g.state.petPos = {x:100,y:100,dock:"none"};
  g.attachPetDrag({
    addEventListener(type, fn) { events[type] = fn; },
    classList:{add(){},remove(){}},style:{},querySelector:()=>null,
    getBoundingClientRect:()=>({left:0,top:100,width:102,height:144}),
    setPointerCapture(){},releasePointerCapture(){},
  });
  const fire = (type, x=100) => events[type]({
    button:0, pointerId:1, clientX:x, clientY:100, target:{closest:()=>false},
    preventDefault(){}, stopPropagation(){},
  });
  g.drag = (...path) => {
    fire("pointerdown");
    for (const x of path) fire("pointermove", x);
    fire("pointerup");
  };
  g.menu = () => fire("contextmenu");
  return g;
}

test("thinking blocks peek and edge snap even with an idle sprite", () => {
  const g = petGestures(), s = g.state;
  s.petMood = "idle";
  assert.equal(g.pickSpriteFile(true), "whale_peek.png");
  s.replay = {busy:true};
  assert.notEqual(g.pickSpriteFile(true), "whale_peek.png");
  s.replay = null;
  s.busy = true;
  assert.notEqual(g.pickSpriteFile(true), "whale_peek.png");
  g.drag(12);
  assert.equal(s.petPos.x, 12);
  assert.equal(s.petPos.dock, "none");
  assert.ok(s.petSpeech);
  s.busy = false;
  g.drag(90);
  assert.equal(s.petPos.dock, "left");
});

test("gestures interrupt results and one another but respect pending and mute", () => {
  const g = petGestures(), s = g.state;
  s.petPos.dock = "left";
  g.speakResult("result", "idle", 5000);
  for (let i=0; i<4; i++) {
    const previous = s.petSpeech;
    g.drag();
    assert.ok(s.petSpeech);
    assert.notEqual(s.petSpeech, previous);
  }
  assert.match(s.petSpeech,/再戳|复读机|好痒|够啦/);
  s.busy = true;
  g.menu();
  assert.match(s.petSpeech,/军师|看完|别急/);
  g.drag(150,90,160,80);
  assert.match(s.petSpeech,/毛线|天旋地转|好晕/);
  const last = s.petSpeech;
  s.pendingRequest = {type:"draw"};
  g.drag();
  assert.equal(s.petSpeech, last);
  s.pendingRequest = null;
  s.petBanter = false;
  g.drag();
  assert.equal(s.petSpeech, "");
});

test("settings reply on each toggle during the same turn", () => {
  const g = petGestures();
  g.settingsReply("G19AOn");
  const first = g.state.petSpeech;
  assert.ok(first);
  g.settingsReply("G19AOff");
  assert.ok(g.state.petSpeech);
  assert.notEqual(g.state.petSpeech, first);
});
