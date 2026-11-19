// What the player does to a row's own control (type, pick, Browse, Real time): turns it into a value for h.commit. A select that needs a
// question (joining Testing) asks it before committing.
import { api } from '../../api.js';
import { askTesting } from '../testing-notice.js';
import { chooseBuild } from '../builds.js';
import { readField, FIELDS } from '../../settings-schema.js';

const TEXT_WAIT_MS = 600;

const OPEN = { save: () => api.openSaveDir(), game: () => api.openGameDir() };

export function createControls(h) {
  const { el, st } = h;

  /** The value a control holds, for the types that need no help. */
  function commitControl(f, t) {
    if (f.type === 'clock') {
      const picked = new Date(t.value);
      if (!t.value || !Number.isFinite(picked.getTime())) return h.draw(true);
      return h.commit(f, Math.round((picked.getTime() - Date.now()) / 60000));
    }
    if (f.type === 'toggle') return h.commit(f, t.checked);
    return h.commit(f, t.value);
  }

  function onSelect(f, value) {
    // joining Testing is a question first: what it means, and that a tester is expected to share findings and logs. Cancel keeps Stable.
    if (f.guard === 'testing' && value === 'testing' && readField(f, st.src) !== 'testing') {
      return askTesting().then(async (yes) => {
        if (!yes) return h.draw(true);
        await h.commit(f, value);
        await chooseBuild('testing', true);   // the Testing builds, right away: install one now or stay and update later
      });
    }
    return h.commit(f, value);
  }

  return {
    /** A control was changed (picked, left, toggled). */
    onChange(t) {
      const f = FIELDS[t.id];
      if (!f) return;
      h.dropLater(f.id);
      if (t.tagName === 'SELECT') onSelect(f, t.value);
      else commitControl(f, t);
    },
    /** A text field is being edited: commit after a pause. */
    onInput(t) {
      if (!t.matches('input.input')) return;
      const f = FIELDS[t.id];
      if (!f || f.commit === 'blur') return;
      h.later(f.id, TEXT_WAIT_MS, () => commitControl(f, t));
    },
    actions: {
      async browse(arg) {
        const f = FIELDS[arg];
        const start = readField(f, st.src) || f.placeholder(h.env()) || null;
        const picked = await api.pickFolder({ title: f.pick, start });
        if (picked) {
          h.dropLater(f.id);
          const input = el.querySelector(`#${f.id}`);
          if (input) input.value = picked;
          h.commit(f, picked);
        }
      },
      async open(arg) {
        await h.flush();
        await OPEN[arg]();
      },
      'clock-real': (id) => h.commit(FIELDS[id], 0),
    },
  };
}
