// SVG chart rendering for every chart family the Insert tab offers.
// Input: a chart spec (type and options) and data from the chartData
// command ({categories, series:[{name, values}], matrix}). Text from the
// workbook is always set with textContent.

const NS = 'http://www.w3.org/2000/svg';
export const PALETTES = {
  colorful: ['#4472C4', '#ED7D31', '#A5A5A5', '#FFC000', '#5B9BD5', '#70AD47', '#264478', '#9E480E', '#636363', '#997300'],
  blue: ['#1F4E79', '#2E75B6', '#9DC3E6', '#BDD7EE', '#5B9BD5', '#203864'],
  green: ['#375623', '#548235', '#A9D18E', '#C5E0B4', '#70AD47', '#2F5597'],
  orange: ['#843C0C', '#C55A11', '#F4B183', '#F8CBAD', '#ED7D31', '#7F6000'],
  mono: ['#262626', '#595959', '#7F7F7F', '#A6A6A6', '#BFBFBF', '#D9D9D9'],
};

export const CHART_TYPES = [
  { id: 'column', name: 'Clustered Column', family: 'Column' },
  { id: 'columnStacked', name: 'Stacked Column', family: 'Column' },
  { id: 'columnStacked100', name: '100% Stacked Column', family: 'Column' },
  { id: 'bar', name: 'Clustered Bar', family: 'Bar' },
  { id: 'barStacked', name: 'Stacked Bar', family: 'Bar' },
  { id: 'barStacked100', name: '100% Stacked Bar', family: 'Bar' },
  { id: 'line', name: 'Line', family: 'Line' },
  { id: 'lineMarkers', name: 'Line with Markers', family: 'Line' },
  { id: 'lineStacked', name: 'Stacked Line', family: 'Line' },
  { id: 'area', name: 'Area', family: 'Area' },
  { id: 'areaStacked', name: 'Stacked Area', family: 'Area' },
  { id: 'areaStacked100', name: '100% Stacked Area', family: 'Area' },
  { id: 'pie', name: 'Pie', family: 'Pie' },
  { id: 'doughnut', name: 'Doughnut', family: 'Pie' },
  { id: 'scatter', name: 'Scatter', family: 'X Y (Scatter)' },
  { id: 'scatterLines', name: 'Scatter with Lines', family: 'X Y (Scatter)' },
  { id: 'bubble', name: 'Bubble', family: 'X Y (Scatter)' },
  { id: 'radar', name: 'Radar', family: 'Radar' },
  { id: 'radarFilled', name: 'Filled Radar', family: 'Radar' },
  { id: 'histogram', name: 'Histogram', family: 'Statistic' },
  { id: 'pareto', name: 'Pareto', family: 'Statistic' },
  { id: 'boxWhisker', name: 'Box and Whisker', family: 'Statistic' },
  { id: 'waterfall', name: 'Waterfall', family: 'Waterfall' },
  { id: 'funnel', name: 'Funnel', family: 'Funnel' },
  { id: 'treemap', name: 'Treemap', family: 'Hierarchy' },
  { id: 'sunburst', name: 'Sunburst', family: 'Hierarchy' },
  { id: 'stock', name: 'High-Low-Close / Open-High-Low-Close', family: 'Stock' },
  { id: 'contour', name: 'Contour (Surface, top view)', family: 'Surface' },
  { id: 'combo', name: 'Clustered Column - Line', family: 'Combo' },
  { id: 'comboSecondary', name: 'Column - Line on Secondary Axis', family: 'Combo' },
];

function s(tag, attrs, parent) {
  const e = document.createElementNS(NS, tag);
  for (const [k, v] of Object.entries(attrs || {})) if (v !== undefined && v !== null) e.setAttribute(k, v);
  if (parent) parent.append(e);
  return e;
}

function text(parent, x, y, str, attrs = {}) {
  const t = s('text', { x, y, 'font-size': 11, fill: '#404040', 'font-family': 'Segoe UI, Arial, sans-serif', ...attrs }, parent);
  t.textContent = str;
  return t;
}

function nice(lo, hi, ticks = 5) {
  if (lo === hi) { hi = lo + 1; lo = Math.min(0, lo); }
  const span = hi - lo;
  const step0 = Math.pow(10, Math.floor(Math.log10(span / ticks)));
  const err = span / ticks / step0;
  const step = step0 * (err >= 7.5 ? 10 : err >= 3.5 ? 5 : err >= 1.5 ? 2 : 1);
  return { lo: Math.floor(lo / step) * step, hi: Math.ceil(hi / step) * step, step };
}

export function formatValue(v, fmt) {
  if (v === null || v === undefined || !isFinite(v)) return '';
  if (fmt && fmt.includes('%')) return (v * 100).toFixed(fmt.includes('.0') ? 1 : 0) + '%';
  const a = Math.abs(v);
  const dec = fmt && /0\.(0+)/.exec(fmt);
  if (dec && a < 1e6) return v.toLocaleString(undefined, { minimumFractionDigits: dec[1].length, maximumFractionDigits: dec[1].length });
  if (a >= 1e9) return +(v / 1e9).toPrecision(3) + 'B';
  if (a >= 1e6) return +(v / 1e6).toPrecision(3) + 'M';
  if (a >= 1e4) return +(v / 1e3).toPrecision(3) + 'K';
  return String(+v.toPrecision(6));
}

