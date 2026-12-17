// Jobs: the list, and an editor that reads and writes the one-line job text (see docs/jobs.md).

import { getJson, postForm } from './api.js';
import { $, $$, fill, h, setOptions, setTip, show } from './dom.js';

const MAX_LENGTH = 255;
const REFRESH_EVERY = 5000;
const OPS_FLAG = [['on', 'is on'], ['off', 'is off']];
const OPS_NUMBER = [['<', 'is below'], ['>', 'is above']];
const OPS_HA = [...OPS_NUMBER, ['=', 'is'], ['!=', 'is not'], ...OPS_FLAG];
const FLAG_OPS = new Set(['on', 'off']);
const TEXT_OPS = new Set(['=', '!=']);

let jobs = null;
let editing = -1;
let limits = null;  // what the controller has: { zones, heaters, aux }

const isFlag = (s) => s === 'alarm' || s === 'scram' || /^job\d+$/.test(s);
const val = (sel) => $(sel).value.trim();
const setVal = (sel, x) => { $(sel).value = x ?? ''; };
const sourceOf = (v) => (v.startsWith('ha:') ? ['ha', v.slice(3)] : [v, '']);
const spaced = (s) => (s || '').split(',').join(', ');
const range = (n) => Array.from({ length: n }, (_, k) => k + 1);

/** The readings a job can use, for this controller: [[code, label]]. */
function sources() {
  const zone = (kind, label) => range(limits.zones).map((n) => [`z${n}${kind}`, `Zone ${n} ${label}`]);
  return [
    ...zone('t', 'temperature'),
    ...zone('h', 'humidity'),
    ...zone('d', 'above its target by'),
    ...range(limits.heaters).map((n) => [`h${n}`, `Heater ${n} output %`]),
    ['alarm', 'Any alarm'],
    ['scram', 'SCRAM tripped'],
    ['ha', 'A Home Assistant entity'],
    ...range(jobs.jobs.length).map((n) => [`job${n}`, `Job ${n} running`]),
  ];
}

// ---------------------------------------------------------------------------
// Job text <-> fields
// ---------------------------------------------------------------------------
/** Job text -> { key: value }; data= takes the rest of the line, split on &. */
export function parseJob(text) {
  const fields = {};
  const t = (text || '').trim();
  let i = 0;
  while (t && i < t.length) {
    const k = t.indexOf(';', i);
    const field = k < 0 ? t.slice(i) : t.slice(i, k);
    const eq = field.indexOf('=');
    const key = (eq < 0 ? field : field.slice(0, eq)).trim().toLowerCase();
    if (key === 'data') {
      fields.data = t.slice(t.indexOf('=', i) + 1).split('&').map((x) => x.trim()).filter(Boolean);
      break;
    }
    if (eq >= 0) fields[key] = field.slice(eq + 1).trim();
    if (k < 0) break;
    i = k + 1;
  }
  return fields;
}

const noSpaces = (s) => s.replaceAll(/\s+/g, '');

function timingParts(run) {
  const parts = [];
  if (val('#jfrom') && val('#jto')) parts.push(`from=${val('#jfrom')}`, `to=${val('#jto')}`);
  if (run === 'times') parts.push(`at=${noSpaces(val('#jat'))}`);
  if (run === 'every') parts.push(`every=${val('#jevery')}`);
  if (val('#jfor') && run !== 'window') parts.push(`for=${val('#jfor')}${$('#jforu').value}`);
  return parts;
}

function conditionParts() {
  const op = val('#jop');
  const src = val('#jsrc') === 'ha' ? `ha:${val('#jha')}` : val('#jsrc');
  if (FLAG_OPS.has(op)) return [`if=${op === 'off' ? '!' : ''}${src}`];
  if (TEXT_OPS.has(op)) return [`if=${src}${op}${val('#jthr')}`];
  const parts = [`if=${src}${op}${noSpaces(val('#jthr'))}`];
  if (val('#jhys') !== '') parts.push(`hys=${val('#jhys')}`);
  return parts;
}

