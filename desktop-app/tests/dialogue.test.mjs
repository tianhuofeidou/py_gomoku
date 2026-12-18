import { test } from "node:test";
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { sceneLines, sceneBank } from "../src/scene-bank.js";
import { desktopPrompt } from "../src/controls.js";
import { openingKind, openingScene, MatchScenes } from "../src/match-scenes.js";
import { maySpeak, priorityOf } from "../src/pet-events.js";

test("the 100 scenes and all branches agree with the Android build", () => {
  const kt = readFileSync(new URL("../../android/app/src/main/java/com/example/gomoku/SceneBank.kt",import.meta.url),"utf8");
  const groups = [...kt.matchAll(/"([A-Z]\d\d\w*):(low|mid|high)" -> listOf\(\s*([\s\S]*?)\n +\)/g)];
  const entries = Object.entries(sceneBank);
  assert.equal(new Set(entries.map(([k])=>k.slice(0,3))).size,100);
  assert.equal(entries.length,153);
  assert.equal(groups.length,entries.flatMap(([,v])=>Object.keys(v)).length);
  let count=0;
  for (const [,key,tier,raw] of groups) {
    const rows=raw.trim().split(/,\s*\n/).map(line=>JSON.parse(line.replace(/,$/,"")));
    const pool=sceneLines(key,{low:2,mid:3,high:4}[tier]);
    assert.deepEqual(rows,pool,key+":"+tier);
    for(const text of pool) {
      count++;
      assert.equal(text.includes("{coord}"),["D05","D06","I06"].includes(key));
      assert.equal(text.includes("{games}"),key.startsWith("G06"));
      assert.doesNotMatch(desktopPrompt(text),/长按|触屏|\*\*/);
    }
  }
  assert.equal(count,1245);
  assert.equal(desktopPrompt("长按小鲸打开辅助面板"),"右键点击小鲸打开辅助面板");
  assert.equal(desktopPrompt("右键喊我"),"右键喊我");
});

const board = coords => coords.map(([r,c],i)=>({r,c,player:i%2+1}));
const flower = board([[7,7],[6,7],[6,8]]);
const moon = board([[7,7],[6,8],[8,8]]);
const rec = moves => ({mode:"ai",humanPlayer:1,moves});
test("third move openings, all symmetries and repetition",()=>{
  for(const [moves,id] of [[flower,"H01"],[moon,"H02"]]) {
    for(let i=0;i<8;i++){
      const changed=moves.map(({r,c,player})=>{
        if(i>=4)c=14-c;
        for(let j=0;j<i%4;j++) [r,c]=[c,14-r];
        return {r,c,player};
      });
      assert.equal(openingKind(changed),id);
      assert.equal(openingScene(changed,1,[]),id);
      assert.equal(openingScene(changed,2,[]),"");
      assert.equal(openingScene(changed,1,[rec(moves)]),i===0?"H03A":"H05");
    }
  }
  assert.equal(openingKind(board([[7,7],[6,7],[7,8]])),"");
  assert.equal(openingScene(flower,1,[rec(moon),rec(flower)]),"H04");
  assert.equal(openingScene(flower,1,Array(4).fill(rec(flower))),"H03B");
});

test("cleared history, no stale opening and repeated taps",()=>{
  const game=new MatchScenes();
  game.human(flower,1000,flower[2]);
  game.rewind(1);
  assert.equal(game.assists.size,0);
  assert.equal(game.tap(false,10),"");
  assert.equal(game.tap(false,20),"");
  assert.equal(game.tap(true,30),"");
  assert.equal(game.tap(true,40),"");
  assert.equal(game.tap(true,50),"C10B");
});

test("every scene and branch has the same priority on Android and desktop",()=>{
  const kotlin=readFileSync(new URL("../../android/app/src/main/java/com/example/gomoku/PetEvents.kt",import.meta.url),"utf8");
  const tiers=[...kotlin.matchAll(/^ +"([A-J]\d{2}(?: [A-J]\d{2})*)",$/gm)].map(m=>m[1].split(" "));
  assert.equal(tiers.length,5);
  assert.equal(tiers.flat().length,100);
  assert.equal(new Set(tiers.flat()).size,100);
  for (const key of Object.keys(sceneBank)) {
    assert.equal(priorityOf(key),tiers.findIndex(row=>row.includes(key.slice(0,3))),key);
  }
});

test("only higher priority requests, results and direct interactions may interrupt",()=>{
  for (let next=0;next<=4;next++) {
    assert.equal(maySpeak(next,null,true),false);
    assert.equal(maySpeak(next,null,false),true);
    for(let active=0;active<=4;active++)
      assert.equal(maySpeak(next,active,false),[0,1,2].includes(next) && next<active);
  }
});