// Renders into an <svg> element sized w x h.
export function renderChart(svg, spec, data, w, h) {
  svg.replaceChildren();
  svg.setAttribute('viewBox', `0 0 ${w} ${h}`);
  svg.setAttribute('role', 'img');
  if (spec.alt) svg.setAttribute('aria-label', spec.alt);
  const pal = spec.colors || PALETTES[spec.palette || 'colorful'];
  const type = spec.chartType || 'column';
  s('rect', { x: 0, y: 0, width: w, height: h, fill: spec.background || '#ffffff' }, svg);
  let top = 8, bottom = h - 8, left = 8, right = w - 8;
  const title = spec.title === undefined ? (data.series.length === 1 ? data.series[0].name : '') : spec.title;
  if (title && spec.showTitle !== false) {
    const t = text(svg, w / 2, 24, title, { 'font-size': 15, 'text-anchor': 'middle', fill: '#333' });
    t.setAttribute('font-weight', 600);
    top = 36;
  }
  const series = data.series || [];
  const legendPos = spec.legend === undefined ? (series.length > 1 || ['pie', 'doughnut', 'funnel'].includes(type) ? 'bottom' : 'none') : spec.legend;
  const legendItems = ['pie', 'doughnut'].includes(type) ? data.categories.map((c, i) => ({ name: c, color: pal[i % pal.length] }))
    : series.map((sr, i) => ({ name: sr.name, color: sr.color || pal[i % pal.length] }));
  if (legendPos !== 'none' && legendItems.length && !['treemap', 'sunburst', 'histogram', 'waterfall', 'boxWhisker', 'funnel', 'contour'].includes(type)) {
    const box = drawLegend(svg, legendItems, legendPos, w, h, top);
    if (legendPos === 'bottom') bottom -= box;
    else if (legendPos === 'top') top += box;
    else if (legendPos === 'right') right -= box;
    else if (legendPos === 'left') left += box;
  }
  const area = { x: left, y: top, w: right - left, h: bottom - top };
  if (area.w < 30 || area.h < 30) return;
  const opts = { pal, spec, fmt: data.numFmt };
  switch (type) {
    case 'pie': case 'doughnut': drawPie(svg, data, area, opts, type === 'doughnut'); break;
    case 'scatter': case 'scatterLines': case 'bubble': drawScatter(svg, data, area, opts, type); break;
    case 'radar': case 'radarFilled': drawRadar(svg, data, area, opts, type === 'radarFilled'); break;
    case 'histogram': case 'pareto': drawHistogram(svg, data, area, opts, type === 'pareto'); break;
    case 'boxWhisker': drawBox(svg, data, area, opts); break;
    case 'waterfall': drawWaterfall(svg, data, area, opts); break;
    case 'funnel': drawFunnel(svg, data, area, opts); break;
    case 'treemap': drawTreemap(svg, data, area, opts); break;
    case 'sunburst': drawSunburst(svg, data, area, opts); break;
    case 'stock': drawStock(svg, data, area, opts); break;
    case 'contour': drawContour(svg, data, area, opts); break;
    default: drawCartesian(svg, data, area, opts, type);
  }
}

function drawLegend(svg, items, pos, w, h, top) {
  const g = s('g', {}, svg);
  if (pos === 'right' || pos === 'left') {
    const width = Math.min(160, Math.max(...items.map((it) => String(it.name).length)) * 6.5 + 26);
    const x0 = pos === 'right' ? w - width : 8;
    items.slice(0, 30).forEach((it, i) => {
      const y = top + 10 + i * 18;
      s('rect', { x: x0, y: y - 8, width: 10, height: 10, fill: it.color }, g);
      text(g, x0 + 14, y + 1, String(it.name).slice(0, 24));
    });
    return width + 8;
  }
  let x = 0, row = 0;
  const rows = [[]];
  items.forEach((it) => {
    const iw = String(it.name).length * 6.3 + 26;
    if (x + iw > w - 20 && rows[row].length) { row++; rows.push([]); x = 0; }
    rows[row].push({ ...it, iw });
    x += iw;
  });
  rows.slice(0, 3).forEach((r, ri) => {
    const total = r.reduce((a, b) => a + b.iw, 0);
    let xx = (w - total) / 2;
    const y = pos === 'bottom' ? h - 10 - (Math.min(rows.length, 3) - 1 - ri) * 18 : top + 10 + ri * 18;
    r.forEach((it) => {
      s('rect', { x: xx, y: y - 8, width: 10, height: 10, fill: it.color }, g);
      text(g, xx + 14, y + 1, String(it.name));
      xx += it.iw;
    });
  });
  return Math.min(rows.length, 3) * 18 + 8;
}

function valueAxis(svg, area, lo, hi, opts, horizontal, secondary) {
  const n = nice(lo, hi);
  const g = s('g', {}, svg);
  const steps = Math.round((n.hi - n.lo) / n.step);
  for (let i = 0; i <= steps; i++) {
    const v = n.lo + i * n.step;
    const t = (v - n.lo) / (n.hi - n.lo);
    if (horizontal) {
      const x = area.x + t * area.w;
      if (opts.spec.gridlines !== false) s('line', { x1: x, y1: area.y, x2: x, y2: area.y + area.h, stroke: '#e3e3e3' }, g);
      text(g, x, area.y + area.h + 14, formatValue(v, opts.fmt), { 'text-anchor': 'middle', 'font-size': 10 });
    } else {
      const y = area.y + area.h - t * area.h;
      if (opts.spec.gridlines !== false && !secondary) s('line', { x1: area.x, y1: y, x2: area.x + area.w, y2: y, stroke: '#e3e3e3' }, g);
      text(g, secondary ? area.x + area.w + 4 : area.x - 4, y + 3, formatValue(v, opts.fmt), { 'text-anchor': secondary ? 'start' : 'end', 'font-size': 10 });
    }
  }
  return n;
}

function axisTitles(svg, area, spec) {
  if (spec.xTitle) text(svg, area.x + area.w / 2, area.y + area.h + 34, spec.xTitle, { 'text-anchor': 'middle', fill: '#555' });
  if (spec.yTitle) {
    const t = text(svg, 0, 0, spec.yTitle, { 'text-anchor': 'middle', fill: '#555' });
    t.setAttribute('transform', `translate(${area.x - 44},${area.y + area.h / 2}) rotate(-90)`);
  }
}

