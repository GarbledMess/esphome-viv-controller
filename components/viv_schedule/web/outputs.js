// The Dimmers and Relays views: one item per dimmer or relay, opening to its settings, its
// name first. Their number is fixed by the board (dimmer channels and relays), so there's no Add
// or Remove. Each keeps its fixed name ("Dimmer 2") for its entities; the name it's given is
// what's shown.

import { postForm } from './api.js';
import { $, fill, h, tip } from './dom.js';
import { entitiesIn, entity } from './live.js';
import { makeItem, syncList } from './lists.js';
import { shortLabel, syncRows } from './controls.js';
import { jobsUsing } from './jobs.js';
import { nameRow, showName } from './names.js';
import { app, isRelay, relayNumber } from './state.js';

/** What each setting is, by the end of its entity's name. */
const DIMMER_TIPS = {
  mode: 'Off: no heat. Auto: holds its zones at their targets. Manual: stays at the output you set below.',
  'manual output': 'How hard the lamp works in Manual mode. Zone limits and SCRAM still apply.',
  output: 'How much of the lamp\'s full power it\'s getting now.',
  'regulated temperature': 'The temperature it\'s working from, taken from its zones.',
  'regulates on': 'If it heats more than one zone, which of them it follows.',
  'autotune running': 'It\'s learning how this lamp warms its zones, by turning it up and down for a while. It does this by itself.',
  'retune now': 'Learn again how the lamp warms its zones. Only needed if you\'ve changed the lamp and don\'t want to wait for it to notice.',
  'PID Kp': 'How strongly it reacts to being off target. Set by itself when it tunes: best left alone.',
  'PID Ki': 'How quickly it corrects a small, lasting error. Set by itself when it tunes: best left alone.',
  'PID error': 'How far it is from its target now.',
  'lamp or channel fault': 'The lamp gives no heat (blown or unplugged), or the dimmer is stuck on.',
  "can't reach target": 'The lamp works, but at full power it still can\'t get its zone up to the target.',
  'has no zone linked': 'It\'s switched on but has nothing to heat, so it stays off. Tick a zone under Heats.',
};
const RELAY_TIPS = {
  mode: 'Off or On: stays that way. Jobs: your jobs switch it.',
  state: 'Whether the relay is on now. It\'s always off while SCRAM has tripped.',
};

const value = (domain, name) => entity(domain, name)?.value;

/** Dimmer i heats exactly the zones ticked in its row (POST /api/links, by zone id). */
async function saveLinks(i, control, status) {
  const ids = [...control.querySelectorAll('input:checked')].map((x) => x.dataset.zone);
  const { ok, data } = await postForm('/api/links', { heater: i + 1, zones: ids.join(',') });
  if (ok) app.state.heaters[i].links = ids.map(Number);  // until the next state shows it
  status.textContent = ok ? 'Saved' : data.error || 'Not saved';
  status.className = ok ? 'saved' : 'saved err';
  setTimeout(() => { status.textContent = ''; }, 2500);
}

/** The zones a dimmer heats: a tick box per zone, by name, from the zone list. */
function linksRow(box, ht, i) {
  let row = box.querySelector('.links');
  if (!row) {
    row = h('div', { class: 'setting links' }, h('span', { class: 'label lbl' }, 'Heats', tip('The zones this dimmer\'s lamp warms. It works to keep all of them right.')),
      h('span', { class: 'control' }, h('span', { class: 'days' }), h('span', { class: 'saved', role: 'status' })));
    box.prepend(row);
  }
  const control = row.querySelector('.days');
  const status = row.querySelector('.saved');
  const shown = [...control.querySelectorAll('input')].map((x) => `${x.dataset.zone}:${x.nextSibling.textContent}`);
  const wanted = app.state.zones.map((z) => `${z.id}:${z.name}`);
  if (shown.join('\n') !== wanted.join('\n')) {
    fill(control, app.state.zones.map((z) => h('label', {},
      h('input', { type: 'checkbox', dataset: { zone: z.id }, onchange: () => saveLinks(i, control, status) }),
      h('span', {}, z.name))));
  }
  if (!app.state.zones.length) fill(control, h('span', { class: 'msg' }, 'No zones yet: add them under Zones'));
  for (const input of control.querySelectorAll('input')) {
    if (document.activeElement !== input) input.checked = (ht.links || []).includes(Number(input.dataset.zone));
  }
}

