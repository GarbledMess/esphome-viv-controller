// SD card status, relay statistics, events and the log files.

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
        h('td', {}, r.name),
        h('td', { class: r.on ? 'on' : 'st' }, r.on ? 'On' : 'Off'),
        h('td', { class: 'num' }, String(r.count)),
        h('td', { class: 'num' }, r.hours === null ? '–' : r.hours.toFixed(1)))),
  );
  // "2026-11-18 08:00:00,Controller started" -> "2026-11-18 08:00  Controller started"
  const events = (app.state.events || []).map((e) => e.replace(/^(\S+ \d\d:\d\d):\d\d,/, '$1  '));
  $('#events').textContent = events.join('\n') || 'Nothing yet';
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