function levelParts(run) {
  let src = val('#jlsrc');
  if (!src) return [];
  if (src === 'ha') src = `ha:${val('#jsrc') === 'ha' && run === 'when' ? val('#jha') : val('#jlha')}`;
  const parts = [`level=${src}:${noSpaces(val('#jlpts'))}`];
  if (val('#jlstep')) parts.push(`step=${val('#jlstep')}`);
  return parts;
}

function homeAssistantParts(run) {
  const parts = [];
  for (const [key, sel] of [['entity', '#jent'], ['start', '#jstart'], ['stop', '#jstop']]) {
    if (val(sel)) parts.push(`${key}=${val(sel)}`);
  }
  parts.push(...levelParts(run));
  const data = val('#jdata').split('\n').map((x) => x.trim()).filter(Boolean);
  if (data.length) parts.push(`data=${data.join('&')}`);
  return parts;
}

/** The editor's fields -> job text. */
function buildJob() {
  const run = val('#jrun');
  const name = val('#jn').replaceAll(/[;&]/g, ' ');
  const parts = name ? [`name=${name}`] : [];
  parts.push(`run=${run}`, ...timingParts(run));
  if (run === 'when') parts.push(...conditionParts());
  if (val('#jmax')) parts.push(`max=${val('#jmax')}`);
  if (val('#jrest')) parts.push(`rest=${val('#jrest')}`);
  parts.push(`do=${val('#jdo')}`);
  if (val('#jsound')) parts.push(`sound=${val('#jsound').replaceAll(';', '')}`);
  if (val('#jdo') === 'ha') parts.push(...homeAssistantParts(run));
  return parts.join(';');
}

// ---------------------------------------------------------------------------
// The editor
// ---------------------------------------------------------------------------
function operatorsFor(src) {
  if (isFlag(src)) return OPS_FLAG;
  return src === 'ha' ? OPS_HA : OPS_NUMBER;
}

function refreshTrigger(run) {
  show($('#lat'), run === 'times');
  show($('#levery'), run === 'every');
  show($('#lif'), run === 'when');
  show($('#lfor'), run !== 'window');
  setTip($('#winhint'), run === 'window'
    ? 'On from the first time until the second.'
    : 'Optional: only between these times. Blank for all day.');
  setTip($('#forhint'), run === 'times' || run === 'every'
    ? 'Required: how long each run lasts.'
    : 'Optional: runs in pulses this long, repeated after the rest while it still holds.');
}

function refreshCondition(run) {
  const src = $('#jsrc').value;
  show($('#jha'), src === 'ha');
  setOptions($('#jop'), operatorsFor(src));
  const op = $('#jop').value;
  show($('#jthr'), !FLAG_OPS.has(op));
  $('#jthr').placeholder = TEXT_OPS.has(op) ? 'a state, e.g. heat' : '60 or 08:00=70, 20:00=85';
  show($('#lhys'), run === 'when' && !FLAG_OPS.has(op) && !TEXT_OPS.has(op));
  setTip($('#ifhint'), src === 'ha'
    ? 'An entity id, with an attribute after a second dot if needed: climate.viv.current_temperature. '
      + 'On means on, open, home, detected or playing.'
    : 'A threshold can change through the day: 08:00=70, 20:00=85 means 70 from 08:00 and 85 from 20:00.');
}

function refreshTarget(run) {
  const toHa = $('#jdo').value === 'ha';
  const levelSource = $('#jlsrc');
  const readings = sources().filter(([s]) => !isFlag(s)).map(([s, label]) => [s, `From ${label.replace('A Home', 'a Home')}`]);
  setOptions(levelSource, [['', 'No: fixed data'], ['time', 'Following the time of day'], ...readings]);
  $$('.ha').forEach((e) => show(e, toHa));
  $$('.jl').forEach((e) => show(e, toHa && levelSource.value !== ''));
  const sharesInput = $('#jsrc').value === 'ha' && run === 'when';
  show($('#ljlha'), toHa && levelSource.value === 'ha' && !sharesInput);
  $('#jlpts').placeholder = levelSource.value === 'time' ? '07:00=0, 08:00=100, 19:00=100, 20:00=0' : '0=30, 3=100';
}

