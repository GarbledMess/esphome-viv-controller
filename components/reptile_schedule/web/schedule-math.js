// The schedule engine, mirrored from schedule.cpp so the editor can draw a schedule before it's
// saved. Points: { m: minute of day, t: temperature, s: style, r: ramp minutes }.

import { hm } from './dom.js';

const DAY = 1440;
const mod = (x, n) => ((x % n) + n) % n;

export function ease(style, f) {
  if (f <= 0) return 0;
  if (f >= 1) return 1;
  switch (style) {
    case 'step': return 1;
    case 'smooth': return f * f * (3 - 2 * f);
    case 'ease-in': return f * f;
    case 'ease-out': return 1 - (1 - f) * (1 - f);
    default: return f;
  }
}

/** Where the schedule stood when point i began. */
function startValue(points, i, depth) {
  const n = points.length;
  const prev = mod(i - 1, n);
  const pp = points[prev];
  if (depth >= n) return pp.t;
  const since = mod(points[i].m - pp.m, DAY);
  if (pp.s === 'step' || !pp.r || since >= pp.r) return pp.t;
  const from = startValue(points, prev, depth + 1);
  return from + (pp.t - from) * ease(pp.s, since / pp.r);
}

/** Scheduled target at minute m (points sorted by time). */
export function scheduleAt(points, m) {
  const n = points.length;
  if (!n) return NaN;
  if (n === 1) return points[0].t;
  let k = n - 1;
  for (let i = 0; i < n; i++) if (points[i].m <= m) k = i;
  const p = points[k];
  const since = mod(m - p.m, DAY);
  if (p.s === 'step' || !p.r || since >= p.r) return p.t;
  const from = startValue(points, k, 0);
  return from + (p.t - from) * ease(p.s, since / p.r);
}

/** Targets stay between the zone's min and max - 1 C. */
export function clampTarget(zone, t) {
  let v = t;
  if (zone.min != null) v = Math.max(v, zone.min);
  if (zone.max != null) v = Math.min(v, zone.max - 1);
  return v;
}

export const sortedPoints = (points) => points.slice().sort((a, b) => a.m - b.m);

/** The schedule's text form, as the device stores it. */
export function scheduleText(points) {
  return sortedPoints(points)
    .map((p) => `${hm(p.m)}=${(+p.t).toFixed(1).replace(/\.0$/, '')}/${p.s}/${p.r | 0}`)
    .join(';');
}
