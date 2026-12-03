// Players, the pure part: what the Who's playing? screen (pages/who.js), the rail's switcher (main.js), the Players page
// (pages/players.js) and the "for {name}" mark on Settings rows read from the list profiles_list sends (profiles.rs Store:
// { active, profiles: [{ id, name, ... }] }). A player is a profile in the code: "player" is the word the pages say.
// Pure: no DOM and no Tauri, so node scripts/test-players-model.mjs runs it.

/** Two or more players: only then is there someone to choose (with one, nothing about players is shown). */
export const hasChoice = (list) => (list?.profiles?.length ?? 0) > 1;

/** The player who plays now, or null before the list loads. */
export const activePlayer = (list) => list?.profiles?.find((p) => p.id === list.active) ?? null;

/** The active player's name when there is a choice (the "for {name}" mark on a Settings row), else ''. */
export const choiceName = (list) => (hasChoice(list) ? activePlayer(list)?.name ?? '' : '');

/**
 * Whether the launcher starts on Who's playing? (main.js, before the first Home of a launcher start): two or more players, and the
 * window was not opened for one player by `--profile` (launcher_state profile_from_command_line: Steam's per-player shortcuts).
 * `asked`: the screen was shown already in this window (a reload after a change of language starts the page again).
 */
export const whoAtStart = (app, list, asked) => !asked && !!app && !app.profile_from_command_line && hasChoice(list);

/** The avatar's letter: the name's first character as a reader sees it (one grapheme, so an accented or CJK letter stays whole). */
export function initialOf(name) {
  const s = String(name ?? '').trim();
  if (!s) return '?';
  let first;
  try {
    first = new Intl.Segmenter(undefined, { granularity: 'grapheme' }).segment(s)[Symbol.iterator]().next().value?.segment;
  } catch {
    first = undefined;   // no Intl.Segmenter: one code point
  }
  return (first ?? Array.from(s)[0]).toLocaleUpperCase();
}

/** The avatar's hue (0-359), fixed for a player: from the id, so a rename keeps the colour. The golden angle spreads ids that differ by one
 *  character (p1, p2, ...) around the wheel. */
export function hueOf(id) {
  let h = 0;
  for (const c of String(id ?? '')) h = (h * 31 + c.codePointAt(0)) % 1000003;
  return Math.round((h * 137.508) % 360) % 360;
}
