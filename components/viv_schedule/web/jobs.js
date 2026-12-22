// Jobs: the list, and an editor that reads and writes the one-line job text (see docs/jobs.md).

import { getJson, postForm } from './api.js';
import { $, $$, fill, h, icon, setOptions, setTip, show } from './dom.js';
import { app } from './state.js';

const MAX_LENGTH = 255;
const REFRESH_EVERY = 5000;
const OPS_FLAG = [['on', 'is on'], ['off', 'is off']];
const OPS_NUMBER = [['<', 'is below'], ['>', 'is above']];
const OPS_HA = [...OPS_NUMBER, ['=', 'is'], ['!=', 'is not'], ...OPS_FLAG];
const FLAG_OPS = new Set(['on', 'off']);
const TEXT_OPS = new Set(['=', '!=']);

const NEW = 0;  // `editing` for a job being added

let jobs = null;
let onChange = () => {};
let editing = null;  // the id of the job open in the editor, NEW, or null
let limits = null;  // what the controller has: { zones: [{ id, name }], heaters (dimmers), aux (relays), max_jobs }

const isFlag = (s) => s === 'alarm' || s === 'scram' || /^job\d+$/.test(s);
const val = (sel) => $(sel).value.trim();
const setVal = (sel, x) => { $(sel).value = x ?? ''; };
const sourceOf = (v) => (v.startsWith('ha:') ? ['ha', v.slice(3)] : [dimmerCode(v), '']);
const spaced = (s) => (s || '').split(',').join(', ');
const range = (n) => Array.from({ length: n }, (_, k) => k + 1);

/** Dimmer n by the name it's been given (from /api/state), e.g. "Basking lamp". */
const dimmerName = (n) => app.state?.heaters[n - 1]?.label || `Dimmer ${n}`;

/** Relay n by the name it's been given. */
const relayName = (n) => app.state?.relays?.find((r) => r.name === `Relay ${n}`)?.label || `Relay ${n}`;

/** Job text from before the relays and dimmers were called that (aux2, h1), as it's written now. */
const relayCode = (code) => (code || '').replace(/^aux(\d+)$/, 'relay$1');
const dimmerCode = (code) => code.replace(/^h(\d+)$/, 'd$1');

/** The readings a job can use, for this controller: [[code, label]]. Zones and other jobs by id,
 *  shown by name. */
function sources() {
  const zone = (kind, label) => limits.zones.map((z) => [`z${z.id}${kind}`, `${z.name} ${label}`]);
  return [
    ...zone('t', 'temperature'),
    ...zone('h', 'humidity'),
    ...zone('d', 'above its target by'),
    ...range(limits.heaters).map((n) => [`d${n}`, `${dimmerName(n)} output %`]),
    ['alarm', 'Any alarm'],
    ['scram', 'SCRAM tripped'],
    ['ha', 'A Home Assistant entity'],
    ...jobs.jobs.filter((job) => job.id !== editing).map((job) => [`job${job.id}`, `“${job.name}” running`]),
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
  if (val('#jfrom') || val('#jto')) parts.push(`from=${val('#jfrom')}`, `to=${val('#jto')}`);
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
    ? 'On from the first time until the second, every day.'
    : 'Only run between these times. Leave blank for all day.');
  setTip($('#forhint'), run === 'times' || run === 'every'
    ? 'How long it stays on each time.'
    : 'Leave blank to stay on the whole time. Or set a length to run in bursts, with a rest between them.');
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
    ? 'Something in Home Assistant, by its entity id, such as sensor.room_temperature. '
      + '"On" also covers open, home, detected and playing.'
    : 'The reading to watch and its limit. The limit can change through the day: 08:00=70, 20:00=85 means 70 from 08:00 and 85 from 20:00.');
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

/** "8:00" or "24:00" as a time box takes it. */
const clockTime = (t) => (t || '').padStart(5, '0').replace(/^0{5}$/, '').replace('24:', '00:');

