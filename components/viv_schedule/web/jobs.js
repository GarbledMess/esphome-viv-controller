// Jobs: the list, and an editor that reads and writes the one-line job text (see README "Jobs").

import { getJson, postForm } from './api.js';
import { $, $$, fill, h, setOptions, show } from './dom.js';

const MAX_LENGTH = 255;
const JOB_COUNT = 8;
const SOURCES = [
  ['z1t', 'Zone 1 temperature'], ['z2t', 'Zone 2 temperature'], ['z3t', 'Zone 3 temperature'],
  ['z1h', 'Zone 1 humidity'], ['z2h', 'Zone 2 humidity'], ['z3h', 'Zone 3 humidity'],
  ['z1d', 'Zone 1 above its target by'], ['z2d', 'Zone 2 above its target by'], ['z3d', 'Zone 3 above its target by'],
  ['h1', 'Heater 1 output %'], ['h2', 'Heater 2 output %'], ['h3', 'Heater 3 output %'], ['h4', 'Heater 4 output %'],
  ['alarm', 'Any alarm'], ['scram', 'SCRAM tripped'], ['ha', 'A Home Assistant entity'],
];
const OPS_FLAG = [['on', 'is on'], ['off', 'is off']];
const OPS_NUMBER = [['<', 'is below'], ['>', 'is above']];
const OPS_HA = [...OPS_NUMBER, ['=', 'is'], ['!=', 'is not'], ...OPS_FLAG];

let jobs = null;
let editing = -1;

const isFlag = (s) => s === 'alarm' || s === 'scram' || /^job\d+$/.test(s);
const val = (sel) => $(sel).value.trim();
const setVal = (sel, x) => { $(sel).value = x === null || x === undefined ? '' : x; };
const sourceOf = (v) => (v.startsWith('ha:') ? ['ha', v.slice(3)] : [v, '']);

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
      fields.data = t.slice(t.indexOf('=', i) + 1).split('&').map((x) => x.trim()).filter((x) => x);
      break;
    }
    if (eq >= 0) fields[key] = field.slice(eq + 1).trim();
    if (k < 0) break;
    i = k + 1;
  }
  return fields;
}

/** The editor's fields -> job text. */
function buildJob() {
  const run = val('#jrun');
  const parts = [];
  const name = val('#jn').replace(/[;&]/g, ' ');
  if (name) parts.push(`name=${name}`);
  parts.push(`run=${run}`);
  if (val('#jfrom') && val('#jto')) parts.push(`from=${val('#jfrom')}`, `to=${val('#jto')}`);
  if (run === 'times') parts.push(`at=${val('#jat').replace(/\s+/g, '')}`);
  if (run === 'every') parts.push(`every=${val('#jevery')}`);
  if (val('#jfor') && run !== 'window') parts.push(`for=${val('#jfor')}${$('#jforu').value}`);
  if (run === 'when') {
    let src = val('#jsrc');
    const op = val('#jop');
    if (src === 'ha') src = `ha:${val('#jha')}`;
    if (op === 'on' || op === 'off') parts.push(`if=${op === 'off' ? '!' : ''}${src}`);
    else if (op === '=' || op === '!=') parts.push(`if=${src}${op}${val('#jthr')}`);
    else parts.push(`if=${src}${op}${val('#jthr').replace(/\s+/g, '')}`);
    if (val('#jhys') !== '' && (op === '<' || op === '>')) parts.push(`hys=${val('#jhys')}`);
  }
  if (val('#jmax')) parts.push(`max=${val('#jmax')}`);
  if (val('#jrest')) parts.push(`rest=${val('#jrest')}`);
  parts.push(`do=${val('#jdo')}`);
  if (val('#jsound')) parts.push(`sound=${val('#jsound').replace(/;/g, '')}`);
  if (val('#jdo') === 'ha') {
    if (val('#jent')) parts.push(`entity=${val('#jent')}`);
    if (val('#jstart')) parts.push(`start=${val('#jstart')}`);
    if (val('#jstop')) parts.push(`stop=${val('#jstop')}`);
    if (val('#jlsrc')) {
      let src = val('#jlsrc');
      if (src === 'ha') src = `ha:${val('#jsrc') === 'ha' && run === 'when' ? val('#jha') : val('#jlha')}`;
      parts.push(`level=${src}:${val('#jlpts').replace(/\s+/g, '')}`);
      if (val('#jlstep')) parts.push(`step=${val('#jlstep')}`);
    }
    const data = val('#jdata').split('\n').map((x) => x.trim()).filter((x) => x);
    if (data.length) parts.push(`data=${data.join('&')}`);
  }
  return parts.join(';');
}

