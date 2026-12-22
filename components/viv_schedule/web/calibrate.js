// Calibrating the probes (POST /api/probes op=calibrate). Each has a correction the controller adds to
// everything it reads: typed in on the probe itself, or worked out for several at once by matching
// them to each other or to a thermometer.

import { postForm } from './api.js';
import { $, fill, h, show, showSaved, tip } from './dom.js';
import { probeLabel } from './state.js';

const NEW_ADDRESS = 1;
const RAW_CEILING = 58;  // calibration.h: from here up, a correction can't lower a reading
const CEILING_NOTE = -3;  // said once a correction brings that near ordinary settings

/** What can be corrected: its key in /api/probes, the most it can be, and its unit. */
const KINDS = [
  { key: 'temp', name: 'Temperature', max: 20, unit: '°C' },
  { key: 'rh', name: 'Humidity', max: 50, unit: '% RH' },
];

const tenth = (v) => Math.round(v * 10) / 10;
const isNumber = (v) => typeof v === 'number' && Number.isFinite(v);

const send = (address, offset) => postForm('/api/probes', { op: 'calibrate', from: address, temp: offset.temp, rh: offset.rh });

// --- One probe -----------------------------------------------------------------------------

/** The Correction setting on probe `address`; `saved()` is called once the controller has taken it. */
export function correctionRow(address, saved) {
  const row = h('div', { class: 'setting correction', id: `probe-${address}-cal` });
  const status = h('span', { class: 'saved', role: 'status' });
  row.inputs = KINDS.map((k) => h('input', {
    type: 'number', min: -k.max, max: k.max, step: 0.1, id: `probe-${address}-${k.key}`, 'aria-label': `${k.name} correction`,
  }));
  const save = async () => {
    const values = row.inputs.map((i) => (i.value === '' ? 0 : i.valueAsNumber));
    const wrong = KINDS.findIndex((k, i) => !isNumber(values[i]) || Math.abs(values[i]) > k.max);
    if (wrong >= 0) {
      showSaved(status, false, `${KINDS[wrong].name}: between −${KINDS[wrong].max} and ${KINDS[wrong].max}`);
      return;
    }
    const { ok, data } = await send(address, { temp: tenth(values[0]), rh: tenth(values[1]) });
    showSaved(status, ok, data.error);
    if (!ok) return;
    row.typed = false;
    saved();
  };
  for (const input of row.inputs) {
    input.addEventListener('input', () => { row.typed = true; });
    input.addEventListener('keydown', (ev) => { if (ev.key === 'Enter') save(); });
  }
  row.raw = h('p', { class: 'raw' });
  row.append(
    h('span', { class: 'label lbl' }, 'Correction',
      tip('Added to everything this probe reads. If it reads 2 °C too hot, enter -2. Use 0 for no correction. It stays with the probe if you move it to another zone.')),
    h('div', { class: 'control' },
      KINDS.map((k, i) => h('span', { class: 'with-unit' }, row.inputs[i], k.unit)),
      h('button', { class: 'btn', onclick: save }, 'Save'), status),
    row.raw,
  );
  return row;
}

/** Shows probe `p`'s correction and what it reads without it, unless it's being typed in. */
export function showCorrection(row, p) {
  const offsets = [p.offset_temp || 0, p.offset_rh || 0];
  if (!row.typed && !row.contains(document.activeElement)) {
    row.inputs.forEach((input, i) => { input.value = String(offsets[i]); });
  }
  const raw = isNumber(p.raw_temp) ? `The probe itself reads ${p.raw_temp.toFixed(1)} °C and ${p.raw_rh.toFixed(1)} % RH.` : '';
  const ceiling = offsets[0] <= CEILING_NOTE
    ? ` Power is always cut when the probe itself reads ${RAW_CEILING} °C, which is ${tenth(RAW_CEILING + offsets[0])} °C corrected, even if the zone's max is higher.` : '';
  row.raw.textContent = raw + ceiling;
}

