// Entry point: loads the device's state and keeps the page up to date.

import { getJson } from './api.js';
import { $, fill, h, hm } from './dom.js';
import { initHistory, invalidateLongTerm, loadLongTerm } from './history.js';
import { initJobs } from './jobs.js';
import { loadFiles, renderLog } from './logs.js';
import { initSelfTest, renderSelfTest } from './selftest.js';
import { app } from './state.js';
import { initTheme } from './theme.js';
import { drawDay, drawLast24h, initScheduleEditor, renderKpis, renderRows, renderTabs } from './zones.js';

const STATE_EVERY = 10000;
const HISTORY_EVERY = 60000;
const FILES_EVERY = 120000;
const LONG_TERM_EVERY = 300000;

function renderClock() {
  if (app.state.valid) {
    $('#clock').textContent = `Device time ${hm(Math.floor(app.state.now))}`;
  } else {
    fill($('#clock'), h('span', { class: 'bad' }, 'Clock not set: using each zone\'s coolest target'));
  }
}

function drawCharts() {
  if (!app.state) return;
  drawDay();
  drawLast24h();
}

function render() {
  setTimeout(loadLongTerm, 0);
  renderLog();
  renderSelfTest();
  renderTabs();
  renderKpis();
  if (!app.edit) {
    app.edit = app.state.zones[app.zone].points.map((p) => ({ ...p }));
    renderRows();
  }
  drawCharts();
  renderClock();
}

async function loadState() {
  try {
    app.state = await getJson('/api/state');
    render();
  } catch {
    fill($('#clock'), h('span', { class: 'bad' }, 'Offline'));
  }
}

async function loadHistory() {
  try {
    app.history = await getJson('/api/history?step=5');
    drawCharts();
  } catch {
    // shown again on the next poll
  }
}

function refreshLongTerm() {
  if (app.dayView) return;
  invalidateLongTerm();
  loadLongTerm();
}

/** Everything drawn on a canvas, again (new size or colours). */
function redraw() {
  drawCharts();
  if (app.state) refreshLongTerm();
}

initTheme(redraw);
initScheduleEditor({ render, reload: loadState });
initHistory();
initJobs();
initSelfTest();
window.addEventListener('resize', redraw);

loadState();
loadHistory();
loadFiles();
setInterval(loadState, STATE_EVERY);
setInterval(loadHistory, HISTORY_EVERY);
setInterval(loadFiles, FILES_EVERY);
setInterval(refreshLongTerm, LONG_TERM_EVERY);
