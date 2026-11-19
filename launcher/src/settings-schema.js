// Every row of the Settings page, and the pure mapping between the files and the controls. No DOM, no Tauri: `node --test` runs it.
// A new setting is one entry in SECTIONS; pages/settings.js draws and saves it without being touched.
// Keys, defaults and ranges come from the runtime's schema (runtime/docs/pkp_ini_schema.json for pkp.ini's [pkp] section), which
// runtime/scripts/gen_settings_doc.ps1 generates from the runtime's settings tables: a row takes them through fromSchema(at), so a
// missing key reads as the default the game itself uses. What the game's own Settings screen sets (display, graphics, sound, controls)
// has no row here. Labels, grouping, option lists and help text stay
// here. scripts/test-settings-schema.mjs checks every key shown is in the schema, live and writable, and every option is a value it takes.
//
// A source is { pkp, config }: read_settings' pkp `section.key` map plus get_config.
// An edit is { file, section, key, value }. file 'pkp' goes to write_settings, 'config' to save_config.
//
// A section: { id, icon (a Font Awesome solid name for faIcon), label, groups }.
// Field: { id, label, type, at, def, options, ... }
//   type     select | toggle | text | path | clock
//   at       where it lives: pkp() or config()
//   read     (src) => the control's value, when the plain mapping of `type` does not fit
//   write    (value, src) => edits, likewise
//   writeSame (src) => true to call write even when the value is unchanged (another key may still need resetting)
//   when     (values, env) => shown or not
//   enabled  (src) => false disables the row
//   lock     (env) => true disables the row for now
// Rows that are not fields: info (label, value, actions), note (a line of text), language, and { expand } for rows made from env.

import { num, t } from './i18n.js';
import { playTimeLine } from './play-time-model.js';
import { shownIn } from './games.js';
import controlsSchema from '../../runtime/docs/controls_schema.json' with { type: 'json' };
import gameIniSchema from '../../runtime/docs/pkp_ini_schema.json' with { type: 'json' };

const pkp = (section, key) => ({ file: 'pkp', section, key });
const config = (key) => ({ file: 'config', section: '', key });

const keyOf = (at) => (at.file === 'config' ? at.key : `${at.section}.${at.key}`);
const rawOf = (src, at) => src[at.file]?.[keyOf(at)];
const has = (src, at) => {
  const raw = rawOf(src, at);
  return raw != null && String(raw).trim() !== '';
};
const edit = (at, value) => ({ ...at, value });

const clamp = (n, lo, hi) => Math.min(hi, Math.max(lo, n));
const truthy = (v) => ['1', 'true', 'yes', 'on'].includes(String(v).trim().toLowerCase());
const fwd = (s) => String(s).trim().replace(/\\/g, '/');
/** The runtime's name_key(): case and `-` are forgiven in the words of the file. */
const word = (v) => String(v).trim().toLowerCase().replace(/-/g, '_');

// ---- the runtime's schema -----------------------------------------------------------------------------------------------------------

/** The generated schema of each file a row can live in. pkp.ini sections other than [pkp] ([fs], [backup], [time]) have no table yet. */
export const SCHEMAS = { controls: controlsSchema, pkp: gameIniSchema };

/** The runtime's entry for a key ({ key, type, default, min, max, choices, auto, read_only, ... }), or undefined. */
export const schemaKey = (at) => SCHEMAS[at.file]?.sections.find((s) => s.name === at.section)?.keys.find((k) => k.key === at.key);

/** A retired key: read and ignored by the runtime, never written. */
export const isRetired = (at) => !!SCHEMAS[at.file]?.retired.some((r) => r.section === at.section && r.key === at.key);

/** { at, def, min, max } of a key from the runtime's schema (min / max only when it has a range). A key it lacks is a bug: throws. */
export function fromSchema(at) {
  const k = schemaKey(at);
  if (!k) throw new Error(`settings-schema: [${at.section}] ${at.key} is not in the runtime's ${at.file} schema`);
  return { at, def: k.default, ...(k.min !== undefined && { min: k.min }), ...(k.max !== undefined && { max: k.max }) };
}

// ---- shader files -------------------------------------------------------------------------------------------------------------------
// env.storage: shader_storage (shader_archive.rs Storage, plus complete and running). env.repack: the running job, or null.

const GB = 2 ** 30;
const gb = (b) => `${(b / GB).toFixed(b >= 10 * GB ? 0 : 1)} GB`;
const count = (n) => num(n);

