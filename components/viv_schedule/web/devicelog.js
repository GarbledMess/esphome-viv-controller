// The device log (Logs > Device log): ESPHome's log lines, live from /events, newest first, with a
// level and a text filter. The last 500 lines are kept.

import { $, fill, h, icon, pad } from './dom.js';
import { onLog } from './live.js';

const KEEP = 500;
const RANK = { E: 0, W: 1, I: 2, C: 3, D: 3, V: 4 };
const CLASS = { E: 'err', W: 'warn' };
const ANSI = new RegExp(`${String.fromCharCode(27)}\\[[0-9;]*m`, 'g');
const lines = [];
let paused = false;

/** "\e[0;33m[W][modbus:098]: Stop waiting\e[0m" -> { level: "W", tag: "modbus", text: "Stop waiting" } */
export function parseLogLine(raw) {
  const plain = raw.replace(ANSI, '').trim();
  const m = /\[([EWICDV])\]\[([^\]]*)\]/.exec(plain);  // anywhere: a time may come first
  if (!m) return { level: 'I', tag: '', text: plain };
  const text = plain.slice(m.index + m[0].length).replace(/^:/, '').trim();
  return { level: m[1], tag: m[2].split(':')[0], text };
}

function now() {
  const d = new Date();
  return `${pad(d.getHours())}:${pad(d.getMinutes())}:${pad(d.getSeconds())}`;
}

function wanted(line, level, filter) {
  if (RANK[line.level] > RANK[level]) return false;
  return !filter || `${line.tag} ${line.text}`.toLowerCase().includes(filter);
}

export function renderDeviceLog() {
  if ($('#lp-device').hidden || paused) return;
  const level = $('#dlevel').value;
  const filter = $('#dfilter').value.trim().toLowerCase();
  const shown = lines.filter((l) => wanted(l, level, filter));
  const none = lines.length ? 'Nothing matches' : 'Waiting for the controller…';
  fill($('#devlog'), shown.length ? shown.map((l) => h('li', { class: CLASS[l.level] || '' },
    h('time', {}, l.time), h('span', { class: 'tag' }, l.tag), h('span', {}, l.text)))
    : h('li', { class: 'st' }, none));
  $('#dcount').textContent = `${shown.length} of ${lines.length} lines`;
}

export function initDeviceLog() {
  onLog((raw) => {
    lines.unshift({ ...parseLogLine(raw), time: now() });
    lines.length = Math.min(lines.length, KEEP);
    renderDeviceLog();
  });
  $('#dlevel').addEventListener('change', renderDeviceLog);
  $('#dfilter').addEventListener('input', renderDeviceLog);
  $('#dclear').onclick = () => {
    lines.length = 0;
    renderDeviceLog();
  };
  $('#dpause').onclick = () => {
    paused = !paused;
    $('#dpause').setAttribute('aria-pressed', paused ? 'true' : 'false');
    fill($('#dpause'), icon(paused ? 'play' : 'pause'), h('span', {}, paused ? 'Resume' : 'Pause'));
    renderDeviceLog();
  };
}
