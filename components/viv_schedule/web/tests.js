// The Tests view: one card per check the controller runs on itself, with a short explanation,
// whether it has found anything, and its settings. Settings are the device's own entities
// (packages/controller/tests.yaml and friends), read and set through ESPHome's web server, and
// save as soon as they change. A setting the device doesn't have is left out, and so is a card
// with nothing to show (the box sensor, when it isn't fitted).

import { $, fill, h, showSaved, tip } from './dom.js';
import { getEntity, press, setNumber, setSelect, setSwitch } from './entities.js';
import { refreshWatcherLine, watcherPanel } from './watcher.js';

const REFRESH_EVERY = 15000;
const RELAY_REFRESH_EVERY = 2000; // the manual relay test's live readings

/** A setting: its entity, what to call it, words that finish the sentence after it, and a "?". */
const number = (name, label, about, help) => ({ kind: 'number', name, label, about, help });
const select = (name, label, help) => ({ kind: 'select', name, label, help });
const toggle = (name, label, help) => ({ kind: 'switch', name, label, help });
/** A live, read-only value. `show` turns the entity's value into text. */
const reading = (name, label, domain, show) => ({ kind: 'reading', name, label, domain, show });

/**
 * The checks, in the order shown. `fault`: what in the "Alarms" text means this check has found
 * something; `faultSensor`: a binary sensor that does; `enabled`: the switch that turns it off.
 */
export const TESTS = [
  {
    id: 'relay',
    title: 'Manual relay test',
    what: 'Lets you open or close the emergency cut-off relay by hand, to check it and its wiring. While you do, every dimmer and relay stays off, and it goes back to normal after 30 minutes. With it open, mains at the dimmer should read about 0; with it closed, about 100 (120 on 60 Hz mains).',
    live: true,
    faultSensor: 'SCRAM relay fault',
    settings: [
      select('Manual relay test', 'SCRAM relay'),
      reading('Output power (SCRAM closed)', 'Relay is', 'binary_sensor', (v) => (v ? 'Closed' : 'Open')),
      reading('Dimmer mains (zero-cross)', 'Mains at the dimmer', 'sensor',
        (v) => (typeof v === 'number' ? `${Math.round(v)} pulses a second` : 'No reading')),
    ],
  },
  {
    id: 'weld',
    title: 'Welded SCRAM relay',
    what: 'Finds an emergency cut-off relay that has stuck closed and can no longer cut the power. It looks for mains still reaching the dimmer when the relay is open: at every start, after every trip, in the relay self-test, and whenever nothing needs power.',
    fault: /SCRAM relay stuck closed/,
    settings: [
      select('Welded SCRAM relay', 'If it welds', 'If you keep heating, only the watcher (if you\'ve fitted one) can still cut the power in an emergency, until you replace the relay.'),
    ],
  },
  {
    id: 'lamp',
    title: 'Lamp check',
    what: 'Finds a blown lamp or a dead dimmer. If a lamp is on full but its zone isn\'t warming, the lamp is turned off for a few minutes. If the zone cools, the lamp was working; if nothing changes, it wasn\'t.',
    fault: /gives no heat|can't reach target/,
    enabled: 'Lamp check',
    settings: [
      toggle('Lamp check', 'Check the lamps'),
      number('Lamp check: full power for', 'Watch a lamp at full power for', 'without its zone warming'),
      number('Lamp check: under target by', 'Only when the zone is under target by'),
      number('Lamp check: off for', 'Then switch it off for'),
      number('Lamp check: at most every', 'At most once per dimmer every'),
    ],
  },
  {
    id: 'runaway',
    title: 'Dimmer stuck on',
    what: 'Finds a dimmer that keeps heating when it\'s told to be off. If a zone goes on getting warmer with all its dimmers at 0, SCRAM cuts the power. This check can\'t be turned off.',
    fault: /stuck on/,
    settings: [
      number('Stuck-on check: dimmers off for', 'All its dimmers at 0 for'),
      number('Stuck-on check: rise of', 'While the zone rises by'),
    ],
  },
  {
    id: 'stuck',
    title: 'Stuck probe',
    what: 'Finds a probe that has frozen at one number. If its reading never moves while the lamps go up and down, it\'s treated as failed, like one that has stopped answering.',
    fault: /probe( \d+)? stuck/,
    settings: [number('Stuck probe check: unchanged for', 'Treat as failed after no change for')],
  },
  {
    id: 'lost',
    title: 'Lost probe',
    what: 'What happens when a zone loses the probes it needs. Its dimmers go off at once, and if the probe is still gone after a while, the choice below applies. A zone with several probes can carry on with the rest: see its settings. A probe in a zone nothing heats only raises an alarm.',
    fault: /probe( \d+)? not reporting/,
    settings: [
      number('Lost probe: respond after', 'Respond after'),
      select('Lost probe response', 'Then', 'SCRAM cuts all the power until you reset it: the safest choice. Stepped turns off only that zone\'s dimmers, as long as another probe can show they really are off. The last choice trusts the dimmer to be off, with nothing to check it.'),
    ],
  },
  {
    id: 'clock',
    title: 'Clock battery',
    what: 'Finds a flat clock battery. Without one, the controller forgets the time in a power cut, and schedules can\'t run until it gets the time from your network.',
    faultSensor: 'Clock battery fault',
    settings: [],
  },
  {
    id: 'box',
    title: 'Controller box temperature',
    what: 'Keeps the controller\'s own box from overheating. A sensor inside runs the fans, and SCRAM cuts the power if the box still gets too hot. If there\'s one on the watcher too, it takes over if this one stops. With neither working, the fans run all the time.',
    fault: /Controller box/,
    optional: true,
    settings: [
      number('Box fans on at', 'Fans on at', 'off 3 °C below'),
      toggle('Box fans always on', 'Fans always on'),
      number('Box SCRAM at', 'SCRAM at'),
    ],
  },
  {
    id: 'watcher',
    title: 'Independent watcher',
    what: 'A second, separate safety controller with its own cut-off relay. It listens to the same probes and cuts the power by itself if a zone overheats, a probe goes quiet, or this controller stops working.',
    fault: /watcher/i,
    settings: [
      toggle('Independent watcher fitted', 'Fitted', 'Only turn this on if you\'ve built one in. Without it, nothing will heat.'),
      number('Watcher box cut-off', 'Controller box cut-off', 'needs a box sensor on either board'),
    ],
    extra: watcherPanel,
  },
];

