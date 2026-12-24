// The drawing set is dark by default; this button switches to light, remembered in this browser.
(function () {
  'use strict';
  var KEY = 'viv-theme';
  var root = document.documentElement;
  var button = document.getElementById('theme');

  function apply(light) {
    if (light) root.dataset.theme = 'light';
    else delete root.dataset.theme;
    button.textContent = light ? 'Dark mode' : 'Light mode';
  }

  try {
    apply(localStorage.getItem(KEY) === 'light');
  } catch (e) {
    apply(false);  // storage blocked: dark, as by default
  }
  button.addEventListener('click', function () {
    var light = root.dataset.theme !== 'light';
    apply(light);
    try {
      localStorage.setItem(KEY, light ? 'light' : 'dark');
    } catch (e) {
      // storage blocked: it just isn't remembered
    }
  });
}());

// The danger warning shows until "I understand" is pressed, then not again in this browser. A button
// in the header brings it back.
(function () {
  'use strict';
  var KEY = 'viv-danger-read';
  var warning = document.querySelector('.danger');
  var again = document.getElementById('danger-show');
  var accept = document.createElement('button');
  accept.type = 'button';
  accept.textContent = 'I understand';
  warning.append(accept);

  function show(on) {
    warning.hidden = !on;
    again.hidden = on;
  }

  try {
    show(localStorage.getItem(KEY) !== 'yes');
  } catch (e) {
    show(true);  // storage blocked: shown each time
  }
  accept.addEventListener('click', function () {
    show(false);
    try {
      localStorage.setItem(KEY, 'yes');
    } catch (e) {
      // storage blocked: it's shown again next time
    }
  });
  again.addEventListener('click', function () {
    show(true);
    warning.scrollIntoView({ block: 'start' });
  });
}());

// On a phone each drawing starts fitted to the screen. Tapping it (or its button) zooms in on that
// spot, to scroll around at full size; tapping again fits it. Wider screens are unaffected.
document.querySelectorAll('figure.sheet').forEach(function (sheet) {
  'use strict';
  var draw = sheet.querySelector('.draw');
  var button = document.createElement('button');
  button.type = 'button';
  button.className = 'zoom';

  function show(full, fx, fy) {
    draw.classList.toggle('full', full);
    draw.classList.toggle('fit', !full);
    button.textContent = full ? 'Fit to screen' : 'Zoom in';
    if (full) {
      draw.scrollLeft = fx * draw.scrollWidth - draw.clientWidth / 2;
      draw.scrollTop = fy * draw.scrollHeight - draw.clientHeight / 2;
    }
  }

  button.addEventListener('click', function () { show(draw.classList.contains('fit'), 0, 0); });
  draw.addEventListener('click', function (e) {
    if (!matchMedia('(max-width:760px)').matches) return;
    var box = draw.querySelector('svg').getBoundingClientRect();
    show(draw.classList.contains('fit'), (e.clientX - box.left) / box.width, (e.clientY - box.top) / box.height);
  });
  sheet.querySelector('.strip').append(button);
  show(false);
});
