// The Heaters and Aux relays views: one item per heater or relay, opening to its settings.
// Their number is fixed by the board (dimmer channels and relays), so there's no Add or Remove.

import { $, h } from './dom.js';
import { entitiesIn, entity } from './live.js';
import { makeItem, syncList } from './lists.js';
import { shortLabel, syncRows } from './controls.js';
import { setSwitch } from './entities.js';
import { jobsUsing } from './jobs.js';
import { app } from './state.js';

const LINK = /^Heater \d+ linked to zone (\d+)$/;
const value = (domain, name) => entity(domain, name)?.value;

function zoneName(n) {
  return app.state?.zones[n - 1]?.name || `Zone ${n}`;
}

/** The zones a heater heats, as tick boxes named after the zones (its "linked to zone N" switches). */
function linksRow(box, links) {
  let row = box.querySelector('.links');
  if (!row) {
    row = h('div', { class: 'setting links' }, h('span', { class: 'label' }, 'Heats'), h('span', { class: 'control days' }));
    box.prepend(row);
  }
  const control = row.querySelector('.control');
  for (const e of links) {
    const n = Number(LINK.exec(e.name)[1]);
    let input = control.querySelector(`input[data-zone="${n}"]`);
    if (!input) {
      input = h('input', { type: 'checkbox', dataset: { zone: n }, onchange: () => setSwitch(e.name, input.checked) });
      control.append(h('label', {}, input, h('span', {}, zoneName(n))));
    }
    input.checked = e.value === true;
  }
}

function heaterSummary(i, ht) {
  const n = i + 1;
  const out = typeof ht.output === 'number' ? `${ht.output.toFixed(0)} %` : '–';
  const mode = value('select', `Heater ${n} mode`);
  const heats = entitiesIn(`Heater ${n}`).filter((e) => LINK.test(e.name) && e.value === true)
    .map((e) => zoneName(Number(LINK.exec(e.name)[1])));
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
      item.name.textContent = ht.name;
      item.sub.textContent = heaterSummary(i, ht);
      item.extra.replaceChildren(faults(`Heater ${key}`, ['lamp or dimmer fault', "can't reach target", 'has no zone linked']) || '');
      item.setOpen(key === open);
      if (key !== open) return;
      const all = entitiesIn(`Heater ${key}`);
      const box = item.body.querySelector('.settings') || item.body.appendChild(h('div', { class: 'settings' }));
      linksRow(box, all.filter((e) => LINK.test(e.name)));
      const rows = box.querySelector('.rows') || box.appendChild(h('div', { class: 'rows' }));
      syncRows(rows, all.filter((e) => !LINK.test(e.name)), shortLabel(`Heater ${key}`));
    });
  return items;
}

function auxSummary(r, n) {
  const mode = value('select', `Aux ${n} mode`);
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
      item.name.textContent = r.name;
      item.sub.textContent = auxSummary(r, key);
      item.setOpen(key === open);
      if (key !== open) return;
      const box = item.body.querySelector('.settings') || item.body.appendChild(h('div', { class: 'settings' }));
      syncRows(box, entitiesIn('Aux relays').filter((e) => e.name.startsWith(`Aux ${key} `)), shortLabel(`Aux ${key}`));
      const use = item.body.querySelector('.note') || item.body.appendChild(h('p', { class: 'note' }));
      use.textContent = `Switched on ${r.count} times, ${r.hours === null ? '–' : r.hours.toFixed(1)} h on in all.`;
    });
}
