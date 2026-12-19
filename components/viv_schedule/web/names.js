// The "Name" setting on a heater, aux relay or probe (POST /api/names). Zones and jobs have their
// own. An empty name puts a heater or relay back to its own ("Heater 2") and takes a probe's away.

import { postForm } from './api.js';
import { h } from './dom.js';

const NAME_MAX = 24;

/**
 * A Name row for `kind` ("heater", "relay" or "probe") number `n` (a probe: its address).
 * `saved(name)` is called once the controller has taken it, to show it at once.
 */
export function nameRow(id, kind, n, saved) {
  const input = h('input', { type: 'text', id, maxlength: NAME_MAX, autocomplete: 'off', spellcheck: 'false' });
  const status = h('span', { class: 'saved', role: 'status' });
  const save = async () => {
    const name = input.value.trim();
    const { ok, data } = await postForm('/api/names', { kind, n, name });
    status.textContent = ok ? 'Saved' : data.error || 'Not saved';
    status.className = ok ? 'saved' : 'saved err';
    if (ok) saved(name);
    setTimeout(() => { status.textContent = ''; }, 2500);
  };
  input.addEventListener('keydown', (ev) => { if (ev.key === 'Enter') save(); });
  const row = h('div', { class: 'setting name' },
    h('label', { class: 'label', for: id }, 'Name'),
    h('div', { class: 'control' }, input, h('button', { class: 'btn', onclick: save }, 'Save'), status));
  row.input = input;
  return row;
}

/** Shows `name` in the row, unless it's being typed in. */
export function showName(row, name, placeholder) {
  row.input.placeholder = placeholder;
  if (document.activeElement !== row.input) row.input.value = name;
}
