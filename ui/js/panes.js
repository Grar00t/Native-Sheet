// Task panes docked at the right of the grid.

import { api } from './api.js';
import { el, a1, colName, parseRange, toast, initials } from './util.js';
import { CHART_TYPES, PALETTES } from './charts.js';
import { SHAPES } from './objects.js';
import { dialog, input, select, check, row, number, confirmBox, promptBox } from './dialogs.js';
import { icon } from './icons.js';

export class Panes {
  constructor(app) {
    this.app = app;
    this.pane = document.getElementById('pane');
    this.title = document.getElementById('pane-title');
    this.body = document.getElementById('pane-body');
    this.kind = null;
    document.getElementById('pane-close').addEventListener('click', () => this.close());
  }

  open(kind, title) {
    this.kind = kind;
    this.title.textContent = title;
    this.pane.hidden = false;
    this.body.replaceChildren();
    return this.body;
  }

  close() {
    this.pane.hidden = true;
    this.kind = null;
    this.app.focusGrid();
  }

  // Re-renders the open pane after workbook changes.
  maybeRefresh() {
    const k = this.kind;
    if (!k) return;
    if (k === 'comments') this.comments();
    else if (k === 'changes') this.changes();
    else if (k === 'pivot') this.pivotFields(this.pivotId, true);
    else if (k === 'selection') this.selectionPane();
    else if (k === 'watch') this.watch();
    else if (k === 'queries') this.queries();
    else if (k === 'access') this.accessibility();
  }

  // ------------------------------------------------------------ comments

  async comments() {
    const b = this.open('comments', 'Comments');
    const g = this.app.grid;
    const list = (g.info.meta.comments || []).slice().sort((x, y) => { const a = parseRange(x.ref), c = parseRange(y.ref); return a[0] - c[0] || a[1] - c[1]; });
    const [ar, ac] = g.sel.active;
    const activeRef = a1(ar, ac);
    const hasHere = list.some((c) => c.ref === activeRef);
    if (!hasHere) {
      const ta = el('textarea', { placeholder: 'Start a conversation. Use @name to mention someone.' });
      b.append(el('div', { class: 'card' }, el('div', { class: 'meta' }, el('b', { text: activeRef }), el('span', { text: 'New comment' })), ta,
        el('div', { class: 'actions' }, el('button', { class: 'btn small primary', text: 'Post', onclick: async () => { if (ta.value.trim() && (await this.app.exec('comment', { sheet: g.sheetId, action: 'add', r: ar, c: ac, text: ta.value }))) this.comments(); } }))));
    }
    if (!list.length && hasHere === false) b.append(el('p', { class: 'hint', text: 'There are no comments on this sheet.' }));
    for (const cm of list) {
      const card = el('div', { class: 'card' + (cm.resolved ? ' resolved' : ''), style: cm.ref === activeRef ? { borderColor: 'var(--accent)' } : {} });
      card.append(el('div', { class: 'meta' }, el('button', { class: 'link-btn', text: cm.ref, onclick: () => { const r = parseRange(cm.ref); g.selectCell(r[0], r[1]); } }), el('span', { text: cm.resolved ? 'Resolved' : '' })));
      for (const msg of cm.thread || []) {
        const text = el('div', { class: 'msg' });
        for (const part of (msg.text || '').split(/(@[\w.\-]+)/)) text.append(part.startsWith('@') ? el('span', { class: 'mention', text: part }) : part);
        card.append(el('div', { class: 'meta' }, el('b', { text: msg.author }), el('span', { text: new Date(msg.time).toLocaleString() + (msg.edited ? ' (edited)' : '') })), text);
        const actions = el('div', { class: 'actions' });
        actions.append(el('button', { class: 'link-btn', text: 'Edit', onclick: async () => { const t = await promptBox('Edit Comment', 'Comment', msg.text); if (t !== null && (await this.app.exec('comment', { sheet: g.sheetId, action: 'edit', id: cm.id, msg: msg.id, text: t }))) this.comments(); } }));
        actions.append(el('button', { class: 'link-btn', text: 'Delete', onclick: async () => { if (await this.app.exec('comment', { sheet: g.sheetId, action: 'deleteMsg', id: cm.id, msg: msg.id })) this.comments(); } }));
        card.append(actions);
      }
      const reply = el('textarea', { placeholder: 'Reply' });
      card.append(reply, el('div', { class: 'actions' },
        el('button', { class: 'btn small', text: cm.resolved ? 'Reopen' : 'Resolve thread', onclick: async () => { if (await this.app.exec('comment', { sheet: g.sheetId, action: 'resolve', id: cm.id, resolved: !cm.resolved })) this.comments(); } }),
        el('button', { class: 'btn small', text: 'Delete thread', onclick: async () => { if (await this.app.exec('comment', { sheet: g.sheetId, action: 'delete', id: cm.id })) this.comments(); } }),
        el('button', { class: 'btn small primary', text: 'Reply', onclick: async () => { if (reply.value.trim() && (await this.app.exec('comment', { sheet: g.sheetId, action: 'reply', id: cm.id, text: reply.value }))) this.comments(); } })));
      b.append(card);
    }
  }

  // ------------------------------------------------------- change history

  async changes() {
    const b = this.open('changes', 'Changes');
    const res = await api('changes', {});
    const items = res.changes.slice().reverse();
    if (!items.length) { b.append(el('p', { class: 'hint', text: 'No changes have been made in this session.' })); return; }
    const filter = input('', { placeholder: 'Filter by sheet, range or person' });
    const list = el('div');
    const fill = () => {
      const q = filter.value.toLowerCase();
      list.replaceChildren(...items.filter((c) => !q || JSON.stringify(c).toLowerCase().includes(q)).slice(0, 500).map((c) => el('div', { class: 'card' },
        el('div', { class: 'meta' }, el('b', { text: c.user }), el('span', { text: new Date(c.time).toLocaleTimeString() })),
        el('div', { class: 'msg', text: `${c.action}${c.range ? ' ' + c.sheetName + '!' + c.range : c.sheetName ? ' on ' + c.sheetName : ''}` }),
        c.old !== undefined || c.new !== undefined ? el('div', { class: 'hint', text: `${c.old !== undefined ? '"' + c.old + '"' : ''} → ${c.new !== undefined ? '"' + c.new + '"' : ''}` }) : null,
        c.range ? el('button', { class: 'link-btn', text: 'Go to', onclick: () => this.app.navigate(`'${c.sheetName.replace(/'/g, "''")}'!${c.range}`) }) : null)));
    };
    filter.addEventListener('input', fill);
    fill();
    b.append(filter, list);
  }