const DOMAIN = { number: 'number', select: 'select', switch: 'switch' };
const domainOf = (s) => s.domain || DOMAIN[s.kind];
const cards = new Map(); // test id -> { card, chip, rows: Map(name -> row) }
let alarms = null; // the "Alarms" text, null while it isn't known

function setSaved(row, ok) {
  showSaved(row.saved, ok);
  if (ok || !row.last) return;
  row.input.blur(); // or it would go on showing the change
  showEntity(row, row.last);
}

function numberControl(s, row) {
  const input = h('input', {
    type: 'number',
    'aria-label': s.label,
    onkeydown: (ev) => {
      if (ev.key === 'Enter') input.blur(); // saves, through the change event
    },
    onchange: async () => {
      const v = Number.parseFloat(input.value);
      const lo = Number.parseFloat(input.min);
      const hi = Number.parseFloat(input.max);
      if (Number.isNaN(v) || v < lo || v > hi) {
        row.saved.textContent = `${input.min}–${input.max}`;
        row.saved.className = 'saved err';
        return;
      }
      setSaved(row, await setNumber(s.name, v));
    },
  });
  row.input = input;
  row.unit = h('span', { class: 'unit' });
  return [input, row.unit];
}

function selectControl(s, row) {
  const input = h('select', {
    'aria-label': s.label,
    onchange: async () => setSaved(row, await setSelect(s.name, input.value)),
  });
  row.input = input;
  return [input];
}

function switchControl(s, row, test) {
  const input = h('input', {
    type: 'checkbox',
    'aria-label': s.label,
    onchange: async () => {
      if (test.enabled === s.name) refreshDisabled(test);
      setSaved(row, await setSwitch(s.name, input.checked));
    },
  });
  row.input = input;
  return [input];
}

function readingControl(s, row) {
  row.input = h('output', { 'aria-label': s.label, 'aria-live': 'polite' }, '–');
  return [row.input];
}

const CONTROLS = { number: numberControl, select: selectControl, switch: switchControl, reading: readingControl };

function settingRow(s, test) {
  const row = { kind: s.kind, saved: h('span', { class: 'saved', role: 'status' }) };
  const controls = CONTROLS[s.kind](s, row, test);
  row.el = h('div', { class: 'setting', hidden: true },
    h('span', { class: 'label lbl' }, s.label, s.help && tip(s.help)),
    s.about ? h('span', { class: 'hint' }, s.about) : null,
    h('span', { class: 'control' }, controls, row.saved));
  return row;
}

