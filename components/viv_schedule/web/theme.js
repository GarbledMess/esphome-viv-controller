// Dark by default; the header button switches to light, remembered in this browser.

import { $, fill, h, icon } from './dom.js';

const KEY = 'viv-theme';

function stored() {
  try {
    return localStorage.getItem(KEY);
  } catch {
    return null;  // storage blocked: dark, as by default
  }
}

function store(theme) {
  try {
    localStorage.setItem(KEY, theme);
  } catch {
    // storage blocked: it just isn't remembered
  }
}

function apply(light) {
  const root = document.documentElement;
  if (light) root.dataset.theme = 'light';
  else delete root.dataset.theme;
  fill($('#theme'), icon(light ? 'moon' : 'sun'), h('span', {}, light ? 'Dark mode' : 'Light mode'));
}

/** Applies the remembered theme; `redraw` repaints whatever reads the colours (the charts). */
export function initTheme(redraw) {
  apply(stored() === 'light');
  $('#theme').onclick = () => {
    const light = document.documentElement.dataset.theme !== 'light';
    store(light ? 'light' : 'dark');
    apply(light);
    redraw();
  };
}
