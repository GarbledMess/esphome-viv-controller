// Zone tabs, figures, the schedule editor and the day / 24-hour charts.

import { postForm } from './api.js';
import { bounds, clearChart, drawChart, hourTicks } from './chart.js';
import { $, cssVar, fill, h, hm, kpi, legendItem } from './dom.js';
import { clampTarget, scheduleAt, scheduleText, sortedPoints } from './schedule-math.js';
import { app, seriesClass, seriesVar } from './state.js';

const MAX_POINTS = 12;
const MINUTES_PER_DAY = 1440;
const DAY_TICKS = [0, 180, 360, 540, 720, 900, 1080, 1260, 1440];
// The device's limits for a schedule step (schedule.h)
const TEMP_MIN = 5;
const TEMP_MAX = 65;
const RAMP_MAX = 720;

const fmtTemp = (v) => (v === null || v === undefined ? '–' : `${v.toFixed(1)} °C`);

let hooks = { render: () => {}, reload: () => {} };

/** Leaves the zone shown, if there's nothing unsaved (or the user lets it go). */
function confirmDiscard() {
  // eslint-disable-next-line no-alert
  return !app.dirty || window.confirm('Discard unsaved changes?');
}

export function renderTabs() {
  fill(
    $('#tabs'),
    app.state.zones.map((z, i) =>
      h('button', {
        class: i === app.zone ? 'on' : '',
        onclick: () => {
          if (!confirmDiscard()) return;
          app.zone = i;
          app.edit = null;
          app.dirty = false;
          app.dayView = false;
          hooks.render();
        },
      }, z.name)),
  );
}

export function renderKpis() {
  const z = app.state.zones[app.zone];
  fill(
    $('#kpis'),
    kpi(fmtTemp(z.temp), 'Temperature'),
    kpi(fmtTemp(z.target), 'Current target'),
    kpi(fmtTemp(z.min), 'Min'),
    kpi(fmtTemp(z.max), 'Max'),
    app.state.heaters.map((ht) => kpi(ht.output === null ? '–' : `${ht.output.toFixed(0)} %`, ht.name)),
  );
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
  }, '✕');
  return h('tr', {}, [time, temp, style, ramp, remove].map((c) => h('td', {}, c)));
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
      { pts: today, c: cssVar('--warn'), w: 2 },
      { pts: plan, c: cssVar('--acc'), w: 2.5 },
    ],
    vline: app.state.valid ? app.state.now : null,
  });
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
  const [lo, hi] = bounds(temp.map((p) => p[1]).concat(target.map((p) => p[1])), 1);
  drawChart($('#chist'), {
    xmin: x0, xmax: x1, ymin: lo, ymax: hi, unit: '°', xticks: ticks,
    series: [
      { pts: target, c: cssVar('--mute'), w: 1.5, dash: [4, 3] },
      { pts: temp, c: cssVar('--warn'), w: 2 },
    ],
  });
  const firstOutput = app.state.zones.length * 2;
  drawChart($('#cout'), {
    xmin: x0, xmax: x1, ymin: 0, ymax: 100, ystep: 25, unit: '%', xticks: ticks,
    series: app.state.heaters.map((_, i) => ({
      pts: rows.map((r) => [r[0], r[1 + firstOutput + i]]), c: cssVar(seriesVar(i)), w: 1.6,
    })),
  });
  fill($('#outleg'), app.state.heaters.map((ht, i) => legendItem(seriesClass(i), `${ht.name} output`)));
}

/** Why the device would refuse these steps, or "" if it wouldn't. */
function invalidReason(points) {
  if (new Set(points.map((p) => p.m)).size !== points.length) return 'Two steps share the same time';
  if (points.some((p) => Number.isNaN(p.t) || p.t < TEMP_MIN || p.t > TEMP_MAX)) {
    return `Temperatures must be ${TEMP_MIN}–${TEMP_MAX} °C`;
  }
  if (points.some((p) => p.r < 0 || p.r > RAMP_MAX)) return `Ramps must be 0–${RAMP_MAX} min`;
  return '';
}

async function postSchedule(zone, text) {
  const { ok } = await postForm('/api/schedule', { zone: zone + 1, s: text });
  return ok;
}

/** Validates the edited steps, then sends them to `zones`; returns the message to show. */
async function saveTo(zones) {
  const problem = invalidReason(app.edit);
  if (problem) return problem;
  const text = scheduleText(app.edit);
  let ok = true;
  for (const zone of zones) ok = (await postSchedule(zone, text)) && ok;
  if (!ok) return zones.length > 1 ? 'Some zones refused the schedule' : 'The controller refused the schedule';
  app.dirty = false;
  app.edit = null;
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
    $('#msg').textContent = await saveTo([app.zone]);
  };
  $('#copy').onclick = async () => {
    // eslint-disable-next-line no-alert
    if (!window.confirm('Copy this schedule to every zone?')) return;
    $('#msg').textContent = 'Copying…';
    $('#msg').textContent = await saveTo(app.state.zones.map((_, i) => i));
  };
}