/** "90", "30s" or "2h" -> minutes, for the fields that are in minutes. */
function minutes(text) {
  const t = /^(\d+(?:\.\d+)?)([smh]?)$/.exec(text || '');
  if (!t) return text;
  return String(Number(t[1]) * ({ s: 1 / 60, h: 60 }[t[2]] ?? 1));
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
  if (!lhs) return { src: limits?.zones.length ? `z${limits.zones[0].id}h` : 'alarm', entity: '', op: 'on', threshold: '' };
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
  setVal('#jfrom', clockTime(f.from));
  setVal('#jto', clockTime(f.to));
  setVal('#jat', spaced(f.at));
  setVal('#jevery', minutes(f.every));
  setVal('#jfor', forValue);
  $('#jforu').value = forUnit;
  $('#jsrc').value = cond.src;
  setVal('#jha', cond.entity || lvl.entity);
  setVal('#jlha', lvl.entity);
  $('#jdo').value = relayCode(f.do) || 'relay1';
  refreshEditor();
  $('#jop').value = cond.op;
  refreshEditor();
  setVal('#jthr', cond.threshold);
  setVal('#jhys', f.hys);
  setVal('#jmax', minutes(f.max));
  setVal('#jrest', minutes(f.rest));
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

/** Sends a change to the jobs (op add, edit or remove); resolves to "" or the controller's reason
 *  for refusing it. */
async function postJob(fields) {
  const { ok, data } = await postForm('/api/jobs', fields);
  setTimeout(loadJobs, 600);
  return ok ? '' : data.error || 'Refused';
}

// ---------------------------------------------------------------------------
// The list: one item per job, by name; each opens to edit it. Add opens an empty one at the top.
// ---------------------------------------------------------------------------
const byId = (id) => jobs.jobs.find((j) => j.id === id);

/** if= text in words: "Hot end humidity is below 08:00=70, 20:00=85". */
function conditionText(text) {
  const c = condition(text);
  const known = limits ? sources().find(([code]) => code === c.src) : null;
  const what = c.src === 'ha' ? c.entity : known?.[1] || c.src;
  return [what, Object.fromEntries(OPS_HA)[c.op] || c.op, c.threshold].filter(Boolean).join(' ');
}

function whenText(f) {
  const texts = {
    window: f.from && f.to ? `${f.from}–${f.to}` : '',
    times: `at ${spaced(f.at)}`,
    every: `every ${f.every} min`,
    when: `when ${conditionText(f.if)}`,
    always: 'all the time',
  };
  return texts[f.run] ?? '';
}

function doText(f) {
  if (f.do === 'ha') return f.entity || 'Home Assistant';
  if (f.do === 'sound') return 'buzzer';
  const relay = /^relay(\d+)$/.exec(relayCode(f.do));
  return relay ? relayName(relay[1]) : f.do || '';
}

/** One line on what the job does, e.g. "08:00–20:00 · Relay 1". */
export function describeJob(text) {
  const f = parseJob(text);
  return [whenText(f), doText(f)].filter(Boolean).join(' · ');
}

/** Puts the editor back in its hiding place, out of any list item. */
function parkEditor() {
  const jed = $('#jed');
  show(jed, false);
  $('#jpark').append(jed);
}

function closeEditor() {
  editing = null;
  parkEditor();
  renderJobs();
}

const itemId = (id) => (id === NEW ? 'job-new' : `job-${id}`);

function openEditor(id) {
  editing = id;
  parkEditor();
  renderJobs();
  $('#jmsg').textContent = '';
  $('#jsave').disabled = false;
  if (limits) setLimitOptions();  // names may have arrived since
  fillEditor(id === NEW ? '' : byId(id).def);
  show($('#jclear'), id !== NEW);
  const body = $(`#${itemId(id)}-body`);
  body.append($('#jed'));
  show($('#jed'), true);
  if (id === NEW) $('#jn').focus();
  body.scrollIntoView({ behavior: 'smooth', block: 'nearest' });
}

function statusChip(job) {
  let cls = 'chip';
  if (job.status.startsWith('Error')) cls = 'chip fault';
  else if (job.on) cls = 'chip ok';
  return h('span', { class: cls }, job.status);
}

/** A change made in the list itself: if it's refused, says why and shows the job as it was. */
async function changeJob(job, change) {
  const error = await postJob({ op: 'edit', id: job.id, ...change });
  if (error) renderJobs();
  $('#jfail').textContent = error && `${job.name}: ${error}`;
}

function jobControls(job) {
  if (!job) return [];
  const enabled = h('label', { class: 'item-on' }, h('input', {
    type: 'checkbox',
    checked: job.en,
    'aria-label': `${job.name} on`,
    onchange: (ev) => changeJob(job, { en: ev.target.checked ? 1 : 0 }),
  }), 'On');
  const runNow = !job.status.startsWith('Error') && h('button', {
    class: 'btn x go', title: 'Run once now', 'aria-label': `Run ${job.name} once now`,
    onclick: () => changeJob(job, { run: 1 }),
  }, icon('play'));
  return [statusChip(job), enabled, runNow];
}

/** A job's item; `job` is undefined for the one being added. */
function jobItem(job) {
  const id = job ? job.id : NEW;
  const open = editing === id;
  const toggle = h('button', {
    class: 'item-toggle',
    'aria-expanded': open ? 'true' : 'false',
    'aria-controls': `${itemId(id)}-body`,
    onclick: () => (open ? closeEditor() : openEditor(id)),
  }, h('span', { class: 'item-name' }, job ? job.name : 'New job'),
  h('span', { class: 'item-sub' }, job ? describeJob(job.def) : 'Not saved yet'));
  return h('li', { class: open ? 'item open' : 'item', id: itemId(id) },
    h('div', { class: 'item-head' }, toggle, jobControls(job)),
    h('div', { class: 'item-body', id: `${itemId(id)}-body`, hidden: !open }));
}

/** The jobs, and the one being added. */
function renderJobs() {
  if (!jobs) return;
  if (editing !== null && editing !== NEW && !byId(editing)) {  // removed meanwhile
    editing = null;
    parkEditor();
  }
  const open = editing !== null && $('#jed').parentElement !== $('#jpark');
  if (open) $('#jpark').append($('#jed'));
  const items = jobs.jobs.map(jobItem);
  if (editing === NEW) items.unshift(jobItem(undefined));
  fill($('#jobs'), items);
  if (open) $(`#${itemId(editing)}-body`).append($('#jed'));
  const most = limits?.max_jobs ?? jobs.jobs.length;
  const room = most - jobs.jobs.length;
  show($('#jempty'), items.length === 0);
  $('#jcount').textContent = room > 0 ? `${jobs.jobs.length} set up · room for ${room} more` : `${jobs.jobs.length} set up · that's the most there can be`;
  $('#jadd').disabled = room <= 0 || editing !== null;
}

/** The names of the jobs that switch `target` (e.g. "relay1"). */
export function jobsUsing(target) {
  if (!jobs) return [];
  return jobs.jobs.filter((job) => relayCode(parseJob(job.def).do) === target).map((job) => job.name);
}

/** The jobs: { name, status, on, error }. */
export function jobSummaries() {
  if (!jobs) return [];
  return jobs.jobs.map((job) => ({ name: job.name, status: job.status, on: job.on, error: job.status.startsWith('Error') }));
}

/** The options that depend on what the controller has (zones, dimmers, relays, jobs). */
function setLimitOptions() {
  setOptions($('#jsrc'), sources());
  setOptions($('#jdo'), [
    ...range(limits.aux).map((n) => [`relay${n}`, relayName(n)]),
    ['ha', 'Something in Home Assistant'],
    ['sound', 'Only the buzzer'],
  ]);
}

export async function loadJobs(render = true) {
  try {
    jobs = await getJson('/api/jobs');
    if (jobs.limits) {
      limits = jobs.limits;
      if (editing === null) setLimitOptions();
    }
    if (render) renderJobs();
    onChange();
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
  $('#jsave').disabled = true;  // until it's opened again, or refused
  const error = await postJob(editing === NEW ? { op: 'add', def: text, en: 1 } : { op: 'edit', id: editing, def: text });
  if (error) {
    $('#jsave').disabled = false;
    fill(message, h('span', { class: 'err' }, error));
    return;
  }
  message.textContent = 'Saved';
  setTimeout(closeEditor, 700);
}

async function removeJob() {
  const job = byId(editing);
  // eslint-disable-next-line no-alert
  if (!job || !window.confirm(`Remove “${job.name}”?`)) return;
  const error = await postJob({ op: 'remove', id: job.id });
  if (error) {
    fill($('#jmsg'), h('span', { class: 'err' }, error));
    return;
  }
  closeEditor();
}

/** Sets up the Jobs view; `changed` is called whenever the jobs are reloaded. */
export function initJobs(changed) {
  onChange = changed;
  $$('#jed input, #jed select, #jed textarea:not(#jraw)').forEach((e) => e.addEventListener('input', refreshEditor));
  $('#jraw').oninput = () => {
    const text = $('#jraw').value;
    const focused = document.activeElement;
    fillEditor(text);
    $('#jraw').value = text;
    focused.focus();
  };
  $('#jcancel').onclick = closeEditor;
  $('#jclear').onclick = removeJob;
  $('#jsave').onclick = saveEditor;
  $('#jadd').onclick = () => openEditor(NEW);
  loadJobs();
  setInterval(() => loadJobs(editing === null), REFRESH_EVERY);
}