/** Shows the fields that apply, and the job text they make. */
function refreshEditor() {
  const run = $('#jrun').value;
  const src = $('#jsrc').value;
  const toHa = $('#jdo').value === 'ha';
  show($('#lat'), run === 'times');
  show($('#levery'), run === 'every');
  show($('#lif'), run === 'when');
  show($('#lfor'), run !== 'window');
  $('#winhint').textContent = run === 'window'
    ? 'On from the first time until the second'
    : 'Optional: only between these times (blank = all day)';
  $('#forhint').textContent = run === 'times' || run === 'every'
    ? 'Required'
    : 'Optional: pulses this long, repeated after the rest while it still holds';

  show($('#jha'), src === 'ha');
  let ops = OPS_NUMBER;
  if (isFlag(src)) ops = OPS_FLAG;
  else if (src === 'ha') ops = OPS_HA;
  setOptions($('#jop'), ops);
  const op = $('#jop').value;
  const textual = op === '=' || op === '!=';
  const flag = op === 'on' || op === 'off';
  show($('#jthr'), !flag);
  $('#jthr').placeholder = textual ? 'a state, e.g. heat' : '60 or 08:00=70, 20:00=85';
  show($('#lhys'), run === 'when' && !flag && !textual);
  $('#ifhint').textContent = src === 'ha'
    ? 'Entity id, with an attribute after a second dot if needed: climate.viv.current_temperature. '
      + 'On means on, open, home, detected or playing.'
    : 'A threshold can change through the day: 08:00=70, 20:00=85 means 70 from 08:00, 85 from 20:00.';

  const levelSource = $('#jlsrc');
  setOptions(levelSource, [
    ['', 'No: fixed data'],
    ['time', 'Following the time of day'],
    ...SOURCES.filter(([s]) => !isFlag(s)).map(([s, label]) => [s, `From ${label.replace('A Home', 'a Home')}`]),
  ]);
  $$('.ha').forEach((e) => show(e, toHa));
  $$('.jl').forEach((e) => show(e, toHa && levelSource.value !== ''));
  show($('#ljlha'), toHa && levelSource.value === 'ha' && !(src === 'ha' && run === 'when'));
  $('#jlpts').placeholder = levelSource.value === 'time' ? '07:00=0, 08:00=100, 19:00=100, 20:00=0' : '0=30, 3=100';
  $('#jraw').value = buildJob();
}

/** Job text -> the editor's fields. */
function fillEditor(text) {
  const f = parseJob(text);
  const spaced = (s) => (s || '').split(',').join(', ');
  setVal('#jn', f.name);
  $('#jrun').value = f.run || 'window';
  setVal('#jfrom', f.from);
  setVal('#jto', f.to);
  setVal('#jat', spaced(f.at));
  setVal('#jevery', f.every);
  const dur = (f.for || '').match(/^([\d.]+)([smh]?)$/);
  setVal('#jfor', dur ? (dur[2] === 'h' ? dur[1] * 60 : dur[1]) : '');
  $('#jforu').value = dur && (dur[2] === 'm' || dur[2] === 'h') ? 'm' : 's';

  let cond = f.if || '';
  let negated = false;
  if (cond[0] === '!' && !/[<>=]/.test(cond)) {
    negated = true;
    cond = cond.slice(1);
  }
  const m = cond.match(/^(ha:[a-z0-9_.]+|[a-z0-9]+)\s*(!=|<|>|=)?(.*)$/);
  let haEntity = '';
  if (m) {
    const [s, e] = sourceOf(m[1]);
    $('#jsrc').value = s;
    haEntity = e;
  } else {
    $('#jsrc').value = 'z1h';
  }
  const level = f.level || '';
  const colon = level.indexOf(':', level.startsWith('ha:') ? 3 : 0);
  let levelSrc = '';
  let levelPoints = '';
  let levelHa = '';
  if (colon > 0) {
    [levelSrc, levelHa] = sourceOf(level.slice(0, colon));
    levelPoints = spaced(level.slice(colon + 1));
  }
  setVal('#jha', haEntity || levelHa);
  setVal('#jlha', levelHa);
  refreshEditor();
  $('#jop').value = m && m[2] ? m[2] : (negated ? 'off' : 'on');
  refreshEditor();
  setVal('#jthr', m && m[2] ? spaced(m[3]) : '');
  setVal('#jhys', f.hys);
  setVal('#jmax', f.max);
  setVal('#jrest', f.rest);
  $('#jdo').value = f.do || 'aux1';
  setVal('#jent', f.entity);
  setVal('#jstart', f.start);
  setVal('#jstop', f.stop);
  setVal('#jsound', f.sound);
  refreshEditor();
  $('#jlsrc').value = levelSrc;
  setVal('#jlpts', levelPoints);
  setVal('#jlstep', f.step);
  $('#jdata').value = (f.data || []).join('\n');
  refreshEditor();
}

async function postJob(i, fields) {
  const { ok, data } = await postForm('/api/jobs', { i: i + 1, ...fields });
  setTimeout(loadJobs, 600);
  return ok ? '' : data.error || 'Rejected';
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

function jobRow(job, i) {
  const f = parseJob(job.def);
  const error = job.status.startsWith('Error');
  let name = h('span', { class: 'st' }, 'Unused');
  if (job.def) name = f.name || h('span', { class: 'st' }, '(no name)');
  let statusClass = '';
  if (error) statusClass = 'err';
  else if (job.on) statusClass = 'on';
  const enabled = job.def && h('input', {
    type: 'checkbox',
    checked: job.en,
    onchange: (ev) => postJob(i, { en: ev.target.checked ? 1 : 0 }),
  });
  const runNow = job.def && !error && h('button', {
    class: 'btn x go', title: 'Run once now', onclick: () => postJob(i, { run: 1 }),
  }, '▶');
  const edit = h('button', { class: 'btn x plain', onclick: () => openEditor(i) }, 'Edit');
  return h('tr', {},
    h('td', {}, String(i + 1)),
    h('td', {}, name),
    h('td', { class: statusClass }, job.status),
    h('td', {}, enabled),
    h('td', { class: 'actions' }, runNow, runNow ? ' ' : null, edit));
}

export async function loadJobs() {
  try {
    jobs = await getJson('/api/jobs');
    fill($('#jobs'), jobs.jobs.map(jobRow));
  } catch {
    // shown again on the next poll
  }
}

export function initJobs() {
  const jobSources = Array.from({ length: JOB_COUNT }, (_, k) => [`job${k + 1}`, `Job ${k + 1} running`]);
  setOptions($('#jsrc'), [...SOURCES, ...jobSources]);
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
  $('#jsave').onclick = async () => {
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
  };
  loadJobs();
  setInterval(() => {
    if (editing < 0) loadJobs();
  }, 5000);
}
