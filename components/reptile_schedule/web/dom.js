// Small DOM helpers: the page builds its elements with these, never from HTML strings.

export const $ = (selector) => document.querySelector(selector);
export const $$ = (selector) => [...document.querySelectorAll(selector)];

function append(el, children) {
  for (const child of children.flat(Infinity)) {
    if (child === null || child === undefined || child === false) continue;
    el.append(child instanceof Node ? child : String(child));
  }
}

/**
 * Creates an element. `props`: "class", "dataset", "on<event>" listeners, element properties
 * (value, checked, title, …) or attributes.
 */
export function h(tag, props = {}, ...children) {
  const el = document.createElement(tag);
  for (const [key, value] of Object.entries(props)) {
    if (value === null || value === undefined || value === false) continue;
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

/** A legend entry: a coloured swatch and a label. */
export function legendItem(color, label) {
  const swatch = h('i');
  swatch.style.background = color;
  return h('span', {}, swatch, label);
}

export const cssVar = (name) => getComputedStyle(document.documentElement).getPropertyValue(name).trim();
export const pad = (n) => String(n).padStart(2, '0');
/** Minute of the day as HH:MM. */
export const hm = (minute) => `${pad(Math.floor(minute / 60))}:${pad(minute % 60)}`;
