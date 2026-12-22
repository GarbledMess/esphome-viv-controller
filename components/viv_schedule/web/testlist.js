// The Tests view as a list: each check's card becomes an item that opens to its settings
// (#tests/<card id>), with a sentence on what it does and the rest under a "?". The cards themselves are built by tests.js and selftest.js.

import { $, h, tip } from './dom.js';
import { go } from './tabs.js';

const firstSentence = (text) => (/^[^.]*\./.exec(text) || [''])[0];

function collapse(card) {
  const head = card.querySelector(':scope > .card-head');
  const title = head.querySelector('h3');
  const what = card.querySelector(':scope > p.what');
  const about = what.textContent;
  what.remove();
  const body = h('div', { class: 'item-body', id: `${card.id}-body`, hidden: true });
  body.append(...[...card.children].filter((c) => c !== head));
  const toggle = h('button', {
    class: 'item-toggle',
    'aria-expanded': 'false',
    'aria-controls': body.id,
    onclick: () => go(toggle.getAttribute('aria-expanded') === 'true' ? 'tests' : `tests/${card.id}`),
  }, h('span', { class: 'item-name' }, title.textContent),
  h('span', { class: 'item-sub' }, firstSentence(about)));
  title.replaceWith(toggle, tip(about));
  head.className = 'item-head';
  card.classList.replace('card', 'item');
  card.append(body);
}

/** Turns the Tests view's cards into list items. */
export function initTestList() {
  for (const card of document.querySelectorAll('#testcards > .card')) collapse(card);
}

/** Opens the check `id` (and closes the others); none if `id` is blank. */
export function openTest(id) {
  for (const item of document.querySelectorAll('#testcards > .item')) {
    const open = item.id === id;
    item.querySelector('.item-toggle').setAttribute('aria-expanded', open ? 'true' : 'false');
    $(`#${item.id}-body`).hidden = !open;
    item.classList.toggle('open', open);
  }
}
