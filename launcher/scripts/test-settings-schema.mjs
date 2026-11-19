// Checks the Settings page (src/settings-schema.js) against the runtime's generated schema (runtime/docs/pkp_ini_schema.json;
// runtime/scripts/gen_settings_doc.ps1 writes it from the runtime's settings table). controls.ini has no launcher rows (the game's own
// Settings screen sets it):
//   - every pkp.ini [pkp] key a row reads or writes is in the schema, not retired and not read only;
//   - a row's default is the schema's (the runtime's) default;
//   - every option a row offers is a value the runtime takes (one of its words, its auto word, or a number in its range);
//   - every gameplay mod has its switch in Settings > Gameplay, with the runtime's default (below).
// pkp.ini sections other than [pkp] ([fs], [backup], [time], [audio]) have no table and are not checked.
// Run: node scripts/test-settings-schema.mjs   (exit 1 on a mismatch)
import { FIELDS, SCHEMAS, gameplayKeys, isGameplaySwitch, schemaKey, isRetired } from '../src/settings-schema.js';

let bad = 0;
const check = (ok, what) => { if (!ok) { console.log(`FAIL ${what}`); bad++; } };
const name = (at) => `${at.file} [${at.section}] ${at.key}`;
const described = (at) => at.file === 'pkp' && SCHEMAS.pkp.sections.some((s) => s.name === at.section);
const word = (v) => String(v).trim().toLowerCase().replace(/-/g, '_');

/** A value the runtime accepts for this key (the launcher's spellings: words lower case). */
function accepts(k, value) {
  const v = word(value);
  if (k.choices) return k.choices.includes(v);
  if (k.auto && v === k.auto) return true;
  if (k.type === 'bool') return ['0', '1', 'true', 'false'].includes(v);
  if (k.type === 'int' || k.type === 'real') {
    const n = Number(String(value).trim());
    if (!Number.isFinite(n) || (k.type === 'int' && !Number.isInteger(n))) return false;
    if (k.zero_ok && n === 0) return true;
    return (k.min === undefined || n >= k.min) && (k.max === undefined || n <= k.max);
  }
  return true;
}

let keys = 0;
for (const f of Object.values(FIELDS)) {
  const ats = [f.at].flat().filter(described);
  for (const at of ats) {
    keys++;
    const k = schemaKey(at);
    check(!!k, `${f.id}: ${name(at)} is not in the runtime's schema`);
    check(!isRetired(at), `${f.id}: ${name(at)} is retired`);
    if (!k) continue;
    check(!k.read_only, `${f.id}: ${name(at)} is read only`);
  }
  if (ats.length !== 1 || f.read) continue;   // rows with their own mapping are checked by their helpers
  const k = schemaKey(ats[0]);
  if (!k) continue;
  if (f.def !== undefined) check(String(f.def) === k.default, `${f.id}: default ${f.def}, the runtime's is ${k.default}`);
  for (const o of f.options ?? []) check(accepts(k, o.value), `${f.id}: option ${o.value} is not a value of ${name(ats[0])}`);
  for (const [from, to] of Object.entries(f.aliases ?? {})) check(accepts(k, to), `${f.id}: alias ${from} -> ${to} is not a value of ${name(ats[0])}`);
  if (f.custom) {
    check(f.custom.min === k.min && f.custom.max === k.max, `${f.id}: custom range ${f.custom.min}..${f.custom.max}, the runtime's ${k.min}..${k.max}`);
    check(accepts(k, f.custom.start), `${f.id}: custom start ${f.custom.start} is out of range`);
  }
}

// Gameplay mods (the runtime's "gameplay" group). A switch is a bool, on by default unless the runtime marks it opt_in (then off), and a
// toggle of Settings > Gameplay with that default unless it is hidden (then no row). A mod's setting ("parent") is a row shown under its
// switch with the runtime's default. A release run (release.yml) runs this too, so a launcher whose schema has a switch turned off for a
// test build does not ship.
const mods = gameplayKeys();
check(mods.length > 0, 'no gameplay mods in the [pkp] schema');
for (const key of mods) {
  const k = schemaKey({ file: 'pkp', section: 'pkp', key });
  const f = FIELDS[key];
  if (isGameplaySwitch(k)) {
    const def = k.opt_in ? '0' : '1';
    check(k.type === 'bool' && k.default === def, `gameplay mod [pkp] ${key}: ${k.type}, default ${k.default}; a switch is a bool, default ${def}${k.opt_in ? ' (opt_in)' : ''}`);
    if (k.hidden) check(!f, `gameplay mod [pkp] ${key} is hidden but has a row in Settings > Gameplay`);
    else check(!!f && f.type === 'toggle' && String(f.def) === def, `gameplay mod [pkp] ${key}: no toggle with default ${def} in Settings > Gameplay`);
  } else {
    const parent = schemaKey({ file: 'pkp', section: 'pkp', key: k.parent });
    check(!!parent && isGameplaySwitch(parent) && !parent.hidden, `gameplay setting [pkp] ${key}: its parent ${k.parent} is not a shown switch`);
    check(!!f && String(f.def) === k.default && typeof f.when === 'function', `gameplay setting [pkp] ${key}: no row with default ${k.default} under ${k.parent} in Settings > Gameplay`);
  }
}

check(keys > 0, 'no keys checked');
console.log(bad ? `${bad} failed` : `settings schema: ${keys} keys ok`);
process.exit(bad ? 1 : 0);
