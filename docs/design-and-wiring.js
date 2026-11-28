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
