// SD card status, relay statistics, the controller's events and the log files.

import { getJson } from './api.js';
import { dayLabel, ymd } from './chart.js';
import { $, fill, h, icon, kpi, show, tip } from './dom.js';
import { app } from './state.js';

const gb = (mb) => (mb === null ? '–' : `${(mb / 1024).toFixed(1)} GB`);
const sdPresent = () => Boolean(app.state?.sd?.present);

export function renderLog() {
  const { sd } = app.state;
  if (!sd) return;
  const dropped = h('span', { class: 'lbl' }, 'Minutes not saved',
    tip('Minutes since the controller started that couldn\'t be written to the card. Heating isn\'t affected.'));
  fill(
    $('#sdk'),
    kpi(sd.present ? 'In use' : 'No card', 'SD card', sd.present ? '' : 'bad'),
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

const kB = (size) => h('td', { class: 'num', dataset: { label: 'Size' } }, `${(size / 1024).toFixed(0)} kB`);
const link = (href, name, text) => h('a', { class: 'btn small', href }, icon(name), text);
const urlOf = (file) => `/logs?f=${encodeURIComponent(file.name)}`;

/** A readings file's day in words: 20261221.rlg, 20261221-1.rlg (the layout changed that day) or undated.rlg. */
function dayName(name) {
  if (name.startsWith('undated')) return 'Before the clock was set';
  const m = /^(\d{8})(-\d+)?\.rlg$/.exec(name);
  if (!m) return '';
  const part = m[2] ? ` (earlier part ${m[2].slice(1)})` : '';
  return `${dayLabel(ymd(name))} ${name.slice(0, 4)}${part}`;
}

/** An event file's month in words: events-202612.txt, or events.txt. */
function monthName(name) {
  if (name === 'events.txt') return 'Before the clock was set';
  const m = /^events-(\d{4})(\d\d)\.txt$/.exec(name);
  return m ? new Date(Number(m[1]), Number(m[2]) - 1).toLocaleDateString('en-GB', { month: 'long', year: 'numeric' }) : '';
}

const dayRow = (file) => h('tr', {},
  h('td', { dataset: { label: 'Day' } }, dayName(file.name)),
  h('td', { dataset: { label: 'Spreadsheet' } }, link(`${urlOf(file)}&fmt=csv`, 'sheet', 'Download')),
  h('td', { dataset: { label: 'Original' } }, link(urlOf(file), 'download', 'Download')), kB(file.size));

const textRow = (label, name) => (file) => h('tr', {},
  h('td', { dataset: { label } }, name(file.name)),
  h('td', { dataset: { label: 'File' } }, link(urlOf(file), 'file', 'Download')), kB(file.size));

function showFiles(section, files, row) {
  show(section, files.length > 0);
  fill(section.querySelector('tbody'), files.map(row));
}

export function initLogs() {
  $('#efilter').addEventListener('input', renderEvents);
}

export async function loadFiles() {
  try {
    const reply = await getJson('/api/logs');
    // Newest first; those from before the clock was set have no date, so they go last.
    const undated = (f) => (/^(undated|events)\./.test(f.name) ? 1 : 0);
    const files = reply.files.sort((a, b) => undated(a) - undated(b) || b.name.localeCompare(a.name));
    const days = files.filter((f) => dayName(f.name));
    const months = files.filter((f) => monthName(f.name));
    showFiles($('#filedays'), days, dayRow);
    showFiles($('#filemonths'), months, textRow('Month', monthName));
    showFiles($('#fileothers'), files.filter((f) => !days.includes(f) && !months.includes(f)), textRow('Name', (name) => name));
    show($('#nofiles'), files.length === 0);
    $('#nofiles').textContent = sdPresent() ? 'Nothing on the card yet. The first readings are saved within a few minutes.'
      : 'No memory card. Put in a microSD card (FAT32, up to 32 GB) to keep readings for as long as you like.';
  } catch {
    // shown again on the next poll
  }
}
