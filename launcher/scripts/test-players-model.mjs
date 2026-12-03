// Tests for the pure part of players (src/players-model.js). Run: node scripts/test-players-model.mjs   (exit 1 on a failure)
import { activePlayer, choiceName, hasChoice, hueOf, initialOf, whoAtStart } from '../src/players-model.js';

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

console.log(bad ? `TEST FAILED (${bad})` : 'players model tests passed');
process.exit(bad ? 1 : 0);