/** Shows the fields that apply, and the job text they make. */
function refreshEditor() {
  const run = $('#jrun').value;
  refreshTrigger(run);
  refreshCondition(run);
  refreshTarget(run);
  $('#jraw').value = buildJob();
}

/** "45s" / "5m" / "2h" -> [number, unit] for the run-length fields (hours shown as minutes). */
function runLength(text) {
  const dur = (text || '').match(/^(\d+(?:\.\d+)?)([smh]?)$/);
  if (!dur) return ['', 's'];
  if (dur[2] === 'h') return [String(Number(dur[1]) * 60), 'm'];
  return [dur[1], dur[2] === 'm' ? 'm' : 's'];
}

/** if= text -> { src, entity, op, threshold }. */
function condition(text) {
  let cond = (text || '').trim();
  let negated = false;
  if (cond.startsWith('!') && !/[<>=]/.test(cond)) {
    negated = true;
    cond = cond.slice(1);
  }
  const at = cond.search(/[<>=!]/);
  const lhs = (at < 0 ? cond : cond.slice(0, at)).trim();
  if (!lhs) return { src: 'z1h', entity: '', op: 'on', threshold: '' };
  const [src, entity] = sourceOf(lhs);
  if (at < 0) return { src, entity, op: negated ? 'off' : 'on', threshold: '' };
  const op = cond.startsWith('!=', at) ? '!=' : cond[at];
  return { src, entity, op, threshold: spaced(cond.slice(at + op.length).trim()) };
}

/** level= text -> { src, entity, points }. */
function level(text) {
  const t = text || '';
  const colon = t.indexOf(':', t.startsWith('ha:') ? 3 : 0);
  if (colon <= 0) return { src: '', entity: '', points: '' };
  const [src, entity] = sourceOf(t.slice(0, colon));
  return { src, entity, points: spaced(t.slice(colon + 1)) };
}

/** Job text -> the editor's fields. Selects whose options depend on others are set in order. */
function fillEditor(text) {
  const f = parseJob(text);
  const cond = condition(f.if);
  const lvl = level(f.level);
  const [forValue, forUnit] = runLength(f.for);
  setVal('#jn', f.name);
  $('#jrun').value = f.run || 'window';
  setVal('#jfrom', f.from);
  setVal('#jto', f.to);
  setVal('#jat', spaced(f.at));
  setVal('#jevery', f.every);
  setVal('#jfor', forValue);
  $('#jforu').value = forUnit;
  $('#jsrc').value = cond.src;
  setVal('#jha', cond.entity || lvl.entity);
  setVal('#jlha', lvl.entity);
  $('#jdo').value = f.do || 'aux1';
  refreshEditor();
  $('#jop').value = cond.op;
  refreshEditor();
  setVal('#jthr', cond.threshold);
  setVal('#jhys', f.hys);
  setVal('#jmax', f.max);
  setVal('#jrest', f.rest);
  setVal('#jent', f.entity);
  setVal('#jstart', f.start);
  setVal('#jstop', f.stop);
  setVal('#jsound', f.sound);
  $('#jlsrc').value = lvl.src;
  setVal('#jlpts', lvl.points);
  setVal('#jlstep', f.step);
  $('#jdata').value = (f.data || []).join('\n');
  refreshEditor();
}

/** Sends a change to job i; resolves to "" or the controller's reason for refusing it. */
async function postJob(i, fields) {
  const { ok, data } = await postForm('/api/jobs', { i: i + 1, ...fields });
  setTimeout(loadJobs, 600);
  return ok ? '' : data.error || 'Refused';
}

function closeEditor() {
  show($('#jed'), false);
  editing = -1;
}

