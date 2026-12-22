// Zone tiles (on the overview), lamp outputs, the schedule editor and the day / 24-hour charts.

import { postForm } from './api.js';
import { bounds, clearChart, drawChart, hourTicks } from './chart.js';
import { $, cssVar, fill, h, hm, icon, legendItem } from './dom.js';
import { clampTarget, scheduleAt, scheduleText, sortedPoints } from './schedule-math.js';
import { app, probeClass, probeLabel, probesApart, seriesClass, seriesVar } from './state.js';

const MAX_POINTS = 12;
const MINUTES_PER_DAY = 1440;
const DAY_TICKS = [0, 180, 360, 540, 720, 900, 1080, 1260, 1440];
// The device's limits for a schedule step (schedule.h)
const TEMP_MIN = 5;
const TEMP_MAX = 65;
const RAMP_MAX = 720;

export const fmtTemp = (v) => (v === null || v === undefined ? '–' : `${v.toFixed(1)} °C`);

let hooks = { render: () => {}, reload: () => {} };

/** Leaves the zone shown, if there's nothing unsaved (or the user lets it go). */
export function confirmDiscard() {
  // eslint-disable-next-line no-alert
  return !app.dirty || window.confirm('Discard unsaved changes?');
}

/** Where `v` sits between `lo` and `hi`, as a percentage (clamped). */
const pct = (v, lo, hi) => (hi > lo ? Math.min(100, Math.max(0, ((v - lo) / (hi - lo)) * 100)) : 0);
export const isNum = (v) => typeof v === 'number' && !Number.isNaN(v);

function zoneTile(z) {
  const fill = h('span', { class: 'fill' });
  const mark = h('span', { class: 'mark', title: 'Target' });
  // Only the data goes in: the positions are worked out in style.css from these.
  if (isNum(z.temp)) fill.style.setProperty('--at', `${pct(z.temp, z.min, z.max)}%`);
  if (isNum(z.target)) mark.style.setProperty('--at', `${pct(z.target, z.min, z.max)}%`);
  else mark.hidden = true;
  const temp = isNum(z.temp) ? [z.temp.toFixed(1), h('small', {}, ' °C')] : h('span', { class: 'bad' }, 'No reading');
  const extra = isNum(z.humidity) ? ` · ${z.humidity.toFixed(0)} % RH` : '';
  return h('a', { class: 'zone-tile', href: `#zones/${z.id}` },
  h('span', { class: 'name' }, z.name),
  h('span', { class: 'temp' }, temp),
  h('span', { class: 'sub' }, `Target ${fmtTemp(z.target)}${extra}`),
  h('span', { class: 'range', 'aria-hidden': 'true' }, fill, mark),
  h('span', { class: 'range-ends', 'aria-hidden': 'true' }, h('span', {}, fmtTemp(z.min)), h('span', {}, fmtTemp(z.max))));
}

let tilesOf = null;  // the state the tiles show

/** The overview's zone tiles; each opens its zone. Only made again for a new state: replacing them
 *  whenever any entity changes loses a click that's under way. */
export function renderTiles() {
  if (tilesOf === app.state) return;
  tilesOf = app.state;
  const zones = app.state.zones;
  fill($('#tiles'), zones.length ? zones.map(zoneTile) : h('a', { class: 'msg', href: '#zones' }, 'No zones yet: add one'));
}

function lampRow(ht, i) {
  const out = isNum(ht.output) ? ht.output : null;
  const bar = h('span', { class: 'bar-fill' });
  bar.classList.add(`bg-${seriesClass(i)}`);
  bar.style.setProperty('--at', `${out ?? 0}%`);
  return h('div', { class: 'lamp-row' },
    h('span', {}, ht.label || ht.name),
    h('span', { class: 'pct' }, out === null ? '–' : `${out.toFixed(0)} %`),
    h('span', { class: 'bar-track', role: 'meter', 'aria-valuemin': 0, 'aria-valuemax': 100, 'aria-valuenow': out ?? 0, 'aria-label': `${ht.label || ht.name} output` }, bar));
}

/** One of the zone's probes and its reading. */
function probeRow(p) {
  const humidity = isNum(p.humidity) ? ` · ${p.humidity.toFixed(0)} % RH` : '';
  return h('div', { class: 'ov-line' }, h('span', {}, probeLabel(p)),
    isNum(p.temp) ? h('span', { class: 'on' }, fmtTemp(p.temp) + humidity) : h('span', { class: 'bad' }, 'Not reporting'));
}

const figure = (value, label) => h('div', { class: 'figure' }, h('b', {}, value), h('span', {}, label));

/** Whether dimmer `ht` heats zone `z`. */
const heats = (ht, z) => (ht.links || []).includes(z.id);