export function storageText(env) {
  const st = env.storage;
  const r = env.repack;
  if (r) {
    const what = r.kind === 'expand' ? t('Unpacking') : t('Packing');
    return r.total ? `${what}: ${Math.floor((100 * r.done) / r.total)}%` : `${what}...`;
  }
  if (!st) return t('Checking');
  switch (st.mode) {
    case 'none': return t('Not set up yet');
    case 'loose': return t('Loose files, {size}', { size: gb(st.loose_bytes) });
    case 'compact': return t('Packed, {size}', { size: gb(st.archive_bytes + st.loose_bytes) });
    default: return t('Partly packed, {size}', { size: gb(st.archive_bytes + st.loose_bytes) });
  }
}

export function storageActions(env) {
  if (env.repack) return [{ act: 'stop-repack', label: t('Stop'), icon: 'square' }];
  const st = env.storage;
  const off = !st?.complete || env.gameBusy || env.taskBusy;
  if (st?.mode === 'loose' || st?.mode === 'mixed') return [{ act: 'compact-shaders', label: t('Free up space'), icon: 'hard-drive', primary: true, disabled: off }];
  if (st?.mode === 'compact') return [{ act: 'expand-shaders', label: t('Use loose files'), icon: 'rotate-ccw', disabled: off }];
  return [];
}

export function storageNote(env) {
  const st = env.storage;
  if (!st || env.repack) return null;
  if (st.mode === 'loose' || st.mode === 'mixed') {
    return { text: t('Packing frees about {size}. Nothing is translated again and the game runs the same. A later update stops reading loose shader files.', { size: gb(st.free_estimate) }) };
  }
  if (st.mode === 'compact' && st.archive_raw_bytes > 0) {
    const ratio = st.archive_raw_bytes / Math.max(1, st.archive_bytes);
    return { text: t('{count} shaders in {size}, {ratio}x smaller than loose files ({raw}).', { count: count(st.archive_shaders), size: gb(st.archive_bytes), ratio: ratio.toFixed(1), raw: gb(st.archive_raw_bytes) }) };
  }
  return null;
}

// ---- quality presets --------------------------------------------------------------------------------------------------------------

// No row uses these any more (the game's own Settings screen sets the preset); scripts/test-settings-schema.mjs still checks them against
// the runtime's schema.
// Ids, labels and which ones set the frame values: kQualityPresets in runtime/src/gfx/play/play_types.cpp (labels without its bracket).
// The values: kPresets in runtime/games/pkp/render/pkp_quality.cpp, which the F1 page applies. The tests parse both files.
// shadow_quality is [display] shadow_quality and aa is [upscale] aa. render_scale 0 and fps_limit -1 are written as auto.
export const QUALITY_PRESETS = [
  { id: 'switch2', label: t('Switch 2'), lod_bias: 0, anisotropy: 0, shadow_quality: 'default', aa: 'off' },
  { id: 'high', label: t('High'), lod_bias: -0.5, anisotropy: 8, shadow_quality: 'high', aa: 'smaa_high' },
  { id: 'ultra', label: t('Ultra'), lod_bias: -1, anisotropy: 16, shadow_quality: 'very_high', aa: 'smaa_ultra' },
  { id: 'steamdeck', label: t('Steam Deck'), lod_bias: 0, anisotropy: 4, shadow_quality: 'default', aa: 'off', render_scale: 75, fps_limit: 40 },
  { id: 'legion_go_s', label: t('Legion Go S'), lod_bias: 0, anisotropy: 8, shadow_quality: 'default', aa: 'off', render_scale: 80, fps_limit: 60 },
  { id: 'laptop', label: t('Laptop'), lod_bias: 0, anisotropy: 4, shadow_quality: 'default', aa: 'off', render_scale: 75, fps_limit: 60 },
  { id: 'desktop', label: t('Desktop PC'), lod_bias: -0.5, anisotropy: 16, shadow_quality: 'very_high', aa: 'smaa_high', render_scale: 0, fps_limit: -1 },
];

// ---- the plain mapping of each type -------------------------------------------------------------------------------------------------

const CLOCK_LIMIT_MIN = 10 * 366 * 24 * 60;
const clockMinutes = (value) => {
  const n = Math.round(Number(String(value).trim()));
  return Number.isFinite(n) ? clamp(n, -CLOCK_LIMIT_MIN, CLOCK_LIMIT_MIN) : 0;
};

