// The controller's entities and log, live from ESPHome's event stream (/events): every entity in
// full when the page connects, then each change as it happens.

const entities = new Map();  // "domain/name" -> the entity's JSON, merged
const groupOrder = new Map();  // section name -> weight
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

/** Opens the stream. */
export function startLive() {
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

/** The entities of a section of ESPHome's page, in its order ("" for those in none). */
export function entitiesIn(group) {
  return [...entities.values()].filter((e) => (e.sorting_group || '') === group).sort((a, b) => weight(a) - weight(b));
}

/** The sections, in their order. */
export const groups = () => [...groupOrder.entries()].sort((a, b) => a[1] - b[1]).map(([name]) => name);

/** One entity, or undefined. */
export const entity = (domain, name) => entities.get(`${domain}/${name}`);
