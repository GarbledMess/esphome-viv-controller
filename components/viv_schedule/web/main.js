// Entry point: the views (Zones, Jobs, Tests, Logs), the status in the header, and keeping the
// page up to date.

import { getJson } from './api.js';
import { $, $$, fill, h, hm, show } from './dom.js';
import { getEntity, press } from './entities.js';
import { initHistory, invalidateLongTerm, loadLongTerm } from './history.js';
import { initJobs } from './jobs.js';
import { loadFiles, renderLog } from './logs.js';
import { initSelfTest, renderSelfTest } from './selftest.js';
import { app } from './state.js';
import { initTests, showTests } from './tests.js';
import { initTheme } from './theme.js';
import { drawDay, drawLast24h, initScheduleEditor, renderKpis, renderRows, renderTabs } from './zones.js';

const STATE_EVERY = 10000;
const HISTORY_EVERY = 60000;
const FILES_EVERY = 120000;
const LONG_TERM_EVERY = 300000;
const VIEWS = ['zones', 'jobs', 'tests', 'logs'];

let view = 'zones';

function renderClock() {
  if (app.state.valid) {
    $('#clock').textContent = `Device time ${hm(Math.floor(app.state.now))}`;
  } else {
    fill($('#clock'), h('span', { class: 'bad' }, 'Clock not set: each zone holds its coolest target'));
  }
}

function drawCharts() {
  if (!app.state || view !== 'zones') return;
  drawDay();
  drawLast24h();
}

function render() {
  renderLog();
  renderSelfTest();
  renderTabs();
  renderKpis();
  if (!app.edit) {
    app.edit = app.state.zones[app.zone].points.map((p) => ({ ...p }));
    renderRows();
  }
  if (view === 'zones') setTimeout(loadLongTerm, 0);
  drawCharts();
  renderClock();
}

async function loadState() {
  try {
    app.state = await getJson('/api/state');
    render();
  } catch {
    $('#clock').textContent = 'Not connected';
    setStatus('offline', 'Offline');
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
  if (app.dayView || view !== 'zones') return;
  invalidateLongTerm();
  loadLongTerm();
}

// ---------------------------------------------------------------------------
// Status: SCRAM and alarms, in the header and, when SCRAM has tripped, a banner
// ---------------------------------------------------------------------------
function setStatus(kind, text) {
  const pill = $('#status');
  pill.className = `status ${kind}`;
  pill.textContent = text;
}

async function loadStatus() {
  const [tripped, reason, alarms] = await Promise.all([
    getEntity('binary_sensor', 'SCRAM tripped'),
    getEntity('text_sensor', 'SCRAM reason'),
    getEntity('text_sensor', 'Alarms'),
  ]);
  const list = alarms && typeof alarms.value === 'string' ? alarms.value.split(';').map((a) => a.trim()).filter(Boolean) : [];
  const scram = tripped?.value === true;
  show($('#banner'), scram);
  if (scram) {
    setStatus('scram', 'SCRAM tripped');
    $('#bannertext').textContent = reason?.value || 'See the event log for why.';
  } else if (list.length) {
    setStatus('alarm', list.length === 1 ? '1 alarm' : `${list.length} alarms`);
  } else if (tripped || alarms) {
    setStatus('', 'All OK');
  }
  $('#status').title = list.join('\n');
}

// ---------------------------------------------------------------------------
// Views
// ---------------------------------------------------------------------------
function showView(name) {
  view = VIEWS.includes(name) ? name : 'zones';
  for (const section of $$('main > section[data-view]')) show(section, section.dataset.view === view);
  for (const link of $$('.views a')) {
    if (link.dataset.view === view) link.setAttribute('aria-current', 'page');
    else link.removeAttribute('aria-current');
  }
  showTests(view === 'tests');
  if (view === 'zones' && app.state) {
    drawCharts();
    loadLongTerm();
  }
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
initTests();
$('#bannerreset').addEventListener('click', async () => {
  await press('SCRAM reset');
  setTimeout(loadStatus, 1500);
});
window.addEventListener('resize', redraw);
window.addEventListener('hashchange', () => showView(location.hash.slice(1)));
showView(location.hash.slice(1));

loadState();
loadHistory();
loadFiles();
loadStatus();
setInterval(loadState, STATE_EVERY);
setInterval(loadStatus, STATE_EVERY);
setInterval(loadHistory, HISTORY_EVERY);
setInterval(loadFiles, FILES_EVERY);
setInterval(refreshLongTerm, LONG_TERM_EVERY);
