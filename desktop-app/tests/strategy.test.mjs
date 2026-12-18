import test from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { createMemoryState, lossAttribution, openingEntryBias, effectiveStrength,
  resignRequiredRounds, settleMemoryGame, rerankCandidatesByMemory } from '../src/memory.js';

const cases = new URL('../../android/app/src/test/resources/opening-memory.csv', import.meta.url);
for (const line of readFileSync(cases, 'utf8').trim().split(/\r?\n/)) {
  if (!line || line.startsWith('#')) continue;
  test(line, () => {
    const [kind, ...fields] = line.split(',');
    const expected = Number(fields.pop());
    const [a, b, c, age] = fields.map(x => x === '-' ? null : Number(x));
    const actual = {
      attribution: () => lossAttribution(a, b),
      disadvantage: () => openingEntryBias({rawCount: 10, weightedW: a, weightedL: b,
        weightedD: c, lastGameId: 10}, 10 + age),
      patience: () => resignRequiredRounds(effectiveStrength({S: a, P: b, N: c}), age),
    }[kind]();
    assert.ok(Math.abs(actual - expected) < 1e-9, String(actual));
  });
}

test('two human victories reduce the AI preference only after the second loss', () => {
  let memory = createMemoryState();
  const pick = () => rerankCandidatesByMemory({
    originalPoint: {r: 6, c: 7},
    candidates: [{r: 6, c: 7, state: 0, score: 125}, {r: 6, c: 8, state: 0, score: 118}],
    biasForPoint: p => p.c === 7 ? openingEntryBias(memory.entries.line, memory.lastGameId) : 0,
  }).move.c;
  for (const column of [7, 8]) {
    memory = settleMemoryGame(memory, {mode: 'ai', outcome: 'human_win', firstPly: 12, lastPly: 12,
      snapshots: [{key: 'line', ply: 10}]});
    assert.equal(pick(), column);
  }
  assert.equal(memory.entries.line.rawLosses, 2);
});