const AT_CLOCK_OFFSET = pkp('time', 'clock_offset');
const AT_CLOCK_SCOPE = pkp('time', 'clock_scope');
const AT_EVENT_PRESET = pkp('time', 'event_preset');
const TIMED_EVENTS = [
  { id: 'copycat', label: t('Copycat Challenge (April 2, 2026)') },
  { id: 'hoppip', label: t('Timed event (March 12, 2026)') },
  { id: 'bulbasaur', label: t('Timed event (April 21, 2026)') },
  { id: 'sableye', label: t('Timed event (May 1, 2026)') },
];
const clockScope = (src) => (has(src, AT_CLOCK_SCOPE) && word(rawOf(src, AT_CLOCK_SCOPE)) === 'all' ? 'all' : 'user');
const scopeNeedsReset = (src) => clockScope(src) === 'all';
const activeEvent = (src) => {
  const id = has(src, AT_EVENT_PRESET) ? word(rawOf(src, AT_EVENT_PRESET)) : 'off';
  return TIMED_EVENTS.some((e) => e.id === id) ? id : 'off';
};

function clockEdits(value, src) {
  const edits = [edit(AT_CLOCK_OFFSET, String(clockMinutes(value)))];
  // Do not add the default key to an older file; only clear a scope left by the earlier preset implementation.
  if (scopeNeedsReset(src)) edits.push(edit(AT_CLOCK_SCOPE, 'user'));
  return edits;
}

const READ = {
  select: (f, src) => word(has(src, f.at) ? rawOf(src, f.at) : f.def),
  toggle: (f, src) => truthy(has(src, f.at) ? rawOf(src, f.at) : f.def),
  path: (f, src) => String(rawOf(src, f.at) ?? ''),
  text: (f, src) => String(rawOf(src, f.at) ?? f.def),
  clock: (f, src) => clockMinutes(has(src, f.at) ? rawOf(src, f.at) : f.def),
};

const WRITE = {
  select: (f, v) => [edit(f.at, String(v))],
  toggle: (f, v) => [edit(f.at, f.at.file === 'config' ? !!v : v ? '1' : '0')],
  path: (f, v) => [edit(f.at, fwd(v))],
  text: (f, v) => [edit(f.at, String(v))],
  clock: (f, v) => [edit(f.at, String(clockMinutes(v)))],
};

// ---- the page ---------------------------------------------------------------------------------------------------------------------

const REPO_URL = 'https://github.com/featureJosh/pokopia-recomp';
const SOURCE_URL = 'https://github.com/Dittobyte/Recompia';
const DISCORD_URL = 'https://discord.recompia.com';
const PRIVACY_URL = 'https://github.com/Dittobyte/Recompia/blob/main/PRIVACY.md';
const open = (url, label = t('Open')) => ({ act: 'open-url', arg: url, label, icon: 'external-link' });
// ---- gameplay mods ------------------------------------------------------------------------------------------------------------------
// The runtime marks its gameplay mods: [pkp] keys in the schema's "gameplay" group (runtime/games/pkp/core/pkp_settings_table.h). A mod's
// switch is a bool, on by default unless the schema says opt_in; a key with a "parent" is a setting of that mod, shown under its switch
// while the switch is on; "hidden" keys get no row. Every row of Settings > Gameplay comes from that list, in the runtime's order; the
// launcher only names them here (label, the options of a number, notes that follow a row). A gameplay key without an entry here throws,
// so a new mod cannot ship without its row (scripts/test-settings-schema.mjs runs this).
const isOn = (id) => (v) => v[id] === true || v[id] === '1';
const GAMEPLAY = {
  jump_momentum: { label: t('Running jump keeps speed') },
  camera_aim: {
    label: t('Camera aim'),
    after: [{ id: 'camera_aim_note', type: 'note', when: isOn('camera_aim'), note: () => ({ text: t('Abilities and tools aim where the camera looks instead of where your character faces, and your character turns to the target when the ability starts.') }) }],
  },
  camera_aim_reach: { label: t('Extra reach in blocks'), options: (k) => Array.from({ length: k.max - k.min + 1 }, (_, n) => n + k.min).map((n) => ({ value: String(n), label: n === 0 ? t('Off') : num(n) })) },
  inventory_sort: { label: t('Sort button in the bag and containers') },
  inventory_autosort: { label: t('Sort each time the bag opens') },
  craft_search: { label: t('Search in the crafting screen') },
  save_now: { label: t('Save button in the pause menu') },
  item_editor: {
    label: t('Item editor (experimental)'),
    after: [{ id: 'item_editor_note', type: 'note', when: isOn('item_editor'), note: () => ({ text: t('Adds an Items tab to the game\'s Settings screen where you change how many of an item in your bag you hold. Off during Link Play. Back up your save first.') }) }],
  },
  pokemon_cap_50: {
    label: t('More creatures in town'),
    after: [{ id: 'pokemon_cap_note', type: 'note', when: isOn('pokemon_cap_50'), note: () => ({ text: t('Experimental. Visitors and temporary spawns share the game\'s 50 slots with your residents, so a high number leaves them less room.') }) }],
  },
  pokemon_cap_limit: { label: t('Creatures in town'), options: (k) => Array.from({ length: k.max - k.min + 1 }, (_, n) => n + k.min).map((n) => ({ value: String(n), label: num(n) })) },
};

