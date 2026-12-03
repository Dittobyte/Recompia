// Players: who can play on this install and who plays now. Add, rename, switch to and remove a player; a removal asks in the player's
// own row first (never a dialog of the browser) and keeps that player's save. Every change goes through the store (store.addPlayer,
// selectPlayer, ...), whose list every view reads, so the rail's switcher, Home and Settings follow by themselves. Opened from the rail's
// switcher (Who's playing? > Manage players) and from Settings > Saves.
import './players.css';
import '../player-avatar.css';
import { api } from '../api.js';
import { t } from '../i18n.js';
import { askText, errText, esc, icon, toast } from '../ui.js';
import { store } from '../store.js';
import { gamePhase } from '../action.js';
import { playTimeLine } from '../play-time-model.js';
import { hueOf, initialOf } from '../players-model.js';

const gameBusy = (s) => ['starting', 'running', 'finishing'].includes(gamePhase(s.game));
const FIRST = 'default';   // the first player holds the save the install had before players: it cannot be removed (profiles.rs)

export function render(el, ctx) {
  el.innerHTML = `<div class="page players">
    <h1>${esc(t('Players'))}</h1>
    <p class="faint">${esc(t('Each player has their own save, online name, Discord and Cloud Islands choices and theme pack. Everyone shares the game files, the shaders and the other settings.'))}</p>
    <div class="banner info" id="players-busy" hidden>${icon('info')}<div>${esc(t('Close the game to change players.'))}</div></div>
    <div class="players-list" id="players-list"></div>
    <div class="cluster"><button class="btn primary" data-act="add">${icon('plus')}${esc(t('Add player'))}</button></div>
  </div>`;
  const list = el.querySelector('#players-list');
  let times = {};          // profile id -> seconds played (play_time.rs)
  let confirming = null;   // the id whose row asks "Remove?"
  let busy = false;        // a change is on its way
  let drawn = '';

  function rowHtml(p, active, off) {
    if (confirming === p.id) {
      return `<div class="players-row glass strong asking" data-id="${esc(p.id)}" role="group" aria-label="${esc(t('Remove {name}?', { name: p.name }))}">
        <span class="player-avatar" style="--hue: ${hueOf(p.id)}" aria-hidden="true">${esc(initialOf(p.name))}</span>
        <div class="grow"><strong>${esc(t('Remove {name}?', { name: p.name }))}</strong><p class="faint">${esc(t('Their save stays in the save folder, so nothing is lost.'))}</p></div>
        <div class="cluster">
          <button class="btn quiet sm" data-act="keep" data-pad-back>${esc(t('Cancel'))}</button>
          <button class="btn danger sm" data-act="remove-yes" ${off ? 'disabled' : ''}>${icon('trash-2')}${esc(t('Remove'))}</button>
        </div>
      </div>`;
    }
    const sub = [active ? t('Playing') : '', playTimeLine(times, p.id)].filter(Boolean).join(' · ');
    return `<div class="players-row glass${active ? ' active' : ''}" data-id="${esc(p.id)}">
      <span class="player-avatar" style="--hue: ${hueOf(p.id)}" aria-hidden="true">${esc(initialOf(p.name))}</span>
      <div class="grow"><strong class="clip">${esc(p.name)}</strong>${sub ? `<p class="faint">${esc(sub)}</p>` : ''}</div>
      <div class="cluster">
        ${active ? '' : `<button class="btn sm" data-act="use" ${off ? 'disabled' : ''}>${icon('user-check')}${esc(t('Use'))}</button>`}
        <button class="btn sm" data-act="rename" ${off ? 'disabled' : ''}>${icon('pencil')}${esc(t('Rename'))}</button>
        ${p.id === FIRST || active ? '' : `<button class="btn quiet sm" data-act="remove" ${off ? 'disabled' : ''}>${icon('trash-2')}${esc(t('Remove'))}</button>`}
      </div>
    </div>`;
  }

  function draw() {
    const s = store.state;
    const off = busy || gameBusy(s);
    el.querySelector('#players-busy').hidden = !gameBusy(s);
    el.querySelector('[data-act="add"]').disabled = off;
    const html = (s.players?.profiles ?? []).map((p) => rowHtml(p, p.id === s.players.active, off)).join('');
    if (html === drawn) return;
    // the focus stays on the same button of the same row across a redraw (a pad would lose its place otherwise)
    const a = document.activeElement;
    const had = list.contains(a) ? { id: a.closest('[data-id]')?.dataset.id, act: a.dataset.act } : null;
    list.innerHTML = html;
    drawn = html;
    if (had) {
      const row = list.querySelector(`[data-id="${CSS.escape(had.id ?? '')}"]`);
      (row?.querySelector(`[data-act="${had.act}"]`) ?? row?.querySelector('button'))?.focus({ preventScroll: true });
    }
  }

  const loadTimes = () => api.profilesPlayTime().then((t2) => { times = t2; draw(); }).catch((e) => console.warn('profiles_play_time', e));

  /** One change through the store; `done` is what the toast says. */
  async function change(run, done) {
    busy = true;
    draw();
    try {
      await run();
      toast(done, 'ok');
    } catch (e) {
      toast(errText(e), 'error');
    }
    busy = false;
    draw();
  }

  async function ask(title, value = '') {
    const name = await askText({ title, body: value ? '' : t('It starts with an empty save. Your other saves are not touched.'), label: t('Player name'), value, ok: value ? t('Rename') : t('Add') });
    if (name === '') toast(t('Type a name for the player'), 'error');
    return name || null;
  }

  el.addEventListener('click', async (e) => {
    const b = e.target.closest('button[data-act]');
    if (!b || b.disabled || busy) return;
    const id = b.closest('[data-id]')?.dataset.id;
    const p = store.state.players?.profiles.find((x) => x.id === id);
    switch (b.dataset.act) {
      case 'add': {
        const name = await ask(t('New player'));
        if (name) await change(() => store.addPlayer(name), t('Player {name} added', { name }));
        return;
      }
      case 'use': return change(() => store.selectPlayer(id), t('Playing as {name}', { name: p.name }));
      case 'rename': {
        const name = await ask(t('Rename player'), p.name);
        if (name && name !== p.name) await change(() => store.renamePlayer(id, name), t('Player renamed'));
        return;
      }
      case 'remove':
        confirming = id;
        draw();
        return list.querySelector(`[data-id="${CSS.escape(id)}"] [data-act="keep"]`)?.focus({ preventScroll: true });   // the safe answer first
      case 'keep':
        confirming = null;
        draw();
        return list.querySelector(`[data-id="${CSS.escape(id)}"] [data-act="remove"]`)?.focus({ preventScroll: true });
      case 'remove-yes':
        confirming = null;
        return change(() => store.removePlayer(id), t('Player removed'));
    }
  });

  // the list is the store's; the game writes its play time while it runs, so it is read again once the game has ended
  let lastPhase = gamePhase(store.state.game);
  ctx.on((s, why) => {
    const phase = gamePhase(s.game);
    if (phase !== lastPhase && (lastPhase === 'running' || lastPhase === 'finishing')) loadTimes();
    lastPhase = phase;
    if (why === 'players' || why === 'player' || why === 'game' || why === 'app') draw();
  });
  draw();
  loadTimes();
}
