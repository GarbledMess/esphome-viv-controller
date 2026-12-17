// The relay self-test schedule: a picker that writes the controller's cron text
// ("Self-test schedule"). Every day and chosen days are built for you; anything else is custom.

import { postForm } from './api.js';
import { $, fill, h, pad, show } from './dom.js';
import { app } from './state.js';

const DAYS = [
  [1, 'Mon'],
  [2, 'Tue'],
  [3, 'Wed'],
  [4, 'Thu'],
  [5, 'Fri'],
  [6, 'Sat'],
  [0, 'Sun'],
];
const DAY_NAMES = ['Sunday', 'Monday', 'Tuesday', 'Wednesday', 'Thursday', 'Friday', 'Saturday'];
const SIMPLE = /^(\d{1,2}) (\d{1,2}) \* \* (\*|[0-7](?:,[0-7])*)$/;

let shown = null; // the controller's text the form was last filled from
let dirty = false;

/** Cron text → the picker's fields: { mode, time, days, cron }. */
export function fromCron(cron) {
  const text = (cron || '').trim().replace(/\s+/g, ' ');
  const m = SIMPLE.exec(text);
  const minute = m ? Number(m[1]) : -1;
  const hour = m ? Number(m[2]) : -1;
  if (minute > 59 || hour > 23 || minute < 0) return { mode: 'custom', time: '12:00', days: [], cron: text };
  const time = `${pad(hour)}:${pad(minute)}`;
  if (m[3] === '*') return { mode: 'daily', time, days: [], cron: text };
  const days = [...new Set(m[3].split(',').map((d) => Number(d) % 7))].sort((a, b) => a - b);
  return { mode: 'weekly', time, days, cron: text };
}

/** The picker's fields → cron text ("" if a choice is missing). */
export function toCron({ mode, time, days, cron }) {
  if (mode === 'custom') return (cron || '').trim().replace(/\s+/g, ' ');
  const [hh, mm] = (time || '').split(':').map(Number);
  if (!Number.isInteger(hh) || !Number.isInteger(mm)) return '';
  if (mode === 'daily') return `${mm} ${hh} * * *`;
  if (!days.length) return '';
  return `${mm} ${hh} * * ${[...days].sort((a, b) => a - b).join(',')}`;
}

/** A short plain description, for the simple cases. */
export function describe(fields) {
  if (fields.mode === 'custom') return fields.cron ? `Cron: ${fields.cron}` : 'Enter a cron schedule';
  if (fields.mode === 'daily') return `Runs at ${fields.time} every day`;
  if (!fields.days.length) return 'Choose at least one day';
  const names = fields.days.length === 7 ? 'every day' : fields.days.map((d) => DAY_NAMES[d]).join(', ');
  return `Runs at ${fields.time} on ${names}`;
}

function readForm() {
  return {
    mode: $('#tmode').value,
    time: $('#ttime').value,
    days: DAYS.map(([d]) => d).filter((d) => $(`#tday${d}`).checked),
    cron: $('#tcron').value,
  };
}

function refresh() {
  const f = readForm();
  show($('#ltime'), f.mode !== 'custom');
  show($('#ldays'), f.mode === 'weekly');
  show($('#lcron'), f.mode === 'custom');
  const cron = toCron(f);
  $('#tdesc').textContent = f.mode === 'custom' ? describe(f) : `${describe(f)} · cron ${cron || '–'}`;
}

function fillForm(cron) {
  const f = fromCron(cron);
  $('#tmode').value = f.mode;
  $('#tmode').dataset.mode = f.mode;
  $('#ttime').value = f.time;
  for (const [d] of DAYS) $(`#tday${d}`).checked = f.days.includes(d);
  $('#tcron').value = f.cron;
  refresh();
}

async function save() {
  const cron = toCron(readForm());
  if (!cron) {
    $('#tmsg').textContent = 'Choose a time and at least one day';
    return;
  }
  $('#tmsg').textContent = 'Saving…';
  const { ok, data } = await postForm('/api/selftest', { s: cron });
  $('#tmsg').textContent = ok ? 'Saved' : `Not saved: ${data.error || 'refused'}`;
  $('#tmsg').className = ok ? 'msg ok' : 'msg err';
  if (ok) {
    dirty = false;
    shown = cron;
  }
}

/** Called with each new device state. */
export function renderSelfTest() {
  const cron = app.state && app.state.self_test;
  show($('#selftest'), typeof cron === 'string');
  if (typeof cron !== 'string' || dirty || cron === shown) return;
  shown = cron;
  fillForm(cron);
}

export function initSelfTest() {
  fill(
    $('#tdays'),
    DAYS.map(([d, name]) => h('label', {}, h('input', { type: 'checkbox', id: `tday${d}` }), h('span', {}, name))),
  );
  const changed = () => {
    dirty = true;
    $('#tmsg').textContent = '';
    $('#tmsg').className = 'msg';
    const f = readForm();
    const before = $('#tmode').dataset.mode || f.mode;
    if (f.mode === 'custom' && before !== 'custom') {
      // Start the custom text from what was picked.
      const built = toCron({ ...f, mode: before });
      if (built) $('#tcron').value = built;
    }
    $('#tmode').dataset.mode = f.mode;
    refresh();
  };
  for (const el of [$('#tmode'), $('#ttime'), $('#tcron'), $('#tdays')]) {
    el.addEventListener('input', changed);
    el.addEventListener('change', changed);
  }
  $('#tsave').addEventListener('click', save);
}