  async versions() {
    const b = this.open('versions', 'Version History');
    const res = await api('versions', {});
    if (!res.versions.length) { b.append(el('p', { class: 'hint', text: 'Versions are kept each time you save the workbook as .xlsx during this session.' })); return; }
    res.versions.map((v, i) => [v, i]).reverse().forEach(([v, i]) => {
      b.append(el('div', { class: 'card' }, el('div', { class: 'meta' }, el('b', { text: new Date(v.time).toLocaleString() }), el('span', { text: Math.round(v.size / 1024) + ' KB' })), el('div', { class: 'msg', text: `${v.label} — saved by ${v.user}` }),
        el('div', { class: 'actions' }, el('button', { class: 'btn small', text: 'Restore', onclick: async () => {
          if (!(await confirmBox('Restore Version', 'Replace the current workbook with this version? Unsaved changes will be lost; the history is kept.'))) return;
          if (await this.app.exec('file', { action: 'restoreVersion', index: i })) await this.app.reloadBook();
        } }))));
    });
  }

  // -------------------------------------------------------- accessibility

  async accessibility() {
    const b = this.open('access', 'Accessibility');
    const res = await api('accessibility', {});
    const groups = { error: 'Errors', warning: 'Warnings', tip: 'Tips' };
    if (!res.issues.length) b.append(el('p', { text: 'No accessibility issues were found.' }));
    for (const [sev, title] of Object.entries(groups)) {
      const items = res.issues.filter((i) => i.severity === sev);
      if (!items.length) continue;
      b.append(el('h3', { text: `${title} (${items.length})` }));
      for (const it of items) {
        b.append(el('div', { class: 'card' }, el('div', { class: 'meta' }, el('b', { text: it.sheetName ? it.sheetName + (it.r !== undefined ? '!' + a1(it.r, it.c) : '') : 'Workbook' })), el('div', { class: 'msg', text: it.message }), el('div', { class: 'hint', text: 'How to fix: ' + it.fix }),
          it.r !== undefined ? el('button', { class: 'link-btn', text: 'Go to', onclick: () => this.app.gotoCell(it.sheet, it.r, it.c) }) : null));
      }
    }
    this.app.updateAccessStatus(res.issues);
  }

  // ------------------------------------------------------- PivotTable fields

  async pivotFields(id, keepOpen) {
    await this.app.loadPivots();
    const pv = (this.app.pivots || []).find((p) => p.id === id);
    if (!pv) { if (!keepOpen) toast('Select a cell in a PivotTable.'); else this.close(); return; }
    this.pivotId = id;
    const b = this.open('pivot', 'PivotTable Fields');
    const fields = (pv.cache && pv.cache.fields) || [];
    const used = new Set([...(pv.rows || []).map(fname), ...(pv.cols || []).map(fname), ...(pv.values || []).map((v) => v.field), ...(pv.pageFields || [])]);
    const save = (patch) => this.app.exec('pivot', { action: 'update', id, patch }).then(async (r) => { if (r) { await this.app.loadPivots(); this.app.objects.invalidateCharts(); this.pivotFields(id, true); } });
    const search = input('', { placeholder: 'Search fields' });
    const list = el('div', { class: 'field-list' });
    const fill = () => {
      list.replaceChildren(...fields.filter((f) => f.toLowerCase().includes(search.value.toLowerCase())).map((f) => {
        const b2 = el('input', { type: 'checkbox', draggable: 'false' });
        b2.checked = used.has(f);
        b2.addEventListener('change', () => {
          if (b2.checked) {
            // Numbers go to Values, text to Rows.
            const numeric = pv.cache && pv.cache.numeric && pv.cache.numeric[f];
            if (numeric || /amount|total|sales|price|units|qty|quantity|cost|revenue|value|count/i.test(f)) save({ values: [...(pv.values || []), { field: f, fn: 'sum' }] });
            else save({ rows: [...(pv.rows || []), f] });
          } else {
            save({ rows: (pv.rows || []).filter((x) => fname(x) !== f), cols: (pv.cols || []).filter((x) => fname(x) !== f), values: (pv.values || []).filter((x) => x.field !== f), pageFields: (pv.pageFields || []).filter((x) => x !== f) });
          }
        });
        const label = el('label', { draggable: 'true' }, b2, el('span', { text: f }));
        label.addEventListener('dragstart', (e) => e.dataTransfer.setData('text/x-field', f));
        return label;
      }));
    };
    search.addEventListener('input', fill);
    fill();
    const area = (key, title) => {
      const items = key === 'values' ? pv.values || [] : key === 'pageFields' ? pv.pageFields || [] : pv[key] || [];
      const box = el('div', { class: 'area' }, el('h4', { text: title }));
      items.forEach((it, i) => {
        const label = key === 'values' ? (it.name || `${it.fn || 'sum'} of ${it.field || 'Calculated'}`) : fname(it);
        const chip = el('div', { class: 'chip', draggable: 'true' }, el('span', { text: label }));
        chip.addEventListener('dragstart', (e) => { e.dataTransfer.setData('text/x-field', key === 'values' ? it.field || '' : fname(it)); e.dataTransfer.setData('text/x-from', key + ':' + i); });
        const menu = el('button', { text: '▾', title: 'Field settings', onclick: (e) => this.fieldMenu(e.currentTarget, pv, key, i, save) });
        chip.append(menu);
        box.append(chip);
      });
      box.addEventListener('dragover', (e) => { e.preventDefault(); box.classList.add('over'); });
      box.addEventListener('dragleave', () => box.classList.remove('over'));
      box.addEventListener('drop', (e) => {
        e.preventDefault();
        box.classList.remove('over');
        const f = e.dataTransfer.getData('text/x-field');
        const from = e.dataTransfer.getData('text/x-from');
        if (!f) return;
        const patch = {};
        const lists = { rows: [...(pv.rows || [])], cols: [...(pv.cols || [])], values: [...(pv.values || [])], pageFields: [...(pv.pageFields || [])] };
        if (from) { const [k, idx] = from.split(':'); lists[k].splice(+idx, 1); patch[k] = lists[k]; }
        if (key === 'values') lists.values.push({ field: f, fn: 'sum' });
        else lists[key].push(f);
        patch[key] = lists[key];
        save(patch);
      });
      return box;
    };
    const layout = select([['compact', 'Compact Form'], ['tabular', 'Tabular Form']], pv.layout || 'compact');
    layout.addEventListener('change', () => save({ layout: layout.value }));
    const sub = check('Subtotals', pv.subtotals !== false);
    sub.input.addEventListener('change', () => save({ subtotals: sub.input.checked }));
    const gr = check('Grand total row', pv.grandRows !== false), gc = check('Grand total column', pv.grandCols !== false);
    gr.input.addEventListener('change', () => save({ grandRows: gr.input.checked }));
    gc.input.addEventListener('change', () => save({ grandCols: gc.input.checked }));
    b.append(el('p', { class: 'hint', text: `${pv.name} — source ${pv.source} (${(pv.cache && pv.cache.records) || 0} records)` }), search, list,
      el('h3', { text: 'Drag fields between areas below' }),
      el('div', { class: 'areas' }, area('pageFields', 'Filters'), area('cols', 'Columns'), area('rows', 'Rows'), area('values', 'Values')),
      el('h3', { text: 'Layout' }), layout, sub, gr, gc,
      el('div', { class: 'actions', style: { display: 'flex', gap: '6px', marginTop: '10px', flexWrap: 'wrap' } },
        el('button', { class: 'btn small', text: 'Refresh', onclick: () => this.app.exec('pivot', { action: 'refresh', id }).then(() => this.pivotFields(id, true)) }),
        el('button', { class: 'btn small', text: 'Calculated Field...', onclick: () => this.calcField(pv, save) }),
        el('button', { class: 'btn small', text: 'Filter...', onclick: () => this.pivotFilter(pv, save) })));
  }