const gameplaySchema = () => SCHEMAS.pkp.sections.find((s) => s.name === 'pkp').keys.filter((k) => k.group === 'gameplay');
/** Every gameplay key of the runtime: switches and their settings, shown or hidden. */
export const gameplayKeys = () => gameplaySchema().map((k) => k.key);
/** A mod's switch (not the setting of another switch). */
export const isGameplaySwitch = (k) => k.group === 'gameplay' && !k.parent;

function gameplayRow(k) {
  const g = GAMEPLAY[k.key];
  if (!g) throw new Error(`settings-schema: gameplay mod [pkp] ${k.key} has no row in GAMEPLAY`);
  const at = fromSchema(pkp('pkp', k.key));
  const row = { id: k.key, label: g.label, ...at };
  if (k.type === 'bool') row.type = 'toggle';
  else if (g.options) Object.assign(row, { type: 'select', options: g.options(k) });
  else throw new Error(`settings-schema: gameplay setting [pkp] ${k.key} (${k.type}) needs options in GAMEPLAY`);
  if (k.parent) row.when = isOn(k.parent);
  return [row, ...(g.after ?? [])];
}

function gameplayRows() {
  const keys = gameplaySchema().filter((k) => !k.hidden);
  return keys.filter(isGameplaySwitch).flatMap((sw) => [
    ...gameplayRow(sw),
    ...keys.filter((k) => k.parent === sw.key).flatMap(gameplayRow),
  ]);
}

export const IMPORT_FACTS = t('Your current save moves to a backup folder first, and the source is only read. A copied save cannot join its original in Link Play.');

// `games` (games.js shownIn): the rows a Recompia: Co-op start has no use for. The co-op start sets the online and relay settings itself
// (coop_launch.rs) and plays its own save folder, so the Online rows, profiles, saves, backups and the game clock are singleplayer
// only; the install (game files, Set up, shaders, Steam, art, updates, repair) is looked after from Recompia.
const SINGLEPLAYER = ['recompia'];