function plotArea(area, horizontal, spec, secondary) {
  const padL = horizontal ? 80 : 48, padB = spec.xTitle ? 42 : 24;
  return { x: area.x + padL + (spec.yTitle ? 14 : 0), y: area.y + 6, w: area.w - padL - 10 - (spec.yTitle ? 14 : 0) - (secondary ? 44 : 0), h: area.h - padB - 6 };
}

function drawCartesian(svg, data, area0, opts, type) {
  const horizontal = type.startsWith('bar');
  const stacked = /Stacked/.test(type), pct = /100/.test(type);
  const isLine = type.startsWith('line'), isArea = type.startsWith('area');
  const combo = type.startsWith('combo');
  const secondary = type === 'comboSecondary' && data.series.length > 1;
  const cats = data.categories;
  const series = data.series;
  const n = cats.length;
  if (!n || !series.length) return;
  const area = plotArea(area0, horizontal, opts.spec, secondary);
  // Value range.
  let lo = 0, hi = 0;
  const sums = cats.map((_, i) => series.reduce((a, sr) => a + (sr.values[i] > 0 ? sr.values[i] : 0), 0));
  const negs = cats.map((_, i) => series.reduce((a, sr) => a + (sr.values[i] < 0 ? sr.values[i] : 0), 0));
  const primary = secondary ? [series[0]] : series;
  if (pct) { lo = 0; hi = 1; }
  else if (stacked) { hi = Math.max(0, ...sums); lo = Math.min(0, ...negs); }
  else for (const sr of primary) for (const v of sr.values) if (v !== null) { hi = Math.max(hi, v); lo = Math.min(lo, v); }
  const savedFmt = opts.fmt;
  if (pct) opts.fmt = '0%';
  const ax = valueAxis(svg, area, lo, hi, opts, horizontal);
  opts.fmt = savedFmt;
  let ax2 = null;
  if (secondary) {
    let l2 = 0, h2 = 0;
    for (const sr of series.slice(1)) for (const v of sr.values) if (v !== null) { h2 = Math.max(h2, v); l2 = Math.min(l2, v); }
    ax2 = valueAxis(svg, area, l2, h2, opts, false, true);
  }
  const scale = (v, axis = ax) => (v - axis.lo) / (axis.hi - axis.lo);
  const band = (horizontal ? area.h : area.w) / n;
  // Category labels.
  const every = Math.max(1, Math.ceil(n / Math.max(1, (horizontal ? area.h / 14 : area.w / 40))));
  cats.forEach((c, i) => {
    if (i % every) return;
    if (horizontal) text(svg, area.x - 6, area.y + band * (i + 0.5) + 4, String(c).slice(0, 14), { 'text-anchor': 'end', 'font-size': 10 });
    else text(svg, area.x + band * (i + 0.5), area.y + area.h + 14, String(c).slice(0, 12), { 'text-anchor': 'middle', 'font-size': 10 });
  });
  // Zero axis line.
  const z = scale(0);
  if (horizontal) s('line', { x1: area.x + z * area.w, y1: area.y, x2: area.x + z * area.w, y2: area.y + area.h, stroke: '#bfbfbf' }, svg);
  else s('line', { x1: area.x, y1: area.y + area.h - z * area.h, x2: area.x + area.w, y2: area.y + area.h - z * area.h, stroke: '#bfbfbf' }, svg);
  const labels = opts.spec.dataLabels;
  const barSeries = combo ? series.slice(0, 1) : isLine || isArea ? [] : series;
  const lineSeries = combo ? series.slice(1) : isLine ? series : [];
  // Bars.
  const pos = cats.map(() => 0), neg = cats.map(() => 0);
  barSeries.forEach((sr, si) => {
    const color = sr.color || opts.pal[si % opts.pal.length];
    const g = s('g', { fill: color }, svg);
    sr.values.forEach((v0, i) => {
      if (v0 === null) return;
      let v = v0;
      if (pct) v = sums[i] - negs[i] ? v0 / (sums[i] - negs[i]) : 0;
      let a, b;
      if (stacked || pct) {
        if (v >= 0) { a = pos[i]; pos[i] += v; b = pos[i]; } else { a = neg[i]; neg[i] += v; b = neg[i]; }
      } else { a = 0; b = v; }
      const gap = band * 0.2, inner = stacked || pct ? band - gap * 2 : (band - gap * 2) / barSeries.length;
      const off = stacked || pct ? gap : gap + inner * si;
      const p1 = scale(Math.min(a, b)), p2 = scale(Math.max(a, b));
      let rect;
      if (horizontal) rect = { x: area.x + p1 * area.w, y: area.y + band * i + off, width: Math.max(0.5, (p2 - p1) * area.w), height: inner };
      else rect = { x: area.x + band * i + off, y: area.y + area.h - p2 * area.h, width: inner, height: Math.max(0.5, (p2 - p1) * area.h) };
      const r = s('rect', rect, g);
      const tip = s('title', {}, r);
      tip.textContent = `${sr.name}, ${cats[i]}: ${formatValue(v0, opts.fmt)}`;
      if (labels) text(svg, rect.x + rect.width / 2 + (horizontal ? rect.width / 2 + 10 : 0), horizontal ? rect.y + rect.height / 2 + 4 : rect.y - 3, formatValue(v0, opts.fmt), { 'text-anchor': 'middle', 'font-size': 9 });
    });
  });
  // Areas.
  if (isArea) {
    const base = cats.map(() => 0);
    series.forEach((sr, si) => {
      const color = sr.color || opts.pal[si % opts.pal.length];
      const pts = [], lower = [];
      sr.values.forEach((v0, i) => {
        let v = v0 || 0;
        if (pct) v = sums[i] ? v / sums[i] : 0;
        const b0 = stacked || pct ? base[i] : 0;
        const b1 = b0 + v;
        if (stacked || pct) base[i] = b1;
        const x = area.x + (n > 1 ? (area.w * i) / (n - 1) : area.w / 2);
        pts.push(`${x},${area.y + area.h - scale(b1) * area.h}`);
        lower.unshift(`${x},${area.y + area.h - scale(b0) * area.h}`);
      });
      s('polygon', { points: pts.concat(lower).join(' '), fill: color, 'fill-opacity': stacked || pct ? 0.9 : 0.6, stroke: color }, svg);
    });
  }
  // Lines.
  const lstack = cats.map(() => 0);
  lineSeries.forEach((sr, k) => {
    const si = combo ? k + 1 : k;
    const color = sr.color || opts.pal[si % opts.pal.length];
    const axis = secondary ? ax2 : ax;
    const pts = [];
    sr.values.forEach((v0, i) => {
      if (v0 === null) return;
      let v = v0;
      if (type === 'lineStacked') { lstack[i] += v0; v = lstack[i]; }
      const x = combo ? area.x + band * (i + 0.5) : area.x + (n > 1 ? (area.w * i) / (n - 1) : area.w / 2);
      pts.push([x, area.y + area.h - scale(v, axis) * area.h, v0, i]);
    });
    s('polyline', { points: pts.map((p) => p[0] + ',' + p[1]).join(' '), fill: 'none', stroke: color, 'stroke-width': 2.25, 'stroke-linejoin': 'round' }, svg);
    if (type === 'lineMarkers' || combo || pts.length < 30) {
      for (const p of pts) {
        const c = s('circle', { cx: p[0], cy: p[1], r: 3, fill: color }, svg);
        const t = s('title', {}, c);
        t.textContent = `${sr.name}, ${cats[p[3]]}: ${formatValue(p[2], opts.fmt)}`;
        if (labels) text(svg, p[0], p[1] - 6, formatValue(p[2], opts.fmt), { 'text-anchor': 'middle', 'font-size': 9 });
      }
    }
    if (opts.spec.trendline) drawTrend(svg, pts.map((p) => [p[3], p[2]]), (x) => area.x + (n > 1 ? (area.w * x) / (n - 1) : area.w / 2), (y) => area.y + area.h - scale(y, axis) * area.h, color, 0, n - 1);
  });
  axisTitles(svg, area, opts.spec);
}