  fieldMenu(anchor, pv, key, i, save) {
    const items = [];
    const lists = { rows: [...(pv.rows || [])], cols: [...(pv.cols || [])], values: [...(pv.values || [])], pageFields: [...(pv.pageFields || [])] };
    const move = (to) => { const [it] = lists[key].splice(i, 1); const f = key === 'values' ? it.field : fname(it); if (to === 'values') lists.values.push({ field: f, fn: 'sum' }); else lists[to].push(to === 'pageFields' ? f : it.field ? f : it); save({ [key]: lists[key], [to]: lists[to] }); };
    if (i > 0) items.push({ label: 'Move Up', run: () => { const l = lists[key]; [l[i - 1], l[i]] = [l[i], l[i - 1]]; save({ [key]: l }); } });
    if (i < lists[key].length - 1) items.push({ label: 'Move Down', run: () => { const l = lists[key]; [l[i + 1], l[i]] = [l[i], l[i + 1]]; save({ [key]: l }); } });
    items.push('-');
    for (const [to, t] of [['pageFields', 'Move to Report Filter'], ['rows', 'Move to Row Labels'], ['cols', 'Move to Column Labels'], ['values', 'Move to Values']]) if (to !== key) items.push({ label: t, run: () => move(to) });
    items.push('-', { label: 'Remove Field', run: () => { lists[key].splice(i, 1); save({ [key]: lists[key] }); } });
    if (key === 'values') items.push({ label: 'Value Field Settings...', run: () => this.valueSettings(pv, i, save) });
    else if (key === 'rows' || key === 'cols') items.push({ label: 'Field Settings...', run: () => this.groupSettings(pv, key, i, save) });
    this.app.menus.show(anchor, items);
  }

  valueSettings(pv, i, save) {
    const v = { ...pv.values[i] };
    const name = input(v.name || '');
    const fn = select([['sum', 'Sum'], ['count', 'Count'], ['average', 'Average'], ['max', 'Max'], ['min', 'Min'], ['product', 'Product'], ['countNums', 'Count Numbers'], ['stdDev', 'StdDev'], ['stdDevp', 'StdDevp'], ['var', 'Var'], ['varp', 'Varp']], v.fn || 'sum');
    const show = select([['normal', 'No Calculation'], ['pctGrand', '% of Grand Total'], ['pctCol', '% of Column Total'], ['pctRow', '% of Row Total'], ['running', 'Running Total In']], v.show || 'normal');
    const fmt = input(v.numFmt || '', { placeholder: 'Number format, e.g. #,##0.00' });
    dialog({
      title: 'Value Field Settings', width: 420, body: el('div', { class: 'form' }, el('label', { text: 'Source' }), el('span', { text: v.field || v.calc || '' }), ...row('Custom Name', name), ...row('Summarize value field by', fn), ...row('Show values as', show), ...row('Number Format', fmt)),
      buttons: [{ label: 'OK', primary: true, onClick: () => { const values = [...pv.values]; values[i] = { ...v, fn: fn.value, show: show.value, name: name.value || undefined, numFmt: fmt.value || undefined }; save({ values }); } }, { label: 'Cancel' }],
    });
  }

  groupSettings(pv, key, i, save) {
    const it = pv[key][i];
    const f = typeof it === 'string' ? { field: it } : { ...it };
    const group = select([['', 'No grouping'], ['years', 'Years'], ['quarters', 'Quarters'], ['months', 'Months'], ['days', 'Days'], ['bins', 'Numeric ranges']], f.group || '');
    const by = number(f.by || 10, { step: 'any' });
    const sort = select([['asc', 'Ascending (A to Z)'], ['desc', 'Descending (Z to A)']], f.sort || 'asc');
    dialog({
      title: 'Field Settings', width: 380, body: el('div', { class: 'form' }, el('label', { text: 'Field' }), el('span', { text: f.field }), ...row('Group', group), ...row('Range size', by, 'For numeric ranges'), ...row('Sort', sort)),
      buttons: [{ label: 'OK', primary: true, onClick: () => { const l = [...pv[key]]; l[i] = group.value || sort.value === 'desc' ? { field: f.field, group: group.value || undefined, by: +by.value, sort: sort.value } : f.field; save({ [key]: l }); } }, { label: 'Cancel' }],
    });
  }