export function renderKpis() {
  fill($('#kpis'), app.state.heaters.map(lampRow));
  const z = app.state.zones[app.zone];
  if (!z) return;
  $('#dayhead').textContent = `${z.name} today`;
  fill($('#figures'), figure(fmtTemp(z.min), 'Zone min'), figure(fmtTemp(z.max), 'Zone max'));
  fill($('#zreadings'), z.probes.map(probeRow));
  const mine = app.state.heaters.map((ht, i) => [ht, i]).filter(([ht]) => heats(ht, z));
  fill($('#zheaters'), mine.length ? mine.map(([ht, i]) => lampRow(ht, i)) : h('p', { class: 'msg' }, 'Nothing heats this zone yet. Choose its dimmers under Dimmers.'));
}

function changed() {
  app.dirty = true;
  $('#msg').textContent = 'Unsaved changes';
  drawDay();
}

function pointRow(p, i) {
  const time = h('input', {
    type: 'time',
    value: hm(p.m),
    'aria-label': 'From',
    onchange: () => {
      const [hh, mm] = time.value.split(':');
      p.m = Number(hh) * 60 + Number(mm);
      changed();
    },
  });
  const temp = h('input', {
    type: 'number', step: 0.5, min: TEMP_MIN, max: TEMP_MAX, value: p.t, 'aria-label': 'Move to (°C)',
    oninput: () => { p.t = Number.parseFloat(temp.value); changed(); },
  });
  const style = h('select', { 'aria-label': 'Ramp style', onchange: () => { p.s = style.value; changed(); } },
    app.state.styles.map((s) => h('option', { selected: s === p.s }, s)));
  const ramp = h('input', {
    type: 'number', step: 5, min: 0, max: RAMP_MAX, value: p.r, 'aria-label': 'Ramp (min)',
    oninput: () => { p.r = Number.parseInt(ramp.value, 10) || 0; changed(); },
  });
  const remove = h('button', {
    class: 'btn x',
    title: 'Remove this step',
    'aria-label': 'Remove this step',
    disabled: app.edit.length <= 1,
    onclick: () => {
      app.edit.splice(i, 1);
      changed();
      renderRows();
    },
  }, icon('close'));
  const labels = ['From', 'Move to (°C)', 'Ramp style', 'Ramp (min)', ''];
  return h('tr', {}, [time, temp, style, ramp, remove].map((c, k) =>
    h('td', labels[k] ? { dataset: { label: labels[k] } } : { class: 'actions' }, c)));
}

export function renderRows() {
  fill($('#rows'), app.edit.map(pointRow));
}

/** Today's readings for the zone shown, from the 24 h history: [actual, recorded target]. */
function todayFromHistory() {
  const today = [];
  const recorded = [];
  if (!app.history) return [today, recorded];
  const midnight = new Date();
  midnight.setHours(0, 0, 0, 0);
  const t0 = midnight / 1000;
  const col = app.zone * 2;
  for (const r of app.history.rows) {
    if (r[0] && r[0] >= t0) {
      const m = (r[0] - t0) / 60;
      today.push([m, r[1 + col]]);
      recorded.push([m, r[2 + col]]);
    }
  }
  return [today, recorded];
}

export function drawDay() {
  const z = app.state.zones[app.zone];
  if (!z) return;
  const points = sortedPoints(app.edit.filter((p) => !Number.isNaN(p.t)));
  const plan = [];
  for (let m = 0; m <= MINUTES_PER_DAY; m += 5) plan.push([m, clampTarget(z, scheduleAt(points, m % MINUTES_PER_DAY))]);
  const [today, recorded] = todayFromHistory();
  const [lo, hi] = bounds(plan.map((p) => p[1]).concat(today.map((p) => p[1]), [z.min, z.max]), 1);
  drawChart($('#cday'), {
    xmin: 0,
    xmax: MINUTES_PER_DAY,
    ymin: lo,
    ymax: hi,
    unit: '°',
    xticks: DAY_TICKS.map((m) => [m, hm(m % MINUTES_PER_DAY)]),
    hlines: [{ y: z.min, c: cssVar('--cool') }, { y: z.max, c: cssVar('--cool') }],
    series: [
      { pts: recorded, c: cssVar('--mute'), w: 1.5, dash: [4, 3] },
      { pts: plan, c: cssVar('--ink'), w: 2 },
      { pts: today, c: cssVar('--heat'), w: 2.5 },
    ],
    vline: app.state.valid ? app.state.now : null,
  });
}