// --- Several at once -----------------------------------------------------------------------

let found = [];  // the probes that can be matched, as last read
const chosen = new Set();  // their addresses

/** What `kind` should read on every chosen probe, or null to leave it alone. Throws if it can't tell. */
function targetFor(kind, probes) {
  const how = $(`#cal-${kind.key}`).value;
  if (how === 'keep') return null;
  if (how === 'average') {
    if (probes.length < 2) throw new Error('Tick two or more probes to match them to each other');
    return probes.reduce((sum, p) => sum + p[kind.key], 0) / probes.length;
  }
  const typed = $(`#cal-${kind.key}-value`).valueAsNumber;
  if (!isNumber(typed)) throw new Error(`Enter the ${kind.name.toLowerCase()} your meter shows`);
  return typed;
}

/** Each chosen probe's new correction: {address, temp, rh}. Throws if one would be too big. */
function matched(probes) {
  const targets = KINDS.map((k) => targetFor(k, probes));
  if (targets.every((t) => t === null)) throw new Error('Choose temperature, humidity or both');
  return probes.map((p) => {
    const offset = { address: p.address };
    KINDS.forEach((k, i) => {
      offset[k.key] = targets[i] === null ? p[`offset_${k.key}`] || 0 : tenth(targets[i] - p[`raw_${k.key}`]);
      if (Math.abs(offset[k.key]) > k.max) {
        throw new Error(`${probeLabel(p)} is more than ${k.max} ${k.unit} out, too far to correct. Nothing was changed.`);
      }
    });
    return offset;
  });
}

function say(text, ok) {
  $('#calmsg').textContent = text;
  $('#calmsg').className = ok ? 'msg ok' : 'msg err';
}

async function match(changed) {
  const probes = found.filter((p) => chosen.has(p.address));
  if (probes.length === 0) {
    say('Tick the probes to match', false);
    return;
  }
  let offsets;
  try {
    offsets = matched(probes);
  } catch (e) {
    say(e.message, false);
    return;
  }
  $('#calgo').disabled = true;
  let failed = '';
  for (const o of offsets) {
    const { ok, data } = await send(o.address, o);  // one at a time: the controller has few connections
    if (!ok) failed = `Probe ${o.address} wasn't changed: ${data.error || 'refused'}`;
  }
  $('#calgo').disabled = false;
  const count = offsets.length === 1 ? '1 probe' : `${offsets.length} probes`;
  say(failed || `Matched ${count}. Check they agree over the next few readings.`, failed === '');
  changed();
}

/** Redraws the card for the probes answering now. */
export function showCalibration(probes) {
  found = probes.filter((p) => p.answering && p.address !== NEW_ADDRESS && isNumber(p.raw_temp));
  show($('#pcal'), found.length > 0);
  const key = found.map((p) => `${p.address}:${p.name || ''}`).join();
  const list = $('#calprobes');
  if (list.dataset.key !== key) {  // only when the probes change, so a tick isn't redrawn under a finger
    list.dataset.key = key;
    fill(list, found.map((p) => h('label', {},
      h('input', {
        type: 'checkbox', checked: chosen.has(p.address), dataset: { cal: p.address },
        onchange: (ev) => (ev.target.checked ? chosen.add(p.address) : chosen.delete(p.address)),
      }),
      h('span', {}, `${probeLabel(p)} `, h('b', { dataset: { reads: p.address } })))));
  }
  for (const p of found) $(`#calprobes [data-reads='${p.address}']`).textContent = `${p.temp.toFixed(1)} °C · ${p.rh.toFixed(0)} %`;
}

/** `changed()`: called once probes have been matched. */
export function initCalibration(changed) {
  for (const k of KINDS) {
    const how = $(`#cal-${k.key}`);
    how.addEventListener('change', () => show($(`#cal-${k.key}-typed`), how.value === 'typed'));
  }
  $('#calgo').addEventListener('click', () => match(changed));
}
