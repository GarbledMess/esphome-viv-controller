// The controller's entities and log, live from ESPHome's event stream (/events): every entity in
// full when the page connects, then each change as it happens. Which section of the page each is
// in comes from the controller (/api/sections, set when the firmware was built): ESPHome's own
// sorting groups only if it hasn't any (from ESPHome 2026.12 those aren't made at all).

import { getJson } from './api.js';

const entities = new Map();  // "domain/name" -> the entity's JSON, merged
const groupOrder = new Map();  // section name -> weight (ESPHome's sorting groups)
let sections = [];  // [{name, entities: [names]}], in page order (/api/sections)
const listeners = new Set();
const logListeners = new Set();
let pending = false;

function changed() {
  if (pending) return;
  pending = true;
  setTimeout(() => {
    pending = false;
    for (const f of listeners) f();
  }, 150);
}

function onState(ev) {
  const e = JSON.parse(ev.data);
  const slash = e.id.indexOf('/');
  const base = { domain: e.id.slice(0, slash), name: e.id.slice(slash + 1) };
  entities.set(e.id, { ...base, ...entities.get(e.id), ...e });
  changed();
}

function onGroup(ev) {
  const g = JSON.parse(ev.data);
  groupOrder.set(g.name, g.sorting_weight);
  changed();
}

async function loadSections() {
  try {
    sections = await getJson('/api/sections');
    changed();
  } catch {
    sections = [];  // older firmware: ESPHome's sorting groups
  }
}

/** Opens the stream, and reads the page's sections. */
export function startLive() {
  loadSections();
  const source = new EventSource('/events');
  source.addEventListener('state', onState);
  source.addEventListener('sorting_group', onGroup);
  source.addEventListener('log', (ev) => {
    for (const f of logListeners) f(ev.data);
  });
}

/** Calls `f` (at most every 150 ms) whenever an entity or section arrives or changes. */
export const onEntities = (f) => listeners.add(f);
/** Calls `f` with each log line. */
export const onLog = (f) => logListeners.add(f);

/** Takes an entity's JSON from a GET (e.g. after changing it), as if it came from the stream. */
export function updateEntity(e) {
  if (e?.id) onState({ data: JSON.stringify(e) });
}

const weight = (e) => e.sorting_weight ?? 0;

/** The entities of a section, in its order ("" for those in none). */
export function entitiesIn(group) {
  if (sections.length) {
    if (group) return entitiesNamed(sections.find((x) => x.name === group)?.entities);
    const placed = new Set(sections.flatMap((x) => x.entities));
    return [...entities.values()].filter((e) => !placed.has(e.name));
  }
  return [...entities.values()].filter((e) => (e.sorting_group || '') === group).sort((a, b) => weight(a) - weight(b));
}

/** The entities with these names, in this order (any that haven't arrived yet are left out). */
export function entitiesNamed(names) {
  const byName = new Map([...entities.values()].map((e) => [e.name, e]));
  return (names || []).map((n) => byName.get(n)).filter(Boolean);
}

/** The sections, in their order. */
export function groups() {
  if (sections.length) return sections.map((x) => x.name);
  return [...groupOrder.entries()].sort((a, b) => a[1] - b[1]).map(([name]) => name);
}

/** One entity, or undefined. */
export const entity = (domain, name) => entities.get(`${domain}/${name}`);