function drawTrend(svg, pts, sx, sy, color, x0, x1) {
  const n = pts.length;
  if (n < 2) return;
  let a = 0, b = 0, c = 0, d = 0;
  for (const [x, y] of pts) { a += x; b += y; c += x * x; d += x * y; }
  const slope = (n * d - a * b) / (n * c - a * a), icpt = (b - slope * a) / n;
  s('line', { x1: sx(x0), y1: sy(icpt + slope * x0), x2: sx(x1), y2: sy(icpt + slope * x1), stroke: color, 'stroke-dasharray': '6 4', 'stroke-width': 1.5 }, svg);
}

function drawPie(svg, data, area, opts, doughnut) {
  const vals = (data.series[0] ? data.series[0].values : []).map((v) => (v > 0 ? v : 0));
  const total = vals.reduce((a, b) => a + b, 0);
  if (!total) return;
  const cx = area.x + area.w / 2, cy = area.y + area.h / 2, r = Math.min(area.w, area.h) / 2 - 6;
  let ang = -Math.PI / 2;
  vals.forEach((v, i) => {
    if (!v) return;
    const a2 = ang + (v / total) * Math.PI * 2;
    const large = a2 - ang > Math.PI ? 1 : 0;
    const p = (a, rr) => [cx + rr * Math.cos(a), cy + rr * Math.sin(a)];
    const [x1, y1] = p(ang, r), [x2, y2] = p(a2, r);
    let d;
    if (v === total) d = `M${cx - r},${cy}a${r},${r} 0 1,0 ${2 * r},0a${r},${r} 0 1,0 ${-2 * r},0`;
    else if (doughnut) {
      const ri = r * 0.55;
      const [x3, y3] = p(a2, ri), [x4, y4] = p(ang, ri);
      d = `M${x1},${y1}A${r},${r} 0 ${large} 1 ${x2},${y2}L${x3},${y3}A${ri},${ri} 0 ${large} 0 ${x4},${y4}Z`;
    } else d = `M${cx},${cy}L${x1},${y1}A${r},${r} 0 ${large} 1 ${x2},${y2}Z`;
    const path = s('path', { d, fill: opts.pal[i % opts.pal.length], stroke: '#fff', 'stroke-width': 1.5 }, svg);
    const t = s('title', {}, path);
    t.textContent = `${data.categories[i]}: ${formatValue(v, opts.fmt)} (${(v / total * 100).toFixed(1)}%)`;
    if (opts.spec.dataLabels !== false && v / total > 0.04) {
      const [lx, ly] = p((ang + a2) / 2, doughnut ? r * 0.78 : r * 0.62);
      text(svg, lx, ly + 4, (v / total * 100).toFixed(0) + '%', { 'text-anchor': 'middle', fill: '#fff', 'font-size': 10, 'font-weight': 600 });
    }
    ang = a2;
  });
  if (doughnut && vals.filter(Boolean).length === 1) s('circle', { cx, cy, r: r * 0.55, fill: '#fff' }, svg);
}

