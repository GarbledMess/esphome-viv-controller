// The Overview: the zones, the controller's status, the heaters, the aux relays and the jobs, at a
// glance; each links to its own view.

import { $, h } from './dom.js';
import { entitiesIn } from './live.js';
import { syncRows } from './controls.js';
import { jobSummaries } from './jobs.js';
import { app } from './state.js';
import { renderKpis, renderTiles } from './zones.js';

function line(label, value, cls, href) {
  return h('a', { class: 'ov-line', href }, h('span', {}, label), h('span', { class: cls }, value));
}

function renderRelays() {
  const aux = app.state.relays.filter((r) => /^Aux \d+$/.test(r.name));
  $('#ovrelays').replaceChildren(...aux.map((r) =>
    line(r.label || r.name, r.on ? 'On' : 'Off', r.on ? 'on' : 'st', `#aux/${r.name.slice(4)}`)));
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
  syncRows($('#ovstatus'), entitiesIn('Status'), (e) => e.name);
}
