(function () {
  'use strict';

  var tab = 'installed';
  var installed = null;
  var available = null;
  var busyTimer = null;
  var canUpload = false;
  var view, errorLine, nameInput, fileInput, storeSelect, uploadButton, updateButton;

  function call(method, op, params, cb) {
    var name = 'package_' + op;
    var args = {};
    for (var k in params || {}) {
      if (params[k] !== undefined && params[k] !== null) args[k] = String(params[k]);
    }
    if (op === 'install') {
      args = { source: args.source || '', name: args.name || '', package_version: '', abi: '', target: '' };
    } else if (op === 'hold' || op === 'unhold') {
      name = 'package_hold';
      args.hold = op === 'hold';
    } else if (op === 'repo_enable') {
      args.enabled = args.enabled === '1';
    } else if (op === 'download_override') {
      args.enabled = args.enabled === '1';
      args.keep = args.keep === '1';
    }
    window.ESPH_COMMAND(name, args, function (success, data, error) {
      if (method === 'GET') cb(success && data !== null && data !== undefined, data, success ? 200 : 0);
      else cb(true, { success: success, error: error }, 200);
    });
  }

  function probeUpload() {
    var xhr = new XMLHttpRequest();
    xhr.open('GET', '/files/storages', true);
    xhr.onload = function () {
      if (xhr.status !== 200) return;
      canUpload = true;
      nameInput.style.display = '';
      uploadButton.style.display = '';
      updateButton.style.display = window.ESPH_COMMAND ? '' : 'none';
      render();
    };
    xhr.send();
  }

  function el(tag, css, text) {
    var e = document.createElement(tag);
    if (css) e.style.cssText = css;
    if (text !== undefined) e.textContent = text;
    return e;
  }

  function kb(n) {
    n = Number(n) || 0;
    return n >= 1048576 ? (n / 1048576).toFixed(1) + ' MB' : Math.round(n / 1024) + ' KB';
  }

  function showError(text) {
    errorLine.textContent = text || '';
  }

  var BTN = 'padding:3px 8px;border-radius:5px;border:0;background:rgba(127,127,127,.25);color:inherit;cursor:pointer;margin-left:4px';
  var BTN_MAIN = 'padding:3px 8px;border-radius:5px;border:0;background:#44739e;color:#fff;cursor:pointer;margin-left:4px';

  function button(text, main, action) {
    var b = el('button', main ? BTN_MAIN : BTN, text);
    b.addEventListener('click', action);
    return b;
  }

  function act(op, params) {
    call('POST', op, params, function (ok, body, status) {
      if (!ok || !body.success) {
        showError(body && body.error ? body.error : 'no answer from the device (HTTP ' + status + ')');
      } else {
        showError('');
      }
      load();
    });
  }

  function install(params) {
    if (!storeSelect || storeSelect.options.length < 2) {
      act('install', params);
      return;
    }
    call('POST', 'install_store', { store: storeSelect.value }, function () {
      act('install', params);
    });
  }

  function fillStores() {
    if (!storeSelect || !installed) return;
    var keep = storeSelect.value;
    storeSelect.textContent = '';
    (installed.stores || []).forEach(function (s) {
      if (!s.available) return;
      var o = el('option', '', (s.store === 0 ? 'Internal' : s.path) + (s.default ? ' (default)' : ''));
      o.value = String(s.store);
      if (keep === '' ? s.default : keep === o.value) o.selected = true;
      storeSelect.appendChild(o);
    });
    storeSelect.parentNode.style.display = storeSelect.options.length < 2 ? 'none' : '';
  }

  function renderStores() {
    var t = table(['Store', 'Used', 'Packages', 'State']);
    (installed.stores || []).forEach(function (s) {
      var actions = [];
      if (!s.default) actions.push(button('Make default', false, function () {
        act('default_store', { store: String(s.store) });
      }));
      else actions.push(el('span', 'opacity:.7', 'Default'));
      if (s.store !== 0) actions.push(button('Forget', false, function () {
        if (confirm('Forget ' + s.path + '? The file stays.')) act('disk_forget', { path: s.path });
      }));
      var state = s.available ? 'available' : 'not available (medium removed)';
      row(t, [s.store === 0 ? 'Internal (packages partition)' : s.path, kb(s.used) + ' of ' + kb(s.size), String(s.packages),
        el('span', 'color:' + (s.available ? '#8bc34a' : '#9e9e9e'), state)], actions);
    });
    view.appendChild(t);
    var add = el('div', 'margin-top:10px;display:flex;gap:6px;align-items:center');
    add.appendChild(el('span', 'flex:0 0 140px', 'Add existing disk'));
    var a = el('input', 'flex:1');
    a.placeholder = '/sdcard/packages.disk';
    add.appendChild(a);
    add.appendChild(button('Add', true, function () {
      act('disk_add', { path: a.value });
    }));
    view.appendChild(add);
    var create = el('div', 'margin-top:6px;display:flex;gap:6px;align-items:center');
    create.appendChild(el('span', 'flex:0 0 140px', 'New disk'));
    var p = el('input', 'flex:1');
    p.placeholder = '/sdcard/packages.disk';
    var size = el('input', 'flex:0 0 90px');
    size.type = 'number';
    size.min = '1';
    size.max = '4095';
    size.value = '256';
    var def = el('input');
    def.type = 'checkbox';
    create.appendChild(p);
    create.appendChild(size);
    create.appendChild(el('span', '', 'MB'));
    create.appendChild(def);
    create.appendChild(el('span', '', 'default'));
    create.appendChild(button('Create', true, function () {
      var path = p.value;
      call('POST', 'disk_create', { path: path, size_mb: size.value }, function (ok, body, status) {
        if (!ok || !body.success) {
          showError(body && body.error ? body.error : 'no answer from the device (HTTP ' + status + ')');
          load();
          return;
        }
        showError('');
        if (!def.checked) {
          load();
          return;
        }
        call('GET', 'list', null, function (ok2, list) {
          var store = null;
          ((ok2 && list.stores) || []).forEach(function (s) {
            if (s.path === path) store = s.store;
          });
          if (store === null) load();
          else act('default_store', { store: String(store) });
        });
      });
    }));
    view.appendChild(create);
    view.appendChild(el('div', 'margin-top:6px;opacity:.7;font-size:12px',
      'A package disk is a plain file (1 MB to 4 GB); removing its medium stops its packages, nothing else.'));
  }

  function table(head) {
    var t = el('table', 'width:100%;border-collapse:collapse;font-size:13px');
    var tr = el('tr', 'opacity:.7;text-align:left');
    head.forEach(function (h, i) {
      tr.appendChild(el('th', i === 0 ? 'padding:6px' : '', h));
    });
    t.appendChild(tr);
    return t;
  }

  function row(t, cells, actions) {
    var tr = el('tr', 'border-top:1px solid rgba(127,127,127,.3)');
    cells.forEach(function (c, i) {
      var td = el('td', i === 0 ? 'padding:6px' : '');
      if (c instanceof Node) td.appendChild(c);
      else td.textContent = c;
      tr.appendChild(td);
    });
    var td = el('td', 'text-align:right;white-space:nowrap');
    actions.forEach(function (a) {
      td.appendChild(a);
    });
    tr.appendChild(td);
    t.appendChild(tr);
  }

  function showOptions(p) {
    window.ESPH_COMMAND('package_options', { name: p.name }, function (ok, data, error) {
      if (!ok || !data) {
        showError(error);
        return;
      }
      var old = document.getElementById('pkg-options');
      if (old) old.remove();
      var box = el('div', 'margin-top:10px;border:1px solid rgba(127,127,127,.5);border-radius:6px;padding:10px');
      box.id = 'pkg-options';
      box.appendChild(el('div', 'font-weight:bold;margin-bottom:6px', 'Options: ' + (p.title || p.name)));
      var shown = 0;
      (data.options || []).forEach(function (o) {
        if (!o.editable) return;
        shown++;
        var line = el('div', 'display:flex;align-items:center;gap:6px;margin:3px 0');
        line.appendChild(el('span', 'flex:1;font-family:monospace', o.path));
        var input;
        if (o.allowed && o.allowed.length) {
          input = el('select', '');
          o.allowed.forEach(function (v) {
            var opt = el('option', '', v);
            opt.value = v;
            input.appendChild(opt);
          });
        } else {
          input = el('input', 'width:220px');
          input.type = o.type === 'secret' || o.type.indexOf('password') >= 0 ? 'password' : 'text';
        }
        var current = typeof o.set === 'string' ? o.set : o.value;
        if (typeof current === 'string') input.value = current;
        line.appendChild(input);
        line.appendChild(button('Set', true, function () {
          window.ESPH_COMMAND('package_option_set', { name: p.name, path: o.path, value: input.value }, function (done, answer, err) {
            showError(done ? '' : err);
            if (done) showOptions(p);
          });
        }));
        box.appendChild(line);
      });
      var lists = data.records || {};
      Object.keys(lists).forEach(function (list) {
        shown++;
        box.appendChild(el('div', 'font-weight:bold;margin:10px 0 4px', 'Records: ' + list));
        var known = {};
        lists[list].forEach(function (r) {
          Object.keys(r.fields || {}).forEach(function (f) {
            known[f] = true;
          });
        });
        lists[list].forEach(function (r) {
          var card = el('div', 'border-top:1px solid rgba(127,127,127,.3);padding:4px 0');
          var head = el('div', 'display:flex;align-items:center;gap:6px');
          head.appendChild(el('span', 'flex:1;font-weight:bold', r.name));
          head.appendChild(button('Remove', false, function () {
            if (!confirm('Remove ' + list + ' ' + r.name + '?')) return;
            window.ESPH_COMMAND('package_record_remove', { name: p.name, list: list, record: r.name }, function (done, answer, err) {
              showError(done ? '' : err);
              if (done) showOptions(p);
            });
          }));
          card.appendChild(head);
          var fields = Object.keys(known);
          fields.push('');
          fields.forEach(function (f) {
            var line = el('div', 'display:flex;align-items:center;gap:6px;margin:3px 0');
            var name = el('input', 'width:140px;font-family:monospace');
            name.value = f;
            name.placeholder = 'field';
            if (f) name.readOnly = true;
            line.appendChild(name);
            var value = el('input', 'flex:1');
            var current = (r.fields || {})[f];
            var secret = f === 'secret' || f === 'password';
            value.type = secret ? 'password' : 'text';
            if (secret) value.placeholder = current === true ? 'set (unchanged when empty)' : 'not set';
            else if (typeof current === 'string') value.value = current;
            line.appendChild(value);
            line.appendChild(button('Set', true, function () {
              if (!name.value || (secret && !value.value)) return;
              window.ESPH_COMMAND('package_record_set', { name: p.name, list: list, record: r.name, field: name.value, value: value.value },
                function (done, answer, err) {
                  showError(done ? '' : err);
                  if (done) showOptions(p);
                });
            }));
            card.appendChild(line);
          });
          box.appendChild(card);
        });
        var add = el('div', 'display:flex;align-items:center;gap:6px;margin:6px 0;border-top:1px solid rgba(127,127,127,.3);padding-top:6px');
        var rec = el('input', 'width:140px');
        rec.placeholder = 'new ' + list;
        var field = el('input', 'width:140px;font-family:monospace');
        field.placeholder = 'field';
        var val = el('input', 'flex:1');
        val.placeholder = 'value';
        add.appendChild(rec);
        add.appendChild(field);
        add.appendChild(val);
        add.appendChild(button('Add', true, function () {
          if (!rec.value || !field.value) return;
          window.ESPH_COMMAND('package_record_set', { name: p.name, list: list, record: rec.value, field: field.value, value: val.value },
            function (done, answer, err) {
              showError(done ? '' : err);
              if (done) showOptions(p);
            });
        }));
        box.appendChild(add);
      });
      if (data.records && !Object.keys(lists).length) {
        var first = el('div', 'display:flex;align-items:center;gap:6px;margin:10px 0 4px');
        var flist = el('input', 'width:110px;font-family:monospace');
        flist.placeholder = 'list';
        var frec = el('input', 'width:110px');
        frec.placeholder = 'record';
        var ffield = el('input', 'width:110px;font-family:monospace');
        ffield.placeholder = 'field';
        var fval = el('input', 'flex:1');
        fval.placeholder = 'value';
        [el('span', 'opacity:.7', 'Add record:'), flist, frec, ffield, fval].forEach(function (n) {
          first.appendChild(n);
        });
        first.style.display = 'none';
        box.appendChild(button('Add record...', false, function () {
          first.style.display = 'flex';
        }));
        first.appendChild(button('Add', true, function () {
          if (!flist.value || !frec.value || !ffield.value) return;
          window.ESPH_COMMAND('package_record_set', { name: p.name, list: flist.value, record: frec.value, field: ffield.value, value: fval.value },
            function (done, answer, err) {
              showError(done ? '' : err);
              if (done) showOptions(p);
            });
        }));
        box.appendChild(first);
      }
      if (p.name === 'cert_store') {
        shown++;
        showCertificates(p, box);
      }
      if (!shown) box.appendChild(el('div', 'opacity:.7', 'No options that can be changed on the device'));
      view.appendChild(box);
    });
  }

  function showCertificates(p, box) {
    box.appendChild(el('div', 'font-weight:bold;margin:10px 0 4px', 'Certificates'));
    var list = el('div', '');
    box.appendChild(list);
    window.ESPH_COMMAND('cert_list', {}, function (ok, data, error) {
      if (!ok) {
        list.appendChild(el('div', 'opacity:.7', error || 'no answer'));
        return;
      }
      var names = (data && data.certificates) || [];
      if (!names.length) list.appendChild(el('div', 'opacity:.7', 'No certificate on the device'));
      names.forEach(function (n) {
        var line = el('div', 'display:flex;align-items:center;gap:6px;margin:3px 0');
        line.appendChild(el('span', 'flex:1;font-family:monospace', n));
        line.appendChild(button('Remove', false, function () {
          if (!confirm('Remove certificate ' + n + '?')) return;
          window.ESPH_COMMAND('cert_remove', { name: n }, function (done, answer, err) {
            showError(done ? '' : err);
            if (done) showOptions(p);
          });
        }));
        list.appendChild(line);
      });
    });
    var add = el('div', 'display:flex;align-items:center;gap:6px;margin:6px 0');
    var name = el('input', 'width:120px');
    name.placeholder = 'name';
    var cert = el('input', 'flex:1');
    cert.placeholder = 'certificate file, e.g. /sdcard/certs/panel.crt';
    var key = el('input', 'flex:1');
    key.placeholder = 'key file (empty for a CA)';
    [name, cert, key].forEach(function (n) {
      add.appendChild(n);
    });
    add.appendChild(button('Add', true, function () {
      if (!name.value || !cert.value) return;
      window.ESPH_COMMAND('cert_add', { name: name.value, certificate: cert.value, key: key.value }, function (done, answer, err) {
        showError(done ? '' : err);
        if (done) showOptions(p);
      });
    }));
    box.appendChild(add);
  }

  function readable(name) {
    var text = String(name || '').replace(/_/g, ' ');
    return text.charAt(0).toUpperCase() + text.slice(1);
  }

  function showDetails(title, name, lines) {
    var old = document.getElementById('pkg-details');
    if (old) old.remove();
    var box = el('div', 'margin-top:10px;border:1px solid rgba(127,127,127,.5);border-radius:6px;padding:10px');
    box.id = 'pkg-details';
    var head = el('div', 'display:flex;align-items:center;margin-bottom:6px');
    head.appendChild(el('span', 'flex:1;font-weight:bold', title));
    head.appendChild(button('Close', false, function () {
      box.remove();
    }));
    box.appendChild(head);
    var list = el('table', 'border-collapse:collapse;font-size:13px');
    function add(label, value) {
      if (value === undefined || value === null || value === '') return;
      var tr = el('tr', '');
      tr.appendChild(el('td', 'padding:2px 12px 2px 0;opacity:.7', label));
      if (value instanceof Node) {
        var td = el('td', '');
        td.appendChild(value);
        tr.appendChild(td);
      } else {
        tr.appendChild(el('td', '', String(value)));
      }
      list.appendChild(tr);
    }
    lines.forEach(function (l) {
      add(l[0], l[1]);
    });
    box.appendChild(list);
    view.appendChild(box);
    if (!window.ESPH_COMMAND) return;
    window.ESPH_COMMAND('package_info', { name: name }, function (ok, data) {
      if (!ok || !data || !box.parentNode) return;
      var known = (data.installed && data.installed.depends) || (data.available && data.available.depends);
      if (lines.every(function (l) {
        return l[0] !== 'Depends';
      })) add('Depends', known);
      if (data.available && data.available.description && lines.every(function (l) {
        return l[0] !== 'Description';
      })) add('Description', data.available.description);
    });
  }

  function renderInstalled() {
    var t = table(['Package']);
    installed.packages.forEach(function (p) {
      var state = installed.installing === p.name ? 'installing' : p.running ? 'running' : p.enabled ? 'enabled' : 'disabled';
      var color = state === 'running' ? '#8bc34a' : state === 'disabled' ? '#9e9e9e' : '#03a9f4';
      if (p.available === false) {
        state = 'unavailable';
        color = '#9e9e9e';
      }
      var title = p.title || readable(p.name);
      var actions = [button('Info', false, function () {
        showDetails(title, p.name, [
          ['Name', p.name],
          ['Version', p.version],
          ['Store', p.store],
          ['Flash', kb(p.flash)],
          ['PSRAM', kb(p.psram)],
          ['State', el('span', 'color:' + color, state)],
          ['Type', p.core ? 'corepackage' : ''],
          ['Hold', p.hold ? 'held' : '']
        ]);
      })];
      if (!p.core) {
        actions.push(button(p.hold ? 'Unhold' : 'Hold', false, function () {
          act(p.hold ? 'unhold' : 'hold', { name: p.name });
        }));
        actions.push(button(p.enabled ? 'Disable' : 'Enable', false, function () {
          act(p.enabled ? 'disable' : 'enable', { name: p.name });
        }));
        actions.push(button('Remove', false, function () {
          if (confirm('Remove ' + p.name + '?')) act('remove', { name: p.name });
        }));
        if (window.ESPH_COMMAND) actions.push(button('Options', false, function () {
          showOptions(p);
        }));
      }
      row(t, [title], actions);
    });
    view.appendChild(t);
    var drop = el('div', 'margin-top:10px;border:1px dashed rgba(127,127,127,.6);border-radius:6px;padding:14px;text-align:center;opacity:.8', 'Drop an .ipk here: uploaded to the packages folder, then installed');
    drop.addEventListener('dragover', function (e) {
      e.preventDefault();
    });
    drop.addEventListener('drop', function (e) {
      e.preventDefault();
      if (e.dataTransfer.files.length) upload(e.dataTransfer.files[0]);
    });
    if (canUpload) view.appendChild(drop);
  }

  function renderAvailable() {
    var bar = el('div', 'margin-bottom:6px');
    bar.appendChild(button('Refresh', true, function () {
      act('refresh', {});
    }));
    view.appendChild(bar);
    if (!available) {
      view.appendChild(el('div', 'opacity:.7;padding:6px', 'No repository index loaded.'));
      return;
    }
    var t = table(['Package']);
    available.packages.forEach(function (p) {
      var title = p.description || readable(p.name);
      var actions = [button('Info', false, function () {
        showDetails(title, p.name, [
          ['Name', p.name],
          ['Version', p.version],
          ['Repository', p.repository + (p.signed ? ' (signed)' : '')],
          ['Size', kb(p.size)],
          ['Flash', kb(p.flash)],
          ['PSRAM', kb(p.psram)],
          ['Depends', p.depends],
          ['Description', p.description],
          ['Installed', p.installed]
        ]);
      })];
      if (!p.installed) actions.push(button('Install', true, function () {
        install({ name: p.name });
      }));
      else actions.push(el('span', 'opacity:.7', 'Installed'));
      row(t, [title], actions);
    });
    view.appendChild(t);
  }

  function renderRepositories() {
    var t = table(['Repository', 'URL', 'Packages', 'State']);
    (available ? available.repositories : []).forEach(function (r) {
      var actions = [button(r.enabled ? 'Disable' : 'Enable', false, function () {
        act('repo_enable', { name: r.name, enabled: r.enabled ? '0' : '1' });
      })];
      if (!r.builtin) actions.push(button('Delete', false, function () {
        if (confirm('Delete ' + r.name + '?')) act('repo_delete', { name: r.name });
      }));
      row(t, [r.name + (r.builtin ? ' (config)' : ''), r.url, String(r.count), r.state], actions);
    });
    view.appendChild(t);
    var add = el('div', 'margin-top:8px;display:flex;gap:6px');
    var n = el('input', 'flex:0 0 140px');
    n.placeholder = 'Name';
    var u = el('input', 'flex:1');
    u.placeholder = 'https://...';
    var k = el('input', 'flex:1');
    k.placeholder = 'Public key (usign)';
    add.appendChild(n);
    add.appendChild(u);
    add.appendChild(k);
    add.appendChild(button('Add', true, function () {
      act('repo_add', { name: n.value, url: u.value, public_key: k.value });
    }));
    view.appendChild(add);
    var override = !!installed.download_override;
    var keep = installed.download_keep !== false;
    var downloads = el('div', 'margin-top:12px;display:flex;gap:6px;align-items:center');
    downloads.appendChild(el('span', 'flex:0 0 140px', 'Downloads'));
    downloads.appendChild(el('span', 'flex:1', override ? 'Download folder instead of the RAM disk'
                                                        : 'RAM disk in PSRAM (biggest package + 64 KB, one per install run), package files removed after the install'));
    downloads.appendChild(button(override ? 'Use RAM disk' : 'Use folder', false, function () {
      act('download_override', { enabled: override ? '0' : '1', keep: keep ? '1' : '0' });
    }));
    view.appendChild(downloads);
    if (override) {
      var folder = el('div', 'margin-top:6px;display:flex;gap:6px;align-items:center');
      folder.appendChild(el('span', 'flex:0 0 140px', 'Download folder'));
      var f = el('input', 'flex:1');
      f.value = installed.download_folder || '';
      f.placeholder = '/sdcard/packages';
      folder.appendChild(f);
      folder.appendChild(button('Set', true, function () {
        act('download_folder', { folder: f.value });
      }));
      view.appendChild(folder);
      var files = el('div', 'margin-top:6px;display:flex;gap:6px;align-items:center');
      files.appendChild(el('span', 'flex:0 0 140px', 'Package files'));
      files.appendChild(el('span', 'flex:1', keep ? 'Kept in the download folder after the install' : 'Removed after the install'));
      files.appendChild(button(keep ? 'Remove after install' : 'Keep', false, function () {
        act('download_override', { enabled: '1', keep: keep ? '0' : '1' });
      }));
      view.appendChild(files);
    }
  }

  function render() {
    view.textContent = '';
    if (!installed) return;
    fillStores();
    if (tab === 'installed') renderInstalled();
    else if (tab === 'available') renderAvailable();
    else if (tab === 'stores') renderStores();
    else renderRepositories();
  }

  function load() {
    call('GET', 'list', null, function (ok, body) {
      if (!ok) return;
      installed = body;
      call('GET', 'available', null, function (ok2, body2) {
        available = ok2 ? body2 : null;
        render();
        var busy = installed.installing || (available && available.refreshing);
        if (busy && !busyTimer) {
          busyTimer = setTimeout(function () {
            busyTimer = null;
            load();
          }, 1000);
        }
      });
    });
  }

  function packageName(file) {
    var base = file.replace(/\.ipk$/i, '');
    var m = /^(.+?)_[^_]+_[^_]+$/.exec(base);
    return (m ? m[1] : base).replace(/-/g, '_');
  }

  function ipkCore(file, done) {
    if (!window.DecompressionStream || !file.arrayBuffer) {
      done(false);
      return;
    }
    var dec = new TextDecoder();
    file.arrayBuffer().then(function (buf) {
      var b = new Uint8Array(buf);
      for (var pos = 8; pos + 60 <= b.length;) {
        var size = parseInt(dec.decode(b.subarray(pos + 48, pos + 58)), 10) || 0;
        if (dec.decode(b.subarray(pos, pos + 16)).indexOf('control.tar.gz') === 0)
          return new Response(new Blob([b.subarray(pos + 60, pos + 60 + size)]).stream().pipeThrough(new DecompressionStream('gzip'))).arrayBuffer();
        pos += 60 + size + (size % 2);
      }
      return new ArrayBuffer(0);
    }).then(function (tar) {
      var t = new Uint8Array(tar);
      for (var pos = 0; pos + 512 <= t.length && t[pos];) {
        var name = dec.decode(t.subarray(pos, pos + 100)).replace(/\0[\s\S]*$/, '');
        var size = parseInt(dec.decode(t.subarray(pos + 124, pos + 136)), 8) || 0;
        if (name === './control' || name === 'control') {
          done(/^ESPHome-Core: yes\r?$/m.test(dec.decode(t.subarray(pos + 512, pos + 512 + size))));
          return;
        }
        pos += 512 + Math.ceil(size / 512) * 512;
      }
      done(false);
    }).catch(function () {
      done(false);
    });
  }

  function upload(file) {
    var name = nameInput.value || packageName(file.name);
    var core = installed && installed.packages.some(function (p) {
      return p.core && p.name === name;
    });
    if (core) {
      showError(name + ' is a corepackage: installed only by the coreinstaller');
      return;
    }
    ipkCore(file, function (flagged) {
      if (flagged) showError(file.name + ' is a corepackage: installed only by the coreinstaller');
      else send(file, name);
    });
  }

  function send(file, name) {
    var dir = installed && installed.directory;
    if (!dir) {
      showError('No packages folder configured on the device');
      return;
    }
    var path = dir + '/' + name + '.ipk';
    var form = new FormData();
    form.append('file', file, name + '.ipk');
    var xhr = new XMLHttpRequest();
    xhr.open('POST', '/files/upload?path=' + encodeURIComponent(path) + '&overwrite=1', true);
    xhr.onload = function () {
      if (xhr.status < 200 || xhr.status >= 300) {
        showError('Upload failed (HTTP ' + xhr.status + ')');
        return;
      }
      install({ name: name, source: path });
    };
    xhr.onerror = function () {
      showError('Upload failed');
    };
    showError('Uploading ' + file.name + ' ...');
    xhr.send(form);
  }

  function updateStart(path) {
    window.ESPH_COMMAND('firmware_update_file', { path: path }, function (success, data, error) {
      showError(success ? 'The update runs, the panel restarts by itself' : error);
    });
  }

  function updateStored(job, path) {
    var xhr = new XMLHttpRequest();
    xhr.open('GET', '/files/job?id=' + job, true);
    xhr.onload = function () {
      var state = xhr.status === 200 ? JSON.parse(xhr.responseText) : { state: 'done', result: 'HTTP ' + xhr.status };
      if (state.state !== 'done') setTimeout(function () { updateStored(job, path); }, 500);
      else if (state.result !== 'OK') showError('Upload failed (' + state.result + ')');
      else updateStart(path);
    };
    xhr.onerror = function () {
      showError('Upload failed');
    };
    xhr.send();
  }

  function updateUpload(file) {
    var dir = installed && installed.directory;
    if (!dir) {
      showError('No packages folder configured on the device');
      return;
    }
    if (!confirm('Start the firmware update with ' + file.name + '? Everything running stops and the panel restarts. Settings stay.')) return;
    var path = dir + '/' + file.name;
    var form = new FormData();
    form.append('file', file, file.name);
    var xhr = new XMLHttpRequest();
    xhr.open('POST', '/files/upload?path=' + encodeURIComponent(path) + '&overwrite=1', true);
    xhr.upload.onprogress = function (e) {
      if (e.lengthComputable) showError('Uploading ' + file.name + ' ' + Math.floor(e.loaded * 100 / e.total) + ' %');
    };
    xhr.onload = function () {
      if (xhr.status < 200 || xhr.status >= 300) {
        showError('Upload failed (HTTP ' + xhr.status + ')');
        return;
      }
      var job = JSON.parse(xhr.responseText).job;
      if (job) updateStored(job, path);
      else updateStart(path);
    };
    xhr.onerror = function () {
      showError('Upload failed');
    };
    xhr.send(form);
  }

  function build() {
    var card =el('div', 'margin:1em 0;background:rgba(127,127,127,.08);border-radius:12px;padding:10px 12px');
    card.id = 'esp-packages';
    var head = el('div', 'display:flex;gap:8px;align-items:center;margin-bottom:8px;flex-wrap:wrap');
    head.appendChild(el('b', 'font-size:16px', 'Packages'));
    var tabs = {};
    [['installed', 'Installed'], ['available', 'Available'], ['repositories', 'Repositories'], ['stores', 'Stores']].forEach(function (t, i) {
      var s = el('span', 'padding:4px 10px;border-radius:6px;cursor:pointer;' + (i === 0 ? 'margin-left:12px' : ''), t[1]);
      s.addEventListener('click', function () {
        tab = t[0];
        paint();
        render();
      });
      tabs[t[0]] = s;
      head.appendChild(s);
    });
    function paint() {
      for (var k in tabs) tabs[k].style.background = k === tab ? '#44739e' : 'rgba(127,127,127,.25)';
      for (var j in tabs) tabs[j].style.color = j === tab ? '#fff' : 'inherit';
    }
    paint();
    nameInput = el('input', 'margin-left:auto;width:120px');
    nameInput.placeholder = 'package name';
    fileInput = el('input');
    fileInput.type = 'file';
    fileInput.accept = '.ipk';
    fileInput.style.display = 'none';
    fileInput.addEventListener('change', function () {
      if (fileInput.files.length) {
        if (!nameInput.value) nameInput.value = packageName(fileInput.files[0].name);
        upload(fileInput.files[0]);
        fileInput.value = '';
      }
    });
    var to = el('span', 'display:none');
    to.appendChild(el('span', 'margin-right:4px;opacity:.7', 'Install to'));
    storeSelect = el('select');
    to.appendChild(storeSelect);
    head.appendChild(to);
    nameInput.style.display = 'none';
    head.appendChild(nameInput);
    head.appendChild(fileInput);
    uploadButton = button('Upload .ipk', false, function () {
      fileInput.click();
    });
    uploadButton.style.display = 'none';
    head.appendChild(uploadButton);
    var updateInput = el('input', 'display:none');
    updateInput.type = 'file';
    updateInput.accept = '.bin';
    updateInput.addEventListener('change', function () {
      if (updateInput.files.length) updateUpload(updateInput.files[0]);
      updateInput.value = '';
    });
    head.appendChild(updateInput);
    updateButton = button('Upload update file', false, function () {
      updateInput.click();
    });
    updateButton.style.display = 'none';
    head.appendChild(updateButton);
    card.appendChild(head);
    view = el('div');
    card.appendChild(view);
    errorLine = el('div', 'margin-top:8px;color:#e57373;font-size:12px');
    card.appendChild(errorLine);
    return card;
  }

  function attach(card) {
    if (window.ESPH_TABS && window.ESPH_TABS.add('packages', 'Packages', card)) {
      card.style.margin = '0';
      return;
    }
    var app = document.querySelector('esp-app');
    function mount() {
      var root = app && app.shadowRoot;
      var anchor = root && root.querySelector('esp-entity-table');
      if (!anchor || !anchor.parentNode) return false;
      anchor.parentNode.insertBefore(card, anchor);
      return true;
    }
    if (!mount()) {
      setTimeout(function () {
        if (!mount()) (app ? app.parentNode : document.body).appendChild(card);
      }, 300);
    }
  }

  function start() {
    attach(build());
    load();
    probeUpload();
  }

  if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', start);
  else start();
})();
