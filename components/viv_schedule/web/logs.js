// SD card status, relay statistics, the controller's events and the log files.

import { getJson } from './api.js';
import { dayLabel, ymd } from './chart.js';
import { $, fill, h, kpi } from './dom.js';
import { app } from './state.js';

const gb = (mb) => (mb === null ? '–' : `${(mb / 1024).toFixed(1)} GB`);
const sdPresent = () => Boolean(app.state?.sd?.present);

export function renderLog() {
  const { sd } = app.state;
  if (!sd) return;
  const dropped = h('span', {
    class: 'tip',
    tabindex: 0,
    dataset: { tip: 'Minute records that couldn\'t be written (no card, or the card was too slow). Control carries on regardless.' },
  }, 'Records dropped');
  fill(
    $('#sdk'),
    kpi(sd.present ? 'Inserted' : 'No card', 'SD card', sd.present ? '' : 'bad'),
    sd.present && kpi(gb(sd.free_mb), `Free of ${gb(sd.total_mb)}`),
    h('div', { class: 'kpi' }, h('b', {}, String(sd.dropped)), dropped),
  );
  fill(
    $('#relays'),
    (app.state.relays || []).map((r) =>
      h('tr', {},
        h('td', {}, r.label || r.name),
        h('td', { class: r.on ? 'on' : 'st' }, r.on ? 'On' : 'Off'),
        h('td', { class: 'num' }, String(r.count)),
        h('td', { class: 'num' }, r.hours === null ? '–' : r.hours.toFixed(1)))),
  );
  renderEvents();
}

/** "2026-11-18 08:00:00,Controller started" -> [time, text]. */
function splitEvent(e) {
  const comma = e.indexOf(',');
  return comma < 0 ? ['', e] : [e.slice(0, comma).replace(/:\d\d$/, ''), e.slice(comma + 1)];
}

/** The controller's recent events (newest first), filtered by the text in the box. */
export function renderEvents() {
  const filter = $('#efilter').value.trim().toLowerCase();
  const all = app.state?.events || [];
  const shown = all.filter((e) => !filter || e.toLowerCase().includes(filter));
  fill($('#events'), shown.map((e) => {
    const [time, text] = splitEvent(e);
    return h('li', {}, h('time', {}, time), h('span', {}, text));
  }));
  const total = all.length === 1 ? '1 event' : `${all.length} events`;
  $('#ecount').textContent = filter ? `${shown.length} of ${all.length}` : total;
  if (!all.length) fill($('#events'), h('li', { class: 'st' }, 'Nothing yet'));
}

function fileEntry(file) {
  const url = `/logs?f=${encodeURIComponent(file.name)}`;
  const size = h('span', { class: 'st' }, `${(file.size / 1024).toFixed(0)} kB`);
  if (file.name.endsWith('.rlg')) {
    const day = /^\d{8}\.rlg$/.test(file.name) ? `${dayLabel(ymd(file.name))} ${file.name.slice(0, 4)}` : file.name;
    return h('div', { class: 'file' }, h('span', { title: file.name }, day), h('a', { href: `${url}&fmt=csv` }, 'Download CSV'),
      h('a', { href: url }, 'Raw file'), size);
  }
  return h('div', { class: 'file' }, h('a', { href: url }, file.name), size);
}

export function initLogs() {
  $('#efilter').addEventListener('input', renderEvents);
}

export async function loadFiles() {
  try {
    const reply = await getJson('/api/logs');
    const files = reply.files.sort((a, b) => b.name.localeCompare(a.name));
    const box = $('#files');
    if (!files.length) {
      box.textContent = sdPresent() ? 'No files yet' : 'Insert a microSD card to keep long-term logs';
      return;
    }
    fill(box, files.map(fileEntry));
  } catch {
    // shown again on the next poll
  }
}