export const SECTIONS = [
  {
    id: 'saves', games: SINGLEPLAYER,
    icon: 'floppy-disk',
    label: t('Saves'),
    groups: [
      {
        title: t('Profiles'),
        rows: [
          { id: 'profiles_note', type: 'note', note: () => ({ text: t('Each profile has its own save, so two people can share one install. They share the game files and the shaders. Switch profiles with the game closed.') }) },
          {
            expand: (env) => (env.profiles?.profiles ?? []).map((p) => {
              const on = p.id === env.profiles.active;
              return {
                id: `profile_${p.id}`, label: p.name, type: 'info',
                value: [on ? t('Playing') : '', playTimeLine(env.playTimes, p.id)].filter(Boolean).join(' · '),
                actions: [
                  ...(on ? [] : [{ act: 'profile-use', arg: p.id, name: p.name, label: t('Use'), icon: 'user-check', disabled: env.gameBusy }]),
                  { act: 'profile-rename', arg: p.id, name: p.name, label: t('Rename'), icon: 'pencil', disabled: env.gameBusy },
                  ...(p.id === 'default' ? [] : [{ act: 'profile-remove', arg: p.id, name: p.name, label: t('Remove'), icon: 'trash-2', disabled: env.gameBusy || on }]),
                ],
              };
            }),
          },
          {
            id: 'profile_new', label: t('New profile'), type: 'info',
            actions: (env) => [{ act: 'profile-new', label: t('Add'), icon: 'plus', disabled: env.gameBusy }],
          },
        ],
      },
      {
        title: '',
        rows: [{
          id: 'save_dir', label: t('Save folder'), type: 'path', at: pkp('fs', 'save_dir'), pick: t('Choose the save folder'), open: 'save',
          placeholder: (env) => `${env.gameDir}/save`,
        }],
      },
      {
        title: t('Backups'),
        rows: [
          {
            id: 'backup_note', type: 'note',
            note: () => ({ text: t('Copies your save every few minutes while you play, so you can go back if a bug stops your progress. It is off until you pick a time. A copy is also made when the game closes. Restoring needs the game closed, and your current save is copied first.') }),
          },
          {
            id: 'backup_minutes', label: t('Back up automatically'), type: 'select', at: pkp('backup', 'interval_minutes'), def: '0',
            options: [{ value: '0', label: t('Off') }, { value: '5', label: t('Every 5 minutes') }, { value: '10', label: t('Every 10 minutes') }, { value: '15', label: t('Every 15 minutes') }],
          },
          {
            id: 'backup_keep', label: t('Backups to keep'), type: 'select', at: pkp('backup', 'keep'), def: '10', when: (v) => v.backup_minutes !== '0',
            options: [{ value: '5', label: t('5') }, { value: '10', label: t('10') }, { value: '20', label: t('20') }, { value: '30', label: t('30') }],
          },
          {
            id: 'backup_state', label: t('Backups'), type: 'info', value: (env) => env.backupLine,
            actions: (env) => [
              { act: 'backup-now', label: t('Back up now'), icon: 'save' },
              { act: 'backup-restore', label: t('Restore'), icon: 'rotate-ccw', disabled: env.gameBusy || !env.backups?.count },
              { act: 'backup-open', label: t('Open folder'), icon: 'folder-open' },
            ],
          },
          { id: 'backup_detail', type: 'note', when: (v, env) => !!env.backupDetail, note: (env) => ({ text: env.backupDetail }) },
        ],
      },
      {
        title: t('Import a save'),
        rows: [
          {
            expand: (env) => env.saveSources.map((s, i) => ({
              id: `source_${i}`, label: s.label, type: 'info', value: s.path, mono: true,
              actions: [{ act: 'import', arg: s.path, name: s.label, label: t('Import'), icon: 'upload', disabled: env.gameBusy || env.importing }],
            })),
          },
          {
            id: 'import_folder', label: t('From a folder'), type: 'info',
            actions: (env) => [{ act: 'import-folder', label: t('Choose a folder'), icon: 'folder-open', disabled: env.gameBusy || env.importing }],
          },
          { id: 'import_result', type: 'note', when: (v, env) => !!env.importResult, note: (env) => env.importResult },
        ],
      },
    ],
  },
  {
    id: 'game',
    icon: 'sliders',
    label: t('Game'),
    groups: [
      {
        title: '',
        rows: [{ id: 'game_settings_note', type: 'note', note: () => ({ text: t("Graphics, sound, controls and online sharing are set in the game's own Settings screen.") }) }],
      },
      {
        // online.rs: sends data off the PC, so off by default; the notice must say exactly what is sent (recompia.com #online says the
        // same). The switch is pkp.ini [pkp] online_presence, the same key as the Home chip and the game's own Settings (Online tab).
        title: t('Online'), games: SINGLEPLAYER,
        rows: [
          {
            id: 'online_name', label: t('Online name'), type: 'text', at: config('online_name'), def: '', placeholder: () => t('anonymous'),
            enabled: (src) => truthy(rawOf(src, pkp('pkp', 'online_presence')) ?? '0'),
          },
          {
            id: 'online_note', type: 'note',
            note: () => ({ text: t('While the game runs, the launcher sends your online name (empty: anonymous), the Recompia version, Windows or Linux, and how many creatures have a home in your save to the Recompia online server. Your save, your profile nickname and your user ID are never sent. recompia.com says how long it is kept.') }),
          },
          { id: 'online_id', label: t('Online ID'), type: 'info', actions: [{ act: 'online-reset', label: t('Reset my online ID'), icon: 'rotate-ccw' }] },
        ],
      },
      {
        title: '', games: SINGLEPLAYER,
        rows: [
          {
            id: 'game_files', label: t('Game files'), type: 'info', value: (env) => env.gameFiles, mono: true,
            actions: [{ act: 'change-files', label: t('Change'), icon: 'folder-open' }],
          },
          {
            id: 'setup_again', label: t('Set up again'), type: 'info',
            actions: (env) => [{ act: 'setup-again', label: t('Set up'), icon: 'wrench', disabled: !env.canSetUp }],
          },
          { id: 'setup_log', label: t('Setup log'), type: 'info', actions: [{ act: 'setup-log', label: t('Open'), icon: 'file-text' }] },
          { id: 'bug_report_logs', label: t('Bug report'), type: 'info', value: t('Logs, settings and co-op save info in one zip. Room codes and invites are left out.'), actions: [{ act: 'save-logs', label: t('Save logs'), icon: 'file-archive' }] },
        ],
      },
      {
        title: t('Gameplay'),
        rows: [
          { id: 'gameplay_note', type: 'note', note: () => ({ text: t('New ways of playing: switch each one on or off here. They take effect the next time the game starts, and they need the game built with this version (Set up again once after an update).') }) },
          ...gameplayRows(),
        ],
      },
      {
        title: t('Steam'), games: SINGLEPLAYER,
        rows: [
          {
            id: 'steam_note', type: 'note',
            note: (env) => ({ text: env.steam && !env.steam.found
              ? t('Steam was not found on this PC, or nobody has signed in to it yet. Start Steam once, sign in, close it, and come back.')
              : t('Adds a shortcut with the Recompia artwork to your Steam library, so it shows in Game Mode and Big Picture. Close Steam first, then start it again afterwards. The shortcut opens this window, which checks for updates, and then you press Play.') }),
          },
          // The buttons stay pressable while Steam runs: the status is read when the page opens, so a player who closes Steam afterwards
          // would face dead buttons. steam.rs checks again on every press and answers "Close Steam first" while it runs.
          {
            id: 'steam_launcher', label: t('Launcher in Steam'), type: 'info', when: (v, env) => !!env.steam?.found,
            value: (env) => (env.steam?.launcher_added ? t('In Steam as {name}', { name: env.steam.launcher_name }) : t('Not in Steam. Opens this window.')),
            actions: (env) => [env.steam?.launcher_added
              ? { act: 'steam-remove-launcher', label: t('Remove'), icon: 'trash-2', disabled: env.steamBusy }
              : { act: 'steam-add-launcher', label: t('Add to Steam'), icon: 'plus', disabled: env.steamBusy }],
          },
          {
            // only for a shortcut an earlier launcher added: it started the game without the window, so updates were skipped. It is never added again.
            id: 'steam_game', label: t('Old game shortcut'), type: 'info', when: (v, env) => !!env.steam?.found && !!env.steam.game_added,
            value: (env) => t('Still in Steam as {name}. This is an old shortcut: the launcher shortcut replaces it.', { name: env.steam.game_name }),
            actions: (env) => [{ act: 'steam-remove-game', label: t('Remove'), icon: 'trash-2', disabled: env.steamBusy }],
          },
          { id: 'steam_running', type: 'note', when: (v, env) => !!env.steam?.running, note: () => ({ text: t('Steam is running. Close it (Steam, Exit) to add or remove a shortcut.') }) },
        ],
      },
      {
        title: t('Shader files'), games: SINGLEPLAYER,
        rows: [
          { id: 'shader_storage', label: t('Storage'), type: 'info', value: storageText, actions: storageActions },
          { id: 'shader_storage_note', type: 'note', when: (v, env) => !!storageNote(env), note: storageNote },
        ],
      },
      {
        title: '',
        rows: [
          {
            // saved on leaving the field, not while typing: half a path would make the whole launcher think the game is gone
            id: 'game_dir', games: SINGLEPLAYER, label: t('Install folder'), type: 'path', at: config('game_dir'), pick: t('Choose the install folder'), open: 'game',
            placeholder: (env) => env.defaultGameDir, commit: 'blur', reloads: true,
          },
          {
            // not the Mods page's Modtopia mods: files that replace the game's own romfs files
            id: 'romfs_mod', games: SINGLEPLAYER, label: t('Replacement game files'), type: 'path', at: pkp('fs', 'romfs_mod'), pick: t('Choose the mods folder'),
            placeholder: () => '',
          },
          {
            id: 'romfs_mod_note', games: SINGLEPLAYER, type: 'note',
            note: () => ({ text: t("Choose the folder that holds the same files and folders as the game's romfs (for example LD_C0_R.BIN at its top level), not the folder around it. Its files replace the game's files with the same path.") }),
          },
          { id: 'minimize_on_play', label: t('Minimise while playing'), type: 'toggle', at: config('minimize_on_play'), def: false },
          { id: 'discord_presence', label: t('Show on Discord while playing'), type: 'toggle', at: config('discord_presence'), def: false },
        ],
      },
      {
        title: t('Game clock'), games: SINGLEPLAYER,
        rows: [
          ...TIMED_EVENTS.map((event) => ({
            id: `event_${event.id}`, label: event.label, type: 'toggle', at: AT_EVENT_PRESET, def: false,
            read: (src) => activeEvent(src) === event.id,
            write: (on) => [edit(AT_EVENT_PRESET, on ? event.id : 'off')], replaces: true,
          })),
          {
            id: 'game_clock', label: t('Date and time in the game'), type: 'clock', at: AT_CLOCK_OFFSET, def: '0', commit: 'blur',
            write: (value, src) => clockEdits(value, src), writeSame: scopeNeedsReset, enabled: (src) => activeEvent(src) === 'off',
          },
          {
            id: 'game_clock_note', type: 'note',
            note: () => ({ text: t('Use this in single player only for now. Play applies the enabled event\'s start date automatically. Your ordinary Game clock is kept and used again when all events are off.') }),
          },
        ],
      },
    ],
  },
  {
    id: 'about',
    icon: 'circle-info',
    label: t('About'),
    groups: [
      {
        title: '',
        rows: [
          { id: 'version', label: t('Version'), type: 'info', value: (env) => env.version, selectable: true },
          {
            id: 'channel', games: SINGLEPLAYER, label: t('Update channel'), type: 'select', at: config('channel'), def: 'stable', guard: 'testing',
            lock: (env) => env.updating || env.gameBusy,
            options: [{ value: 'stable', label: t('Stable') }, { value: 'testing', label: t('Testing') }],
          },
          {
            id: 'channel_note', games: SINGLEPLAYER, type: 'note', when: (v) => v.channel === 'testing',
            note: () => ({ text: t('Testing builds come first and may have bugs. Testing does not update by itself: pick each build with Choose a version below. As a tester you are expected to tell us what you find and share pkp.log: use Report a problem below. Your saves and settings are kept. To go back to Stable, wait until Stable has a newer version than the one you have, or install it from the releases page.') }),
          },
          {
            id: 'testing_help', games: SINGLEPLAYER, label: t('Testing help'), type: 'info', when: (v) => v.channel === 'testing',
            value: t('What to test is listed with each Testing build in What\'s New.'),
            actions: () => [
              { act: 'open-url', arg: `${REPO_URL}/issues/new?template=bug_report.yml`, label: t('Report a problem'), icon: 'external-link' },
              { act: 'open-log', label: t('Show pkp.log'), icon: 'file-text' },
            ],
          },
          {
            id: 'builds', games: SINGLEPLAYER, label: t('Versions'), type: 'info', value: (env) => t('You have {version}', { version: env.version }),
            actions: (env) => [{ act: 'builds-open', label: t('Choose a version'), icon: 'download', disabled: env.gameBusy || env.updating || env.taskBusy }],
          },
          {
            id: 'updates', games: SINGLEPLAYER, label: t('Updates'), type: 'info', value: (env) => env.updateText,
            actions: (env) => [
              ...(env.canUpdate ? [{ act: 'update', label: t('Update'), icon: 'download', primary: true }] : []),
              { act: 'check-updates', label: t('Check for updates'), icon: 'refresh-cw', disabled: env.checking },
            ],
          },
          // not a file setting: the language is per PC like the colours (i18n.js), so the row has no `at` and pages/settings.js hands the pick to setLanguage
          { id: 'language', label: t('Language'), type: 'language' },
          { id: 'licence', label: t('Licence'), type: 'info', value: 'GPL-3.0-or-later' },
          { id: 'built_with', label: t('Built with'), type: 'info', value: t('Tauri 2, Lucide (ISC), Inter (OFL)') },
          { id: 'repo', label: t('Source code'), type: 'info', actions: (env) => [open(`${SOURCE_URL}/tree/v${env.version}`, 'GitHub')] },
          { id: 'licences', label: t('Licences'), type: 'info', actions: [{ act: 'licences-open', label: t('Open folder'), icon: 'folder-open' }] },
          { id: 'privacy', label: t('Privacy'), type: 'info', actions: [open(PRIVACY_URL, 'GitHub')] },
          { id: 'community', label: t('Community'), type: 'info', value: t('Recompia Discord: help, testing and chat'), actions: [open(DISCORD_URL, t('Join Discord'))] },
          { id: 'meadow-credit', label: 'Meadow', type: 'info', value: t('Original artwork made for the project') },
          { id: 'bug', label: t('Report a bug'), type: 'info', actions: [open(`${REPO_URL}/issues/new/choose`)] },
        ],
      },
      {
        title: t('Troubleshooting'), games: SINGLEPLAYER,
        rows: [
          {
            id: 'repair', label: t('Repair and reset'), type: 'info',
            value: t('Settings, caches and old copies. You see what changes first.'),
            actions: (env) => [{ act: 'repair-open', label: t('Repair and reset'), icon: 'wrench', disabled: env.gameBusy || env.updating || env.taskBusy }],
          },
          {
            id: 'without_mods', label: t('Start without mods'), type: 'info',
            value: t('Starts the game once without mods. Your mods and their settings stay as they are.'),
            actions: (env) => [{ act: 'play-without-mods', label: t('Start without mods'), icon: 'play', disabled: !env.canPlay }],
          },
          {
            id: 'repair_undo', label: t('Undo last repair'), type: 'info', when: (v, env) => !!env.repairBackup,
            value: (env) => (env.repairBackup ? t('Puts back {files}', { files: env.repairBackup.files.join(', ') }) : ''),
            actions: (env) => [{ act: 'repair-undo', label: t('Undo'), icon: 'rotate-ccw', disabled: env.gameBusy || env.updating || env.taskBusy }],
          },
        ],
      },
      {
        title: '',
        rows: [{
          id: 'legal', type: 'note',
          note: () => ({ text: t('No game files are included. You need your own copy of the game, from a console you own. This project is not affiliated with or endorsed by Nintendo, The Pokemon Company or Koei Tecmo.') }),
        }],
      },
    ],
  },
];

