// Adding, changing and removing zones (POST /api/zones). Each zone is a probe with a name, a min
// and a max; the controller keeps the list, so nothing here needs a rebuild.

import { postForm } from './api.js';
import { $, show } from './dom.js';
import { app } from './state.js';
import { go } from './tabs.js';

let hooks = { reload: () => {} };
let shownId = 0;  // the zone whose settings are in the form

const ADDRESS_MAX = 247;

/** The form's fields as the API takes them. */
function fields(prefix) {
  return {
    name: $(`#${prefix}name`).value.trim(),
    address: $(`#${prefix}addr`).value,
    min: $(`#${prefix}min`).value,
    max: $(`#${prefix}max`).value,
  };
}

/** Why the controller would refuse these fields, or "" (it checks again itself). */
function problem(f, self) {
  const others = app.state.zones.filter((z) => z.id !== self);
  const address = Number(f.address);
  if (!f.name) return 'A zone needs a name';
  if (others.some((z) => z.name.toLowerCase() === f.name.toLowerCase())) return `There's already a zone called ${f.name}`;
  if (!Number.isInteger(address) || address < 1 || address > ADDRESS_MAX) return 'The probe address must be 1–247';
  const owner = others.find((z) => z.address === address);
  if (owner) return `Probe ${address} is already ${owner.name}'s`;
  const span = Number(f.max) - Number(f.min);
  if (Number.isNaN(span) || span < 1) return 'Max must be at least 1 °C above min';
  return '';
}

/** The lowest address no zone uses: a new probe's likely address. */
function freeAddress() {
  const used = new Set(app.state.zones.map((z) => z.address));
  let a = 2;  // 1 is where new probes arrive: never a zone's
  while (used.has(a) && a < ADDRESS_MAX) a++;
  return a;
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
  $('#znaddr').value = Number.isInteger(address) ? address : freeAddress();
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

/** Puts zone `z`'s settings in the form (unless they're being edited). */
export function fillZoneSettings(z) {
  const form = $('#zp-settings');
  if (shownId === z.id && form.contains(document.activeElement)) return;
  shownId = z.id;
  $('#zsname').value = z.name;
  $('#zsaddr').value = z.address;
  $('#zsmin').value = z.min ?? '';
  $('#zsmax').value = z.max ?? '';
}

async function saveZone() {
  const f = fields('zs');
  const why = problem(f, shownId);
  if (why) {
    $('#zsmsg').textContent = why;
    $('#zsmsg').className = 'msg err';
    return;
  }
  await send('edit', { id: shownId, ...f }, $('#zsmsg'));
}

/** What removing zone `z` does, for the confirmation. */
function removeWarning(z) {
  const heaters = app.state.heaters.filter((ht) => (ht.links || []).includes(z.id)).map((ht) => ht.label || ht.name);
  const lines = [`Remove ${z.name}?`];
  if (heaters.length) lines.push(`${heaters.join(', ')} heat${heaters.length === 1 ? 's' : ''} it: set to 0 at once and unlinked. A heater left with no zone stays at 0.`);
  lines.push('Its schedule and history go with it.');
  if (heaters.length && app.state.watcher?.fitted) lines.push(`The independent watcher stops watching probe ${z.address} by itself, 15 minutes later.`);
  return lines.join('\n\n');
}

async function removeZone() {
  const z = app.state.zones.find((x) => x.id === shownId);
  // eslint-disable-next-line no-alert
  if (!z || !window.confirm(removeWarning(z))) return;
  if (await send('remove', { id: z.id }, $('#zsmsg'))) go('zones');
}

/** The Zones tab with the new-zone form open for the probe at `address` (from the Probes tab). */
/** The new-zone form, for the probe at `address`, starting with the probe's name if it has one. */
export function addZoneFor(address, name = '') {
  go('zones');
  setTimeout(() => openNew(address, name), 0);  // once the Zones tab is showing
}

export function initZoneEditor(callbacks) {
  hooks = callbacks;
  $('#zadd').onclick = () => openNew();
  $('#zncancel').onclick = closeNew;
  $('#znsave').onclick = addZone;
  $('#zssave').onclick = saveZone;
  $('#zsremove').onclick = removeZone;
}
