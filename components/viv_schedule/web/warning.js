// The safety warning: at the top of every tab until someone presses "I understand". The controller
// remembers that, so no browser is shown it again. Settings has a button to read it again.

import { postForm } from './api.js';
import { $, show, showSaved } from './dom.js';
import { app } from './state.js';

let accepted = false;  // here, just now: the next reading of the state may still be from before
let reopened = false;

/** Shows the warning if it hasn't been accepted, or has been asked for. */
export function renderWarning() {
  show($('#dangernote'), reopened || !(accepted || app.state.warning_read));
}

async function accept() {
  const { ok, data } = await postForm('/api/warning', { read: 1 });
  if (!ok) {
    showSaved($('#dangermsg'), false, data.error);
    return;
  }
  accepted = true;
  reopened = false;
  show($('#dangernote'), false);
}

function reopen() {
  reopened = true;
  show($('#dangernote'), true);
  $('#dangernote').scrollIntoView({ block: 'start' });
  $('#dangerok').focus();
}

export function initWarning() {
  $('#dangerok').onclick = accept;
  $('#dangershow').onclick = reopen;
}