  calcField(pv, save) {
    const name = input('Field1'), formula = input('', { placeholder: "e.g. Sales - Cost  or  'Unit Price' * Units" });
    dialog({
      title: 'Insert Calculated Field', width: 460, body: el('div', { class: 'form' }, ...row('Name', name), ...row('Formula', formula, 'Calculated fields work on the sums of the fields they use.'), el('label', { text: 'Fields' }), el('div', { class: 'hint', text: ((pv.cache && pv.cache.fields) || []).join(', ') })),
      buttons: [{ label: 'OK', primary: true, onClick: () => save({ values: [...(pv.values || []), { calc: formula.value.replace(/^=/, ''), name: name.value }] }) }, { label: 'Cancel' }],
    });
  }

  async pivotFilter(pv, save) {
    const fields = (pv.cache && pv.cache.fields) || [];
    const field = select(fields, fields[0]);
    const list = el('div', { class: 'listbox', style: { maxHeight: '220px', padding: '4px' } });
    let boxes = [];
    const fill = async () => {
      const cf = [...new Set([...(pv.cacheFields || []), field.value])];
      if (!(pv.cacheFields || []).includes(field.value)) { await this.app.exec('pivot', { action: 'update', id: pv.id, patch: { cacheFields: cf } }); await this.app.loadPivots(); pv = this.app.pivots.find((p) => p.id === pv.id); }
      const items = (pv.cache.items && pv.cache.items[field.value]) || [];
      const flt = (pv.filters || []).find((f) => f.field === field.value);
      boxes = items.map((v) => { const b = check(v, !flt || !flt.values || flt.values.some((x) => x.toLowerCase() === v.toLowerCase())); b.v = v; return b; });
      list.replaceChildren(...boxes);
    };
    field.addEventListener('change', fill);
    await fill();
    dialog({
      title: 'Filter PivotTable', width: 380, body: el('div', { class: 'form one' }, field, list),
      buttons: [{ label: 'OK', primary: true, onClick: () => {
        const chosen = boxes.filter((b) => b.input.checked).map((b) => b.v);
        const filters = (pv.filters || []).filter((f) => f.field !== field.value);
        if (chosen.length !== boxes.length) filters.push({ field: field.value, values: chosen });
        save({ filters });
      } }, { label: 'Cancel' }],
    });
  }

  // ----------------------------------------------------- queries & editor

  async queries() {
    const b = this.open('queries', 'Queries & Connections');
    await this.app.loadBookMeta();
    const qs = this.app.bookMeta.queries || [];
    if (!qs.length) b.append(el('p', { class: 'hint', text: 'No queries. Use Data > Get Data to import and shape data.' }));
    for (const q of qs) {
      b.append(el('div', { class: 'card' }, el('div', { class: 'meta' }, el('b', { text: q.name }), el('span', { text: q.rowsLoaded !== undefined ? q.rowsLoaded + ' rows loaded' : 'Connection only' })),
        el('div', { class: 'hint', text: q.refreshed ? 'Refreshed ' + new Date(q.refreshed).toLocaleString() : '' }),
        el('div', { class: 'actions' },
          el('button', { class: 'btn small', text: 'Edit', onclick: () => this.queryEditor(q, false) }),
          el('button', { class: 'btn small', text: 'Refresh', onclick: () => this.app.exec('query', { action: 'refresh', name: q.name }).then(() => this.queries()) }),
          el('button', { class: 'btn small', text: 'Delete', onclick: async () => { if (await confirmBox('Delete Query', `Delete the query "${q.name}"? The loaded table stays on its sheet.`)) { await this.app.exec('query', { action: 'delete', name: q.name }); this.queries(); } } }))));
    }
  }

