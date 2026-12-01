// What the launcher remembers in localStorage for one player: a page's own choices, kept as `<player id>/<name>` (profiles.rs ids
// are safe in a key). Today: Link Play's page memory (pages/linkplay.js `pkp.linkplay`), co-op's own relay address and split screen
// options (pages/coop.js `pkp.coop.relay`, `pkp.coop.split`). What belongs to the PC stays under its plain name and does not come
// here: the theme and its cache (themes.js), the language (i18n.js), the hidden sidebar (main.js), Who's playing? once per window
// (sessionStorage, pages/who.js).
//
// Before players had their own, each of these was kept under its plain name. That value is never dropped: a player without a value of
// their own reads it, and the first read copies it to the first player's key (the first player is who it was made by). The plain key
// stays as it is, for an older launcher.
//
// `players` is profiles_list ({ active, profiles }, store.state.players); null before it loads, read as the first player's. Every
// read and write goes through try/catch: a private window or a full storage keeps the choice for this run only. Pure apart from the
// storage passed in (localStorage by default), so node scripts/test-players-model.mjs runs it with a stand-in.

const FIRST = 'default';   // profiles.rs DEFAULT_ID: the one player there is without profiles.json

const local = () => { try { return globalThis.localStorage ?? null; } catch { return null; } };
const keyOf = (player, name) => `${player}/${name}`;
const firstOf = (players) => players?.profiles?.[0]?.id ?? FIRST;
const activeOf = (players) => (players?.profiles?.some((p) => p.id === players.active) ? players.active : firstOf(players));

/** The memory of the player who plays now: read(name) gives the text kept (null when none), write(name, text) keeps it. */
export function playerMemory(players, storage = local()) {
  const player = activeOf(players);
  const first = firstOf(players);
  return {
    read(name) {
      try {
        const own = storage.getItem(keyOf(player, name));
        if (own !== null) return own;
        const plain = storage.getItem(name);
        if (plain !== null && storage.getItem(keyOf(first, name)) === null) storage.setItem(keyOf(first, name), plain);
        return plain;
      } catch {
        return null;
      }
    },
    write(name, text) {
      try { storage.setItem(keyOf(player, name), text); } catch { /* kept for this run only */ }
    },
  };
}

/** Forgets `name` for every player and its plain key (Repair's reset of the launcher's own memory). */
export function forgetForEveryone(name, storage = local()) {
  try {
    const keys = Array.from({ length: storage.length }, (_, i) => storage.key(i));
    for (const k of keys) if (k === name || k?.endsWith(`/${name}`)) storage.removeItem(k);
  } catch { /* nothing to clear */ }
}
