// The independent watcher, on the Tests view's watcher card: how it is, whether it has the
// latest settings, and the probes it watches (one item per zone, by name) with each one's cut-off.
// What it watches is worked out by the controller (every zone a dimmer heats) and sent to the
// watcher; only the cut-offs are set here (/api/watcher).

import { postForm } from './api.js';
import { $, fill, h, icon, tip } from './dom.js';
import { getEntity } from './entities.js';
import { makeItem, syncList } from './lists.js';
import { app } from './state.js';

let hooks = { reload: () => {} };

const fmt = (v) => (typeof v === 'number' ? `${v.toFixed(1)} °C` : '–');

const SYNC_TEXT = {
  in_step: ['Up to date', 'ok'],
  waiting: ['Waiting for the watcher to take them', ''],
  unreachable: ['No answer from the watcher', 'err'],
  off: ['Not sent: the watcher isn\'t fitted', ''],
  none: ['Not sent: this build has no link to the watcher', ''],
};

const WIRE_FAULT = {
  silent: 'nothing arrives on pin 18. A watcher on this version\'s firmware sends something there every few seconds even if it hears nothing, so the fault is between its pin 10 and pin 18, or it isn\'t running',
  garbled: 'something arrives on pin 18, but nothing valid: a poor connection from its pin 10, or firmware that doesn\'t match',
  deaf: 'pin 18 works, but nothing reaches the watcher from pin 42. The fault is between pin 42 and its pin 7',
};

/** How the controller and the watcher are talking: [text, class]. */
function linkText(w) {
  if (!w.fitted || !w.wire) return ['–', ''];
  const fault = WIRE_FAULT[w.wire];
  if (!fault) return w.wire === 'ok' ? ['Wire', 'ok'] : ['Starting', ''];
  return w.wifi ? [`Wi-Fi, because the wire is down: ${fault}`, 'warn'] : [`Down, and no answer over Wi-Fi. The wire: ${fault}`, 'err'];
}

function heard(age) {
  if (typeof age !== 'number') return 'not heard yet';
  return age < 120 ? `heard ${age} s ago` : `heard ${Math.round(age / 60)} min ago`;
}

/** `callbacks.reload`: reads the device's state again (after a change). */
export function initWatcher(callbacks) {
  hooks = callbacks;
}

/** The card's own part, made once (tests.js puts it in the card). */
export function watcherPanel() {
  const row = (label, id, help) => h('div', { class: 'setting' },
    h('span', { class: 'label lbl' }, label, tip(help)),
    h('span', { class: 'control value', id }));
  return h('div', { class: 'watcher', id: 'watcher' },
    h('div', { class: 'settings wstatus' },
      row('State', 'wstate', 'What the watcher says it\'s doing.'),
      row('Allows heating', 'wallows', 'Whether the watcher is letting the power through now.'),
      row('Settings', 'wsync', 'Whether the watcher has been given the latest list of probes and cut-offs.'),
      row('Link', 'wlink', 'How this controller talks to the watcher: by its wire, or by Wi-Fi if the wire fails.')),
    h('div', { class: 'btns' },
      h('span', { class: 'msg', id: 'wmsg', role: 'status' }),
      h('span', { class: 'sp' }),
      h('button', { class: 'btn', id: 'wreset', onclick: resetWatcher }, icon('reset'), 'Reset watcher')),
    h('h4', { class: 'lbl' }, 'Watched zones', tip('The watcher looks after every zone that has a dimmer, and nothing else. If a probe is taken off the list, it keeps watching it for 15 more minutes, in case that was a mistake.')),
    h('p', { class: 'note', id: 'wnone', hidden: true },
      'Nothing heats a zone, so there\'s nothing to watch, and the watcher lets the power through.'),
    h('ul', { class: 'items', id: 'wzones', 'aria-label': 'Watched zones' }),
    h('p', { class: 'note', id: 'wheld', hidden: true }));
}

async function resetWatcher() {
  const msg = $('#wmsg');
  const { ok, data } = await postForm('/api/watcher', { op: 'reset' });
  msg.textContent = ok ? 'Reset sent' : data.error || 'Not sent';
  msg.className = ok ? 'msg ok' : 'msg err';
  if (ok) hooks.reload();
}

async function saveCut(item, z, value) {
  if (item.input.validity.badInput) return;
  const { ok, data } = await postForm('/api/watcher', { op: 'cut', zone: z.id, cut: value });
  item.msg.textContent = ok ? 'Saved' : data.error || 'Not saved';
  item.msg.className = ok ? 'msg ok' : 'msg err';
  if (ok) hooks.reload();
}

