// Choosing a zone's probes: a button for each probe that's free (or already the zone's), by name and
// with its reading, and a box for the address of one that isn't plugged in.

import { getJson } from './api.js';
import { fill, h } from './dom.js';
import { app } from './state.js';

const ADDRESS_MIN = 2;  // 1 is where new probes arrive: never a zone's
const ADDRESS_MAX = 247;

const label = (p) => p.name || `Probe ${p.address}`;
const reading = (p) => (typeof p.temp === 'number' ? ` · ${p.temp.toFixed(1)} °C` : '');

export class ProbePicker {
  /** `root`: where it goes; `changed`: called when the choice changes. */
  constructor(root, changed) {
    this.root = root;
    this.changed = changed;
    this.found = [];
    this.chosen = [];  // addresses, in the order they were picked
    this.zone = 0;
    this.problem = '';
  }

  /** Starts with `chosen` for zone `zone` (0: a new one), and looks up what's plugged in. */
  async start(zone, chosen) {
    this.zone = zone;
    this.chosen = [...chosen];
    this.render();
    try {
      this.found = (await getJson('/api/probes')).found || [];
    } catch {
      this.found = [];  // no list: the zone's own, and by number
    }
    this.render();
  }

  /** Whose the probe at `address` is, if it's in another zone. */
  owner(address) {
    return app.state.zones.find((z) => z.id !== this.zone && z.probes.some((p) => p.address === address));
  }

  /** Every probe on offer: the zone's own, then the free ones. */
  offered() {
    const mine = app.state.zones.find((z) => z.id === this.zone)?.probes || [];
    const known = new Map([...this.found, ...mine].map((p) => [p.address, p]));
    for (const a of this.chosen) if (!known.has(a)) known.set(a, { address: a });
    return [...known.values()].filter((p) => p.address >= ADDRESS_MIN && !this.owner(p.address)).sort((a, b) => a.address - b.address);
  }

  /** [address, name] of the chosen ones. */
  names() {
    return this.offered().filter((p) => this.chosen.includes(p.address)).map((p) => [p.address, label(p)]);
  }

  pick(address, on) {
    this.chosen = this.chosen.filter((a) => a !== address);
    if (on) this.chosen.push(address);
    this.changed();
  }

  addTyped(input) {
    const address = input.valueAsNumber;
    const owner = this.owner(address);
    if (!input.checkValidity() || !Number.isInteger(address)) this.problem = `Probe addresses are ${ADDRESS_MIN} to ${ADDRESS_MAX}`;
    else if (owner) this.problem = `Probe ${address} is already ${owner.name}'s`;
    else if (!this.chosen.includes(address)) this.pick(address, true);
    this.render();
    this.problem = '';
  }

  render() {
    const input = h('input', { type: 'number', min: ADDRESS_MIN, max: ADDRESS_MAX, step: 1, 'aria-label': 'Probe address', placeholder: 'address' });
    input.addEventListener('keydown', (ev) => { if (ev.key === 'Enter') this.addTyped(input); });
    fill(this.root,
      h('div', { class: 'days probe-chips' }, this.offered().map((p) => h('label', {},
        h('input', {
          type: 'checkbox', checked: this.chosen.includes(p.address), dataset: { probe: p.address },
          onchange: (ev) => this.pick(p.address, ev.target.checked),
        }),
        h('span', {}, label(p) + reading(p))))),
      h('div', { class: 'probe-typed' }, h('span', { class: 'msg' }, 'Not plugged in? Add it by address:'), input,
        h('button', { class: 'btn', type: 'button', onclick: () => this.addTyped(input) }, 'Add'),
        h('span', { class: 'msg err', role: 'status' }, this.problem)));
  }
}
