// Who's playing?: a full-window screen (main.js PAGES full: the page tabs go, the rail stays) with one tile per player, the player who
// played last on the accent (.btn.primary, focused, so A or Enter plays as them at once), and an Add player tile. The launcher starts on
// it before the first Home of a launcher start when there are two or more players and the window was not opened for one by `--profile`
// (whoOwed; main.js), and the rail's switcher opens it at any time (ctx.from === 'switcher', with Back). A pick goes through
// store.selectPlayer, which tells every view (store.playerChanged); then the screen goes on to ctx.next, where main.js offers the picked
// player's Cloud Islands sign-in when it is owed. The way out without a pick (Back, Esc, the pad's B) keeps the player who plays now.
import './who.css';
import '../player-avatar.css';
import { t } from '../i18n.js';
import { askText, errText, esc, icon, toast } from '../ui.js';
import { store } from '../store.js';
import { gamePhase } from '../action.js';
import { activePlayer, hueOf, initialOf, whoAtStart } from '../players-model.js';

const ASKED = 'whoAsked';   // sessionStorage: shown once in this window (a change of language reloads the page, not the launcher)

const asked = () => { try { return sessionStorage.getItem(ASKED) === '1'; } catch { return false; } };

/** Whether the launcher starts on this screen (main.js asks once per launcher start, before the sign-in). */
export const whoOwed = (s) => whoAtStart(s.app, s.players, asked());

const gameBusy = (s) => ['starting', 'running', 'finishing'].includes(gamePhase(s.game));

/** One player's tile; the one who plays now is the accent. */
const tileHtml = (p, active, off) => `<button class="btn player-tile${active ? ' primary' : ''}" data-player="${esc(p.id)}" ${off && !active ? 'disabled' : ''}>
    <span class="player-avatar" style="--hue: ${hueOf(p.id)}" aria-hidden="true">${esc(initialOf(p.name))}</span>
    <span class="player-tile-name clip">${esc(p.name)}</span>
  </button>`;

/** ctx.next, ctx.nextOpts: where to go on to (the game's Home at start, the page the switcher was pressed on); ctx.release: called once
 *  the screen is gone (main.js holds the start questions back meanwhile); ctx.from: 'switcher' when the rail's switcher opened it. */
export function render(host, ctx) {
  try { sessionStorage.setItem(ASKED, '1'); } catch { /* asked again only if the page reloads */ }
  const next = ctx.next || ctx.game.home;
  const fromSwitcher = ctx.from === 'switcher';
  host.innerHTML = `<div class="who-screen"><section class="who-card" aria-labelledby="who-title">
      <h1 id="who-title">${esc(t("Who's playing?"))}</h1>
      <div class="who-tiles" role="group" aria-labelledby="who-title"></div>
      <p class="who-note faint" hidden>${esc(t('Close the game to change players.'))}</p>
      <div class="who-actions">
        ${fromSwitcher ? `<button class="btn quiet" data-act="back" data-pad-back>${icon('arrow-left')}${esc(t('Back'))}</button>` : ''}
        <button class="btn quiet" data-act="manage">${icon('users')}${esc(t('Manage players'))}</button>
      </div>
    </section></div>`;
  const root = host.firstElementChild;
  const tiles = root.querySelector('.who-tiles');
  let busy = false;
  let gone = false;
  let drawn = '';

  const draw = (focus) => {
    const s = store.state;
    const list = s.players?.profiles ?? [];
    const off = busy || gameBusy(s);
    const html = list.map((p) => tileHtml(p, p.id === s.players.active, off)).join('')
      + `<button class="btn player-tile add" data-act="add" ${busy ? 'disabled' : ''}><span class="player-avatar add" aria-hidden="true">${icon('plus')}</span><span class="player-tile-name clip">${esc(t('Add player'))}</span></button>`;
    root.querySelector('.who-note').hidden = !gameBusy(s);
    if (html !== drawn) {
      const had = root.contains(document.activeElement) ? document.activeElement.dataset.player ?? document.activeElement.dataset.act : null;
      tiles.innerHTML = html;
      drawn = html;
      if (had) root.querySelector(`[data-player="${CSS.escape(had)}"], [data-act="${CSS.escape(had)}"]`)?.focus({ preventScroll: true });
    }
    if (focus) (root.querySelector(focus) ?? root.querySelector('.player-tile.primary'))?.focus({ preventScroll: true });
  };

  /** On to the next page, with the player who plays now (a pick, or nobody picked). */
  const leave = () => {
    if (gone) return;
    gone = true;
    ctx.go(next, ctx.nextOpts);
  };

  async function pick(id) {
    if (busy) return;
    const was = store.state.players?.active;
    busy = true;
    draw();
    try {
      const list = await store.selectPlayer(id);
      if (list.active !== was) toast(t('Playing as {name}', { name: activePlayer(list)?.name ?? '' }), 'ok');
      busy = false;
      leave();
    } catch (e) {
      toast(errText(e), 'error');   // the game started meanwhile, say: the player who plays now still goes on
      busy = false;
      draw();
    }
  }

  async function add() {
    const name = await askText({ title: t('New player'), body: t('It starts with an empty save. Your other saves are not touched.'), label: t('Player name'), ok: t('Add') });
    if (name === '') return toast(t('Type a name for the player'), 'error');
    if (!name || gone) return;
    busy = true;
    draw();
    try {
      const list = await store.addPlayer(name);
      toast(t('Player {name} added', { name }), 'ok');
      busy = false;
      draw(`[data-player="${CSS.escape(list.profiles.at(-1)?.id ?? '')}"]`);   // the new tile: A plays as them
    } catch (e) {
      toast(errText(e), 'error');
      busy = false;
      draw();
    }
  }

  root.addEventListener('click', (e) => {
    const b = e.target.closest('button');
    if (!b || b.disabled || gone) return;
    if (b.dataset.player) return pick(b.dataset.player);
    if (b.dataset.act === 'add') return add();
    if (b.dataset.act === 'back') return leave();
    if (b.dataset.act === 'manage') {
      gone = true;
      ctx.go('players');
    }
  });
  // Esc: the way out without a pick, as Back (and the pad's B) is; not while a question is open
  const onKey = (e) => {
    if (e.key === 'Escape' && !document.querySelector('dialog[open]') && !busy) leave();
  };
  document.addEventListener('keydown', onKey);
  const off = store.subscribe((_s, why) => { if (!gone && ['players', 'player', 'game', 'app'].includes(why)) draw(); });

  draw();
  // main.js focuses the view once the page is in place: the tile takes the focus after that
  requestAnimationFrame(() => { if (!gone && !root.contains(document.activeElement)) draw('.player-tile.primary'); });

  return () => {
    gone = true;
    off();
    document.removeEventListener('keydown', onKey);
    ctx.release?.();
  };
}
