// What the page knows, shared by its parts.

export const app = {
  state: null,     // /api/state
  history: null,   // /api/history (last 24 h)
  zone: 0,         // zone shown
  edit: null,      // schedule points being edited for that zone
  dirty: false,    // unsaved schedule changes
  dayView: false,  // long-term chart is showing one day from a search
};

/** Heater output colours, in order. */
export const SERIES_COLOURS = ['#3f6b4f', '#b5532f', '#3d6b9e', '#8a6d1f', '#7a4f8f', '#2f7f80'];