/** The Name row at the top of a dimmer's or relay's settings: blank until it's given one. */
function nameField(box, id, kind, n, it) {
  let row = box.querySelector('.setting.name');
  if (!row) {
    row = nameRow(id, kind, n, (name) => { it.label = name || it.name; });
    box.prepend(row);
  }
  showName(row, it.label && it.label !== it.name ? it.label : '', it.name);
}

/** The names of the zones dimmer `ht` heats. */
function heatsNames(ht) {
  return app.state.zones.filter((z) => (ht.links || []).includes(z.id)).map((z) => z.name);
}

/** What a dimmer's or relay's entities' names start with: "Dimmer 2", or the name it had when the
 *  firmware was built (Home Assistant's entities are named after it then). */
const prefixOf = (it, own) => it.entity || own;

function dimmerSummary(ht) {
  const out = typeof ht.output === 'number' ? `${ht.output.toFixed(0)} %` : '–';
  const mode = value('select', `${prefixOf(ht, ht.name)} mode`);
  const heats = heatsNames(ht);
  return [out, mode, heats.length ? `heats ${heats.join(', ')}` : 'heats no zone'].filter(Boolean).join(' · ');
}

function faults(prefix, names) {
  const found = names.filter((what) => value('binary_sensor', `${prefix} ${what}`) === true);
  return found.length ? h('span', { class: 'chip fault' }, found[0]) : null;
}

export function renderDimmers(open) {
  if (!app.state) return;
  const items = syncList($('#dimmerlist'), app.state.heaters.map((ht, i) => [String(i + 1), ht, i]),
    ([key]) => makeItem(`dimmer-${key}`, `dimmers/${key}`, 'dimmers'),
    (item, [key, ht, i]) => {
      item.name.textContent = ht.label || ht.name;
      item.sub.textContent = dimmerSummary(ht);
      const prefix = prefixOf(ht, ht.name);
      item.extra.replaceChildren(faults(prefix, ['lamp or channel fault', "can't reach target", 'has no zone linked']) || '');
      item.setOpen(key === open);
      if (key !== open) return;
      const box = item.body.querySelector('.settings') || item.body.appendChild(h('div', { class: 'settings' }));
      linksRow(box, ht, i);
      nameField(box, `dimmer-${key}-name`, 'dimmer', i + 1, ht);
      const rows = box.querySelector('.rows') || box.appendChild(h('div', { class: 'rows' }));
      syncRows(rows, entitiesIn(`Dimmer ${key}`), shortLabel(prefix), DIMMER_TIPS);  // its section, in its order
    });
  return items;
}

function relaySummary(r, n) {
  const mode = value('select', `${prefixOf(r, r.name)} mode`);
  const used = jobsUsing(`relay${n}`);
  return [r.on ? 'On' : 'Off', mode && `mode ${mode}`, used.length ? `used by ${used.join(', ')}` : 'no job uses it']
    .filter(Boolean).join(' · ');
}

export function renderRelays(open) {
  if (!app.state) return;
  const relays = app.state.relays.map((r, i) => [r, i]).filter(([r]) => isRelay(r));
  syncList($('#relaylist'), relays.map(([r]) => [relayNumber(r), r]),
    ([key]) => makeItem(`relay-${key}`, `relays/${key}`, 'relays'),
    (item, [key, r]) => {
      item.name.textContent = r.label || r.name;
      item.sub.textContent = relaySummary(r, key);
      item.setOpen(key === open);
      if (key !== open) return;
      const box = item.body.querySelector('.settings') || item.body.appendChild(h('div', { class: 'settings' }));
      nameField(box, `relay-${key}-name`, 'relay', app.state.relays.indexOf(r) + 1, r);
      const rows = box.querySelector('.rows') || box.appendChild(h('div', { class: 'rows' }));
      const mine = new Set(r.entities || []);
      syncRows(rows, entitiesIn('Relays').filter((e) => mine.has(e.name)), shortLabel(prefixOf(r, r.name)), RELAY_TIPS);
      const use = item.body.querySelector('.note') || item.body.appendChild(h('p', { class: 'note' }));
      use.textContent = `Switched on ${r.count} times, and on for ${r.hours === null ? '–' : r.hours.toFixed(1)} hours in all.`;
    });
}
