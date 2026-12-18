// What the page knows, shared by its parts.

export const app = {
  state: null,     // /api/state
  history: null,   // /api/history (last 24 h)
  zone: 0,         // zone shown
  edit: null,      // schedule points being edited for that zone
  dirty: false,    // unsaved schedule changes
  dayView: false,  // long-term chart is showing one day from a search
  openZoneNamed: '',  // a zone just added: opened when it appears
};

const SERIES = 6;  // heater line colours in style.css: --s1 … --s6

/** Heater i's line colour: its swatch class and the CSS variable. */
export const seriesClass = (i) => `s${(i % SERIES) + 1}`;
export const seriesVar = (i) => `--${seriesClass(i)}`;
