// The Probes tab: every probe on the RS485 bus (GET /api/probes), found with "Find probes", which
// zone uses each, and changing a probe's address (POST /api/probes). XY-MD02s come set to address
// 1 and take a new address at their next power-on, so new ones are added one at a time; an
// address where several answer at once is flagged (their replies collide).

import { getJson, postForm } from './api.js';
import { $, h, show } from './dom.js';
import { makeItem, syncList } from './lists.js';
import { app } from './state.js';
import { addZoneFor } from './zoneedit.js';

const SCANNING_EVERY = 1000;
const IDLE_EVERY = 10000;
const ADDRESS_MAX = 247;
const FACTORY = 1;  // every new XY-MD02's address

let probes = null;  // the last /api/probes
let open = '';  // the address whose item is open, as text
let timer = 0;
let visible = false;

const fmt = (v, unit) => (typeof v === 'number' ? `${v.toFixed(1)} ${unit}` : '–');

/** One line on a probe: its reading and who uses it. */
function summary(p) {
  const use = p.zone ? `used by ${p.zone}` : 'not in a zone';
  return `${fmt(p.temp, '°C')} · ${fmt(p.rh, '% RH')} · ${use}`;
}

const zoneAddresses = () => (app.state?.zones || []).map((z) => z.address);

/** The lowest address above the one new probes come with that no zone and no probe uses. */
function nextFree() {
  const used = new Set([...zoneAddresses(), ...(probes?.found || []).map((p) => p.address)]);
  for (let a = FACTORY + 1; a <= ADDRESS_MAX; a++) if (!used.has(a)) return a;
  return 0;
}

function setMsg(el, text, ok) {
  el.textContent = text;
  el.className = ok ? 'msg ok' : 'msg err';
}

async function changeAddress(item, from) {
  const to = Number(item.to.value);
  if (!Number.isInteger(to) || to < 1 || to > ADDRESS_MAX) {
    setMsg(item.msg, 'The new address must be 1–247', false);
    return;
  }
  if (probes.found.some((p) => p.address === to)) {
    setMsg(item.msg, `Probe ${to} is already on the bus: pick a free address`, false);
    return;
  }
  // A zone's probe takes its zone with it, so the zone never points at an empty address.
  const op = item.zone ? 'move' : 'readdress';
  const { ok, data } = await postForm('/api/probes', { op, from, to });
  const moved = item.zone ? ` (${item.zone} follows it)` : '';
  setMsg(item.msg, ok ? `Asked probe ${from} to change to ${to}${moved}…` : data.error || 'Refused', ok);
  if (ok) poll();
}

function makeProbe([key]) {
  const item = makeItem(`probe-${key}`, `probes/${key}`, 'probes');
  item.to = h('input', { type: 'number', min: 1, max: ADDRESS_MAX, step: 1, id: `probe-${key}-to`, inputmode: 'numeric' });
  item.msg = h('p', { class: 'msg', 'aria-live': 'polite' });
  item.add = h('button', { class: 'btn', onclick: () => addZoneFor(Number(key)) }, 'Add as zone');

  item.body.append(
    h('div', { class: 'settings' },
      h('div', { class: 'setting' },
        h('label', { class: 'label', for: item.to.id }, 'Change its address to'),
        h('span', { class: 'hint' }, 'It takes the new address when next powered on: unplug it, plug it back in, then Find probes.'),
        h('div', { class: 'control' }, item.to,
          h('button', { class: 'btn', onclick: () => changeAddress(item, Number(key)) }, 'Change')))),
    h('div', { class: 'actions' }, item.add),
    item.msg,
  );
  return item;
}

function updateProbe(item, [key, p]) {
  item.name.textContent = `Probe ${key}`;
  item.sub.textContent = summary(p);
  show(item.add, !p.zone);
  item.zone = p.zone;
  if (!item.to.value) item.to.value = nextFree() || '';
  item.setOpen(open === key);
}

/** The readdress line: what happened to the last change of address. */
function readdressText(r) {
  const texts = {
    checking: `Changing probe ${r.from} to ${r.to}: checking for it at ${r.to}…`,
    done: `Probe ${r.from} now answers at ${r.to}.`,
    power_cycle: `Probe ${r.from} was told to change to ${r.to}. Unplug it and plug it back in, then press Find probes.`,
  };
  return texts[r.state] || '';
}

/** The warning for addresses where the replies came back garbled. */
function garbledText(addresses) {
  if (addresses.length === 0) return '';
  const zoned = app.state?.zones?.find((z) => z.address === FACTORY && addresses.includes(FACTORY));
  if (zoned) {
    return `A new probe is answering at address 1 together with ${zoned.name}'s probe, so neither can be read. `
      + `Unplug ${zoned.name}'s probe, give the new one an address of its own here, then plug ${zoned.name}'s back in.`;
  }
  const where = addresses.length === 1 ? `address ${addresses[0]}` : `addresses ${addresses.join(', ')}`;
  return `More than one probe seems to be answering at ${where}: their replies collide, so none can be read. `
    + 'Leave only one probe at each address connected, give it a new address, then connect the next. '
    + 'If only one is connected there, check its wiring.';
}

function render() {
  if (!probes) return;
  const missing = probes.available === false;
  show($('#pnobus'), missing);
  $('#pfind').disabled = missing || probes.scanning;
  show($('#pprogress'), probes.scanning === true);
  if (probes.scanning) {
    $('#pbar').value = probes.at;
    $('#pbar').max = probes.max;
    $('#pat').textContent = `Asking address ${probes.at} of ${probes.max}`;
  }
  const found = probes.found || [];
  show($('#pnone'), !missing && !probes.scanning && found.length === 0);
  $('#pcount').textContent = found.length === 1 ? '1 probe' : `${found.length} probes`;
  const re = readdressText(probes.readdress || {});
  $('#pre').textContent = re;
  show($('#pre'), re !== '');
  const garbled = garbledText(probes.garbled || []);
  $('#pgarbled').textContent = garbled;
  show($('#pgarbled'), garbled !== '');
  syncList($('#probelist'), found.map((p) => [String(p.address), p]), makeProbe, updateProbe);
}

async function poll() {
  clearTimeout(timer);
  try {
    probes = await getJson('/api/probes');
    render();
  } catch {
    // shown again on the next poll
  }
  if (visible) timer = setTimeout(poll, probes?.scanning ? SCANNING_EVERY : IDLE_EVERY);
}

async function find() {
  $('#pfind').disabled = true;
  const { ok, data } = await postForm('/api/probes', { op: 'scan' });
  if (!ok) setMsg($('#pmsg'), data.error || 'Refused', false);
  else $('#pmsg').textContent = '';
  setTimeout(poll, 500);
}

/** The Probes tab shown (`rest`: [address of the open item]) or hidden (null). */
export function showProbes(rest) {
  visible = rest !== null;
  if (!visible) {
    clearTimeout(timer);
    return;
  }
  open = rest[0] || '';
  render();
  poll();
}

export function initProbes() {
  $('#pfind').addEventListener('click', find);
}
