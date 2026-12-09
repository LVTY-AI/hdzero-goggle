/* Bottom tab bar shared by all portal pages. Load with <script src="/nav.js" defer>.
 * A page with <body data-autohide> gets a bar that hides 3 s after load and after
 * each tap, and comes back on any tap (used over the live video). While it is
 * shown there, <body> has class tabs-shown. */
(function () {
  'use strict';
  var HIDE_MS = 3000;
  var SVG = '<svg viewBox="0 0 24 24" width="24" height="24" aria-hidden="true" focusable="false">';
  var PAGES = [
    { href: '/', label: 'Live', icon: SVG + '<circle cx="12" cy="12" r="5" fill="currentColor"/>' +
      '<circle cx="12" cy="12" r="9" fill="none" stroke="currentColor" stroke-width="2"/></svg>' },
    { href: '/recordings', label: 'Recordings', icon: SVG +
      '<rect x="3" y="3" width="8" height="8" rx="1.5" fill="currentColor"/>' +
      '<rect x="13" y="3" width="8" height="8" rx="1.5" fill="currentColor"/>' +
      '<rect x="3" y="13" width="8" height="8" rx="1.5" fill="currentColor"/>' +
      '<rect x="13" y="13" width="8" height="8" rx="1.5" fill="currentColor"/></svg>' }
  ];

  var path = location.pathname;
  if (path.length > 1 && path.charAt(path.length - 1) === '/') path = path.slice(0, -1);

  var nav = document.createElement('nav');
  nav.id = 'tabs';
  PAGES.forEach(function (p) {
    var a = document.createElement('a');
    a.href = p.href;
    if (p.href === path) a.setAttribute('aria-current', 'page');
    var i = document.createElement('span');
    i.className = 'tab-icon';
    i.innerHTML = p.icon;
    var l = document.createElement('span');
    l.className = 'tab-label';
    l.textContent = p.label;
    a.appendChild(i);
    a.appendChild(l);
    nav.appendChild(a);
  });
  document.body.appendChild(nav);

  if (!document.body.hasAttribute('data-autohide')) return;
  var timer = 0;
  function shown(on) {
    nav.classList.toggle('tabs-hidden', !on);
    document.body.classList.toggle('tabs-shown', on);
  }
  function show() {
    shown(true);
    clearTimeout(timer);
    timer = setTimeout(function () { shown(false); }, HIDE_MS);
  }
  // A tap that starts while the bar is hidden only reveals it: its click arrives after
  // touchend has already shown the bar, so cancel that click on a tab.
  // The mousedown a browser fires for a touch comes after touchend (bar already shown),
  // so mousedown only counts when no touch came just before it.
  var startedHidden = false, lastTouch = 0;
  function down() { startedHidden = nav.classList.contains('tabs-hidden'); }
  document.addEventListener('touchstart', function () { lastTouch = Date.now(); down(); },
                            { capture: true, passive: true });
  document.addEventListener('mousedown', function () {
    if (Date.now() - lastTouch > 1000) down();
  }, true);
  nav.addEventListener('click', function (e) {
    if (startedHidden) e.preventDefault();
    startedHidden = false;
  });
  // Passive: the page's own tap handlers (tap to play) must still see every tap.
  document.addEventListener('click', show, { passive: true });
  document.addEventListener('touchend', show, { passive: true });
  show();
})();
