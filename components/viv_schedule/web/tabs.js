// Tabs and the address: every view, sub-view and open item has its own #address, so a reload,
// a bookmark or Back returns to it. Tabs follow the WAI-ARIA tabs pattern (arrow keys, Home, End).

/** The address after the #, split: "zones/2/history" -> ["zones", "2", "history"]. */
export const route = () => decodeURIComponent(location.hash.slice(1)).split('/').filter(Boolean);

/** Goes to an address (a new history entry, so Back returns). */
export function go(path) {
  location.hash = `#${path}`;
}

/** Marks the tab `key` selected in `tablist` and shows its panel, hiding the others' panels. */
export function selectTab(tablist, key) {
  for (const tab of tablist.querySelectorAll('[role=tab]')) {
    const on = tab.dataset.tab === key;
    tab.setAttribute('aria-selected', on ? 'true' : 'false');
    tab.tabIndex = on ? 0 : -1;
    const panel = document.getElementById(tab.getAttribute('aria-controls'));
    if (panel) panel.hidden = !on;
  }
}

const KEY_MOVES = { ArrowRight: 1, ArrowDown: 1, ArrowLeft: -1, ArrowUp: -1 };

function nextTab(tabs, current, key) {
  if (key === 'Home') return tabs[0];
  if (key === 'End') return tabs.at(-1);
  const step = KEY_MOVES[key];
  return step ? tabs[(tabs.indexOf(current) + step + tabs.length) % tabs.length] : null;
}

/** Arrow keys, Home and End move between the tabs and open the one reached. */
export function wireTablist(tablist) {
  tablist.addEventListener('keydown', (ev) => {
    const tabs = [...tablist.querySelectorAll('[role=tab]')];
    const next = nextTab(tabs, ev.target, ev.key);
    if (!next) return;
    ev.preventDefault();
    next.focus();
    next.click();
  });
}