  queryEditor(query, isNew) {
    const q = JSON.parse(JSON.stringify(query));
    q.steps = q.steps || [];
    let cur = q.steps.length;
    const b = this.open('query', 'Query Editor');
    this.pane.style.width = '560px';
    const name = input(q.name);
    const stepsEl = el('ul', { class: 'steps' });
    const preview = el('div', { style: { overflow: 'auto', maxHeight: '320px', border: '1px solid var(--line)' } });
    const status = el('div', { class: 'hint' });
    const describe = (s) => {
      switch (s.op) {
        case 'filter': return `Filtered ${s.col} ${s.cmp} ${s.value ?? ''}`;
        case 'sort': return `Sorted ${s.col}${s.desc ? ' descending' : ''}`;
        case 'removeColumns': return 'Removed ' + (s.cols || []).join(', ');
        case 'keepColumns': return 'Kept ' + (s.cols || []).join(', ');
        case 'renameColumn': return `Renamed ${s.from} to ${s.to}`;
        case 'changeType': return `Changed ${s.col} to ${s.type}`;
        case 'addColumn': return `Added ${s.name} = ${s.formula}`;
        case 'groupBy': return 'Grouped by ' + (s.keys || []).join(', ');
        default: return s.op;
      }
    };
    let cols = [];
    const refresh = async () => {
      stepsEl.replaceChildren(el('li', { class: cur === 0 ? 'cur' : '', onclick: () => { cur = 0; refresh(); } }, el('span', { text: 'Source (' + q.source.type + ')' })),
        ...q.steps.map((s, i) => el('li', { class: cur === i + 1 ? 'cur' : '', onclick: () => { cur = i + 1; refresh(); } }, el('span', { text: describe(s) }), el('button', { class: 'link-btn', text: '✕', title: 'Delete step', onclick: (e) => { e.stopPropagation(); q.steps.splice(i, 1); cur = Math.min(cur, q.steps.length); refresh(); } }))));
      try {
        const res = await api('queryPreview', { query: { ...q, previewStep: cur }, rows: 100 });
        const p = res.preview;
        cols = p.cols;
        const table = el('table', { class: 'dt' }, el('tr', {}, ...p.cols.map((c) => {
          const th = el('th', { text: c, title: 'Column options', style: { cursor: 'pointer' } });
          th.addEventListener('click', () => this.columnMenu(th, c, q, refresh, () => cur = q.steps.length));
          return th;
        })), ...p.rows.map((r) => el('tr', {}, ...r.map((v) => el('td', { class: typeof v === 'number' ? 'num' : '', text: v === null ? 'null' : String(v) })))));
        preview.replaceChildren(table);
        status.textContent = `${p.cols.length} columns, ${p.total} rows` + (p.total > 100 ? ' (first 100 shown)' : '');
      } catch (e) {
        preview.replaceChildren(el('p', { class: 'err', text: e.message }));
        status.textContent = '';
      }
    };
    const addStep = (s) => { q.steps.splice(cur, 0, s); cur++; refresh(); };
    const tools = el('div', { style: { display: 'flex', flexWrap: 'wrap', gap: '4px', margin: '6px 0' } },
      el('button', { class: 'btn small', text: 'Use First Row as Headers', onclick: () => addStep({ op: 'promoteHeaders' }) }),
      el('button', { class: 'btn small', text: 'Remove Duplicates', onclick: () => addStep({ op: 'removeDuplicates' }) }),
      el('button', { class: 'btn small', text: 'Remove Blank Rows', onclick: () => addStep({ op: 'removeBlankRows' }) }),
      el('button', { class: 'btn small', text: 'Keep Top Rows...', onclick: async () => { const n = await promptBox('Keep Top Rows', 'Number of rows', '10'); if (n) addStep({ op: 'keepTop', n: +n }); } }),
      el('button', { class: 'btn small', text: 'Remove Top Rows...', onclick: async () => { const n = await promptBox('Remove Top Rows', 'Number of rows', '1'); if (n) addStep({ op: 'removeTop', n: +n }); } }),
      el('button', { class: 'btn small', text: 'Group By...', onclick: () => this.groupByDialog(cols, addStep) }),
      el('button', { class: 'btn small', text: 'Custom Column...', onclick: () => {
        const nm = input('Custom'), f = input('', { placeholder: '[Units] * [Price]' });
        dialog({ title: 'Custom Column', width: 440, body: el('div', { class: 'form' }, ...row('New column name', nm), ...row('Formula', f, 'Use [Column Name] for values in the row; any worksheet function works.'), el('label', { text: 'Columns' }), el('div', { class: 'hint', text: cols.join(', ') })), buttons: [{ label: 'OK', primary: true, onClick: () => addStep({ op: 'addColumn', name: nm.value, formula: f.value }) }, { label: 'Cancel' }] });
      } }),
      el('button', { class: 'btn small', text: 'Index Column', onclick: () => addStep({ op: 'addIndex', name: 'Index', start: 1 }) }),
      el('button', { class: 'btn small', text: 'Transpose', onclick: () => addStep({ op: 'transpose' }) }),
      el('button', { class: 'btn small', text: 'Append Queries...', onclick: () => { const others = (this.app.bookMeta.queries || []).map((x) => x.name).filter((n) => n !== q.name); if (!others.length) { toast('There are no other queries.'); return; } const s = select(others); dialog({ title: 'Append', body: el('div', { class: 'form' }, ...row('Append', s)), buttons: [{ label: 'OK', primary: true, onClick: () => addStep({ op: 'append', queries: [s.value] }) }, { label: 'Cancel' }] }); } }),
      el('button', { class: 'btn small', text: 'Merge Queries...', onclick: () => this.mergeDialog(q, cols, addStep) }));
    const load = check('Load to a table on a new sheet', q.load ? q.load.enabled !== false : true);
    b.append(el('div', { class: 'form' }, ...row('Name', name)), tools, el('div', { style: { display: 'grid', gridTemplateColumns: '1fr', gap: '6px' } }, preview, status), el('h3', { text: 'Applied Steps' }), stepsEl, load,
      el('div', { style: { display: 'flex', gap: '6px', justifyContent: 'flex-end', marginTop: '10px' } },
        el('button', { class: 'btn', text: 'Cancel', onclick: () => { this.pane.style.width = ''; this.close(); } }),
        el('button', { class: 'btn primary', text: 'Close & Load', onclick: async () => {
          q.name = name.value.trim() || 'Query';
          q.load = { ...(q.load || {}), enabled: load.input.checked };
          delete q.previewStep;
          const res = isNew ? await this.app.exec('query', { action: 'add', query: q }) : await this.app.exec('query', { action: 'update', name: query.name, query: q });
          if (res) { this.pane.style.width = ''; this.close(); await this.app.refreshAll(); }
        } })));
    refresh();
  }

