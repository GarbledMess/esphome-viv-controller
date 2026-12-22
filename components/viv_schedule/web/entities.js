// The device's own entities, through ESPHome's web server (GET /<domain>/<name>, POST
// /<domain>/<name>/<action>). The Tests view and the status pill use these, so they always show
// what Home Assistant and the "All entities" page show.

import { PATIENCE } from './api.js';

function url(domain, name, action) {
  const base = `/${domain}/${encodeURIComponent(name)}`;
  return action ? `${base}/${action}` : base;
}

/** The entity's JSON (with min, max, step and options when `all`), null if the device has no such
 *  entity, or undefined if it didn't answer. */
export async function getEntity(domain, name, all = false) {
  try {
    const response = await fetch(url(domain, name) + (all ? '?detail=all' : ''), { signal: AbortSignal.timeout(PATIENCE) });
    return response.ok ? await response.json() : null;
  } catch {
    return undefined;
  }
}

async function post(domain, name, action, params = {}) {
  const query = new URLSearchParams(params).toString();
  try {
    const response = await fetch(url(domain, name, action) + (query ? `?${query}` : ''), { method: 'POST', signal: AbortSignal.timeout(PATIENCE) });
    return response.ok;
  } catch {
    return false;
  }
}

export const setNumber = (name, value) => post('number', name, 'set', { value });
export const setSelect = (name, option) => post('select', name, 'set', { option });
export const setSwitch = (name, on) => post('switch', name, on ? 'turn_on' : 'turn_off');
export const press = (name) => post('button', name, 'press');
export const setText = (name, value) => post('text', name, 'set', { value });