/** A probe's own readings in the 24 h history: its columns follow the zones' and the dimmers'. */
function probeRows(rows, address) {
  const i = (app.history.probes || []).indexOf(address);
  const col = 1 + app.state.zones.length * 2 + app.state.heaters.length + i;
  return i < 0 ? [] : rows.map((r) => [r[0], r[col]]);
}

export function drawLast24h() {
  const rows = app.history ? app.history.rows.filter((r) => r[0]) : [];
  if (!rows.length) {
    clearChart($('#chist'));
    clearChart($('#cout'));
    return;
  }
  const col = app.zone * 2;
  const x0 = rows[0][0];
  const x1 = Math.max(rows.at(-1)[0] || x0 + 1, x0 + 1);
  const ticks = hourTicks(x0, x1);
  const temp = rows.map((r) => [r[0], r[1 + col]]);
  const target = rows.map((r) => [r[0], r[2 + col]]);
  const probes = probesApart(app.state.zones[app.zone]);
  const lines = probes.map((p, i) => ({ pts: probeRows(rows, p.address), c: cssVar(`--${probeClass(i)}`), w: 1.3 }));
  const [lo, hi] = bounds([temp, target, ...lines.map((s) => s.pts)].flat().map((p) => p[1]), 1);
  drawChart($('#chist'), {
    xmin: x0, xmax: x1, ymin: lo, ymax: hi, unit: '°', xticks: ticks,
    series: [
      { pts: target, c: cssVar('--mute'), w: 1.5, dash: [4, 3] },
      { pts: temp, c: cssVar('--heat'), w: 2.5 },
      ...lines,
    ],
  });
  fill($('#histprobes'), probes.map((p, i) => legendItem(probeClass(i), probeLabel(p))));
  const firstOutput = app.state.zones.length * 2;
  drawChart($('#cout'), {
    xmin: x0, xmax: x1, ymin: 0, ymax: 100, ystep: 25, unit: '%', xticks: ticks,
    series: app.state.heaters.map((_, i) => ({
      pts: rows.map((r) => [r[0], r[1 + firstOutput + i]]), c: cssVar(seriesVar(i)), w: 1.6,
    })),
  });
  fill($('#outleg'), app.state.heaters.map((ht, i) => legendItem(seriesClass(i), `${ht.label || ht.name} output`)));
}

/** Why the device would refuse these steps, or "" if it wouldn't. */
function invalidReason(points) {
  if (points.some((p) => Number.isNaN(p.m))) return 'Every step needs a time';
  if (new Set(points.map((p) => p.m)).size !== points.length) return 'Two steps share the same time';
  if (points.some((p) => Number.isNaN(p.t) || p.t < TEMP_MIN || p.t > TEMP_MAX)) {
    return `Temperatures must be ${TEMP_MIN}–${TEMP_MAX} °C`;
  }
  if (points.some((p) => p.r < 0 || p.r > RAMP_MAX)) return `Ramps must be 0–${RAMP_MAX} min`;
  return '';
}

/** Validates the edited steps, then sends them to `zones`; returns the message to show. */
async function saveTo(zones) {
  const problem = invalidReason(app.edit);
  if (problem) return problem;
  const text = scheduleText(app.edit);
  const refused = [];
  for (const { id, name } of zones) {
    const { ok, data } = await postForm('/api/schedule', { zone: id, s: text });
    if (!ok) refused.push(`${name}: ${data.error || 'refused'}`);
  }
  if (refused.length) return refused.join('. ');
  app.dirty = scheduleText(app.edit) !== text;  // changed again while it was being saved
  setTimeout(hooks.reload, 800);
  return zones.length > 1 ? 'Copied to all zones' : 'Saved';
}

function addPoint() {
  if (app.edit.length >= MAX_POINTS) {
    $('#msg').textContent = `${MAX_POINTS} steps at most`;
    return;
  }
  const last = sortedPoints(app.edit).pop();
  app.edit.push({ m: last ? (last.m + 60) % MINUTES_PER_DAY : 720, t: last ? last.t : 28, s: 'smooth', r: 60 });
  changed();
  renderRows();
}

export function initScheduleEditor(callbacks) {
  hooks = callbacks;
  $('#add').onclick = addPoint;
  $('#revert').onclick = () => {
    app.edit = null;
    app.dirty = false;
    $('#msg').textContent = '';
    hooks.render();
  };
  $('#save').onclick = async () => {
    $('#msg').textContent = 'Saving…';
    $('#msg').textContent = await saveTo([app.state.zones[app.zone]]);
  };
  $('#copy').onclick = async () => {
    // eslint-disable-next-line no-alert
    if (!window.confirm('Copy this schedule to every zone?')) return;
    $('#msg').textContent = 'Copying…';
    $('#msg').textContent = await saveTo(app.state.zones);
  };
}