export const FIELDS = Object.fromEntries(
  SECTIONS.flatMap((s) => s.groups.flatMap((g) => g.rows)).filter((r) => r.at).map((f) => [f.id, f]),
);

// ---- reading and writing ------------------------------------------------------------------------------------------------------------

export const makeSource = (dump, cfg) => ({ pkp: dump.pkp, config: cfg });

export const readField = (f, src) => (f.read ? f.read(src) : READ[f.type](f, src));

export const readAll = (src) => Object.fromEntries(Object.values(FIELDS).map((f) => [f.id, readField(f, src)]));

/**
 * What it takes to give field `f` this value: nothing when that is what it already reads as, and never a key that already holds the
 * text. Reading and writing back is therefore no edit at all, so a value the page cannot show survives.
 */
export function writeField(f, value, src) {
  if (String(readField(f, src)) === String(value) && !f.writeSame?.(src)) return [];
  const edits = f.write ? f.write(value, src) : WRITE[f.type](f, value);
  return edits.filter((e) => String(rawOf(src, e)) !== String(e.value));
}

/** The source as it reads after the edits. */
export function applyEdits(src, edits) {
  const next = { ...src, pkp: { ...src.pkp }, config: { ...src.config } };
  for (const e of edits) next[e.file][keyOf(e)] = e.value;
  return next;
}

