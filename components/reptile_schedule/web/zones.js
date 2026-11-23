// Zone tabs, figures, the schedule editor and the day / 24-hour charts.

import { postForm } from './api.js';
import { bounds, drawChart } from './chart.js';
import { $, cssVar, fill, h, hm, legendItem, pad } from './dom.js';
import { clampTarget, scheduleAt, scheduleText, sortedPoints } from './schedule-math.js';
import { SERIES_COLOURS, app } from './state.js';

const MAX_POINTS = 12;
const fmtTemp = (v) => (v === null || v === undefined ? '–' : `${v.toFixed(1)} °C`);
const kpi = (value, label) => h('div', { class: 'kpi' }, h('b', {}, value), h('span', {}, label));

let hooks = { render: () => {}, reload: () => {} };

export function renderTabs() {
  fill(
    $('#tabs'),
    app.state.zones.map((z, i) =>
      h('button', {
        class: i === app.zone ? 'on' : '',
        onclick: () => {
          // eslint-disable-next-line no-alert
          if (app.dirty && !window.confirm('Discard unsaved changes?')) return;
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
    onchange: () => {
      const [hh, mm] = time.value.split(':');
      p.m = +hh * 60 + +mm;
      changed();
    },
  });
  const temp = h('input', {
    type: 'number', step: 0.5, min: 5, max: 65, value: p.t,
    oninput: () => { p.t = parseFloat(temp.value); changed(); },
  });
  const style = h('select', { onchange: () => { p.s = style.value; changed(); } },
    app.state.styles.map((s) => h('option', { selected: s === p.s }, s)));
  const ramp = h('input', {
    type: 'number', step: 5, min: 0, max: 720, value: p.r,
    oninput: () => { p.r = parseInt(ramp.value, 10) || 0; changed(); },
  });
  const remove = h('button', {
    class: 'btn x',
    title: 'Remove',
    onclick: () => {
      if (app.edit.length <= 1) return;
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

export function drawDay() {
  const z = app.state.zones[app.zone];
  const points = sortedPoints(app.edit.filter((p) => !Number.isNaN(p.t)));
  const plan = [];
  for (let m = 0; m <= 1440; m += 5) plan.push([m, clampTarget(z, scheduleAt(points, m % 1440))]);
  const today = [];
  const recorded = [];
  if (app.history) {
    const midnight = new Date();
    midnight.setHours(0, 0, 0, 0);
    const t0 = midnight / 1000;
    const col = app.zone * 2;
    for (const r of app.history.rows) {
      if (!r[0] || r[0] < t0) continue;
      const m = (r[0] - t0) / 60;
      today.push([m, r[1 + col]]);
      recorded.push([m, r[2 + col]]);
    }
  }
  const [lo, hi] = bounds(plan.map((p) => p[1]).concat(today.map((p) => p[1]), [z.min, z.max]), 1);
  drawChart($('#cday'), {
    xmin: 0,
    xmax: 1440,
    ymin: lo,
    ymax: hi,
    unit: '°',
    xticks: [0, 180, 360, 540, 720, 900, 1080, 1260, 1440].map((m) => [m, hm(m % 1440)]),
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
    drawChart($('#chist'), { xmin: 0, xmax: 1, ymin: 15, ymax: 35, xticks: [], series: [] });
    return;
  }
  const col = app.zone * 2;
  const x0 = rows[0][0];
  const x1 = Math.max(rows[rows.length - 1][0] || x0 + 1, x0 + 1);
  const ticks = [];
  for (let t = Math.ceil(x0 / 10800) * 10800; t <= x1; t += 10800) {
    ticks.push([t, `${pad(new Date(t * 1000).getHours())}:00`]);
  }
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
  const colour = (i) => SERIES_COLOURS[i % SERIES_COLOURS.length];
  drawChart($('#cout'), {
    xmin: x0, xmax: x1, ymin: 0, ymax: 100, ystep: 25, unit: '%', xticks: ticks,
    series: app.state.heaters.map((_, i) => ({ pts: rows.map((r) => [r[0], r[1 + firstOutput + i]]), c: colour(i), w: 1.6 })),
  });
  fill($('#outleg'), app.state.heaters.map((ht, i) => legendItem(colour(i), `${ht.name} output`)));
}

async function postSchedule(zone, text) {
  const { ok } = await postForm('/api/schedule', { zone: zone + 1, s: text });
  return ok;
}

export function initScheduleEditor(callbacks) {
  hooks = callbacks;
  $('#add').onclick = () => {
    if (app.edit.length >= MAX_POINTS) {
      $('#msg').textContent = `Maximum ${MAX_POINTS} points`;
      return;
    }
    const last = sortedPoints(app.edit).pop();
    app.edit.push({ m: last ? (last.m + 60) % 1440 : 720, t: last ? last.t : 28, s: 'smooth', r: 60 });
    changed();
    renderRows();
  };
  $('#revert').onclick = () => {
    app.edit = null;
    app.dirty = false;
    $('#msg').textContent = '';
    hooks.render();
  };
  $('#save').onclick = async () => {
    if (new Set(app.edit.map((p) => p.m)).size !== app.edit.length) {
      $('#msg').textContent = 'Two points share the same time';
      return;
    }
    $('#msg').textContent = 'Saving…';
    if (await postSchedule(app.zone, scheduleText(app.edit))) {
      app.dirty = false;
      $('#msg').textContent = 'Saved';
      app.edit = null;
      setTimeout(hooks.reload, 800);
    } else {
      $('#msg').textContent = 'Rejected: check times, temperatures (5–65 °C) and ramps (0–720 min)';
    }
  };
  $('#copy').onclick = async () => {
    // eslint-disable-next-line no-alert
    if (!window.confirm('Copy this schedule to every zone?')) return;
    const text = scheduleText(app.edit);
    let ok = true;
    for (let i = 0; i < app.state.zones.length; i++) ok = (await postSchedule(i, text)) && ok;
    $('#msg').textContent = ok ? 'Copied to all zones' : 'Some zones rejected the schedule';
    app.dirty = false;
    app.edit = null;
    setTimeout(hooks.reload, 800);
  };
}
