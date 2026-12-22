// The Settings view: every other section of the controller's entities, one item each.

import { $ } from './dom.js';
import { entitiesIn, groups } from './live.js';
import { makeItem, syncList } from './lists.js';
import { syncRows } from './controls.js';

// Sections shown on their own views (Overview, Dimmers, Relays), and the zones' and jobs'
// Home Assistant entities (the Zones and Jobs views show the zones and jobs themselves).
const ELSEWHERE = /^(Status|Dimmer \d+|Relays|Zone entities|Job entities)$/;
const OTHER = 'Other';
const TITLES = { Settings: 'General' };  // "Settings" inside Settings says nothing
const TIPS = {
  'SCRAM margin above zone max': 'How far over a zone\'s max the temperature may go before SCRAM cuts all the power. It always cuts by 58 °C.',
  'Lost probe response': 'What to do if a zone has lost the probes it needs. Its own dimmers always go off at once; this decides about the rest.',
  'Automatic PID tuning': 'Lets each dimmer learn by itself how its lamp warms its zones. Leave it on.',
  'Independent watcher fitted': 'Turn this on if you\'ve fitted the separate safety controller. If it\'s on without one, nothing will heat.',
  'Watcher box cut-off': 'The watcher cuts the power if the inside of the controller\'s box gets this hot. It needs a box sensor on either board.',
  Buzzer: 'What the buzzer may sound for. Leave it off if you haven\'t fitted one.',
  'Buzzer volume': 'How loud the buzzer is.',
  'Test buzzer': 'Plays a short chime.',
  'Self-test': 'What the controller\'s checks on itself last found.',
  'Self-test schedule': 'When the relay self-test runs. It\'s easier to set on the Tests tab.',
  'Run self-test': 'Runs the relay self-test now. Dimmers and relays go off for 15–35 seconds.',
  'SCRAM test (trip now)': 'Cuts all the power, as a real emergency would, so you can check it works. You\'ll need to reset it afterwards.',
  'SCRAM relay fault': 'The emergency cut-off relay isn\'t doing what it\'s told. Don\'t leave it like that.',
  'Clock battery fault': 'The clock lost time while the controller was off. Change its coin cell.',
  'Clock not set': 'The controller doesn\'t know the time, so each zone holds its coolest target.',
  'Dimmer mains (zero-cross)': 'About 100 when mains reaches the dimmer (120 on 60 Hz mains), and 0 when it doesn\'t.',
  'SD card present': 'Whether a memory card is in the controller, for long-term history.',
  'SD card free space': 'Room left on the memory card. A year of readings takes about 17 MB.',
  'Box fans on at': 'The fans in the controller\'s box start at this temperature, and stop 3 °C below it.',
  'Box fans always on': 'Runs the fans all the time.',
  'Box SCRAM at': 'SCRAM cuts all the power if the inside of the controller\'s box gets this hot.',
  Restart: 'Restarts the controller. Everything is off for about 20 seconds.',
  Uptime: 'How long since the controller last started.',
};
const slug = (name) => name.toLowerCase().replaceAll(/[^a-z0-9]+/g, '-');

function sections() {
  const found = groups().filter((g) => !ELSEWHERE.test(g));
  if (entitiesIn('').length) found.push(OTHER);
  return found;
}

export function renderSettings(open) {
  syncList($('#settinglist'), sections().map((g) => [slug(g), g]),
    ([key]) => makeItem(`set-${key}`, `settings/${key}`, 'settings'),
    (item, [key, g]) => {
      const list = entitiesIn(g === OTHER ? '' : g);
      item.name.textContent = TITLES[g] || g;
      item.sub.textContent = list.map((e) => e.name).slice(0, 3).join(', ') + (list.length > 3 ? ', …' : '');
      item.setOpen(key === open);
      if (key !== open) return;
      if (!item.body.firstChild) item.body.append(document.createElement('div'));
      item.body.firstChild.className = 'settings';
      syncRows(item.body.firstChild, list, (e) => e.name, TIPS);
    });
}
