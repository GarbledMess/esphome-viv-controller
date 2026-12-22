// Adding, changing and removing zones (POST /api/zones). Each zone is one or more probes with a name,
// a min and a max; the controller keeps the list, so nothing here needs a rebuild.

import { postForm } from './api.js';
import { $, setOptions, show } from './dom.js';
import { ProbePicker } from './probepick.js';
import { app } from './state.js';
import { go } from './tabs.js';

const MOST_PROBES = 8;  // in one zone (zone_probes.h)

let hooks = { reload: () => {} };
let shownId = 0;  // the zone whose settings are in the form
let editing = false;  // they've been changed and not saved
const pickers = {};  // zn: the new zone's probes; zs: the open zone's

/** The form's fields as the API takes them. */
function fields(prefix) {
  return {
    name: $(`#${prefix}name`).value.trim(),
    probes: pickers[prefix].chosen.join(','),
    min: $(`#${prefix}min`).value,
    max: $(`#${prefix}max`).value,
  };
}

/** How the open zone uses its probes. */
const rules = () => ({
  heat_on: $('#zsheat').value, scram_on: $('#zsscram').value, lost: $('#zslost').value, gap: $('#zsgap').value,
});

/** Why the controller would refuse these fields, or "" (it checks again itself). */
function problem(f, self) {
  const others = app.state.zones.filter((z) => z.id !== self);
  if (!f.name) return 'A zone needs a name';
  if (others.some((z) => z.name.toLowerCase() === f.name.toLowerCase())) return `There's already a zone called ${f.name}`;
  if (!f.probes) return 'Choose at least one probe';
  if (f.probes.split(',').length > MOST_PROBES) return `A zone can have ${MOST_PROBES} probes at most`;
  const span = Number(f.max) - Number(f.min);
  if (Number.isNaN(span) || span < 1) return 'Max must be at least 1 °C above min';
  return '';
}

async function send(op, f, message) {
  const { ok, data } = await postForm('/api/zones', { op, ...f });
  message.textContent = ok ? 'Saved' : data.error || 'Refused';
  message.className = ok ? 'msg ok' : 'msg err';
  if (ok) setTimeout(hooks.reload, 600);
  return ok;
}

function openNew(address, name = '') {
  $('#znname').value = name;
  pickers.zn.start(0, Number.isInteger(address) ? [address] : []);
  $('#znmsg').textContent = '';
  show($('#znew'), true);
  $('#zadd').disabled = true;
  $('#znname').focus();
}

function closeNew() {
  show($('#znew'), false);
  $('#zadd').disabled = app.state.zones.length >= app.state.max_zones;
}

async function addZone() {
  const f = fields('zn');
  const why = problem(f, 0);
  if (why) {
    $('#znmsg').textContent = why;
    $('#znmsg').className = 'msg err';
    return;
  }
  if (await send('add', f, $('#znmsg'))) {
    app.openZoneNamed = f.name;  // opened once it's in the list
    setTimeout(closeNew, 600);
  }
}

/** The choices of which probe to follow: the zone's chosen probes, by name. */
function refreshRules() {
  const names = pickers.zs.names();
  const choices = [['hottest', 'The hottest probe'], ['average', 'The average of its probes'], ['coolest', 'The coolest probe'],
    ...names.map(([address, name]) => [String(address), `Only ${name}`])];
  setOptions($('#zsheat'), choices);
  setOptions($('#zsscram'), choices);
  show($('#zsrules'), names.length > 1);  // one probe: nothing to choose
  show($('#lgap'), $('#zslost').value === 'stand_in');
  show($('#zsscramwarn'), names.length > 1 && $('#zsscram').value !== 'hottest');
}

/** Puts zone `z`'s settings in the form (unless they're being edited). */
export function fillZoneSettings(z) {
  if (shownId === z.id && (editing || $('#zp-settings').contains(document.activeElement))) return;
  const another = shownId !== z.id;
  shownId = z.id;
  editing = false;
  $('#zsname').value = z.name;
  $('#zsmin').value = z.min ?? '';
  $('#zsmax').value = z.max ?? '';
  const chosen = z.probes.map((p) => p.address);
  if (another || chosen.join() !== pickers.zs.chosen.join()) pickers.zs.start(z.id, chosen).then(() => showRules(z));
  showRules(z);
}

function showRules(z) {
  if (editing) return;
  refreshRules();
  $('#zsheat').value = z.heat_on;
  $('#zsscram').value = z.scram_on;
  $('#zslost').value = z.lost;
  $('#zsgap').value = z.gap;
  refreshRules();
}

async function saveZone() {
  const f = fields('zs');
  const why = problem(f, shownId);
  if (why) {
    $('#zsmsg').textContent = why;
    $('#zsmsg').className = 'msg err';
    return;
  }
  if (await send('edit', { id: shownId, ...f, ...rules() }, $('#zsmsg'))) editing = false;
}

/** What removing zone `z` does, for the confirmation. */
function removeWarning(z) {
  const dimmers = app.state.heaters.filter((ht) => (ht.links || []).includes(z.id)).map((ht) => ht.label || ht.name);
  const lines = [`Remove ${z.name}?`];
  if (dimmers.length) lines.push(`${dimmers.join(', ')} heat${dimmers.length === 1 ? 's' : ''} it, and will stop at once. A dimmer with no zone left stays off.`);
  lines.push('Its schedule and history go with it.');
  if (dimmers.length && app.state.watcher?.fitted) lines.push('The independent watcher stops watching its probes by itself, 15 minutes later.');
  return lines.join('\n\n');
}

async function removeZone() {
  const z = app.state.zones.find((x) => x.id === shownId);
  // eslint-disable-next-line no-alert
  if (!z || !window.confirm(removeWarning(z))) return;
  if (await send('remove', { id: z.id }, $('#zsmsg'))) go('zones');
}

/** The new-zone form, for the probe at `address`, starting with the probe's name if it has one. */
export function addZoneFor(address, name = '') {
  go('zones');
  setTimeout(() => openNew(address, name), 0);  // once the Zones tab is showing
}

export function initZoneEditor(callbacks) {
  hooks = callbacks;
  pickers.zn = new ProbePicker($('#znprobes'), () => {});
  pickers.zs = new ProbePicker($('#zsprobes'), () => {
    editing = true;
    $('#zsmsg').textContent = 'Unsaved changes';
    refreshRules();
  });
  $('#zp-settings').addEventListener('input', () => {
    editing = true;
    $('#zsmsg').textContent = 'Unsaved changes';
    refreshRules();
  });
  $('#zadd').onclick = () => openNew();
  $('#zncancel').onclick = closeNew;
  $('#znsave').onclick = addZone;
  $('#zssave').onclick = saveZone;
  $('#zsremove').onclick = removeZone;
}
