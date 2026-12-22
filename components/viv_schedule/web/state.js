// What the page knows, shared by its parts.

export const app = {
  state: null,     // /api/state
  history: null,   // /api/history (last 24 h)
  zone: 0,         // zone shown
  edit: null,      // schedule points being edited for that zone
  editZone: 0,     // its id
  editFrom: '',    // and its schedule when the editing started
  dirty: false,    // unsaved schedule changes
  dayView: false,  // long-term chart is showing one day from a search
  openZoneNamed: '',  // a zone just added: opened when it appears
};

const SERIES = 6;  // dimmer line colours in style.css: --s1 … --s6

/** Whether `r` is one of the relays you can use (not SCRAM's), and its number. */
export const isRelay = (r) => /^Relay \d+$/.test(r.name);
export const relayNumber = (r) => r.name.replace('Relay ', '');

/** Dimmer i's line colour: its swatch class and the CSS variable. */
export const seriesClass = (i) => `s${(i % SERIES) + 1}`;
export const seriesVar = (i) => `--${seriesClass(i)}`;
