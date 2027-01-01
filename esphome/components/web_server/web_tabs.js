(function () {
  'use strict';

  var FONT = 'font-family:-apple-system,system-ui,Helvetica,Roboto,Oxygen,Ubuntu,sans-serif;color:inherit;position:relative';
  var BAR = 'display:flex;gap:4px;margin-top:1em';
  var TAB = 'display:inline-flex;max-width:45%;font-weight:400;padding-inline:1.5em;padding-top:.5em;padding-bottom:.5em;' +
    'align-items:center;border-radius:12px 12px 0 0;cursor:pointer;user-select:none;transition:background-color 150ms;' +
    'white-space:nowrap;overflow:hidden;text-overflow:ellipsis;background-color:';
  var TAB_OFF = 'rgba(127,127,127,.12)';
  var TAB_ON = 'rgba(127,127,127,.3)';
  var PANEL = 'position:relative;border:2px solid rgba(127,127,127,.3);padding:0;overflow:hidden';

  var known = {};
  var strip = null;
  var items = [];
  var selected = null;
  var picked = false;

  function el(tag, css, text) {
    var e = document.createElement(tag);
    if (css) e.style.cssText = css;
    if (text !== undefined) e.textContent = text;
    return e;
  }

  function place(card, tries) {
    var app = document.querySelector('esp-app');
    var root = app && app.shadowRoot;
    var log = root && root.querySelector('esp-log');
    var anchor = log || (root && root.querySelector('esp-entity-table'));
    if (anchor && anchor.parentNode) {
      anchor.parentNode.insertBefore(card, anchor);
      return;
    }
    if (tries < 20) {
      setTimeout(function () {
        place(card, tries + 1);
      }, 100);
      return;
    }
    (app && app.parentNode ? app.parentNode : document.body).appendChild(card);
  }

  function build() {
    var card = el('div', FONT);
    card.id = 'esph-tabs';
    var bar = el('div', BAR);
    card.appendChild(bar);
    strip = { card: card, bar: bar };
    place(card, 0);
  }

  function widen() {
    strip.bar.dispatchEvent(new CustomEvent('log-tab-header-double-clicked', { bubbles: true, composed: true }));
  }

  function select(id) {
    selected = id;
    items.forEach(function (item) {
      var on = item.id === id;
      item.tab.style.backgroundColor = on ? TAB_ON : TAB_OFF;
      if (item.panel) item.panel.style.display = on ? '' : 'none';
      else item.element.style.display = on ? '' : 'none';
      if (on && item.onShow) item.onShow();
    });
  }

  function add(id, title, element, options) {
    if (!strip) build();
    options = options || {};
    var order = known[id] ? known[id].order : items.length + 1000;
    var item = { id: id, order: order, element: element, panel: null, onShow: options.onShow || null };
    item.tab = el('div', TAB + TAB_OFF, known[id] ? known[id].title : title);
    item.tab.addEventListener('dblclick', widen);
    item.tab.addEventListener('click', function () {
      picked = true;
      select(id);
    });
    var at = 0;
    while (at < items.length && items[at].order <= order) at++;
    strip.bar.insertBefore(item.tab, at < items.length ? items[at].tab : null);
    items.splice(at, 0, item);
    if (options.inPlace) {
      if (element.parentNode) element.parentNode.insertBefore(strip.card, element);
    } else {
      item.panel = el('div', PANEL);
      item.panel.style.display = 'none';
      item.panel.appendChild(element);
      strip.card.appendChild(item.panel);
    }
    select(picked && selected !== null ? selected : items[0].id);
    return true;
  }

  function command(name, args, done) {
    var xhr = new XMLHttpRequest();
    xhr.open('POST', '/command/' + encodeURIComponent(name), true);
    xhr.setRequestHeader('Content-Type', 'application/json');
    xhr.onload = function () {
      var body = null;
      try {
        body = JSON.parse(xhr.responseText);
      } catch (e) {
        body = null;
      }
      if (body === null) done(false, null, 'no answer from the device (HTTP ' + xhr.status + ')');
      else done(body.success === true, body.data, body.error || '');
    };
    xhr.onerror = function () {
      done(false, null, 'no answer from the device (HTTP 0)');
    };
    xhr.send(JSON.stringify(args || {}));
  }

  function load(urls) {
    if (!urls.length) return;
    var script = document.createElement('script');
    script.src = urls[0];
    script.onload = script.onerror = function () {
      load(urls.slice(1));
    };
    document.body.appendChild(script);
  }

  function start() {
    var xhr = new XMLHttpRequest();
    xhr.open('GET', '/tabs', true);
    xhr.onload = function () {
      var body = null;
      try {
        body = JSON.parse(xhr.responseText);
      } catch (e) {
        body = null;
      }
      if (xhr.status !== 200 || !body || !body.tabs) return;
      var urls = [];
      body.tabs.forEach(function (tab, index) {
        known[tab.id] = { title: tab.title, order: index };
        urls.push(tab.url);
      });
      window.ESPH_COMMAND = command;
      window.ESPH_TABS = {
        add: body.strip ? add : function () {
          return false;
        }
      };
      load(urls);
    };
    xhr.send();
  }

  if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', start);
  else start();
})();