function drawScatter(svg, data, area0, opts, type) {
  const m = data.matrix || [];
  // First numeric column is X; following columns are Y series (bubble: Y, size pairs).
  const rows = m.filter((row) => typeof row[0] === 'number');
  const header = m.length && typeof m[0][0] !== 'number' ? m[0] : null;
  if (!rows.length) return;
  const area = plotArea(area0, false, opts.spec);
  const xs = rows.map((r) => r[0]);
  const ycols = [];
  const ncol = rows[0].length;
  if (type === 'bubble') { for (let c = 1; c + 1 < ncol; c += 2) ycols.push([c, c + 1]); }
  else for (let c = 1; c < ncol; c++) ycols.push([c]);
  let ylo = Infinity, yhi = -Infinity;
  for (const [c] of ycols) for (const r of rows) if (typeof r[c] === 'number') { ylo = Math.min(ylo, r[c]); yhi = Math.max(yhi, r[c]); }
  if (!isFinite(ylo)) return;
  const xn = nice(Math.min(...xs), Math.max(...xs));
  const yn = valueAxis(svg, area, Math.min(0, ylo), yhi, opts, false);
  for (let v = xn.lo; v <= xn.hi + 1e-9; v += xn.step) {
    const x = area.x + ((v - xn.lo) / (xn.hi - xn.lo)) * area.w;
    text(svg, x, area.y + area.h + 14, formatValue(v), { 'text-anchor': 'middle', 'font-size': 10 });
  }
  s('line', { x1: area.x, y1: area.y + area.h, x2: area.x + area.w, y2: area.y + area.h, stroke: '#bfbfbf' }, svg);
  const sx = (v) => area.x + ((v - xn.lo) / (xn.hi - xn.lo)) * area.w;
  const sy = (v) => area.y + area.h - ((v - yn.lo) / (yn.hi - yn.lo)) * area.h;
  let maxSize = 0;
  if (type === 'bubble') for (const [, sc] of ycols) for (const r of rows) if (typeof r[sc] === 'number') maxSize = Math.max(maxSize, Math.abs(r[sc]));
  ycols.forEach(([c, sc], i) => {
    const color = opts.pal[i % opts.pal.length];
    const pts = rows.filter((r) => typeof r[c] === 'number').map((r) => [r[0], r[c], sc ? r[sc] : 0]);
    if (type === 'scatterLines') s('polyline', { points: pts.slice().sort((a, b) => a[0] - b[0]).map((p) => sx(p[0]) + ',' + sy(p[1])).join(' '), fill: 'none', stroke: color, 'stroke-width': 2 }, svg);
    for (const p of pts) {
      const rad = type === 'bubble' ? 4 + 22 * Math.sqrt(Math.abs(p[2]) / (maxSize || 1)) : 4;
      const cc = s('circle', { cx: sx(p[0]), cy: sy(p[1]), r: rad, fill: color, 'fill-opacity': type === 'bubble' ? 0.6 : 1 }, svg);
      const t = s('title', {}, cc);
      t.textContent = `(${formatValue(p[0])}, ${formatValue(p[1])})` + (type === 'bubble' ? ` size ${formatValue(p[2])}` : '');
    }
    if (opts.spec.trendline) drawTrend(svg, pts, sx, sy, color, xn.lo, xn.hi);
    if (header) { /* names come from the header row in the legend */ }
  });
  axisTitles(svg, area, opts.spec);
}

function drawRadar(svg, data, area, opts, filled) {
  const cats = data.categories, n = cats.length;
  if (n < 3) return;
  const cx = area.x + area.w / 2, cy = area.y + area.h / 2 + 4, r = Math.min(area.w, area.h) / 2 - 24;
  let hi = 0;
  for (const sr of data.series) for (const v of sr.values) if (v !== null) hi = Math.max(hi, v);
  const nn = nice(0, hi);
  for (let k = 1; k <= 4; k++) {
    const rr = (r * k) / 4;
    s('polygon', { points: cats.map((_, i) => { const a = -Math.PI / 2 + (i * 2 * Math.PI) / n; return `${cx + rr * Math.cos(a)},${cy + rr * Math.sin(a)}`; }).join(' '), fill: 'none', stroke: '#e0e0e0' }, svg);
  }
  cats.forEach((c, i) => {
    const a = -Math.PI / 2 + (i * 2 * Math.PI) / n;
    s('line', { x1: cx, y1: cy, x2: cx + r * Math.cos(a), y2: cy + r * Math.sin(a), stroke: '#e0e0e0' }, svg);
    text(svg, cx + (r + 12) * Math.cos(a), cy + (r + 12) * Math.sin(a) + 4, String(c).slice(0, 12), { 'text-anchor': 'middle', 'font-size': 10 });
  });
  data.series.forEach((sr, si) => {
    const color = opts.pal[si % opts.pal.length];
    const pts = sr.values.map((v, i) => { const a = -Math.PI / 2 + (i * 2 * Math.PI) / n; const rr = r * ((v || 0) / nn.hi); return `${cx + rr * Math.cos(a)},${cy + rr * Math.sin(a)}`; });
    s('polygon', { points: pts.join(' '), fill: filled ? color : 'none', 'fill-opacity': 0.35, stroke: color, 'stroke-width': 2 }, svg);
  });
}

function allNumbers(data) {
  const out = [];
  for (const row of data.matrix || []) for (const v of row) if (typeof v === 'number') out.push(v);
  if (!out.length) for (const sr of data.series) for (const v of sr.values) if (v !== null) out.push(v);
  return out;
}

