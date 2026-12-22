// The safety warning: in full the first time this browser opens the page, until it's accepted;
// after that a line at the foot of every tab, which opens it again.

import { $, show } from './dom.js';

const KEY = 'viv-danger-read';

function read() {
  try {
    return localStorage.getItem(KEY) === 'yes';
  } catch {
    return false;  // storage blocked: shown each time
  }
}

function accept() {
  try {
    localStorage.setItem(KEY, 'yes');
  } catch {
    // storage blocked: it's shown again next time
  }
  show($('#dangernote'), false);
}

export function initWarning() {
  show($('#dangernote'), !read());
  $('#dangerok').onclick = accept;
  $('#dangershow').onclick = () => {
    show($('#dangernote'), true);
    $('#dangernote').scrollIntoView({ block: 'start' });
    $('#dangerok').focus();
  };
}
