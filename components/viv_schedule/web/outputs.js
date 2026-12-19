// The Heaters and Aux relays views: one item per heater or relay, opening to its settings, its
// name first. Their number is fixed by the board (dimmer channels and relays), so there's no Add
// or Remove. Each keeps its fixed name ("Heater 2") for its entities; the name it's given is
// what's shown.

import { postForm } from './api.js';
import { $, fill, h } from './dom.js';
import { entitiesIn, entity } from './live.js';
import { makeItem, syncList } from './lists.js';
import { shortLabel, syncRows } from './controls.js';
import { jobsUsing } from './jobs.js';
import { nameRow, showName } from './names.js';
import { app } from './state.js';

const value = (domain, name) => entity(domain, name)?.value;

/** Heater i heats exactly the zones ticked in its row (POST /api/links, by zone id). */
async function saveLinks(i, control, status) {
  const ids = [...control.querySelectorAll('input:checked')].map((x) => x.dataset.zone);
  const { ok, data } = await postForm('/api/links', { heater: i + 1, zones: ids.join(',') });
  if (ok) app.state.heaters[i].links = ids.map(Number);  // until the next state shows it
  status.textContent = ok ? 'Saved' : data.error || 'Not saved';
  status.className = ok ? 'saved' : 'saved err';
  setTimeout(() => { status.textContent = ''; }, 2500);
}

/** The zones a heater heats: a tick box per zone, by name, from the zone list. */
function linksRow(box, ht, i) {
  let row = box.querySelector('.links');
  if (!row) {
    row = h('div', { class: 'setting links' }, h('span', { class: 'label' }, 'Heats'),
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

/** The Name row at the top of a heater's or relay's settings: blank until it's given one. */
function nameField(box, id, kind, n, it) {
  let row = box.querySelector('.setting.name');
  if (!row) {
    row = nameRow(id, kind, n, (name) => { it.label = name || it.name; });
    box.prepend(row);
  }
  showName(row, it.label && it.label !== it.name ? it.label : '', it.name);
}

/** The names of the zones heater `ht` heats. */
function heatsNames(ht) {
  return app.state.zones.filter((z) => (ht.links || []).includes(z.id)).map((z) => z.name);
}

/** What a heater's or relay's entities' names start with: "Heater 2", or the name it had when the
 *  firmware was built (Home Assistant's entities are named after it then). */
const prefixOf = (it, own) => it.entity || own;

function heaterSummary(ht) {
  const out = typeof ht.output === 'number' ? `${ht.output.toFixed(0)} %` : '–';
  const mode = value('select', `${prefixOf(ht, ht.name)} mode`);
  const heats = heatsNames(ht);
  return [out, mode, heats.length ? `heats ${heats.join(', ')}` : 'heats no zone'].filter(Boolean).join(' · ');
}

function faults(prefix, names) {
  const found = names.filter((what) => value('binary_sensor', `${prefix} ${what}`) === true);
  return found.length ? h('span', { class: 'chip fault' }, found[0]) : null;
}

export function renderHeaters(open) {
  if (!app.state) return;
  const items = syncList($('#heaterlist'), app.state.heaters.map((ht, i) => [String(i + 1), ht, i]),
    ([key]) => makeItem(`heater-${key}`, `heaters/${key}`, 'heaters'),
    (item, [key, ht, i]) => {
      item.name.textContent = ht.label || ht.name;
      item.sub.textContent = heaterSummary(ht);
      const prefix = prefixOf(ht, ht.name);
      item.extra.replaceChildren(faults(prefix, ['lamp or dimmer fault', "can't reach target", 'has no zone linked']) || '');
      item.setOpen(key === open);
      if (key !== open) return;
      const box = item.body.querySelector('.settings') || item.body.appendChild(h('div', { class: 'settings' }));
      linksRow(box, ht, i);
      nameField(box, `heater-${key}-name`, 'heater', i + 1, ht);
      const rows = box.querySelector('.rows') || box.appendChild(h('div', { class: 'rows' }));
      syncRows(rows, entitiesIn(`Heater ${key}`), shortLabel(prefix));  // its section, in its order
    });
  return items;
}

function auxSummary(r, n) {
  const mode = value('select', `${prefixOf(r, r.name)} mode`);
  const used = jobsUsing(`aux${n}`);
  return [r.on ? 'On' : 'Off', mode && `mode ${mode}`, used.length ? `used by ${used.join(', ')}` : 'no job uses it']
    .filter(Boolean).join(' · ');
}

export function renderAux(open) {
  if (!app.state) return;
  const relays = app.state.relays.map((r, i) => [r, i]).filter(([r]) => /^Aux \d+$/.test(r.name));
  syncList($('#auxlist'), relays.map(([r]) => [r.name.slice(4), r]),
    ([key]) => makeItem(`aux-${key}`, `aux/${key}`, 'aux'),
    (item, [key, r]) => {
      item.name.textContent = r.label || r.name;
      item.sub.textContent = auxSummary(r, key);
      item.setOpen(key === open);
      if (key !== open) return;
      const box = item.body.querySelector('.settings') || item.body.appendChild(h('div', { class: 'settings' }));
      nameField(box, `aux-${key}-name`, 'relay', app.state.relays.indexOf(r) + 1, r);
      const rows = box.querySelector('.rows') || box.appendChild(h('div', { class: 'rows' }));
      const mine = new Set(r.entities || []);
      syncRows(rows, entitiesIn('Aux relays').filter((e) => mine.has(e.name)), shortLabel(prefixOf(r, r.name)));
      const use = item.body.querySelector('.note') || item.body.appendChild(h('p', { class: 'note' }));
      use.textContent = `Switched on ${r.count} times, ${r.hours === null ? '–' : r.hours.toFixed(1)} h on in all.`;
    });
}
