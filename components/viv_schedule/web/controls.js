// A row per entity (label, then its value or a control that changes it), for the settings lists.
// Rows are kept and updated in place, and a control being used isn't overwritten.

import { fill, h, tip } from './dom.js';
import { getEntity, press, setNumber, setSelect, setSwitch, setText } from './entities.js';
import { updateEntity } from './live.js';

const focused = (el) => document.activeElement === el;

/** Shows whether a change was saved, then re-reads the entity. */
async function saved(row, ok, e) {
  row.saved.textContent = ok ? 'Saved' : 'Not saved';
  row.saved.className = ok ? 'saved' : 'saved err';
  setTimeout(() => { row.saved.textContent = ''; }, 2500);
  updateEntity(await getEntity(e.domain, e.name, true));
}

function numberControl(row, e) {
  const input = h('input', { type: 'number', 'aria-label': row.label });
  input.onchange = async () => {
    const ok = input.checkValidity() && Number.isFinite(input.valueAsNumber) && await setNumber(e.name, input.value);
    saved(row, ok, e);
  };
  row.unit = h('span', { class: 'unit' });
  row.show = (x) => {
    input.min = x.min_value ?? '';
    input.max = x.max_value ?? '';
    input.step = x.step ?? 'any';
    row.unit.textContent = x.uom || '';
    if (!focused(input)) input.value = x.value ?? '';
  };
  return [input, row.unit];
}

function selectControl(row, e) {
  const input = h('select', { 'aria-label': row.label, onchange: async () => saved(row, await setSelect(e.name, input.value), e) });
  row.show = (x) => {
    const options = x.option || [];
    if ([...input.options].map((o) => o.value).join('\n') !== options.join('\n')) {
      fill(input, options.map((o) => h('option', { value: o }, o)));
    }
    if (!focused(input)) input.value = x.value ?? '';
  };
  return [input];
}

function switchControl(row, e) {
  const input = h('input', {
    type: 'checkbox', 'aria-label': row.label, onchange: async () => saved(row, await setSwitch(e.name, input.checked), e),
  });
  row.show = (x) => { input.checked = x.value === true; };
  return [input];
}

function buttonControl(row, e) {
  return [h('button', { class: 'btn', onclick: async () => saved(row, await press(e.name), e) }, 'Press')];
}

function textControl(row, e) {
  const input = h('input', { type: 'text', 'aria-label': row.label, onchange: async () => saved(row, await setText(e.name, input.value), e) });
  row.show = (x) => {
    if (x.max_length) input.maxLength = x.max_length;
    if (!focused(input)) input.value = x.value ?? '';
  };
  return [input];
}

function stateText(x) {
  if (x.domain === 'binary_sensor') return x.value === true ? 'Yes' : 'No';
  if (typeof x.state === 'string' && x.state !== '') return x.state;
  if (typeof x.value === 'number') return [x.value, x.uom].filter((v) => v !== undefined && v !== '').join(' ');
  return x.value ?? '–';
}

function readOnly(row) {
  const value = h('span', { class: 'value' });
  row.show = (x) => {
    value.textContent = stateText(x);
    value.classList.toggle('bad', x.domain === 'binary_sensor' && x.value === true && /fault|alarm|tripped|can't|no zone/i.test(x.name));
  };
  return [value];
}

const CONTROLS = { number: numberControl, select: selectControl, switch: switchControl, button: buttonControl, text: textControl };

/** What entity `e` is, from `tips`: { its name, or the end of it: text }. */
function tipFor(e, tips) {
  if (tips[e.name]) return tips[e.name];
  const found = Object.keys(tips).filter((end) => e.name.endsWith(` ${end}`)).sort((a, b) => b.length - a.length);
  return found.length ? tips[found[0]] : '';
}

function makeRow(e, label, help) {
  const row = { label, saved: h('span', { class: 'saved', role: 'status' }), show: () => {} };
  const make = CONTROLS[e.domain];
  const controls = (make || readOnly)(row, e);
  const compact = !make || e.domain === 'button' || e.domain === 'switch';
  row.el = h('div', { class: compact ? 'setting ro' : 'setting', dataset: { entity: e.id } },
    h('span', { class: 'label lbl' }, label, help && tip(help)), h('span', { class: 'control' }, controls, row.saved));
  return row;
}

/** Fills `box` with a row per entity, in order; `labelOf(e)` names each row and `tips` explains it. */
export function syncRows(box, list, labelOf, tips = {}) {
  const rows = box.rows || new Map();
  box.rows = rows;
  const ids = new Set(list.map((e) => e.id));
  for (const [id, row] of rows) {
    if (!ids.has(id)) {
      row.el.remove();
      rows.delete(id);
    }
  }
  list.forEach((e, i) => {
    if (!rows.has(e.id)) rows.set(e.id, makeRow(e, labelOf(e), tipFor(e, tips)));
    const row = rows.get(e.id);
    row.show(e);
    if (box.children[i] !== row.el) box.insertBefore(row.el, box.children[i] || null);
  });
}

/** "Dimmer 2 PID Kp" in "Dimmer 2" -> "PID Kp" (the item already says which dimmer). */
export function shortLabel(prefix) {
  return (e) => {
    const rest = e.name.startsWith(`${prefix} `) ? e.name.slice(prefix.length + 1) : e.name;
    return rest.charAt(0).toUpperCase() + rest.slice(1);
  };
}
