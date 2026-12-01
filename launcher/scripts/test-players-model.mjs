// Tests for the pure part of players (src/players-model.js). Run: node scripts/test-players-model.mjs   (exit 1 on a failure)
import { activePlayer, choiceName, hasChoice, hueOf, initialOf, whoAtStart } from '../src/players-model.js';
import { forgetForEveryone, playerMemory } from '../src/player-memory.js';

let bad = 0;
const check = (ok, what) => { if (!ok) { console.log(`FAIL ${what}`); bad++; } };

const one = { active: 'default', profiles: [{ id: 'default', name: 'Player' }] };
const two = { active: 'p1', profiles: [{ id: 'default', name: 'Player' }, { id: 'p1', name: 'Kit' }] };

check(!hasChoice(null) && !hasChoice(one) && hasChoice(two), 'a choice needs two players');
check(activePlayer(two)?.name === 'Kit' && activePlayer(null) === null, 'the active player');
check(choiceName(one) === '' && choiceName(two) === 'Kit', '"for {name}" only with a choice');

const app = { profile_from_command_line: false };
check(whoAtStart(app, two, false), 'two players at start: asked');
check(!whoAtStart(app, one, false), 'one player: never asked');
check(!whoAtStart({ profile_from_command_line: true }, two, false), '--profile picked the player: not asked');
check(!whoAtStart(app, two, true), 'asked once per window');
check(!whoAtStart(null, two, false), 'no launcher state yet: not asked');

check(initialOf('kit') === 'K' && initialOf('  émile') === 'É', 'the first letter, upper case');
check(initialOf('') === '?' && initialOf(null) === '?', 'no name: a question mark');
check(initialOf('山田') === '山' && initialOf('😀x') === '😀', 'a whole character, never half of one');
check(hueOf('p1') === hueOf('p1') && hueOf('p1') >= 0 && hueOf('p1') < 360, 'a fixed hue per id');

// player memory (src/player-memory.js): each player's own key; the value from before players had their own is used, never dropped
{
  const fake = (init = {}) => {
    const m = new Map(Object.entries(init));
    return { m, getItem: (k) => (m.has(k) ? m.get(k) : null), setItem: (k, v) => m.set(k, String(v)), removeItem: (k) => m.delete(k), key: (i) => [...m.keys()][i] ?? null, get length() { return m.size; } };
  };
  const s = fake({ 'pkp.linkplay': 'old' });
  check(playerMemory(null, s).read('pkp.linkplay') === 'old' && s.m.get('default/pkp.linkplay') === 'old', 'before the list loads: the first player, who gets the old value');
  check(s.m.get('pkp.linkplay') === 'old', 'the old key stays');
  const k = playerMemory(two, s);
  check(k.read('pkp.linkplay') === 'old', 'a player without their own value starts from the old one');
  k.write('pkp.linkplay', 'kit');
  check(k.read('pkp.linkplay') === 'kit' && playerMemory(one, s).read('pkp.linkplay') === 'old', 'each player reads their own');
  check(s.m.get('p1/pkp.linkplay') === 'kit' && s.m.get('pkp.linkplay') === 'old', 'a write goes to the player\'s key only');
  const fresh = fake({ 'pkp.coop.relay': '192.0.2.10:47610' });
  check(playerMemory(two, fresh).read('pkp.coop.relay') === '192.0.2.10:47610' && fresh.m.get('default/pkp.coop.relay') === '192.0.2.10:47610' && !fresh.m.has('p1/pkp.coop.relay'),
    'the first read of another player copies the old value to the first player');
  check(playerMemory({ active: 'gone', profiles: one.profiles }, s).read('pkp.linkplay') === 'old', 'an unknown active player reads as the first');
  check(playerMemory(one, fake()).read('x') === null, 'nothing kept: null');
  const theme = fake({ theme: 'dusk', 'pkp.linkplay': 'a', 'default/pkp.linkplay': 'b', 'p1/pkp.linkplay': 'c' });
  forgetForEveryone('pkp.linkplay', theme);
  check([...theme.m.keys()].join() === 'theme', 'Repair forgets every player\'s copy and the old one, nothing else');
  const broken = { getItem: () => { throw new Error('denied'); }, setItem: () => { throw new Error('denied'); } };
  check(playerMemory(two, broken).read('x') === null && playerMemory(two, broken).write('x', 'y') === undefined, 'no storage: nothing thrown');
}

console.log(bad ? `TEST FAILED (${bad})` : 'players model tests passed');
process.exit(bad ? 1 : 0);