  columnMenu(anchor, col, q, refresh, toEnd) {
    const add = (s) => { toEnd(); q.steps.push(s); refresh(); };
    this.app.menus.show(anchor, [
      { label: 'Sort Ascending', run: () => add({ op: 'sort', col }) },
      { label: 'Sort Descending', run: () => add({ op: 'sort', col, desc: true }) },
      { label: 'Filter...', run: () => {
        const cmp = select([['eq', 'equals'], ['ne', 'does not equal'], ['gt', 'is greater than'], ['ge', 'is greater than or equal to'], ['lt', 'is less than'], ['le', 'is less than or equal to'], ['contains', 'contains'], ['notContains', 'does not contain'], ['beginsWith', 'begins with'], ['endsWith', 'ends with'], ['null', 'is empty'], ['notNull', 'is not empty']], 'eq');
        const v = input('');
        dialog({ title: 'Filter Rows', width: 400, body: el('div', { class: 'form' }, ...row(`Keep rows where '${col}'`, cmp), ...row('Value', v)), buttons: [{ label: 'OK', primary: true, onClick: () => add({ op: 'filter', col, cmp: cmp.value, value: v.value !== '' && !isNaN(+v.value) ? +v.value : v.value }) }, { label: 'Cancel' }] });
      } },
      '-',
      { label: 'Remove', run: () => add({ op: 'removeColumns', cols: [col] }) },
      { label: 'Remove Other Columns', run: () => add({ op: 'keepColumns', cols: [col] }) },
      { label: 'Rename...', run: async () => { const t = await promptBox('Rename Column', 'New name', col); if (t) add({ op: 'renameColumn', from: col, to: t }); } },
      { label: 'Change Type', sub: [['number', 'Decimal Number'], ['whole', 'Whole Number'], ['text', 'Text'], ['date', 'Date'], ['bool', 'True/False']].map(([t, l]) => ({ label: l, run: () => add({ op: 'changeType', col, type: t }) })) },
      { label: 'Transform', sub: [['upper', 'UPPERCASE'], ['lower', 'lowercase'], ['proper', 'Capitalize Each Word'], ['trim', 'Trim'], ['clean', 'Clean'], ['length', 'Length'], ['round', 'Round'], ['abs', 'Absolute Value'], ['year', 'Year'], ['month', 'Month'], ['day', 'Day'], ['quarter', 'Quarter']].map(([t, l]) => ({ label: l, run: () => add({ op: 'transform', col, fn: t }) })) },
      { label: 'Replace Values...', run: () => { const f = input(''), r = input(''); dialog({ title: 'Replace Values', width: 380, body: el('div', { class: 'form' }, ...row('Value to find', f), ...row('Replace with', r)), buttons: [{ label: 'OK', primary: true, onClick: () => add({ op: 'replaceValues', col, find: f.value, replace: r.value }) }, { label: 'Cancel' }] }); } },
      { label: 'Split Column by Delimiter...', run: async () => { const d = await promptBox('Split Column', 'Delimiter', ','); if (d) add({ op: 'splitColumn', col, delimiter: d }); } },
      { label: 'Fill Down', run: () => add({ op: 'fillDown', col }) },
      { label: 'Fill Up', run: () => add({ op: 'fillUp', col }) },
      { label: 'Unpivot Other Columns', run: () => add({ op: 'unpivot', cols: [col], others: true }) },
      { label: 'Unpivot This Column', run: () => add({ op: 'unpivot', cols: [col] }) },
      { label: 'Pivot Column...', run: () => { const vals = input(''); const fn = select(['sum', 'count', 'min', 'max', 'none'], 'sum'); dialog({ title: 'Pivot Column', width: 400, body: el('div', { class: 'form' }, ...row('Values column', vals), ...row('Aggregate', fn)), buttons: [{ label: 'OK', primary: true, onClick: () => add({ op: 'pivotColumn', col, values: vals.value, fn: fn.value }) }, { label: 'Cancel' }] }); } },
    ]);
  }

  groupByDialog(cols, addStep) {
    const key = select(cols, cols[0]);
    const aggs = el('div', { style: { display: 'flex', flexDirection: 'column', gap: '4px' } });
    const addAgg = () => {
      const nm = input('Count'), fn = select([['countRows', 'Count Rows'], ['sum', 'Sum'], ['average', 'Average'], ['min', 'Min'], ['max', 'Max'], ['countDistinct', 'Count Distinct Rows'], ['count', 'Count']], 'countRows'), col = select(cols, cols[0]);
      const line = el('div', { style: { display: 'grid', gridTemplateColumns: '1fr 1fr 1fr', gap: '4px' } }, nm, fn, col);
      line.read = () => ({ name: nm.value, fn: fn.value, col: col.value });
      aggs.append(line);
    };
    addAgg();
    dialog({
      title: 'Group By', width: 520, body: el('div', { class: 'form one' }, el('label', { text: 'Group by' }), key, el('label', { text: 'New column name / Operation / Column' }), aggs, el('button', { class: 'btn small', text: 'Add aggregation', onclick: addAgg })),
      buttons: [{ label: 'OK', primary: true, onClick: () => addStep({ op: 'groupBy', keys: [key.value], aggs: [...aggs.children].map((l) => l.read()) }) }, { label: 'Cancel' }],
    });
  }

  mergeDialog(q, cols, addStep) {
    const others = (this.app.bookMeta.queries || []).map((x) => x.name).filter((n) => n !== q.name);
    if (!others.length) { toast('Create another query to merge with.'); return; }
    const other = select(others), left = select(cols, cols[0]), right = input(cols[0]);
    const kind = select([['left', 'Left Outer (all from first, matching from second)'], ['inner', 'Inner (only matching rows)'], ['full', 'Full Outer (all rows from both)'], ['leftAnti', 'Left Anti (rows only in first)']], 'left');
    dialog({
      title: 'Merge', width: 480, body: el('div', { class: 'form' }, ...row('Match column', left), ...row('With query', other), ...row('On column', right), ...row('Join Kind', kind)),
      buttons: [{ label: 'OK', primary: true, onClick: () => addStep({ op: 'merge', query: other.value, left: left.value, right: right.value, kind: kind.value }) }, { label: 'Cancel' }],
    });
  }

  // --------------------------------------------------------- code editor

  codeEditor(name) {
    const b = this.open('code', 'Code Editor');
    this.pane.style.width = '520px';
    const scripts = this.app.bookMeta.scripts || [];
    const pick = select([['', 'New script'], ...scripts.map((s) => [s.name, s.name])], name || '');
    const nm = input(name || 'Script' + (scripts.length + 1));
    const code = el('textarea', { class: 'field code', spellcheck: 'false' });
    const load = () => {
      const s = scripts.find((x) => x.name === pick.value);
      nm.value = s ? s.name : 'Script' + (scripts.length + 1);
      code.value = JSON.stringify(s ? s.steps : [{ cmd: 'set', args: { r: 0, c: 0, text: 'Hello' } }, { cmd: 'format', args: { ranges: [[0, 0, 0, 0]], patch: { b: 1 } } }], null, 2);
    };
    pick.addEventListener('change', load);
    load();
    const out = el('div', { class: 'hint', style: { whiteSpace: 'pre-wrap' } });
    b.append(el('div', { class: 'form' }, ...row('Script', pick), ...row('Name', nm)),
      el('p', { class: 'hint', text: 'A script is a list of workbook commands: {"cmd": ..., "args": {...}}. Recorded macros produce the same format. A script runs as one step that Undo reverts.' }),
      code, out,
      el('div', { style: { display: 'flex', gap: '6px', marginTop: '8px', flexWrap: 'wrap' } },
        el('button', { class: 'btn small', text: 'Command reference', onclick: () => this.help('api') }),
        el('span', { style: { flex: 1 } }),
        el('button', { class: 'btn small', text: 'Save', onclick: async () => {
          let steps;
          try { steps = JSON.parse(code.value); } catch (e) { out.textContent = 'The script is not valid JSON: ' + e.message; return; }
          if (await this.app.exec('script', { action: 'save', old: pick.value || nm.value, script: { name: nm.value, steps } })) { await this.app.loadBookMeta(); out.textContent = 'Saved.'; }
        } }),
        el('button', { class: 'btn small primary', text: 'Run', onclick: async () => {
          let steps;
          try { steps = JSON.parse(code.value); } catch (e) { out.textContent = 'The script is not valid JSON: ' + e.message; return; }
          if (!(await this.app.exec('script', { action: 'save', old: pick.value || nm.value, script: { name: nm.value, steps } }))) return;
          await this.app.loadBookMeta();
          const res = await this.app.runScript(nm.value);
          out.textContent = res ? `Ran ${steps.length} step(s).` : '';
        } })));
  }

