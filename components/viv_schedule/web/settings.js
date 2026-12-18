// The Settings view: every other section of the controller's entities, one item each.

import { $ } from './dom.js';
import { entitiesIn, groups } from './live.js';
import { makeItem, syncList } from './lists.js';
import { syncRows } from './controls.js';

// Sections shown on their own views (Overview, Heaters, Aux relays), and the zones' and jobs'
// Home Assistant entities (the Zones and Jobs views show the zones and jobs themselves).
const ELSEWHERE = /^(Status|Heater \d+|Aux relays|Zone entities|Job entities)$/;
const OTHER = 'Other';
const TITLES = { Settings: 'General' };  // "Settings" inside Settings says nothing
const slug = (name) => name.toLowerCase().replaceAll(/[^a-z0-9]+/g, '-');

function sections() {
  const found = groups().filter((g) => !ELSEWHERE.test(g));
  if (entitiesIn('').length) found.push(OTHER);
  return found;
}

export function renderSettings(open) {
  syncList($('#settinglist'), sections().map((g) => [slug(g), g]),
    ([key]) => makeItem(`set-${key}`, `settings/${key}`, 'settings'),
    (item, [key, g]) => {
      const list = entitiesIn(g === OTHER ? '' : g);
      item.name.textContent = TITLES[g] || g;
      item.sub.textContent = list.map((e) => e.name).slice(0, 3).join(', ') + (list.length > 3 ? ', …' : '');
      item.setOpen(key === open);
      if (key !== open) return;
      if (!item.body.firstChild) item.body.append(document.createElement('div'));
      item.body.firstChild.className = 'settings';
      syncRows(item.body.firstChild, list, (e) => e.name);
    });
}
