// The "?" explanations. Anything with data-tip shows it in one bubble, on hover, when tapped, or
// when tabbed to. The bubble is kept on the screen, wherever its "?" is. Escape closes it.

import { h } from './dom.js';

const EDGE = 12;  // least space to the window's edge
const GAP = 8;    // between the "?" and the bubble

let bubble = null;
let shownFor = null;

function place(target) {
  const at = target.getBoundingClientRect();
  const box = bubble.getBoundingClientRect();
  const left = Math.min(at.left, document.documentElement.clientWidth - box.width - EDGE);
  const below = at.bottom + GAP;
  const fits = below + box.height + EDGE <= window.innerHeight;
  bubble.style.setProperty('--left', `${Math.max(EDGE, left)}px`);
  bubble.style.setProperty('--top', `${fits ? below : Math.max(EDGE, at.top - GAP - box.height)}px`);
}

function hide() {
  if (!shownFor) return;
  shownFor.removeAttribute('aria-describedby');
  shownFor = null;
  bubble.hidden = true;
}

function showFor(target) {
  if (target === shownFor) return;
  hide();
  if (!target.dataset.tip) return;
  shownFor = target;
  bubble.textContent = target.dataset.tip;
  bubble.hidden = false;
  target.setAttribute('aria-describedby', bubble.id);
  place(target);
}

const tipOf = (ev) => (ev.target instanceof Element ? ev.target.closest('.q') : null);

export function initTips() {
  bubble = h('div', { class: 'tip-bubble', id: 'tipbubble', role: 'tooltip', hidden: true });
  document.body.append(bubble);
  document.addEventListener('pointerover', (ev) => {
    const target = tipOf(ev);
    if (target) showFor(target);
    else if (shownFor && document.activeElement !== shownFor) hide();
  });
  document.addEventListener('focusin', (ev) => (tipOf(ev) ? showFor(tipOf(ev)) : hide()));
  document.addEventListener('click', (ev) => {
    const target = tipOf(ev);
    if (!target) return;
    ev.preventDefault();  // a "?" inside a label doesn't jump to the label's box
    target.focus();
    showFor(target);
  });
  document.addEventListener('keydown', (ev) => { if (ev.key === 'Escape') hide(); });
  document.addEventListener('focusout', hide);
  document.addEventListener('scroll', () => { if (shownFor) place(shownFor); }, true);
}
