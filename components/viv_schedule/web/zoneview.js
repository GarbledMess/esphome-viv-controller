// The Zones view: the zones set up on the controller, by name; the open one shows its day and
// schedule, its history, or its settings (#zones/<zone id>/<schedule|history|settings>).

import { $, fill, h, show } from './dom.js';
import { makeItem, syncList } from './lists.js';
import { app } from './state.js';
import { go, route, selectTab } from './tabs.js';
import { fillZoneSettings } from './zoneedit.js';
import { confirmDiscard, fmtTemp, isNum } from './zones.js';

const TABS = ['schedule', 'history', 'settings'];
let shown = { zone: -1, id: 0, tab: 'schedule' };

function summary(z) {
  const temp = isNum(z.temp) ? `${z.temp.toFixed(1)} °C` : 'No reading';
  const rh = isNum(z.humidity) ? ` · ${z.humidity.toFixed(0)} % RH` : '';
  const probes = z.probes.length === 1 ? '1 probe' : `${z.probes.length} probes`;
  return `${temp} · target ${fmtTemp(z.target)}${rh} · ${probes}`;
}

/** What's wrong with its probes: the zone can't be controlled, or it's carrying on without one. */
function faultChip(z) {
  if (z.fresh === false) return h('span', { class: 'chip fault' }, 'Probe not reporting');
  if (!z.standing_in) return null;
  const lost = z.probes.filter((p) => !isNum(p.temp)).map((p) => p.name || `Probe ${p.address}`);
  return h('span', { class: 'chip warn' }, `Carrying on without ${lost.join(', ')}`);
}

/** A zone just added, opened once it's in the list. */
function openAdded() {
  const z = app.openZoneNamed && app.state.zones.find((x) => x.name === app.openZoneNamed);
  if (!z) return;
  app.openZoneNamed = '';
  go(`zones/${z.id}/settings`);
}

/** The open zone moved in the list (one before it was removed), or went: follow it by id. */
function followOpenZone(zones) {
  if (shown.zone < 0) return;
  const now = zones.findIndex((z) => z.id === shown.id);
  if (now < 0) {
    park();
    return;
  }
  if (app.zone === shown.zone) app.zone = now;
  shown.zone = now;
}

/** Brings the zone list up to date (names, readings, faults) and the open zone's settings. */
export function renderZones() {
  if (!app.state) return;
  const zones = app.state.zones;
  followOpenZone(zones);
  syncList($('#zonelist'), zones.map((z) => [String(z.id), z]),
    ([key]) => makeItem(`zone-${key}`, `zones/${key}`, 'zones'),
    (item, [, z]) => {
      item.name.textContent = z.name;
      item.sub.textContent = summary(z);
      fill(item.extra, faultChip(z));
    });
  show($('#zempty'), zones.length === 0);
  $('#zcount').textContent = `${zones.length} of ${app.state.max_zones}`;
  if ($('#znew').hidden) $('#zadd').disabled = zones.length >= app.state.max_zones;
  if (shown.zone >= 0 && zones[shown.zone]) fillZoneSettings(zones[shown.zone]);
  openAdded();
}

function park() {
  $('#zpark').append($('#zdetail'));
  for (const item of $('#zonelist').items?.values() || []) item.setOpen(false);
  shown = { zone: -1, id: 0, tab: 'schedule' };
}

/** Switches the zone being edited; false if the user keeps unsaved changes instead. */
function pickZone(zone, hooks) {
  if (zone === app.zone && app.edit) return true;
  if (zone !== app.zone && !confirmDiscard()) return false;
  app.zone = zone;
  app.edit = null;
  app.editZone = 0;
  app.dirty = false;
  app.dayView = false;
  $('#msg').textContent = '';
  $('#zsmsg').textContent = '';
  hooks.render();
  return true;
}

/** Shows #zones/<id>/<tab>; `hooks.render` redraws the zone, `hooks.redraw` its charts. */
export function showZones(parts, hooks) {
  if (!app.state) return;
  renderZones();
  const id = Number.parseInt(parts[0], 10);
  const zone = app.state.zones.findIndex((z) => z.id === id);
  if (zone < 0) {
    park();
    return;
  }
  if (!pickZone(zone, hooks)) {
    history.replaceState(null, '', `#zones/${app.state.zones[shown.zone]?.id}/${shown.tab}`);
    return;
  }
  const tab = TABS.includes(parts[1]) ? parts[1] : 'schedule';
  const items = $('#zonelist').items;
  for (const [key, item] of items) item.setOpen(Number(key) === id);
  items.get(String(id)).body.append($('#zdetail'));
  for (const t of TABS) $(`#ztab-${t}`).href = `#zones/${id}/${t}`;
  selectTab($('#ztabs'), tab);
  shown = { zone, id, tab };
  renderZones();
  hooks.redraw();
}

/** Which part of the open zone is showing ('' if none is open). */
export const zoneTab = () => (route()[0] === 'zones' && shown.zone >= 0 ? shown.tab : '');