function drawHistogram(svg, data, area0, opts, pareto) {
  let bins, labels, counts;
  if (pareto) {
    // Pareto: categories sorted by value, with a cumulative percentage line.
    const pairs = data.categories.map((c, i) => [c, data.series[0] ? data.series[0].values[i] || 0 : 0]).sort((a, b) => b[1] - a[1]);
    labels = pairs.map((p) => String(p[0]));
    counts = pairs.map((p) => p[1]);
  } else {
    const vals = allNumbers(data);
    if (!vals.length) return;
    const mn = Math.min(...vals), mx = Math.max(...vals);
    const k = opts.spec.bins || Math.max(1, Math.ceil(Math.log2(vals.length)) + 1);
    const width = opts.spec.binWidth || (mx - mn) / k || 1;
    bins = [];
    for (let i = 0; i < k; i++) bins.push(mn + width * i);
    counts = bins.map(() => 0);
    for (const v of vals) counts[Math.min(k - 1, Math.floor((v - mn) / width))]++;
    labels = bins.map((b, i) => (i === 0 ? '[' : '(') + formatValue(b) + ', ' + formatValue(b + width) + ']');
  }
  const area = plotArea(area0, false, opts.spec, pareto);
  const ax = valueAxis(svg, area, 0, Math.max(...counts), opts, false);
  const band = area.w / counts.length;
  counts.forEach((v, i) => {
    const hgt = (v / ax.hi) * area.h;
    const r = s('rect', { x: area.x + band * i + 1, y: area.y + area.h - hgt, width: band - 2, height: hgt, fill: opts.pal[0] }, svg);
    const t = s('title', {}, r);
    t.textContent = `${labels[i]}: ${v}`;
    if (band > 30 || i % Math.ceil(30 / band) === 0) text(svg, area.x + band * (i + 0.5), area.y + area.h + 14, labels[i].slice(0, 16), { 'text-anchor': 'middle', 'font-size': 9 });
  });
  if (pareto) {
    const total = counts.reduce((a, b) => a + b, 0) || 1;
    let run = 0;
    const pts = counts.map((v, i) => { run += v; return `${area.x + band * (i + 0.5)},${area.y + area.h - (run / total) * area.h}`; });
    s('polyline', { points: pts.join(' '), fill: 'none', stroke: opts.pal[1], 'stroke-width': 2 }, svg);
    for (let p = 0; p <= 100; p += 25) text(svg, area.x + area.w + 4, area.y + area.h - (p / 100) * area.h + 3, p + '%', { 'font-size': 10 });
  }
}

function quantile(sorted, q) {
  const pos = (sorted.length - 1) * q, lo = Math.floor(pos), hi = Math.ceil(pos);
  return sorted[lo] + (sorted[hi] - sorted[lo]) * (pos - lo);
}

function drawBox(svg, data, area0, opts) {
  // One box per numeric column of the range.
  const m = data.matrix || [];
  const header = m.length && m[0].some((v) => typeof v === 'string') ? m[0] : null;
  const rows = header ? m.slice(1) : m;
  const ncol = m.length ? m[0].length : 0;
  const groups = [];
  for (let c = 0; c < ncol; c++) {
    const vals = rows.map((r) => r[c]).filter((v) => typeof v === 'number').sort((a, b) => a - b);
    if (vals.length) groups.push({ name: header ? String(header[c] ?? '') : 'Series' + (c + 1), vals });
  }
  if (!groups.length) return;
  const area = plotArea(area0, false, opts.spec);
  const all = groups.flatMap((g) => g.vals);
  const ax = valueAxis(svg, area, Math.min(...all), Math.max(...all), opts, false);
  const sy = (v) => area.y + area.h - ((v - ax.lo) / (ax.hi - ax.lo)) * area.h;
  const band = area.w / groups.length;
  groups.forEach((g, i) => {
    const color = opts.pal[i % opts.pal.length];
    const q1 = quantile(g.vals, 0.25), q2 = quantile(g.vals, 0.5), q3 = quantile(g.vals, 0.75), iqr = q3 - q1;
    const inside = g.vals.filter((v) => v >= q1 - 1.5 * iqr && v <= q3 + 1.5 * iqr);
    const lo = Math.min(...inside), hi = Math.max(...inside);
    const cx = area.x + band * (i + 0.5), bw = Math.min(60, band * 0.5);
    s('line', { x1: cx, y1: sy(hi), x2: cx, y2: sy(q3), stroke: '#555' }, svg);
    s('line', { x1: cx, y1: sy(q1), x2: cx, y2: sy(lo), stroke: '#555' }, svg);
    s('line', { x1: cx - bw / 4, y1: sy(hi), x2: cx + bw / 4, y2: sy(hi), stroke: '#555' }, svg);
    s('line', { x1: cx - bw / 4, y1: sy(lo), x2: cx + bw / 4, y2: sy(lo), stroke: '#555' }, svg);
    s('rect', { x: cx - bw / 2, y: sy(q3), width: bw, height: Math.max(1, sy(q1) - sy(q3)), fill: color, 'fill-opacity': 0.8, stroke: '#555' }, svg);
    s('line', { x1: cx - bw / 2, y1: sy(q2), x2: cx + bw / 2, y2: sy(q2), stroke: '#222', 'stroke-width': 1.5 }, svg);
    const mean = g.vals.reduce((a, b) => a + b, 0) / g.vals.length;
    text(svg, cx, sy(mean) + 4, '×', { 'text-anchor': 'middle', 'font-size': 12, fill: '#222' });
    for (const v of g.vals) if (v < lo || v > hi) s('circle', { cx, cy: sy(v), r: 2.5, fill: 'none', stroke: '#555' }, svg);
    text(svg, cx, area.y + area.h + 14, g.name.slice(0, 14), { 'text-anchor': 'middle', 'font-size': 10 });
  });
}

function drawWaterfall(svg, data, area0, opts) {
  const vals = data.series[0] ? data.series[0].values.map((v) => v || 0) : [];
  if (!vals.length) return;
  const totals = new Set(opts.spec.totals || []);
  const area = plotArea(area0, false, opts.spec);
  let run = 0, lo = 0, hi = 0;
  const bars = vals.map((v, i) => {
    let a, b;
    if (totals.has(i)) { a = 0; b = v; run = v; }
    else { a = run; b = run + v; run = b; }
    lo = Math.min(lo, a, b);
    hi = Math.max(hi, a, b);
    return { a, b, v, total: totals.has(i) };
  });
  const ax = valueAxis(svg, area, lo, hi, opts, false);
  const sy = (v) => area.y + area.h - ((v - ax.lo) / (ax.hi - ax.lo)) * area.h;
  const band = area.w / bars.length;
  bars.forEach((b, i) => {
    const color = b.total ? '#A5A5A5' : b.v >= 0 ? '#4472C4' : '#ED7D31';
    const y1 = sy(Math.max(b.a, b.b)), y2 = sy(Math.min(b.a, b.b));
    const r = s('rect', { x: area.x + band * i + band * 0.15, y: y1, width: band * 0.7, height: Math.max(1, y2 - y1), fill: color }, svg);
    const t = s('title', {}, r);
    t.textContent = `${data.categories[i]}: ${formatValue(b.v, opts.fmt)}`;
    if (i + 1 < bars.length) s('line', { x1: area.x + band * i + band * 0.85, y1: sy(b.b), x2: area.x + band * (i + 1) + band * 0.15, y2: sy(b.b), stroke: '#999', 'stroke-dasharray': '2 2' }, svg);
    text(svg, area.x + band * (i + 0.5), area.y + area.h + 14, String(data.categories[i]).slice(0, 12), { 'text-anchor': 'middle', 'font-size': 10 });
    if (opts.spec.dataLabels !== false) text(svg, area.x + band * (i + 0.5), y1 - 3, formatValue(b.v, opts.fmt), { 'text-anchor': 'middle', 'font-size': 9 });
  });
}

