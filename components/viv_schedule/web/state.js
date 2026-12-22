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

/** What a probe is called, and what the SD card log calls its temperature (by address: names change). */
export const probeLabel = (p) => p.name || `Probe ${p.address}`;
export const probeColumn = (p) => `Probe ${p.address} temperature`;

/** Zone `z`'s probes that have lines of their own: with only one, it's the zone's line. */
export const probesApart = (z) => (z.probes.length > 1 ? z.probes : []);

/** Dimmer i's line colour: its swatch class and the CSS variable. */
export const seriesClass = (i) => `s${(i % SERIES) + 1}`;
export const seriesVar = (i) => `--${seriesClass(i)}`;
/** Probe i's: from the second, as the first is the zone's own line's. */
export const probeClass = (i) => `s${(i % (SERIES - 1)) + 2}`;
