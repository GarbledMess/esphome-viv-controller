// Small DOM helpers: the page builds its elements with these, never from HTML strings.

export const $ = (selector) => document.querySelector(selector);
export const $$ = (selector) => [...document.querySelectorAll(selector)];

const isEmpty = (x) => x === null || x === undefined || x === false;

function append(el, children) {
  for (const child of children.flat(Infinity)) {
    if (!isEmpty(child)) el.append(child instanceof Node ? child : String(child));
  }
}

/**
 * Creates an element. `props`: "class", "dataset", "on<event>" listeners, element properties
 * (value, checked, title, …) or attributes.
 */
export function h(tag, props = {}, ...children) {
  const el = document.createElement(tag);
  for (const [key, value] of Object.entries(props)) {
    if (isEmpty(value)) continue;
    if (key === 'class') el.className = value;
    else if (key === 'dataset') Object.assign(el.dataset, value);
    else if (key.startsWith('on')) el.addEventListener(key.slice(2), value);
    else if (key in el) el[key] = value;
    else el.setAttribute(key, value === true ? '' : value);
  }
  append(el, children);
  return el;
}

/** Replaces an element's contents. */
export function fill(el, ...children) {
  el.replaceChildren();
  append(el, children);
}

export function show(el, visible) {
  el.hidden = !visible;
}

/** Sets a select's options from [value, label] pairs, keeping the selection if it's still there. */
export function setOptions(select, pairs) {
  const current = select.value;
  fill(select, pairs.map(([value, label]) => h('option', { value }, label)));
  if (pairs.some(([value]) => value === current)) select.value = current;
}

/** A legend entry: a swatch (a colour class from style.css: acc, warn, s1 …) and a label. */
export const legendItem = (swatch, label) => h('span', {}, h('i', { class: `sw ${swatch}` }), label);

/** A big figure with a label under it. */
export const kpi = (value, label, cls = '') => h('div', { class: 'kpi' }, h('b', { class: cls }, value), h('span', {}, label));

/** Sets the tooltip of a `.tip` element ("" for none). */
export function setTip(el, text) {
  el.dataset.tip = text;
}

export const cssVar = (name) => getComputedStyle(document.documentElement).getPropertyValue(name).trim();
export const pad = (n) => String(n).padStart(2, '0');
/** Minute of the day as HH:MM. */
export const hm = (minute) => `${pad(Math.floor(minute / 60))}:${pad(minute % 60)}`;
