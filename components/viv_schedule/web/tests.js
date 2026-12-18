// The Tests view: one card per check the controller runs on itself, with a short explanation,
// whether it has found anything, and its settings. Settings are the device's own entities
// (packages/controller/tests.yaml and friends), read and set through ESPHome's web server, and
// save as soon as they change. A setting the device doesn't have is left out, and so is a card
// with nothing to show (the box sensor, when it isn't fitted).

import { $, fill, h } from './dom.js';
import { getEntity, press, setNumber, setSelect, setSwitch } from './entities.js';
import { refreshWatcherLine, watcherPanel } from './watcher.js';

const REFRESH_EVERY = 15000;
const RELAY_REFRESH_EVERY = 2000; // the manual relay test's live readings

const number = (name, label, help) => ({ kind: 'number', name, label, help });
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
    what: 'Hold the SCRAM relay open or closed by hand to check it and its wiring. While it\'s held, every heater stays at 0 and the aux relays are open, and it goes back to automatic after 30 minutes. Held open, mains at the dimmer should read about 0; held closed, about 100 (120 on 60 Hz mains).',
    live: true,
    faultSensor: 'SCRAM relay fault',
    settings: [
      select('Manual relay test', 'SCRAM relay'),
      reading('Heater power (SCRAM closed)', 'Relay is', 'binary_sensor', (v) => (v ? 'Closed' : 'Open')),
      reading('Dimmer mains (zero-cross)', 'Mains at the dimmer', 'sensor',
        (v) => (typeof v === 'number' ? `${Math.round(v)} pulses a second` : 'No reading')),
    ],
  },
  {
    id: 'weld',
    title: 'Welded SCRAM relay',
    what: 'Mains still reaching the dimmer with the SCRAM relay open means its contacts have welded. Checked at every boot, after every trip, in the relay self-test and whenever nothing needs the relay.',
    faultSensor: 'SCRAM relay fault',
    settings: [
      select('Welded SCRAM relay', 'If it welds', 'Keeping on heating leaves the watcher\'s relay, if fitted, as the only cut-off until the relay is replaced.'),
    ],
  },
  {
    id: 'lamp',
    title: 'Lamp check',
    what: 'Finds a blown lamp or a dead dimmer channel from the heat. A heater at full power that isn\'t warming its zone is switched off for a few minutes; how the zone cools shows whether the lamp was doing anything.',
    fault: /Heater \d+ (gives no heat|can't reach)/,
    enabled: 'Lamp check',
    settings: [
      toggle('Lamp check', 'Check the lamps'),
      number('Lamp check: full power for', 'Watch a lamp at full power for', 'without its zone warming'),
      number('Lamp check: under target by', 'Only when the zone is under target by'),
      number('Lamp check: off for', 'Then switch it off for'),
      number('Lamp check: at most every', 'At most once per heater every'),
    ],
  },
  {
    id: 'runaway',
    title: 'Stuck-on dimmer channel',
    what: 'A zone that keeps warming while every heater on it is at 0 has a dimmer channel stuck on. SCRAM trips and cuts the power.',
    fault: /stuck on/,
    note: 'Trips SCRAM, so it can\'t be turned off.',
    settings: [
      number('Stuck-on check: heaters off for', 'Every heater at 0 for'),
      number('Stuck-on check: rise of', 'While the zone rises by'),
    ],
  },
  {
    id: 'stuck',
    title: 'Stuck probe',
    what: 'A probe whose reading doesn\'t move while its lamps\' output swings a long way is treated as failed, so a zone is never heated on a frozen number.',
    fault: /probe stuck/,
    settings: [number('Stuck probe check: unchanged for', 'Treat as failed after no change for')],
  },
  {
    id: 'lost',
    title: 'Lost probe',
    what: 'A probe that stops answering has its heaters set to 0 at once. If it\'s still gone after the delay, the response below applies. A probe no heater uses only raises an alarm.',
    fault: /probe not reporting/,
    settings: [
      number('Lost probe: respond after', 'Respond after'),
      select('Lost probe response', 'Then'),
    ],
  },
  {
    id: 'clock',
    title: 'Clock battery',
    what: 'When network time arrives, the controller checks whether its clock lost time while it was off. If it did, the clock battery is flat and schedules would run at the wrong time after a power cut.',
    faultSensor: 'Clock battery fault',
    settings: [],
  },
  {
    id: 'box',
    title: 'Controller box temperature',
    what: 'The box\'s own sensor runs the box fans, and trips SCRAM if the box itself gets too hot. The fans run whenever the sensor stops reading.',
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
    what: 'A separate small controller with its own relay. It listens to the probes and cuts power itself if a zone overheats, a probe goes silent or this controller stops polling. Its relay is checked in the relay self-test. This controller tells it what to watch over the wire between them.',
    fault: /Watcher/,
    settings: [
      toggle('Independent watcher fitted', 'Fitted'),
      number('Watcher box cut-off', 'Controller box cut-off', 'if the watcher has its own box sensor'),
    ],
    extra: watcherPanel,
  },
];

const DOMAIN = { number: 'number', select: 'select', switch: 'switch' };
const domainOf = (s) => s.domain || DOMAIN[s.kind];
const cards = new Map(); // test id -> { card, chip, rows: Map(name -> row) }
let alarms = '';

function setSaved(row, ok) {
  row.saved.textContent = ok ? 'Saved' : 'Not saved';
  row.saved.className = ok ? 'saved' : 'saved err';
  clearTimeout(row.timer);
  row.timer = setTimeout(() => { row.saved.textContent = ''; }, ok ? 2500 : 6000);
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
    h('span', { class: 'label' }, s.label),
    s.help ? h('span', { class: 'hint' }, s.help) : null,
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
    test.extra ? test.extra() : null,
    test.note ? h('p', { class: 'note' }, test.note) : null);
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
  if (row.kind === 'reading') row.input.textContent = s.show(e.value);
  else if (row.kind === 'number') showNumber(row, e);
  else if (row.kind === 'select') showSelect(row, e);
  else if (document.activeElement !== row.input) row.input.checked = e.value === true;
}

function refreshChip(test) {
  const c = cards.get(test.id);
  const off = test.enabled && c.rows.get(test.enabled)?.input.checked === false;
  const faulty = c.faulty || (test.fault && test.fault.test(alarms));
  let text = 'OK';
  let cls = 'chip ok';
  if (off) {
    text = 'Off';
    cls = 'chip off';
  } else if (faulty) {
    text = 'Found a fault';
    cls = 'chip fault';
  }
  c.chip.textContent = text;
  c.chip.className = cls;
}

async function refreshTest(test) {
  const c = cards.get(test.id);
  const found = await Promise.all(
    test.settings.map(async (s) => [s, await getEntity(domainOf(s), s.name, s.kind !== 'reading')]),
  );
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
  if (test.faultSensor) c.faulty = (await getEntity('binary_sensor', test.faultSensor))?.value === true;
  refreshDisabled(test);
}

/** The relay self-test card's status: the controller's "Self-test" summary. */
async function refreshProof() {
  const e = await getEntity('text_sensor', 'Self-test');
  const text = e && typeof e.value === 'string' ? e.value : '';
  const chip = $('#proofchip');
  const ok = !text || /^All OK/i.test(text);
  chip.textContent = ok ? 'OK' : 'Found a fault';
  chip.className = ok ? 'chip ok' : 'chip fault';
  $('#proofresult').textContent = text ? `Last result: ${text}` : '';
}

let visible = false;

export async function refreshTests() {
  if (!visible) return;
  alarms = (await getEntity('text_sensor', 'Alarms'))?.value || '';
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