/** { ini: edits for write_settings, config: the keys for save_config, or null } */
export function splitEdits(edits) {
  const own = edits.filter((e) => e.file === 'config');
  return { ini: edits.filter((e) => e.file !== 'config'), config: own.length ? Object.fromEntries(own.map((e) => [e.key, e.value])) : null };
}

// ---- what a control shows ---------------------------------------------------------------------------------------------------------

/** The option a value selects, 'custom' when it is none of them. Never changes the value itself. */
export function shownChoice(f, value) {
  return f.options.some((o) => o.value === String(value)) ? String(value) : 'custom';
}

/** The options to offer; Custom only names a value the list cannot show. */
export function optionsFor(f, value, env = {}) {
  const list = f.options.filter((o) => !o.offer || o.offer(env) || o.value === value).map(({ value: v, label }) => ({ value: v, label }));
  return list.some((o) => o.value === value) ? list : [...list, { value: 'custom', label: t('Custom'), disabled: true }];
}

export const isVisible = (row, values, env) => (row.when ? row.when(values, env) : true);

export const isEnabled = (f, src, env) => (f.enabled ? f.enabled(src) : true) && !f.lock?.(env);

/** The sections shown in game `id` (games.js), each holding only its groups and rows shown there; a section left empty is gone. FIELDS
 *  keeps every row whatever the game: a row hidden in one game still reads and writes the same key. */
export const sectionsIn = (id) => SECTIONS.filter((s) => shownIn(s, id))
  .map((s) => ({ ...s, groups: s.groups.filter((g) => shownIn(g, id)).map((g) => ({ ...g, rows: g.rows.filter((r) => shownIn(r, id)) })) }))
  .filter((s) => s.groups.some((g) => g.rows.length));

/** The rows of a group with `expand` entries unfolded and hidden rows gone. */
export const rowsOf = (group, values, env) => group.rows.flatMap((r) => (r.expand ? r.expand(env) : [r])).filter((r) => isVisible(r, values, env));