function openEditor(i) {
  editing = i;
  $('#jtitle').textContent = `Job ${i + 1}`;
  $('#jmsg').textContent = '';
  fillEditor(jobs.jobs[i].def);
  show($('#jed'), true);
  $('#jed').scrollIntoView({ behavior: 'smooth', block: 'nearest' });
}

// ---------------------------------------------------------------------------
// The list
// ---------------------------------------------------------------------------
function jobName(job) {
  if (!job.def) return h('span', { class: 'st' }, 'Unused');
  return parseJob(job.def).name || h('span', { class: 'st' }, '(no name)');
}

function statusClass(job, error) {
  if (error) return 'err';
  return job.on ? 'on' : '';
}

function jobRow(job, i) {
  const error = job.status.startsWith('Error');
  const enabled = job.def && h('input', {
    type: 'checkbox',
    checked: job.en,
    'aria-label': `Job ${i + 1} enabled`,
    onchange: (ev) => postJob(i, { en: ev.target.checked ? 1 : 0 }),
  });
  const runNow = job.def && !error && h('button', {
    class: 'btn x go', title: 'Run once now', 'aria-label': `Run job ${i + 1} once now`, onclick: () => postJob(i, { run: 1 }),
  }, '▶');
  const edit = h('button', { class: 'btn x plain', 'aria-label': `Edit job ${i + 1}`, onclick: () => openEditor(i) },
    job.def ? 'Edit' : 'Set up');
  return h('tr', {},
    h('td', { class: 'num jobno' }, String(i + 1)),
    h('td', { dataset: { label: `Job ${i + 1}` }, class: 'jobname' }, jobName(job)),
    h('td', { class: `jobstatus ${statusClass(job, error)}` }, job.def ? job.status : ''),
    h('td', { class: 'jobon' }, enabled || null),
    h('td', { class: 'actions' }, runNow, runNow ? ' ' : null, edit));
}

/** The options that depend on what the controller has (zones, heaters, aux relays). */
function setLimitOptions() {
  setOptions($('#jsrc'), sources());
  setOptions($('#jdo'), [
    ...range(limits.aux).map((n) => [`aux${n}`, `Aux relay ${n}`]),
    ['ha', 'Something in Home Assistant'],
    ['sound', 'Only the buzzer'],
  ]);
}

export async function loadJobs() {
  try {
    jobs = await getJson('/api/jobs');
    if (!limits && jobs.limits) {
      limits = jobs.limits;
      setLimitOptions();
    }
    fill($('#jobs'), jobs.jobs.map(jobRow));
  } catch {
    // shown again on the next poll
  }
}

async function saveEditor() {
  const text = $('#jraw').value.trim();
  const message = $('#jmsg');
  if (text.length > MAX_LENGTH) {
    message.textContent = `Too long (${MAX_LENGTH} characters at most)`;
    return;
  }
  message.textContent = 'Saving…';
  const error = await postJob(editing, { def: text });
  if (error) {
    fill(message, h('span', { class: 'err' }, error));
    return;
  }
  message.textContent = 'Saved';
  setTimeout(closeEditor, 700);
}

export function initJobs() {
  $$('#jed input, #jed select, #jed textarea:not(#jraw)').forEach((e) => e.addEventListener('input', refreshEditor));
  $('#jraw').oninput = () => {
    const text = $('#jraw').value;
    const focused = document.activeElement;
    fillEditor(text);
    $('#jraw').value = text;
    focused.focus();
  };
  $('#jcancel').onclick = closeEditor;
  $('#jclear').onclick = async () => {
    // eslint-disable-next-line no-alert
    if (!window.confirm(`Clear job ${editing + 1}?`)) return;
    await postJob(editing, { def: '', en: 0 });
    closeEditor();
  };
  $('#jsave').onclick = saveEditor;
  loadJobs();
  setInterval(() => {
    if (editing < 0) loadJobs();
  }, REFRESH_EVERY);
}