  // ------------------------------------------------------ format panes

  chartFormat(id) {
    const o = this.app.objects.get(id);
    if (!o) return;
    const b = this.open('chart', 'Format Chart');
    const upd = (patch) => this.app.objects.update(id, patch);
    const title = input(o.title ?? '');
    title.addEventListener('change', () => upd({ title: title.value }));
    const showTitle = check('Show chart title', o.showTitle !== false);
    showTitle.input.addEventListener('change', () => upd({ showTitle: showTitle.input.checked }));
    const type = select(CHART_TYPES.map((t) => [t.id, t.name]), o.chartType);
    type.addEventListener('change', () => upd({ chartType: type.value }));
    const legend = select([['bottom', 'Bottom'], ['top', 'Top'], ['right', 'Right'], ['left', 'Left'], ['none', 'None']], o.legend || 'bottom');
    legend.addEventListener('change', () => upd({ legend: legend.value }));
    const labels = check('Data labels', !!o.dataLabels);
    labels.input.addEventListener('change', () => upd({ dataLabels: labels.input.checked }));
    const grid = check('Major gridlines', o.gridlines !== false);
    grid.input.addEventListener('change', () => upd({ gridlines: grid.input.checked }));
    const trend = check('Linear trendline', !!o.trendline);
    trend.input.addEventListener('change', () => upd({ trendline: trend.input.checked }));
    const xT = input(o.xTitle || ''), yT = input(o.yTitle || '');
    xT.addEventListener('change', () => upd({ xTitle: xT.value || null }));
    yT.addEventListener('change', () => upd({ yTitle: yT.value || null }));
    const pal = select(Object.keys(PALETTES), o.palette || 'colorful');
    pal.addEventListener('change', () => upd({ palette: pal.value }));
    const range = input(o.range || '');
    range.addEventListener('change', () => upd({ range: range.value }));
    const alt = el('textarea', { class: 'field' });
    alt.value = o.alt || '';
    alt.addEventListener('change', () => upd({ alt: alt.value }));
    b.append(el('div', { class: 'form' }, ...row('Chart type', type), ...row('Title', title), el('span'), showTitle, ...row('Legend', legend), el('span'), labels, el('span'), grid, el('span'), trend, ...row('Horizontal axis title', xT), ...row('Vertical axis title', yT), ...row('Colors', pal), ...row('Data range', range), ...row('Alt text', alt)));
  }

  shapeFormat(id) {
    const o = this.app.objects.get(id);
    if (!o) return;
    const b = this.open('shape', 'Format Shape');
    const upd = (patch) => this.app.objects.update(id, patch);
    const fill = el('input', { type: 'color', value: o.fill || '#4472C4' }), stroke = el('input', { type: 'color', value: o.stroke || '#2F5597' });
    fill.addEventListener('change', () => upd({ fill: fill.value }));
    stroke.addEventListener('change', () => upd({ stroke: stroke.value }));
    const width = number(o.strokeWidth || 1.5, { step: 0.25, min: 0 });
    width.addEventListener('change', () => upd({ strokeWidth: +width.value }));
    const text = el('textarea', { class: 'field' });
    text.value = o.text || '';
    text.addEventListener('change', () => upd({ text: text.value }));
    const color = el('input', { type: 'color', value: o.color || '#FFFFFF' });
    color.addEventListener('change', () => upd({ color: color.value }));
    const shape = select(Object.entries(SHAPES).map(([k, v]) => [k, v.name]), o.shape || 'rect');
    shape.addEventListener('change', () => upd({ shape: shape.value }));
    const alt = el('textarea', { class: 'field' });
    alt.value = o.alt || '';
    alt.addEventListener('change', () => upd({ alt: alt.value }));
    b.append(el('div', { class: 'form' }, ...(o.type === 'shape' ? row('Shape', shape) : []), ...row('Fill', fill), ...row('Line', stroke), ...row('Line width', width), ...row('Text', text), ...row('Text color', color), ...row('Alt text', alt)));
  }

  selectionPane() {
    const b = this.open('selection', 'Selection');
    const list = this.app.objects.list();
    if (!list.length) b.append(el('p', { class: 'hint', text: 'There are no objects on this sheet.' }));
    list.slice().reverse().forEach((o) => {
      b.append(el('div', { class: 'card', style: { padding: '4px 8px', display: 'flex', alignItems: 'center', gap: '6px' } },
        el('button', { class: 'link-btn', style: { flex: 1, textAlign: 'left' }, text: o.name || o.type, onclick: () => this.app.objects.select(o.id) }),
        el('button', { class: 'btn small', text: 'Front', onclick: () => this.app.exec('object', { sheet: this.app.grid.sheetId, action: 'order', id: o.id, to: 'front' }) }),
        el('button', { class: 'btn small', text: 'Back', onclick: () => this.app.exec('object', { sheet: this.app.grid.sheetId, action: 'order', id: o.id, to: 'back' }) }),
        el('button', { class: 'btn small', text: 'Rename', onclick: async () => { const n = await promptBox('Rename', 'Name', o.name || ''); if (n) this.app.objects.update(o.id, { name: n }); } })));
    });
  }

  // ------------------------------------------------------------ watch

