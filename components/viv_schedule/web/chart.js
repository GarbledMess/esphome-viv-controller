// Line charts on a canvas, and the axis helpers the page's charts share.

import { cssVar, pad } from './dom.js';

const MARGIN = { left: 44, right: 12, top: 10, bottom: 24 };
const MONTHS = ['Jan', 'Feb', 'Mar', 'Apr', 'May', 'Jun', 'Jul', 'Aug', 'Sep', 'Oct', 'Nov', 'Dec'];

export function niceStep(range) {
  for (const v of [0.5, 1, 2, 5, 10, 20, 25, 50]) if (range / v <= 7) return v;
  return 100;
}

/** [low, high] around the finite values, padded; a sensible default if there are none. */
export function bounds(values, padding) {
  const v = values.filter((x) => x !== null && x !== undefined && !Number.isNaN(x));
  if (!v.length) return [15, 35];
  return [Math.floor(Math.min(...v) - padding), Math.ceil(Math.max(...v) + padding)];
}

/** Breaks the line where consecutive points are more than `limit` apart. */
export function gaps(points, limit) {
  const out = [];
  points.forEach((p, i) => {
    if (i && p[0] - points[i - 1][0] > limit) out.push([p[0] - 1, null]);
    out.push(p);
  });
  return out;
}

/** YYYYMMDD -> local Date. */
export const ymd = (s) => new Date(+s.slice(0, 4), +s.slice(4, 6) - 1, +s.slice(6, 8));
export const dayLabel = (d) => `${d.getDate()} ${MONTHS[d.getMonth()]}`;

export function dayTicks(x0, x1) {
  const span = (x1 - x0) / 86400;
  let every = 61;
  if (span <= 8) every = 1;
  else if (span <= 31) every = 5;
  else if (span <= 92) every = 15;
  const ticks = [];
  const d = new Date(x0 * 1000);
  d.setHours(0, 0, 0, 0);
  while (d / 1000 <= x1) {
    const wanted = span <= 8 || d.getDate() % every === 1 || (every === 61 && d.getDate() === 1);
    if (d / 1000 >= x0 && wanted) ticks.push([d / 1000, dayLabel(d)]);
    d.setDate(d.getDate() + 1);
  }
  return ticks;
}

export function hourTicks(x0, x1) {
  const ticks = [];
  for (let v = Math.ceil(x0 / 10800) * 10800; v <= x1; v += 10800) {
    ticks.push([v, `${pad(new Date(v * 1000).getHours())}:00`]);
  }
  return ticks;
}

/** Canvas helpers for one chart: its scales and a line. */
function frame(canvas, o) {
  const dpr = window.devicePixelRatio || 1;
  const W = canvas.clientWidth;
  const H = canvas.clientHeight;
  canvas.width = W * dpr;
  canvas.height = H * dpr;
  const g = canvas.getContext('2d');
  g.scale(dpr, dpr);
  g.clearRect(0, 0, W, H);
  const { left, right, top, bottom } = MARGIN;
  const w = W - left - right;
  const h = H - top - bottom;
  const valid = Number.isFinite(o.ymin) && Number.isFinite(o.ymax) && o.ymax > o.ymin;
  const lo = valid ? o.ymin : 0;
  const hi = valid ? o.ymax : 1;
  return {
    g, W, H, left, top, w, h, lo, hi,
    X: (x) => left + ((x - o.xmin) / (o.xmax - o.xmin)) * w,
    Y: (y) => top + (1 - (y - lo) / (hi - lo)) * h,
    line(x0, y0, x1, y1) {
      g.beginPath();
      g.moveTo(x0, y0);
      g.lineTo(x1, y1);
      g.stroke();
    },
  };
}

function drawAxes(f, o) {
  const { g, X, Y, left, top, w, h, W, H, lo, hi } = f;
  g.font = '12px "Atkinson Hyperlegible Next", system-ui, sans-serif';
  g.fillStyle = cssVar('--mute');
  g.strokeStyle = cssVar('--line');
  g.lineWidth = 1;
  const step = o.ystep || niceStep(hi - lo);
  for (let y = Math.ceil(lo / step) * step; y <= hi + 1e-9; y += step) {
    f.line(left, Y(y), left + w, Y(y));
    g.fillText(`${Math.round(y * 10) / 10}${o.unit || ''}`, 4, Y(y) + 4);
  }
  // Tick labels that would run into the one before are left out (narrow screens).
  let lastRight = -Infinity;
  for (const [x, label] of o.xticks) {
    const tw = g.measureText(label).width;
    const at = Math.min(Math.max(X(x) - tw / 2, left - 8), W - tw - 2);
    f.line(X(x), top + h, X(x), top + h + 4);
    if (at < lastRight + 8) continue;
    g.fillText(label, at, H - 6);
    lastRight = at + tw;
  }
}

const missing = (y) => y === null || y === undefined || Number.isNaN(y);

function drawSeries(f, s) {
  const { g, X, Y } = f;
  g.strokeStyle = s.c;
  g.lineWidth = s.w || 2;
  g.setLineDash(s.dash || []);
  g.beginPath();
  let drawing = false;
  for (const [x, y] of s.pts) {
    if (missing(y)) {
      drawing = false;
    } else {
      if (drawing) g.lineTo(X(x), Y(y));
      else g.moveTo(X(x), Y(y));
      drawing = true;
    }
  }
  g.stroke();
  g.setLineDash([]);
}

function drawDashed(f, colour, dash, x0, y0, x1, y1) {
  f.g.strokeStyle = colour;
  f.g.lineWidth = 1;
  f.g.setLineDash(dash);
  f.line(x0, y0, x1, y1);
  f.g.setLineDash([]);
}

/**
 * Draws a chart. o: { xmin, xmax, ymin, ymax, ystep?, unit?, xticks: [[x, label]],
 * hlines?: [{ y, c }], series: [{ pts: [[x, y]], c, w?, dash? }], vline? }
 */
export function drawChart(canvas, o) {
  const f = frame(canvas, o);
  drawAxes(f, o);
  for (const hl of o.hlines || []) {
    if (!missing(hl.y)) drawDashed(f, hl.c, [5, 4], f.left, f.Y(hl.y), f.left + f.w, f.Y(hl.y));
  }
  for (const s of o.series) drawSeries(f, s);
  if (!missing(o.vline)) drawDashed(f, cssVar('--ink'), [2, 3], f.X(o.vline), f.top, f.X(o.vline), f.top + f.h);
}

/** An empty chart (while loading, or with nothing to show). */
export function clearChart(canvas) {
  drawChart(canvas, { xmin: 0, xmax: 1, ymin: 15, ymax: 35, xticks: [], series: [] });
}