function drawFunnel(svg, data, area, opts) {
  const vals = data.series[0] ? data.series[0].values.map((v) => Math.max(0, v || 0)) : [];
  const mx = Math.max(...vals, 0);
  if (!mx) return;
  const bh = area.h / vals.length;
  const labelW = 90;
  vals.forEach((v, i) => {
    const w = ((area.w - labelW) * v) / mx;
    const x = area.x + labelW + (area.w - labelW - w) / 2;
    s('rect', { x, y: area.y + bh * i + 2, width: Math.max(1, w), height: bh - 4, fill: opts.pal[0] }, svg);
    text(svg, area.x + labelW - 6, area.y + bh * (i + 0.5) + 4, String(data.categories[i]).slice(0, 14), { 'text-anchor': 'end' });
    text(svg, x + w / 2, area.y + bh * (i + 0.5) + 4, formatValue(v, opts.fmt), { 'text-anchor': 'middle', fill: '#fff', 'font-weight': 600 });
  });
}

// Builds a hierarchy from the raw range: leading text columns are levels,
// the last numeric column is the value.
function hierarchy(data) {
  const m = data.matrix || [];
  const header = m.length && m[0].every((v) => typeof v === 'string' || v === null) ? 1 : 0;
  const root = { name: '', value: 0, kids: new Map() };
  for (const row of m.slice(header)) {
    let vi = row.length - 1;
    while (vi >= 0 && typeof row[vi] !== 'number') vi--;
    if (vi < 0) continue;
    const v = Math.max(0, row[vi]);
    let node = root;
    root.value += v;
    let last = '';
    for (let c = 0; c < vi; c++) {
      const label = row[c] === null ? last : String(row[c]);
      last = label;
      if (!label) continue;
      if (!node.kids.has(label)) node.kids.set(label, { name: label, value: 0, kids: new Map() });
      node = node.kids.get(label);
      node.value += v;
    }
  }
  return root;
}

function drawTreemap(svg, data, area, opts) {
  const root = hierarchy(data);
  if (!root.value) return;
  const layout = (nodes, x, y, w, h, depth, colorIdx) => {
    // Squarified-ish: split along the longer side by cumulative value.
    const total = nodes.reduce((a, n) => a + n.value, 0);
    let off = 0;
    nodes.forEach((n, i) => {
      const f = n.value / total;
      const rect = w >= h ? { x: x + off * w, y, w: f * w, h } : { x, y: y + off * h, w, h: f * h };
      off += f;
      const ci = depth === 0 ? i : colorIdx;
      const kids = [...n.kids.values()].sort((a, b) => b.value - a.value);
      if (kids.length && depth < 3 && rect.w > 20 && rect.h > 20) layout(kids, rect.x, rect.y, rect.w, rect.h, depth + 1, ci);
      else {
        const r = s('rect', { x: rect.x, y: rect.y, width: Math.max(0, rect.w), height: Math.max(0, rect.h), fill: opts.pal[ci % opts.pal.length], stroke: '#fff', 'stroke-width': 1.5 }, svg);
        const t = s('title', {}, r);
        t.textContent = `${n.name}: ${formatValue(n.value, opts.fmt)}`;
        if (rect.w > 40 && rect.h > 16) text(svg, rect.x + 4, rect.y + 14, n.name.slice(0, Math.floor(rect.w / 6.5)), { fill: '#fff', 'font-size': 10 });
      }
    });
  };
  layout([...root.kids.values()].sort((a, b) => b.value - a.value), area.x, area.y, area.w, area.h, 0, 0);
}

function drawSunburst(svg, data, area, opts) {
  const root = hierarchy(data);
  if (!root.value) return;
  const cx = area.x + area.w / 2, cy = area.y + area.h / 2;
  let depth = 0;
  const measure = (n, d) => { depth = Math.max(depth, d); for (const k of n.kids.values()) measure(k, d + 1); };
  measure(root, 0);
  const ring = (Math.min(area.w, area.h) / 2 - 4) / (depth + 0.6);
  const draw = (n, a0, a1, d, ci) => {
    let a = a0;
    [...n.kids.values()].forEach((k, i) => {
      const span = ((a1 - a0) * k.value) / n.value;
      const r0 = ring * (d + 0.6), r1 = ring * (d + 1.6);
      const p = (ang, r) => `${cx + r * Math.cos(ang)},${cy + r * Math.sin(ang)}`;
      const large = span > Math.PI ? 1 : 0;
      const col = d === 0 ? opts.pal[i % opts.pal.length] : opts.pal[ci % opts.pal.length];
      const path = s('path', { d: `M${p(a, r1)}A${r1},${r1} 0 ${large} 1 ${p(a + span, r1)}L${p(a + span, r0)}A${r0},${r0} 0 ${large} 0 ${p(a, r0)}Z`, fill: col, 'fill-opacity': 1 - d * 0.18, stroke: '#fff' }, svg);
      const t = s('title', {}, path);
      t.textContent = `${k.name}: ${formatValue(k.value, opts.fmt)}`;
      if (span > 0.25) {
        const mid = a + span / 2, rr = (r0 + r1) / 2;
        text(svg, cx + rr * Math.cos(mid), cy + rr * Math.sin(mid) + 3, k.name.slice(0, 10), { 'text-anchor': 'middle', 'font-size': 9, fill: '#fff' });
      }
      draw(k, a, a + span, d + 1, d === 0 ? i : ci);
      a += span;
    });
  };
  draw(root, -Math.PI / 2, Math.PI * 1.5, 0, 0);
}