  async watch() {
    const b = this.open('watch', 'Watch Window');
    const add = el('button', { class: 'btn small', text: 'Add Watch...', onclick: () => {
      const g = this.app.grid;
      const [r, c] = g.sel.active;
      this.app.watches.push({ sheet: g.sheetId, r, c });
      this.watch();
    } });
    const table = el('table', { class: 'dt' }, el('tr', {}, el('th', { text: 'Sheet' }), el('th', { text: 'Cell' }), el('th', { text: 'Value' }), el('th', { text: 'Formula' }), el('th', { text: '' })));
    for (const [i, w] of this.app.watches.entries()) {
      const sh = this.app.state.sheets.find((s) => s.id === w.sheet);
      if (!sh) continue;
      const info = await api('cell', { sheet: w.sheet, r: w.r, c: w.c }).catch(() => null);
      table.append(el('tr', {}, el('td', { text: sh.name }), el('td', { text: a1(w.r, w.c) }), el('td', { text: info ? info.display : '' }), el('td', { text: info && info.formula ? info.input : '' }), el('td', {}, el('button', { class: 'link-btn', text: 'Delete', onclick: () => { this.app.watches.splice(i, 1); this.watch(); } }))));
    }
    b.append(add, table);
  }

  // ------------------------------------------------------------- help

  help(topic) {
    const b = this.open('help', 'Help');
    b.classList.add('help');
    const sec = (t, ...kids) => el('div', {}, el('h3', { text: t }), ...kids);
    const keys = [['Ctrl+N / Ctrl+O / Ctrl+S', 'New, open, save'], ['Ctrl+Z / Ctrl+Y', 'Undo, redo'], ['Ctrl+C / Ctrl+X / Ctrl+V', 'Copy, cut, paste'], ['Ctrl+Alt+V', 'Paste Special'], ['F2', 'Edit the active cell'], ['F4', 'Toggle absolute reference while editing; repeat last action otherwise'], ['Alt+Enter', 'New line in a cell'], ['Ctrl+Enter', 'Fill the selection with the entry'], ['Ctrl+Shift+Enter', 'Enter an array formula'], ['Ctrl+Arrow', 'Move to the edge of data'], ['Ctrl+Shift+Arrow', 'Extend the selection to the edge of data'], ['Ctrl+Home / Ctrl+End', 'First / last used cell'], ['Ctrl+Space / Shift+Space', 'Select column / row'], ['Ctrl+A', 'Select the current region, then the sheet'], ['Ctrl+1', 'Format Cells'], ['Ctrl+B / I / U / 5', 'Bold, italic, underline, strikethrough'], ['Ctrl+Shift+$ % # @ !', 'Currency, percent, date, time, number format'], ['Ctrl+; / Ctrl+Shift+;', 'Insert date / time'], ['Ctrl+D / Ctrl+R', 'Fill down / right'], ['Ctrl+E', 'Flash Fill'], ['Ctrl+T', 'Create Table'], ['Ctrl+K', 'Insert hyperlink'], ['Ctrl+F / Ctrl+H', 'Find / Replace'], ['Ctrl+G / F5', 'Go To'], ['Ctrl+Shift+L', 'Toggle filter'], ['Alt+=', 'AutoSum'], ['Shift+F2', 'New note'], ['Ctrl+Shift+F2', 'New comment'], ['Shift+F3', 'Insert Function'], ['Ctrl+F3', 'Name Manager'], ['F9 / Shift+F9', 'Calculate workbook / sheet'], ['Ctrl+` ', 'Show formulas'], ['Shift+F11', 'New sheet'], ['Ctrl+PageUp/PageDown', 'Previous / next sheet'], ['Ctrl+- / Ctrl+Shift+=', 'Delete / insert cells'], ['Ctrl+9 / Ctrl+0', 'Hide rows / columns'], ['Alt+Shift+Right/Left', 'Group / ungroup'], ['Ctrl+F1', 'Show or hide the ribbon'], ['Alt+Q', 'Search']];
    if (topic === 'api') {
      b.append(sec('Script commands', el('p', { text: 'Each step is {"cmd": name, "args": {...}}. Rectangles are [row1, col1, row2, col2], zero-based. Useful commands:' }),
        el('table', {}, ...[['set', 'r, c, text: enter a value or formula'], ['setRange', 'r, c, values: 2D array of inputs'], ['format', 'ranges, patch: b, i, u, s, font, size, color, fill, ha, vat, wrap, fmt, indent, border'], ['clear', 'ranges, what: all | contents | formats | comments | links'], ['insertDelete', 'what: rows | cols | cells, at, n, delete'], ['sort', 'rect, keys: [{col, desc}], header'], ['filter', 'action: toggle | column | clear, rect, col, spec'], ['merge', 'ranges, mode: merge | center | across | unmerge'], ['sheetOp', 'action: add | delete | rename | move | copy | hide | unhide, sheet, name'], ['paste', 'src: {sheet, rect}, rect, what, transpose, cut'], ['fill', 'src, dst, mode: series | copy'], ['table', 'action: create | update | resize | convert, rect, name, patch'], ['pivot', 'action: create | update | refresh | delete, spec, id, patch'], ['cf', 'action: add | update | delete | clear, ranges, rule'], ['validation', 'ranges, rule'], ['name', 'action: set | delete, name, formula, scope'], ['calc', 'action: now | full | sheet | settings']].map(([k, v]) => el('tr', {}, el('td', {}, el('code', { text: k })), el('td', { text: v }))))));
      return;
    }
    b.append(
      sec('Getting started', el('p', { text: 'Type in any cell and press Enter. Start with = to enter a formula; click cells while typing a formula to insert references. Press F1 any time for this pane.' })),
      sec('Search', el('p', { text: 'Press Alt+Q and type the name of a command or function to run it.' })),
      sec('Keyboard shortcuts', el('table', {}, ...keys.map(([k, v]) => el('tr', {}, el('td', {}, el('span', { class: 'kbd', text: k })), el('td', { text: v }))))),
      sec('Files', el('p', { text: 'Workbooks are saved as .xlsx and can be exchanged with other spreadsheet programs. Features without a place in the .xlsx format (queries, scripts, sparkline settings, drawing objects) are stored in an extra part of the file that other programs ignore.' })),
      sec('Working together', el('p', { text: 'Share opens the workbook in another window on this computer. Everyone sees changes as they happen; selections show in colour. The change history and version history are in the Review tab.' })),
      sec('About', el('p', { text: 'Native Sheet runs entirely on this computer. It makes no network requests to other machines.' })));
  }
}

function fname(x) { return typeof x === 'string' ? x : x.field; }

export { icon, initials, colName };
