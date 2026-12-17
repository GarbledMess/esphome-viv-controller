// Lists of items that open to show more (zones, heaters, aux relays, settings, tests): one open at a
// time, each with its own #address. Items are kept and updated in place, so typing isn't lost.

import { h } from './dom.js';
import { go } from './tabs.js';

/** A list item: a toggle (name and a summary line), room for controls beside it, and a body. */
export function makeItem(id, href, parentHref) {
  const name = h('span', { class: 'item-name' });
  const sub = h('span', { class: 'item-sub' });
  const extra = h('span', { class: 'item-extra' });
  const body = h('div', { class: 'item-body', id: `${id}-body`, hidden: true });
  const toggle = h('button', {
    class: 'item-toggle',
    'aria-expanded': 'false',
    'aria-controls': body.id,
    onclick: () => go(toggle.getAttribute('aria-expanded') === 'true' ? parentHref : href),
  }, name, sub);
  const li = h('li', { class: 'item', id }, h('div', { class: 'item-head' }, toggle, extra), body);
  return {
    li, name, sub, extra, body,
    setOpen(open) {
      toggle.setAttribute('aria-expanded', open ? 'true' : 'false');
      body.hidden = !open;
      li.classList.toggle('open', open);
    },
  };
}

/** Makes `list` hold one item per entry, in order: `make(entry)` builds a new one, `update(item,
 *  entry)` refreshes it. Entries are [key, …]. Returns the items by key. */
export function syncList(list, entries, make, update) {
  const items = list.items || new Map();
  list.items = items;
  const keys = new Set(entries.map((e) => e[0]));
  for (const [key, item] of items) {
    if (!keys.has(key)) {
      item.li.remove();
      items.delete(key);
    }
  }
  entries.forEach((entry, i) => {
    if (!items.has(entry[0])) items.set(entry[0], make(entry));
    const item = items.get(entry[0]);
    update(item, entry);
    if (list.children[i] !== item.li) list.insertBefore(item.li, list.children[i] || null);
  });
  return items;
}
