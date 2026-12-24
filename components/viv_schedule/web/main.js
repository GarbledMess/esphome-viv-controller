// Entry point: the views (tabs, each with its own #address), the status in the header, and keeping
// the page up to date.

import { getJson } from './api.js';
import { $, fill, h, hm, show } from './dom.js';
import { initDeviceLog, renderDeviceLog } from './devicelog.js';
import { getEntity, press } from './entities.js';
import { initHistory, invalidateLongTerm, loadLongTerm } from './history.js';
import { initJobs } from './jobs.js';
import { startLive, onEntities } from './live.js';
import { initLogs, loadFiles, renderLog } from './logs.js';
import { renderDimmers, renderRelays } from './outputs.js';
import { renderOverview } from './overview.js';
import { initProbes, showProbes } from './probes.js';
import { initSelfTest, renderSelfTest } from './selftest.js';
import { renderSettings } from './settings.js';
import { app } from './state.js';
import { route, selectTab, wireTablist } from './tabs.js';
import { initTestList, openTest } from './testlist.js';
import { initTests, showTests } from './tests.js';
import { initWatcher, renderWatcher } from './watcher.js';
import { initTheme } from './theme.js';
import { initTips } from './tips.js';
import { initWarning, renderWarning } from './warning.js';
import { initZoneEditor } from './zoneedit.js';
import { renderZones, showZones, zoneTab } from './zoneview.js';
import { drawDay, drawLast24h, initScheduleEditor, renderRows } from './zones.js';

const STATE_EVERY = 10000;
const HISTORY_EVERY = 60000;
const FILES_EVERY = 120000;
const LONG_TERM_EVERY = 300000;
const VIEWS = ['overview', 'zones', 'probes', 'dimmers', 'relays', 'jobs', 'tests', 'settings', 'logs'];
/** Addresses from before the dimmers and relays were called that: bookmarks still work. */
const OLD_VIEWS = { heaters: 'dimmers', aux: 'relays' };
const LOG_TABS = ['events', 'device', 'sd', 'relays'];

let parts = [];  // the address: [view, …]
const view = () => parts[0];

function renderClock() {
  if (app.state.valid) {
    $('#clock').textContent = `Device time ${hm(Math.floor(app.state.now))}`;
  } else {
    fill($('#clock'), h('span', { class: 'bad' }, 'Clock not set: each zone holds its coolest target'));
  }
}

function drawCharts() {
  const tab = zoneTab();
  if (!app.state || !app.edit) return;
  if (tab === 'schedule') drawDay();
  if (tab === 'history') drawLast24h();
}

/** The quiet notice that Home Assistant's entities are behind the lists or the names (they're
 *  made, or named, when the firmware is built). */
function renderHaNotice() {
  const behind = app.state.ha?.behind === true;
  show($('#zhanote'), behind);
  show($('#jhanote'), behind);
  show($('#dhanote'), behind);
  show($('#rhanote'), behind);
}

/** The views that list things, brought up to date (state, entities or jobs changed). */
function renderLists() {
  if (!app.state) return;
  renderHaNotice();
  renderOverview();
  renderZones();
  renderDimmers(view() === 'dimmers' ? parts[1] : '');
  renderRelays(view() === 'relays' ? parts[1] : '');
  renderSettings(view() === 'settings' ? parts[1] : '');
  renderWatcher(view() === 'tests' && parts[1] === 'test-watcher' ? parts[2] || '' : '');
}

/** The schedule editor holds the shown zone's schedule: read again if that's another zone now (it was
 *  removed, or moved in the list) or, with nothing unsaved, if the schedule was changed elsewhere. */
function loadEdit() {
  const { zones } = app.state;
  const at = zones.findIndex((z) => z.id === app.editZone);
  if (at >= 0) app.zone = at;
  else if (app.zone >= zones.length) app.zone = 0;
  const z = zones[app.zone];
  if (!z || (app.edit && at >= 0 && (app.dirty || app.editFrom === z.schedule))) return;
  app.edit = z.points.map((p) => ({ ...p }));
  app.editZone = z.id;
  app.editFrom = z.schedule;
  app.dirty = false;
  renderRows();
}

function render() {
  renderWarning();
  renderLog();
  renderSelfTest();
  loadEdit();
  renderLists();
  if (zoneTab() === 'history') setTimeout(loadLongTerm, 0);
  drawCharts();
  renderClock();
}

