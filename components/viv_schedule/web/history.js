// Long-term history from the SD card, and searching it.

import { getJson } from './api.js';
import { bounds, clearChart, dayLabel, dayTicks, drawChart, gaps, hourTicks, ymd } from './chart.js';
import { $, cssVar, fill, h, legendItem, pad, setOptions, show } from './dom.js';
import { app, probeClass, probeColumn, probeLabel, probesApart } from './state.js';

const HALF_DAY = 43200;
const DAILY_GAP = 129600;  // 1.5 days
const MERGE_GAP = 180;     // seconds between hits that still count as one span

let valueNames = null;  // the logged values, for the search box
let shownKey = '';

/** pairs: [colour name from style.css (warn, mute, cool, ink), label] */
const legend = (pairs) => fill($('#longleg'), pairs.map(([colour, label]) => legendItem(colour, label)));

/** A logged value as people know it: a probe's by its name, if it has one ("Probe 5 temperature"). */
function spoken(column) {
  const [, address, what] = /^Probe (\d+) (temperature|humidity)$/.exec(column) || [];
  const probe = app.state.zones.flatMap((z) => z.probes).find((p) => p.address === Number(address));
  return probe && probe.name ? `${probe.name} ${what} (probe ${address})` : column;
}

function setValueNames(names, count) {
  const all = [...new Set([...names.slice(0, count), ...(valueNames || [])])];
  if (all.length === valueNames?.length) return;
  const first = !valueNames;
  valueNames = all;
  const select = $('#qn');
  setOptions(select, valueNames.map((n) => [n, spoken(n)]));
  const i = valueNames.indexOf(`${app.state.zones[app.zone].name} temperature`);
  if (first && i >= 0) select.selectedIndex = i;
}

/** Columns `wanted` from /api/logdata days, as [time, value] lists. */
function columns(reply, wanted) {
  const out = wanted.map(() => []);
  let names = [];
  for (const day of reply.days) {
    if (day.names) {
      ({ names } = day);
      setValueNames(day.names, day.nv);
    }
    const index = wanted.map((w) => names.indexOf(w));
    for (const r of day.rows) index.forEach((k, i) => out[i].push([r[0], k < 0 ? null : r[1 + k]]));
  }
  return out;
}

function showEmpty(message) {
  $('#longmsg').textContent = message;
  fill($('#longleg'));
  clearChart($('#clong'));
}

async function detailedRange(days, temperature, target, probes) {
  const reply = await getJson(`/api/logdata?days=${days}&step=${days <= 7 ? 5 : 15}`);
  const [temp, targ, ...own] = columns(reply, [temperature, target, ...probes.map(probeColumn)]);
  if (!temp.some(([, v]) => v !== null)) return null;
  const limit = reply.step * 60 * 3;
  return {
    series: [
      { pts: gaps(targ, limit), c: cssVar('--mute'), w: 1.5, dash: [4, 3] },
      { pts: gaps(temp, limit), c: cssVar('--heat'), w: 2 },
      ...own.map((pts, i) => ({ pts: gaps(pts, limit), c: cssVar(`--${probeClass(i)}`), w: 1.2 })),
    ],
    legend: [['acc', 'Temperature'], ['mute', 'Target'], ...probes.map((p, i) => [probeClass(i), probeLabel(p)])],
    x0: temp[0][0],
    x1: temp[temp.length - 1][0],
    message: `${temp.length} points, every ${reply.step} min`,
  };
}

async function dailyRange(days, temperature, target, probes) {
  const reply = await getJson(`/api/logsummary?days=${days}`);
  let names = [];
  const highs = [];
  const lows = [];
  const targets = [];
  const own = probes.map(() => []);
  for (const day of reply.days) {
    if (day.names) {
      ({ names } = day);
      setValueNames(day.names, day.nv);
    }
    const a = names.indexOf(temperature);
    const b = names.indexOf(target);
    const noon = ymd(day.date) / 1000 + HALF_DAY;
    if (a >= 0) {
      highs.push([noon, day.max[a]]);
      lows.push([noon, day.min[a]]);
    }
    if (b >= 0) targets.push([noon, day.max[b]]);
    probes.forEach((p, i) => own[i].push([noon, day.max[names.indexOf(probeColumn(p))] ?? null]));
  }
  if (!highs.length) return null;
  return {
    series: [
      { pts: gaps(targets, DAILY_GAP), c: cssVar('--mute'), w: 1.5, dash: [4, 3] },
      { pts: gaps(highs, DAILY_GAP), c: cssVar('--heat'), w: 1.8 },
      { pts: gaps(lows, DAILY_GAP), c: cssVar('--cool'), w: 1.8 },
      ...own.map((pts, i) => ({ pts: gaps(pts, DAILY_GAP), c: cssVar(`--${probeClass(i)}`), w: 1.2 })),
    ],
    legend: [['acc', 'Daily max'], ['cool', 'Daily min'], ['mute', 'Highest target'],
      ...probes.map((p, i) => [probeClass(i), `${probeLabel(p)} max`])],
    x0: highs[0][0] - HALF_DAY,
    x1: highs[highs.length - 1][0] + HALF_DAY,
    message: `${highs.length} days`,
  };
}

