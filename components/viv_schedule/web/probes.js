// The Probes tab: every probe on the RS485 bus (GET /api/probes), found with "Find probes", which
// zone uses each, changing a probe's address, and freeing the addresses kept for probes that aren't
// plugged in (POST /api/probes). XY-MD02s come set to address 1; the controller gives a new one there
// the next free address by itself (probe_poll.h), which it uses from its next power-up.

import { getJson, postForm } from './api.js';
import { correctionRow, initCalibration, showCalibration, showCorrection } from './calibrate.js';
import { $, h, icon, show, tip } from './dom.js';
import { makeItem, syncList } from './lists.js';
import { nameRow, showName } from './names.js';
import { addZoneFor } from './zoneedit.js';

const SCANNING_EVERY = 1000;
const IDLE_EVERY = 3000;
const ADDRESS_MAX = 247;
const NEW_ADDRESS = 1;  // every new XY-MD02's address: never a zone's

let probes = null;  // the last /api/probes
let open = '';  // the address whose item is open, as text
let timer = 0;
let visible = false;

const fmt = (v, unit) => (typeof v === 'number' ? `${v.toFixed(1)} ${unit}` : '–');

/** One line on a probe: its reading and who uses it. */
function summary(p) {
  const use = p.zone ? `used by ${p.zone}` : 'not in a zone';
  const where = p.name ? [`address ${p.address}`] : [];  // unnamed, its name is its address
  const reading = p.answering ? [fmt(p.temp, '°C'), fmt(p.rh, '% RH'), ...(p.offset_temp || p.offset_rh ? ['corrected'] : [])] : ['not answering (unplugged?)'];
  return [...where, ...reading, use].join(' · ');
}

function setMsg(el, text, ok) {
  el.textContent = text;
  el.className = ok ? 'msg ok' : 'msg err';
}

async function changeAddress(item, from) {
  const to = Number(item.to.value);
  if (!Number.isInteger(to) || to <= NEW_ADDRESS || to > ADDRESS_MAX) {
    setMsg(item.msg, 'The new address must be 2–247 (1 is where new probes arrive)', false);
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
  item.to = h('input', { type: 'number', min: NEW_ADDRESS + 1, max: ADDRESS_MAX, step: 1, id: `probe-${key}-to`, inputmode: 'numeric' });
  item.to.addEventListener('input', () => { item.typed = item.to.value !== ''; });
  item.msg = h('p', { class: 'msg', 'aria-live': 'polite' });
  item.add = h('button', { class: 'btn', onclick: () => addZoneFor(Number(key), item.probeName || '') }, icon('plus'), 'New zone with this probe');
  item.addHelp = tip('To use it in a zone you already have, open that zone, then Settings, and tick it there.');
  item.nameRow = nameRow(`probe-${key}-name`, 'probe', Number(key), (name) => {
    item.probeName = name;
    poll();
  });

  item.correction = correctionRow(Number(key), poll);
  item.changeRow = h('div', { class: 'setting' },
    h('span', { class: 'label lbl' }, h('label', { for: item.to.id }, 'Change its address to'),
      tip('The number this probe answers to, from 2 to 247. No two can share one. It starts using the new one after you unplug it and plug it back in.')),
    h('div', { class: 'control' }, item.to,
      h('button', { class: 'btn', onclick: () => changeAddress(item, Number(key)) }, 'Change')));
  item.body.append(
    h('div', { class: 'settings' }, item.nameRow, item.correction, item.changeRow),
    h('div', { class: 'actions lbl' }, item.add, item.addHelp),
    item.msg,
  );
  return item;
}

/** Where the new probe at address 1 has got to, or '' if the last change was another probe's. */
function newProbeState() {
  const r = probes.readdress || {};
  return r.from === NEW_ADDRESS ? r.state : '';
}

/** A new probe at address 1, being given its own: what's happening, instead of its readings. */
function newProbeText() {
  const { to } = probes.readdress || {};
  const texts = {
    checking: `Setting it to address ${to}…`,
    power_cycle: `Set to address ${to}, which it uses from its next power-up. You can unplug it now, wait 5 seconds and plug in the next one.`,
    unconfirmed: `Told to use address ${to}, but it didn't confirm it. Unplug it and plug it back in to check: it should come up as probe ${to}.`,
  };
  return texts[newProbeState()] || 'Found: giving it an address of its own in a moment…';
}

function updateProbe(item, [key, p]) {
  const isNew = p.address === NEW_ADDRESS && !p.zone;
  item.probeName = p.name || '';
  item.name.textContent = isNew ? 'New probe' : p.name || `Probe ${key}`;
  item.sub.textContent = isNew ? newProbeText() : summary(p);
  show(item.nameRow, !isNew);  // named once it has an address of its own
  showName(item.nameRow, p.name || '', `Probe ${key}`);
  show(item.add, !p.zone && !isNew);
  show(item.addHelp, !p.zone && !isNew);
  show(item.changeRow, !isNew);
  show(item.correction, !isNew);
  showCorrection(item.correction, p);
  item.zone = p.zone;
  if (!item.typed) item.to.value = probes.next || '';
  item.setOpen(open === key);
}

/** The readdress line: what happened to the last change of address. */
function readdressText(r) {
  if (r.from === NEW_ADDRESS) {
    const fresh = {
      done: `The new probe is now probe ${r.to}: open it below to put it in a zone.`,
      // the rest is said on the new probe's own line, while it's plugged in
      power_cycle: probes.found.some((p) => p.address === NEW_ADDRESS) ? ''
        : `The last new probe was set to address ${r.to}: write that on it.`,
    };
    return fresh[r.state] || '';
  }
  const texts = {
    checking: `Changing probe ${r.from} to ${r.to}: checking for it at ${r.to}…`,
    done: `Probe ${r.from} now answers at ${r.to}.`,
    power_cycle: `Probe ${r.from} is set to address ${r.to}, and uses it from its next power-up.`,
    unconfirmed: `Probe ${r.from} was told to use address ${r.to}, but hasn't confirmed it. Unplug it and plug it back in to check.`,
  };
  return texts[r.state] || '';
}

/** One address kept for a probe that isn't answering now, with a button to free it. */
function makeKept([key]) {
  const item = { text: h('span', { class: 'kept-text' }) };
  item.free = h('button', { class: 'btn', onclick: () => freeAddress(item, Number(key)) }, 'Free');
  item.li = h('li', { class: 'kept', id: `kept-${key}` }, item.text, item.free);
  return item;
}

function updateKept(item, [key, k]) {
  item.text.textContent = k.had ? `${key}: a probe that isn't answering now` : `${key}: given to a probe, never answered there`;
}

async function freeAddress(item, address) {
  item.free.disabled = true;
  const { ok, data } = await postForm('/api/probes', { op: 'free', from: address });
  setMsg($('#pkeptmsg'), ok ? `Address ${address} is free for another probe.` : data.error || 'Refused', ok);
  item.free.disabled = false;
  poll();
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
  const there = found.filter((p) => p.answering).length;
  $('#pcount').textContent = there === 1 ? '1 probe answering' : `${there} probes answering`;
  const re = readdressText(probes.readdress || {});
  $('#pre').textContent = re;
  show($('#pre'), re !== '');
  syncList($('#probelist'), found.map((p) => [String(p.address), p]), makeProbe, updateProbe);
  showCalibration(found);
  const kept = probes.kept || [];
  show($('#pkept'), kept.length > 0);
  syncList($('#pkeptlist'), kept.map((k) => [String(k.address), k]), makeKept, updateKept);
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
  initCalibration(poll);
}
