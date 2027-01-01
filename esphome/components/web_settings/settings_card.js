(function () {
  'use strict';

  var GROUP_DEFAULT = 255;
  var WEB_OFF = 4;
  var MOVED = '#03a9f4';
  var CELL = 'text-align:left;padding:6px 8px;border-bottom:1px solid rgba(127,127,127,.25)';
  var BTN = 'padding:3px 8px;border-radius:5px;border:0;background:rgba(127,127,127,.25);color:inherit;cursor:pointer;margin-left:4px';

  var groups = [];
  var defaults = [];
  var entities = [];
  var states = {};
  var busy = false;
  var view, errorLine;

  function el(tag, css, text) {
    var e = document.createElement(tag);
    if (css) e.style.cssText = css;
    if (text !== undefined) e.textContent = text;
    return e;
  }

  function showError(text) {
    errorLine.textContent = text || '';
  }

  function id(e) {
    return e.kind + '/' + e.key;
  }

  function path(e) {
    return '/' + e.kind + '/' + encodeURIComponent(e.name);
  }

  function request(method, url, done) {
    var xhr = new XMLHttpRequest();
    xhr.open(method, url, true);
    xhr.onload = function () {
      var body = null;
      try {
        body = JSON.parse(xhr.responseText);
      } catch (e) {
        body = null;
      }
      done(xhr.status >= 200 && xhr.status < 300, body, xhr.status);
    };
    xhr.onerror = function () {
      done(false, null, 0);
    };
    xhr.send();
  }

  function act(e, action, query) {
    request('POST', path(e) + '/' + action + (query || ''), function (ok, body, status) {
      if (ok) {
        showError('');
        return;
      }
      showError(e.name + ': not changed (HTTP ' + status + ')');
      fetchState(e, render);
    });
  }

  function toggle(e, state) {
    var on = state.value === true || state.state === 'ON';
    var s = el('span', 'display:inline-block;width:34px;height:18px;border-radius:9px;position:relative;vertical-align:middle;cursor:pointer;background:' + (on ? '#44739e' : 'rgba(127,127,127,.45)'));
    s.appendChild(el('span', 'position:absolute;top:2px;width:14px;height:14px;border-radius:50%;background:#fff;left:' + (on ? '18px' : '2px')));
    s.addEventListener('click', function () {
      state.value = !on;
      state.state = on ? 'OFF' : 'ON';
      act(e, on ? 'turn_off' : 'turn_on');
      render();
    });
    return s;
  }

  function field(e, state, type, css) {
    var input = el('input', css);
    input.type = type;
    input.value = state.value === undefined || state.value === null ? '' : String(state.value);
    input.addEventListener('change', function () {
      state.value = input.value;
      act(e, 'set', '?value=' + encodeURIComponent(input.value));
    });
    return input;
  }

  function control(e, state) {
    if (e.kind === 'switch') return toggle(e, state);
    if (e.kind === 'button') {
      var press = el('button', BTN, 'Press');
      press.addEventListener('click', function () {
        act(e, 'press');
      });
      return press;
    }
    if (e.kind === 'select') {
      var select = el('select');
      (state.option || []).forEach(function (name) {
        var o = el('option', '', name);
        o.value = name;
        select.appendChild(o);
      });
      select.value = state.value;
      select.addEventListener('change', function () {
        state.value = select.value;
        act(e, 'set', '?option=' + encodeURIComponent(select.value));
      });
      return select;
    }
    if (e.kind === 'number') {
      var row = el('div', 'display:flex;gap:6px;align-items:center');
      var number = field(e, state, 'number', 'width:90px');
      number.min = state.min_value;
      number.max = state.max_value;
      number.step = state.step;
      row.appendChild(number);
      if (state.uom) row.appendChild(el('span', '', state.uom));
      return row;
    }
    if (e.kind === 'text') {
      var text = field(e, state, state.mode === 1 ? 'password' : 'text', 'width:200px');
      if (state.max_length > 0) text.maxLength = state.max_length;
      return text;
    }
    if (e.kind === 'date' || e.kind === 'time') return field(e, state, e.kind, '');
    if (e.kind === 'datetime') return field(e, state, 'text', 'width:200px');
    return el('span', 'opacity:.7', state.state === undefined ? '' : String(state.state));
  }

  function groupSelect(e) {
    var select = el('select');
    var first = el('option', '', 'Default');
    first.value = '';
    select.appendChild(first);
    groups.forEach(function (g) {
      var o = el('option', '', g.name);
      o.value = g.name;
      select.appendChild(o);
    });
    var moved = e.id !== GROUP_DEFAULT;
    select.value = moved ? e.group : '';
    if (moved) select.style.color = MOVED;
    select.addEventListener('change', function () {
      window.ESPH_COMMAND('entity_group_set', { kind: e.kind, key: String(e.key), group: select.value }, function (ok, data, error) {
        showError(ok ? '' : error);
        load(false);
      });
    });
    return select;
  }

  function render() {
    var order = [];
    defaults.forEach(function (name) {
      if (order.indexOf(name) < 0) order.push(name);
    });
    groups.forEach(function (g) {
      if (order.indexOf(g.name) < 0) order.push(g.name);
    });
    entities.forEach(function (e) {
      if (order.indexOf(e.group) < 0) order.push(e.group);
    });
    var table = el('table', 'border-collapse:collapse;width:100%;font-size:14px');
    var head = el('tr');
    head.appendChild(el('th', CELL + ';font-size:12px;opacity:.7', 'Entity'));
    head.appendChild(el('th', CELL + ';font-size:12px;opacity:.7', ''));
    head.appendChild(el('th', CELL + ';font-size:12px;opacity:.7', 'Group'));
    table.appendChild(head);
    order.forEach(function (name) {
      var rows = entities.filter(function (e) {
        return e.group === name && states[id(e)];
      });
      if (!rows.length) return;
      var title = el('tr');
      var cell = el('td', CELL);
      cell.colSpan = 3;
      cell.appendChild(el('b', '', name));
      title.appendChild(cell);
      table.appendChild(title);
      rows.forEach(function (e) {
        var row = el('tr');
        row.appendChild(el('td', CELL, e.name));
        var middle = el('td', CELL);
        middle.appendChild(control(e, states[id(e)]));
        row.appendChild(middle);
        var last = el('td', CELL);
        last.appendChild(groupSelect(e));
        row.appendChild(last);
        table.appendChild(row);
      });
    });
    view.textContent = '';
    view.appendChild(table);
    view.appendChild(pkgView);
  }

  var pkgView = el('div', 'margin-top:12px');
  var pkgBusy = false;

  function pkgCommand(name, args, done) {
    window.ESPH_COMMAND(name, args, function (ok, data, error) {
      showError(ok ? '' : error);
      done(ok, data);
    });
  }

  function valueInput(o) {
    var input;
    if (o.allowed && o.allowed.length) {
      input = el('select');
      o.allowed.forEach(function (v) {
        var opt = el('option', '', v);
        opt.value = v;
        input.appendChild(opt);
      });
    } else {
      input = el('input', 'width:200px');
      input.type = o.secret ? 'password' : 'text';
    }
    if (typeof o.value === 'string') input.value = o.value;
    return input;
  }

  function line(label, input, action, extra) {
    var row = el('tr');
    row.appendChild(el('td', CELL + ';font-family:monospace', label));
    var middle = el('td', CELL);
    middle.appendChild(input);
    row.appendChild(middle);
    var last = el('td', CELL);
    var set = el('button', BTN, 'Set');
    set.addEventListener('click', function () {
      action(input.value);
    });
    last.appendChild(set);
    if (extra) last.appendChild(extra);
    row.appendChild(last);
    return row;
  }

  function pkgSection(p, data, table) {
    var rows = [];
    var reload = function () {
      pkgLoad();
    };
    (data.options || []).forEach(function (o) {
      if (!o.editable) return;
      var current = typeof o.set === 'string' ? o.set : o.value;
      var secret = o.type === 'secret' || String(o.type).indexOf('password') >= 0;
      rows.push(line(o.path, valueInput({ allowed: o.allowed, value: current, secret: secret }), function (v) {
        pkgCommand('package_option_set', { name: p.name, path: o.path, value: v }, reload);
      }));
    });
    var records = data.records || {};
    Object.keys(records).forEach(function (list) {
      (records[list] || []).forEach(function (r) {
        Object.keys(r.fields || {}).forEach(function (f) {
          var v = r.fields[f];
          var secret = f === 'secret' || f === 'password';
          var input = valueInput({ value: secret || typeof v !== 'string' ? '' : v, secret: secret });
          rows.push(line(list + '[' + r.name + '].' + f, input, function (value) {
            pkgCommand('package_record_set', { name: p.name, list: list, record: r.name, field: f, value: value }, reload);
          }, null));
        });
        var del = el('button', BTN, 'Remove ' + r.name);
        del.addEventListener('click', function () {
          if (confirm('Remove ' + list + ' ' + r.name + '?')) pkgCommand('package_record_remove', { name: p.name, list: list, record: r.name }, reload);
        });
        var row = el('tr');
        var cell = el('td', CELL);
        cell.colSpan = 3;
        cell.appendChild(del);
        row.appendChild(cell);
        rows.push(row);
      });
    });
    var add = el('tr');
    var cell = el('td', CELL);
    cell.colSpan = 3;
    var inputs = ['list', 'record', 'field', 'value'].map(function (n) {
      var i = el('input', 'width:110px;margin-right:4px');
      i.placeholder = n;
      cell.appendChild(i);
      return i;
    });
    var addBtn = el('button', BTN, 'Add record');
    addBtn.addEventListener('click', function () {
      if (!inputs[0].value || !inputs[1].value || !inputs[2].value) return;
      pkgCommand('package_record_set', { name: p.name, list: inputs[0].value, record: inputs[1].value, field: inputs[2].value, value: inputs[3].value }, reload);
    });
    cell.appendChild(addBtn);
    add.appendChild(cell);
    if (!rows.length) return;
    var title = el('tr');
    var head = el('td', CELL);
    head.colSpan = 3;
    head.appendChild(el('b', '', p.title || p.name));
    title.appendChild(head);
    table.appendChild(title);
    rows.forEach(function (r) {
      table.appendChild(r);
    });
    table.appendChild(add);
  }

  var PKG_PAGE = 6;
  var pkgNames = null;
  var pkgIndex = 0;
  var pkgTable = null;

  function pkgReset() {
    pkgNames = null;
    pkgIndex = 0;
    pkgTable = null;
    pkgView.textContent = '';
  }

  function pkgLoad() {
    if (pkgBusy) return;
    pkgReset();
    pkgPage();
  }

  function pkgPage() {
    if (pkgBusy || (pkgNames && pkgIndex >= pkgNames.length)) return;
    pkgBusy = true;
    var run = function () {
      var end = Math.min(pkgIndex + PKG_PAGE, pkgNames.length);
      var next = function () {
        if (pkgIndex >= end) {
          pkgBusy = false;
          pkgView.textContent = '';
          pkgView.appendChild(el('b', 'font-size:15px', 'Package settings'));
          pkgView.appendChild(pkgTable);
          check();
          return;
        }
        var p = pkgNames[pkgIndex++];
        pkgCommand('package_options', { name: p.name }, function (done, opts) {
          if (done && opts) pkgSection(p, opts, pkgTable);
          next();
        });
      };
      next();
    };
    if (pkgNames) {
      run();
      return;
    }
    pkgCommand('package_list', {}, function (ok, data) {
      if (!ok || !data) {
        pkgBusy = false;
        return;
      }
      pkgNames = data.packages || [];
      pkgTable = el('table', 'border-collapse:collapse;width:100%;font-size:14px');
      run();
    });
  }

  function fetchState(e, done) {
    request('GET', path(e) + '?detail=all', function (ok, body) {
      if (ok && body) states[id(e)] = body;
      else delete states[id(e)];
      done();
    });
  }

  var listOffset = 0;
  var listDone = false;
  var sentinel;

  function fetchStates(rows, done) {
    var i = 0;
    var step = function () {
      while (i < rows.length && states[id(rows[i])]) i++;
      if (i >= rows.length) {
        done();
        return;
      }
      fetchState(rows[i++], step);
    };
    step();
  }

  function check() {
    if (!sentinel || !sentinel.offsetParent) return;
    if (sentinel.getBoundingClientRect().top < window.innerHeight * 3) nextPage();
  }

  function nextPage() {
    if (busy) return;
    if (!listDone) {
      busy = true;
      fetchList();
      return;
    }
    pkgPage();
  }

  function fetchList() {
    window.ESPH_COMMAND('entity_group_list', { kind: '', offset: listOffset, category: 'config' }, function (ok, data, error) {
      if (!ok || !data) {
        busy = false;
        showError(error);
        return;
      }
      var rows = [];
      (data.entities || []).forEach(function (e) {
        if ((e.off & WEB_OFF) === 0) {
          entities.push(e);
          rows.push(e);
        }
      });
      var got = (data.entities || []).length;
      listOffset += data.page || got;
      if (!got || listOffset >= data.count) listDone = true;
      fetchStates(rows, function () {
        busy = false;
        render();
        check();
      });
    });
  }

  function load(fresh) {
    if (busy) return;
    busy = true;
    if (fresh) states = {};
    entities = [];
    listOffset = 0;
    listDone = false;
    pkgReset();
    window.ESPH_COMMAND('entity_groups', {}, function (ok, data, error) {
      if (!ok || !data) {
        busy = false;
        showError(error);
        return;
      }
      showError('');
      groups = data.groups || [];
      defaults = data.defaults || [];
      fetchList();
    });
  }

  function build() {
    var card = el('div', 'margin:1em 0;background:rgba(127,127,127,.08);border-radius:12px;padding:10px 12px');
    card.id = 'esp-settings';
    var head = el('div', 'display:flex;gap:8px;align-items:center;margin-bottom:8px;flex-wrap:wrap');
    head.appendChild(el('b', 'font-size:16px', 'Settings'));
    card.appendChild(head);
    view = el('div');
    card.appendChild(view);
    errorLine = el('div', 'margin-top:8px;color:#e57373;font-size:12px');
    card.appendChild(errorLine);
    sentinel = el('div', 'height:1px');
    card.appendChild(sentinel);
    if (window.IntersectionObserver) {
      new IntersectionObserver(function (seen) {
        if (seen[0].isIntersecting) nextPage();
      }, { rootMargin: '0px 0px 200% 0px' }).observe(sentinel);
    }
    window.addEventListener('scroll', check, { passive: true });
    return card;
  }

  function start() {
    var card = build();
    var shown = function () {
      load(true);
    };
    if (window.ESPH_TABS && window.ESPH_TABS.add('settings', 'Settings', card, { onShow: shown })) {
      card.style.margin = '0';
      return;
    }
    var app = document.querySelector('esp-app');
    var root = app && app.shadowRoot;
    var anchor = root && root.querySelector('esp-entity-table');
    if (anchor && anchor.parentNode) anchor.parentNode.insertBefore(card, anchor.nextSibling);
    else (app && app.parentNode ? app.parentNode : document.body).appendChild(card);
    load(true);
  }

  if (!window.ESPH_COMMAND) return;
  if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', start);
  else start();
})();