export async function loadLongTerm(force = false) {
  if (!app.state) return;
  const days = +$('#lr').value;
  const probes = probesApart(app.state.zones[app.zone]);
  const key = [days, app.zone, ...probes.map(probeColumn)].join('/');
  if (!force && (app.dayView || key === shownKey)) return;
  shownKey = key;
  app.dayView = false;
  show($('#lback'), false);
  if (!app.state.sd || !app.state.sd.present) {
    showEmpty('Insert a microSD card to keep long-term history');
    return;
  }
  const z = app.state.zones[app.zone];
  const temperature = `${z.name} temperature`;
  const target = `${z.name} target`;
  $('#longmsg').textContent = 'Loading…';
  try {
    const view = days <= 30 ? await detailedRange(days, temperature, target, probes) : await dailyRange(days, temperature, target, probes);
    if (key !== shownKey) return;  // another zone or period since
    if (!view) {
      showEmpty('Nothing logged under this name in this period yet. If you\'ve renamed the zone, its earlier history is under the old name: search for it below.');
      return;
    }
    const all = view.series.flatMap((s) => s.pts.map((p) => p[1])).concat([z.min, z.max]);
    const [lo, hi] = bounds(all, 1);
    drawChart($('#clong'), {
      xmin: view.x0,
      xmax: Math.max(view.x1, view.x0 + 1),
      ymin: lo,
      ymax: hi,
      unit: '°',
      xticks: dayTicks(view.x0, view.x1),
      hlines: [{ y: z.min, c: cssVar('--cool') }, { y: z.max, c: cssVar('--cool') }],
      series: view.series,
    });
    legend(view.legend);
    $('#longmsg').textContent = view.message;
  } catch {
    showEmpty('Could not read the SD card');
  }
}

/** Forget what's shown, so the next loadLongTerm() redraws it. */
export function invalidateLongTerm() {
  shownKey = '';
}

const clock = (t) => {
  const d = new Date(t * 1000);
  return `${pad(d.getHours())}:${pad(d.getMinutes())}`;
};

async function showDay(day, name, above, threshold) {
  const reply = await getJson(`/api/logdata?from=${day}&days=1&step=1`);
  const [points] = columns(reply, [name]);
  if (!points.length) return;
  const crosses = (v) => v !== null && (above ? v > threshold : v < threshold);
  const spans = [];
  let current = null;
  for (const [t, v] of points) {
    if (!crosses(v)) continue;
    if (current && t - current.end <= MERGE_GAP) {
      current.end = t;
      current.extreme = above ? Math.max(current.extreme, v) : Math.min(current.extreme, v);
    } else {
      current = { start: t, end: t, extreme: v };
      spans.push(current);
    }
  }
  const x0 = points[0][0];
  const x1 = points[points.length - 1][0];
  const [lo, hi] = bounds(points.map((p) => p[1]).concat([threshold]), 1);
  drawChart($('#clong'), {
    xmin: x0,
    xmax: Math.max(x1, x0 + 1),
    ymin: lo,
    ymax: hi,
    xticks: hourTicks(x0, x1),
    hlines: [{ y: threshold, c: cssVar('--ink') }],
    series: [{ pts: gaps(points, MERGE_GAP), c: cssVar('--heat'), w: 1.6 }],
  });
  legend([['acc', `${spoken(name)}, ${dayLabel(ymd(day))}`], ['ink', 'Threshold']]);
  $('#longmsg').textContent = `Minute-by-minute view of ${dayLabel(ymd(day))} ·`;
  show($('#lback'), true);
  app.dayView = true;
  const word = above ? 'peak' : 'low';
  $('#qspan').textContent = spans
    .map((s) => `${clock(s.start)}–${clock(s.end)} (${word} ${s.extreme.toFixed(1)})`)
    .join(', ');
}

/** Days of the summary whose max (above) or min (below) passes the threshold: [[date, extreme]]. */
function matchingDays(reply, name, above, threshold) {
  let names = [];
  const hits = [];
  for (const day of reply.days) {
    if (day.names) ({ names } = day);
    const i = names.indexOf(name);
    if (i < 0) continue;
    const extreme = above ? day.max[i] : day.min[i];
    if (extreme !== null && (above ? extreme > threshold : extreme < threshold)) hits.push([day.date, extreme]);
  }
  return hits;
}

function dayLink([date, extreme], i, name, above, threshold) {
  return [
    i ? ', ' : '',
    h('a', {
      href: '#',
      onclick: (ev) => {
        ev.preventDefault();
        showDay(date, name, above, threshold);
      },
    }, `${dayLabel(ymd(date))} ${date.slice(0, 4)}`),
    ' ',
    h('span', { class: 'st' }, `(${above ? 'max' : 'min'} ${extreme.toFixed(1)})`),
  ];
}

async function search() {
  const name = $('#qn').value;
  const above = $('#qop').value === '>';
  const threshold = Number.parseFloat($('#qv').value);
  const results = $('#qres');
  fill($('#qspan'));
  if (!name || Number.isNaN(threshold)) {
    results.textContent = 'Choose a value and a threshold';
    return;
  }
  results.textContent = 'Searching…';
  try {
    const hits = matchingDays(await getJson('/api/logsummary?days=366'), name, above, threshold);
    if (!hits.length) {
      results.textContent = 'No days match';
      return;
    }
    const links = hits.reverse().map((hit, i) => dayLink(hit, i, name, above, threshold));
    fill(results, `${hits.length} day${hits.length > 1 ? 's' : ''} (newest first): `, links);
  } catch {
    results.textContent = 'Could not read the SD card';
  }
}

export function initHistory() {
  $('#lr').onchange = () => loadLongTerm(true);
  $('#qgo').onclick = search;
  $('#lback').onclick = (ev) => {
    ev.preventDefault();
    loadLongTerm(true);
  };
}
