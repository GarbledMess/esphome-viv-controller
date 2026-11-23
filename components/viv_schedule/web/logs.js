// SD card status, relay statistics, events and the log files.

import { getJson } from './api.js';
import { $, fill, h } from './dom.js';
import { app } from './state.js';

const gb = (mb) => (mb === null ? '–' : `${(mb / 1024).toFixed(1)} GB`);
const kpi = (value, label, cls) => h('div', { class: 'kpi' }, h('b', { class: cls }, value), h('span', {}, label));

export function renderLog() {
  const { sd } = app.state;
  if (!sd) return;
  fill(
    $('#sdk'),
    kpi(sd.present ? 'Inserted' : 'No card', 'SD card', sd.present ? '' : 'bad'),
    sd.present && kpi(gb(sd.free_mb), `Free of ${gb(sd.total_mb)}`),
    kpi(String(sd.dropped), 'Records dropped'),
  );
  fill(
    $('#relays'),
    (app.state.relays || []).map((r) =>
      h('tr', {},
        h('td', {}, r.name),
        h('td', {}, r.on ? 'On' : 'Off'),
        h('td', {}, String(r.count)),
        h('td', {}, r.hours === null ? '–' : r.hours.toFixed(1)))),
  );
  $('#events').textContent = (app.state.events || []).join('\n') || '–';
}

function fileEntry(file) {
  const url = `/logs?f=${encodeURIComponent(file.name)}`;
  const size = h('span', { class: 'st' }, `${(file.size / 1024).toFixed(0)} kB`);
  if (file.name.endsWith('.rlg')) {
    return [file.name, ' – ', h('a', { href: `${url}&fmt=csv` }, 'CSV'), ' · ', h('a', { href: url }, 'raw'), ' ', size];
  }
  return [h('a', { href: url }, file.name), ' ', size];
}

export async function loadFiles() {
  try {
    const reply = await getJson('/api/logs');
    const files = reply.files.sort((a, b) => b.name.localeCompare(a.name));
    const box = $('#files');
    if (!files.length) {
      box.textContent = app.state && app.state.sd && app.state.sd.present
        ? 'No files yet'
        : 'Insert a microSD card to keep long-term logs';
      return;
    }
    fill(box, files.map((f, i) => [i ? h('br') : null, fileEntry(f)]));
  } catch {
    // shown again on the next poll
  }
}