async function loadState() {
  const first = !app.state;
  try {
    app.state = await getJson('/api/state');
  } catch {
    $('#clock').textContent = 'Not connected';
    setStatus('offline', 'Offline');
    return;
  }
  render();  // a fault here is the page's, not the connection's: it shows in the browser console
  if (first) showRoute();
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
  if (app.dayView || zoneTab() !== 'history') return;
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

/** The alarms in the "Alarms" entity's text, which is "None" when there aren't any. */
function alarmList(text) {
  if (!text || text === 'None') return [];
  return text.split(';').map((a) => a.trim()).filter(Boolean);
}

async function loadStatus() {
  const [tripped, reason, alarms] = await Promise.all([
    getEntity('binary_sensor', 'SCRAM tripped'),
    getEntity('text_sensor', 'SCRAM reason'),
    getEntity('text_sensor', 'Alarms'),
  ]);
  if (!tripped || !alarms) return;  // not known: what's shown stays, and loadState() says it's offline
  const list = alarmList(alarms.value);
  const scram = tripped.value === true;
  $('#banner').hidden = !scram;
  if (scram) {
    setStatus('scram', 'SCRAM tripped');
    $('#bannertext').textContent = reason?.value || 'See the event log for why.';
  } else if (list.length) {
    setStatus('alarm', list.length === 1 ? '1 alarm' : `${list.length} alarms`);
  } else {
    setStatus('', 'All OK');
  }
  showAlarms(list);
}

/** The status in the header opens the list of alarms (when there are any). */
function showAlarms(list) {
  const pill = $('#status');
  pill.disabled = list.length === 0;
  fill($('#alarmlist'), ...list.map((a) => h('li', {}, a)));
  if (list.length === 0) setAlarmsOpen(false);
}

function setAlarmsOpen(open) {
  $('#alarms').hidden = !open;
  $('#status').setAttribute('aria-expanded', String(open));
}

// ---------------------------------------------------------------------------
// Views: #view/…
// ---------------------------------------------------------------------------
function showLogs(tab) {
  const key = LOG_TABS.includes(tab) ? tab : 'events';
  selectTab($('#logtabs'), key);
  if (key === 'device') renderDeviceLog();
}

const ROUTES = {
  zones: (rest) => showZones(rest, { render, redraw }),
  tests: (rest) => openTest(rest[0] || ''),
  logs: (rest) => showLogs(rest[0]),
};

function showRoute() {
  const found = route();
  found[0] = OLD_VIEWS[found[0]] || found[0];
  const name = VIEWS.includes(found[0]) ? found[0] : 'overview';
  parts = [name, ...found.slice(1)];
  selectTab($('#viewtabs'), name);
  showTests(name === 'tests');
  showProbes(name === 'probes' ? parts.slice(1) : null);
  ROUTES[name]?.(parts.slice(1));
  renderLists();
  if (name === 'zones') redraw();
  if (name === 'logs') loadFiles();
}

/** Everything drawn on a canvas, again (new size or colours). */
function redraw() {
  drawCharts();
  if (app.state) refreshLongTerm();
}

initTips();
initWarning();
initTheme(redraw);
initScheduleEditor({ render, reload: loadState });
initZoneEditor({ reload: () => Promise.all([loadState(), loadHistory()]) });  // its columns follow the zones
initWatcher({ reload: loadState });
initHistory();
initJobs(renderLists);
initSelfTest();
initTests();
initTestList();
initProbes();
initLogs();
initDeviceLog();
for (const list of document.querySelectorAll('[role=tablist]')) wireTablist(list);
$('#status').addEventListener('click', () => setAlarmsOpen($('#alarms').hidden));
$('#bannerreset').addEventListener('click', async () => {
  if (await press('SCRAM reset')) setTimeout(loadStatus, 1500);
  else $('#bannertext').textContent = 'Not reset: no answer from the controller.';
});
window.addEventListener('resize', redraw);
window.addEventListener('hashchange', showRoute);
onEntities(renderLists);
showRoute();
startLive();

loadState();
loadHistory();
loadStatus();
setInterval(loadState, STATE_EVERY);
setInterval(loadStatus, STATE_EVERY);
setInterval(loadHistory, HISTORY_EVERY);
setInterval(() => { if (view() === 'logs') loadFiles(); }, FILES_EVERY);  // slow with years of files on the card
setInterval(refreshLongTerm, LONG_TERM_EVERY);