function drawStock(svg, data, area0, opts) {
  // Series order: High, Low, Close or Open, High, Low, Close.
  const sr = data.series;
  if (sr.length < 3) return;
  const ohlc = sr.length >= 4;
  const O = ohlc ? sr[0].values : null, H = sr[ohlc ? 1 : 0].values, Lo = sr[ohlc ? 2 : 1].values, C = sr[ohlc ? 3 : 2].values;
  const area = plotArea(area0, false, opts.spec);
  const all = [...H, ...Lo].filter((v) => v !== null);
  const ax = valueAxis(svg, area, Math.min(...all), Math.max(...all), opts, false);
  const sy = (v) => area.y + area.h - ((v - ax.lo) / (ax.hi - ax.lo)) * area.h;
  const n = data.categories.length, band = area.w / n;
  for (let i = 0; i < n; i++) {
    const cx = area.x + band * (i + 0.5);
    if (H[i] === null || Lo[i] === null) continue;
    s('line', { x1: cx, y1: sy(H[i]), x2: cx, y2: sy(Lo[i]), stroke: '#444' }, svg);
    if (ohlc && O[i] !== null && C[i] !== null) {
      const up = C[i] >= O[i];
      s('rect', { x: cx - band * 0.3, y: sy(Math.max(O[i], C[i])), width: band * 0.6, height: Math.max(1, Math.abs(sy(O[i]) - sy(C[i]))), fill: up ? '#fff' : '#444', stroke: '#444' }, svg);
    } else if (C[i] !== null) s('line', { x1: cx, y1: sy(C[i]), x2: cx + band * 0.3, y2: sy(C[i]), stroke: '#444', 'stroke-width': 2 }, svg);
    if (i % Math.max(1, Math.ceil(n / (area.w / 50))) === 0) text(svg, cx, area.y + area.h + 14, String(data.categories[i]).slice(0, 10), { 'text-anchor': 'middle', 'font-size': 9 });
  }
}

function drawContour(svg, data, area0, opts) {
  // A grid of numbers drawn as coloured bands (the top view of a surface).
  const m = (data.matrix || []).map((r) => r.map((v) => (typeof v === 'number' ? v : null)));
  const rows = m.filter((r) => r.some((v) => v !== null));
  if (!rows.length) return;
  const all = rows.flat().filter((v) => v !== null);
  const lo = Math.min(...all), hi = Math.max(...all);
  const bands = 6;
  const colors = ['#2E5597', '#4472C4', '#70AD47', '#FFC000', '#ED7D31', '#C00000'];
  const legendW = 90;
  const area = { x: area0.x, y: area0.y, w: area0.w - legendW, h: area0.h };
  const cw = area.w / rows[0].length, ch = area.h / rows.length;
  rows.forEach((r, i) => r.forEach((v, j) => {
    if (v === null) return;
    const b = Math.min(bands - 1, Math.floor(((v - lo) / ((hi - lo) || 1)) * bands));
    const rc = s('rect', { x: area.x + j * cw, y: area.y + i * ch, width: cw + 0.5, height: ch + 0.5, fill: colors[b] }, svg);
    const t = s('title', {}, rc);
    t.textContent = formatValue(v);
  }));
  for (let b = 0; b < bands; b++) {
    const y = area.y + 10 + b * 18;
    s('rect', { x: area.x + area.w + 10, y: y - 8, width: 10, height: 10, fill: colors[b] }, svg);
    text(svg, area.x + area.w + 24, y + 1, formatValue(lo + ((hi - lo) * b) / bands) + '-' + formatValue(lo + ((hi - lo) * (b + 1)) / bands), { 'font-size': 9 });
  }
}

// Small preview thumbnails for the chart type picker.
export function chartThumb(type) {
  const svg = document.createElementNS(NS, 'svg');
  const data = {
    categories: ['A', 'B', 'C', 'D'],
    series: [{ name: 'S1', values: [3, 5, 2, 4] }, { name: 'S2', values: [2, 3, 4, 3] }, { name: 'S3', values: [4, 2, 3, 5] }, { name: 'S4', values: [1, 2, 1.5, 2.5] }],
    matrix: [['X', 'Y', 'Z'], [1, 3, 2], [2, 5, 1], [3, 2, 4], [4, 4, 3], [5, 6, 2]],
  };
  if (type === 'treemap' || type === 'sunburst') data.matrix = [['A', 'a1', 4], ['A', 'a2', 3], ['B', 'b1', 5], ['C', 'c1', 2], ['C', 'c2', 2]];
  if (type === 'stock') data.series = [{ name: 'O', values: [3, 4, 3, 5] }, { name: 'H', values: [5, 6, 5, 7] }, { name: 'L', values: [2, 3, 2, 4] }, { name: 'C', values: [4, 3, 4, 6] }];
  if (type === 'pie' || type === 'doughnut' || type === 'funnel' || type === 'waterfall' || type === 'pareto') data.series = [{ name: 'S1', values: [5, 3, 2, 1] }];
  renderChart(svg, { chartType: type, legend: 'none', showTitle: false, gridlines: false, dataLabels: false }, data, 160, 110);
  for (const t of svg.querySelectorAll('text')) t.remove();
  return svg;
}