function makeZone(z) {
  const item = makeItem(`wz-${z.id}`, `tests/test-watcher/${z.id}`, 'tests/test-watcher');
  item.input = h('input', {
    type: 'number',
    step: 0.5,
    'aria-label': `Watcher cut-off for ${z.name}`,
    onkeydown: (ev) => {
      if (ev.key === 'Enter') item.input.blur();
    },
    onchange: () => saveCut(item, item.zone, item.input.value),
  });
  item.msg = h('span', { class: 'msg', role: 'status' });
  item.def = h('span', { class: 'hint' });
  item.help = tip('');
  item.useDefault = h('button', {
    class: 'btn',
    onclick: () => {
      item.input.value = '';
      saveCut(item, item.zone, '');
    },
  }, 'Use the default');
  item.read = h('span', { class: 'control value' });
  item.body.append(h('div', { class: 'settings' },
    h('div', { class: 'setting' },
      h('span', { class: 'label lbl' }, 'Cut-off', item.help),
      item.def,
      h('span', { class: 'control' }, item.input, h('span', { class: 'unit' }, '°C'))),
    h('div', { class: 'setting' }, h('span', { class: 'label' }, 'Watcher reads'), item.read)),
  h('div', { class: 'btns' }, item.msg, h('span', { class: 'sp' }), item.useDefault));
  return item;
}

function updateZone(item, z, open, w) {
  item.zone = z;
  item.name.textContent = z.name;
  item.sub.textContent = `cut-off ${fmt(z.cut_off)}${z.own ? '' : ' (default)'} · ${z.probes.map((p) => (typeof p.temp === 'number' ? fmt(p.temp) : heard(p.age))).join(', ')}`;
  item.setOpen(String(z.id) === open);
  item.input.min = w.cut_off_min;
  item.input.max = w.cut_off_max;
  item.input.placeholder = String(z.default);
  if (document.activeElement !== item.input) item.input.value = z.own ? String(z.cut_off) : '';
  item.def.textContent = `default ${fmt(z.default)}`;
  item.help.dataset.tip = `The watcher cuts the power when any of this zone's probes gets this hot. The default is 2 °C above where this controller would cut it. It must be above the zone's max (${fmt(z.max)}) and at most ${w.cut_off_max} °C.`;
  item.useDefault.disabled = !z.own;
  fill(item.read, z.probes.map((p) => h('span', { class: 'wread' }, probeText(z, p))));
}

/** What the watcher last read from one probe, and its cut-off there if that isn't the zone's yet. */
function probeText(z, p) {
  const which = z.probes.length > 1 ? `Probe ${p.address}: ` : '';
  const applied = typeof p.applied === 'number' && p.applied !== z.cut_off ? `, cut-off there ${fmt(p.applied)}` : '';
  return `${which}${fmt(p.temp)}, ${heard(p.age)}${applied}`;
}

function syncText(w) {
  const [text, cls] = SYNC_TEXT[w.sync] || SYNC_TEXT.waiting;
  return [text + (w.behind ? ' (for over 10 minutes)' : ''), cls];
}

/** Brings the card up to date from /api/state; `open`: the zone item open (its id), or ''. */
export function renderWatcher(open) {
  const w = app.state?.watcher;
  const panel = $('#watcher');
  if (!w || !panel) return;
  $('#wstate').textContent = w.state || (w.fitted ? 'Not known' : 'Not fitted');
  const [text, cls] = syncText(w);
  $('#wsync').textContent = text;
  $('#wsync').className = `control value ${cls}`;
  const [link, linkClass] = linkText(w);
  $('#wlink').textContent = link;
  $('#wlink').className = `control value ${linkClass}`;
  $('#wreset').disabled = !w.fitted || w.sync === 'none';
  const zones = w.zones || [];
  $('#wnone').hidden = zones.length > 0;
  syncList($('#wzones'), zones.map((z) => [String(z.id), z]), ([, z]) => makeZone(z), (item, [, z]) => updateZone(item, z, open, w));
  const held = w.held || [];
  $('#wheld').hidden = held.length === 0;
  const names = held.map((p) => p.name + ' (probe ' + p.address + ')').join(', ');
  fill($('#wheld'), held.length ? 'Still watching for a few minutes after they were dropped: ' + names + '.' : '');
}

/** "Allows heating": the line the controller itself acts on. */
export async function refreshWatcherLine() {
  const e = await getEntity('binary_sensor', 'Watcher allows heating');
  const el = $('#wallows');
  if (!el) return;
  const on = e?.value === true;
  let text = '–';
  if (e) text = on ? 'Yes' : 'No';
  el.textContent = text;
  el.className = on ? 'control value ok' : 'control value';
}
