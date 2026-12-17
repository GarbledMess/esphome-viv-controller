// The Zones view: a list of zones; the open one shows its day and schedule, its history, or its
// settings (#zones/<n>/<schedule|history|settings>).

import { $, fill, h } from './dom.js';
import { entitiesIn, entity } from './live.js';
import { makeItem, syncList } from './lists.js';
import { shortLabel, syncRows } from './controls.js';
import { app } from './state.js';
import { route, selectTab } from './tabs.js';
import { confirmDiscard, fmtTemp, isNum } from './zones.js';

const TABS = ['schedule', 'history', 'settings'];
let shown = { zone: -1, tab: 'schedule' };

function summary(z) {
  const temp = isNum(z.temp) ? `${z.temp.toFixed(1)} °C` : 'No reading';
  const rh = isNum(z.humidity) ? ` · ${z.humidity.toFixed(0)} % RH` : '';
  return `${temp} · target ${fmtTemp(z.target)}${rh}`;
}

function faultChip(n) {
  const fault = entity('binary_sensor', `Zone ${n} probe fault`)?.value === true;
  return fault ? h('span', { class: 'chip fault' }, 'Probe fault') : null;
}

/** Brings the zone list up to date (names, readings, faults) and the open zone's settings. */
export function renderZones() {
  if (!app.state) return;
  syncList($('#zonelist'), app.state.zones.map((z, i) => [String(i + 1), z]),
    ([key]) => makeItem(`zone-${key}`, `zones/${key}`, 'zones'),
    (item, [key, z]) => {
      item.name.textContent = z.name;
      item.sub.textContent = summary(z);
      fill(item.extra, faultChip(key));
    });
  if (shown.zone >= 0) syncRows($('#zsettings'), entitiesIn(`Zone ${shown.zone + 1}`), shortLabel(`Zone ${shown.zone + 1}`));
}

function park() {
  $('#zpark').append($('#zdetail'));
  for (const item of $('#zonelist').items?.values() || []) item.setOpen(false);
  shown = { zone: -1, tab: 'schedule' };
}

/** Switches the zone being edited; false if the user keeps unsaved changes instead. */
function pickZone(zone, hooks) {
  if (zone === app.zone && app.edit) return true;
  if (zone !== app.zone && !confirmDiscard()) return false;
  app.zone = zone;
  app.edit = null;
  app.dirty = false;
  app.dayView = false;
  $('#msg').textContent = '';
  hooks.render();
  return true;
}

/** Shows #zones/<n>/<tab>; `hooks.render` redraws the zone, `hooks.redraw` its charts. */
export function showZones(parts, hooks) {
  if (!app.state) return;
  renderZones();
  const zone = Number.parseInt(parts[0], 10) - 1;
  if (!(zone >= 0 && zone < app.state.zones.length)) {
    park();
    return;
  }
  if (!pickZone(zone, hooks)) {
    history.replaceState(null, '', `#zones/${shown.zone + 1}/${shown.tab}`);
    return;
  }
  const tab = TABS.includes(parts[1]) ? parts[1] : 'schedule';
  const items = $('#zonelist').items;
  for (const [key, item] of items) item.setOpen(Number(key) === zone + 1);
  items.get(String(zone + 1)).body.append($('#zdetail'));
  for (const t of TABS) $(`#ztab-${t}`).href = `#zones/${zone + 1}/${t}`;
  selectTab($('#ztabs'), tab);
  shown = { zone, tab };
  renderZones();
  hooks.redraw();
}

/** Which part of the open zone is showing ('' if none is open). */
export const zoneTab = () => (route()[0] === 'zones' && shown.zone >= 0 ? shown.tab : '');
