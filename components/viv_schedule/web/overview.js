// The Overview: the zones, the controller's status, the dimmers, the relays and the jobs, at a
// glance; each links to its own view.

import { $, h } from './dom.js';
import { entitiesIn } from './live.js';
import { syncRows } from './controls.js';
import { jobSummaries } from './jobs.js';
import { app, isRelay, relayNumber } from './state.js';
import { renderKpis, renderTiles } from './zones.js';

const STATUS_TIPS = {
  'SCRAM tripped': 'SCRAM is the emergency stop. Yes means it has cut the power to every dimmer and relay, and stays that way until you reset it.',
  'SCRAM reason': 'Why SCRAM last cut the power.',
  'SCRAM reset': 'Turns the power back on after SCRAM has cut it. Fix the cause first.',
  'Output power (SCRAM closed)': 'Whether mains power is reaching the dimmers and relays.',
  'Any alarm': 'Whether anything needs your attention.',
  Alarms: 'Everything that needs your attention now.',
  'Silence buzzer': 'Stops the noise for the alarms there are now. A new alarm sounds again.',
  'Watcher allows heating': 'The separate safety controller is happy for the power to be on.',
};

function line(label, value, cls, href) {
  return h('a', { class: 'ov-line', href }, h('span', {}, label), h('span', { class: cls }, value));
}

function renderRelays() {
  $('#ovrelays').replaceChildren(...app.state.relays.filter(isRelay).map((r) =>
    line(r.label || r.name, r.on ? 'On' : 'Off', r.on ? 'on' : 'st', `#relays/${relayNumber(r)}`)));
}

function jobClass(j) {
  if (j.error) return 'err';
  return j.on ? 'on' : 'st';
}

function renderJobLines() {
  const jobs = jobSummaries();
  $('#ovjobs').replaceChildren(...(jobs.length
    ? jobs.map((j) => line(j.name, j.status, jobClass(j), '#jobs'))
    : [h('a', { href: '#jobs' }, 'No jobs yet: add one')]));
}

export function renderOverview() {
  if (!app.state) return;
  renderTiles();
  renderKpis();
  renderRelays();
  renderJobLines();
  syncRows($('#ovstatus'), entitiesIn('Status'), (e) => e.name, STATUS_TIPS);
}