/** The other settings of a check that's turned off are greyed out. */
function refreshDisabled(test) {
  const c = cards.get(test.id);
  const off = test.enabled && c.rows.get(test.enabled)?.input.checked === false;
  for (const [name, row] of c.rows) {
    if (name !== test.enabled && row.kind !== 'reading') row.input.disabled = off;
  }
  refreshChip(test);
}

function buildCard(test) {
  const chip = h('span', { class: 'chip' }, '–');
  const rows = new Map(test.settings.map((s) => [s.name, settingRow(s, test)]));
  const card = h('div', { class: 'card', id: `test-${test.id}`, hidden: Boolean(test.optional) },
    h('div', { class: 'card-head' }, h('h3', {}, test.title), chip),
    h('p', { class: 'what' }, test.what),
    rows.size ? h('div', { class: 'settings' }, [...rows.values()].map((r) => r.el)) : null,
    test.extra ? test.extra() : null);
  cards.set(test.id, { card, chip, rows, faulty: false });
  return card;
}

function showNumber(row, e) {
  row.input.min = e.min_value;
  row.input.max = e.max_value;
  row.input.step = e.step;
  row.unit.textContent = e.uom || '';
  if (document.activeElement !== row.input) row.input.value = e.value;
}

function showSelect(row, e) {
  if (row.input.options.length !== (e.option || []).length) {
    fill(row.input, (e.option || []).map((o) => h('option', { value: o }, o)));
  }
  if (document.activeElement !== row.input) row.input.value = e.value;
}

function showEntity(row, e, s) {
  row.last = e;
  if (row.kind === 'reading') row.input.textContent = s.show(e.value);
  else if (row.kind === 'number') showNumber(row, e);
  else if (row.kind === 'select') showSelect(row, e);
  else if (document.activeElement !== row.input) row.input.checked = e.value === true;
}

const CHIPS = { ok: 'OK', off: 'Off', fault: 'Found a fault', unknown: '–' };

function setChip(chip, state) {
  chip.textContent = CHIPS[state];
  chip.className = `chip ${state}`;
}

function refreshChip(test) {
  const c = cards.get(test.id);
  let state = 'ok';
  if (alarms === null || c.faulty === null) state = 'unknown';
  else if (test.enabled && c.rows.get(test.enabled)?.input.checked === false) state = 'off';
  else if (c.faulty || test.fault?.test(alarms)) state = 'fault';
  setChip(c.chip, state);
}

async function refreshTest(test) {
  const c = cards.get(test.id);
  const found = await Promise.all(
    test.settings.map(async (s) => [s, await getEntity(domainOf(s), s.name, s.kind !== 'reading')]),
  );
  if (test.faultSensor) c.faulty = (await getEntity('binary_sensor', test.faultSensor))?.value ?? null;
  if (found.some(([, e]) => e === undefined)) { // no answer: leave the settings as they are
    refreshChip(test);
    return;
  }
  let any = false;
  for (const [s, e] of found) {
    const row = c.rows.get(s.name);
    row.el.hidden = !e;
    if (e) {
      any = true;
      showEntity(row, e, s);
    }
  }
  if (test.optional) c.card.hidden = !any;
  refreshDisabled(test);
}

/** The relay self-test card's status: the controller's "Self-test" summary. */
async function refreshProof() {
  const e = await getEntity('text_sensor', 'Self-test');
  const text = e && typeof e.value === 'string' ? e.value : '';
  let state = 'unknown';
  if (text) state = /^All OK/i.test(text) ? 'ok' : 'fault';
  setChip($('#proofchip'), state);
  $('#proofresult').textContent = text ? `Last result: ${text}` : '';
}

let visible = false;

export async function refreshTests() {
  if (!visible) return;
  alarms = (await getEntity('text_sensor', 'Alarms'))?.value ?? null;
  await Promise.all([refreshProof(), refreshWatcherLine(), ...TESTS.map(refreshTest)]);
}

/** Called when the Tests view is shown or hidden. */
export function showTests(on) {
  visible = on;
  if (on) refreshTests();
}

export function initTests() {
  const box = $('#testcards');
  for (const test of TESTS) box.append(buildCard(test));
  $('#trun').addEventListener('click', async () => {
    $('#tmsg').textContent = (await press('Run self-test')) ? 'Self-test started' : 'Couldn\'t start the self-test';
    setTimeout(refreshProof, 30000);
  });
  setInterval(refreshTests, REFRESH_EVERY);
  setInterval(() => {
    if (visible) for (const test of TESTS) if (test.live) refreshTest(test);
  }, RELAY_REFRESH_EVERY);
}
