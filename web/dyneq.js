// The Dynamic EQ (pedal firmware 1.3.68 on): four bands that each cut or lift their own range of the sound, but only while
// it is loud. Uses the helpers in extras.js. Each block has its own bands: 32 bytes from AT.dyn (orl_preset.h), 8 a band.
'use strict';

const DYN_FREQ = 0, DYN_Q = 1, DYN_GAIN = 2, DYN_RANGE = 3, DYN_THR = 4, DYN_ATT = 5, DYN_REL = 6, DYN_FLAGS = 7;     // flags: on | knee << 1
const DYN_BANDS = 4, DYN_SPAN = 24, DYN_HUE = ['#ff9d6a', '#e6d84e', '#5fcf80', '#6aa5ff'], DYN_LIVE = '#45d0c5';
// OpenRig's own starting points (fw/dyneq_presets.h). They set Amount, Level and Threshold too.
const DYN_STARTS = [
  ['Palm-Mute Low Tighten', 'Holds back the low thump of palm mutes', [31, 36, 64, 48, 97, 50, 61, 29, 44, 43, 64, 56, 93, 55, 57, 21, 65, 91, 64, 53, 70, 60, 49, 20, 98, 52, 64, 51, 78, 33, 44, 12]],
  ['Cab Fizz Tame', 'Turns harsh highs down when you dig in', [106, 36, 64, 48, 74, 26, 38, 13, 97, 52, 64, 53, 80, 33, 44, 13, 31, 36, 64, 48, 97, 50, 61, 28, 65, 91, 64, 53, 70, 60, 49, 20]],
  ['Midrange Resonance', 'Catches a note in the mids that sticks out', [65, 91, 64, 53, 70, 60, 49, 21, 77, 91, 64, 56, 68, 60, 49, 12, 31, 36, 64, 48, 97, 50, 61, 28, 98, 52, 64, 51, 78, 33, 44, 12]],
];
let dynSel = 0, dynDrags = 0, dynShow = localStorage.getItem('dynspectrum') || 'off', dynWheel;

const dynDb24 = v => 2 * ccDb(v), dynCc24 = d => dbCc(d / 2), dynThr = v => v * 60 / 127 - 60, dynKnee = f => 1 + 0.5 * (f >> 1 & 63);
const dynAtt = v => 0.5 * 200 ** (v / 127), dynRel = v => 10 * 100 ** (v / 127);
const DYN_ROWS = [[DYN_FREQ, 'frequency', v => hz(bandHz(v)), 'Frequency'], [DYN_Q, 'Q', v => bandQ(v).toFixed(2), 'Q (width)'], [DYN_RANGE, 'range', v => dbs(dynDb24(v)), 'Range'],
  [DYN_THR, 'threshold', v => dynThr(v).toFixed(1) + ' dB', 'Band threshold'], [DYN_GAIN, 'gain', signedDb, 'Gain'],
  [DYN_ATT, 'attack', v => fineMs(dynAtt(v)), 'Attack'], [DYN_REL, 'release', v => fineMs(dynRel(v)), 'Release']];      // a band's sliders, and the knee
function dynOf(b) {                          // the bands as numbers
  const e = dynBands(ed.st, b);
  return [...Array(DYN_BANDS).keys()].map(i => {
    const x = e.subarray(i * 8, i * 8 + 8);
    return {on: !!(x[DYN_FLAGS] & 1), f: Math.min(bandHz(x[DYN_FREQ]), 21000), q: bandQ(x[DYN_Q]), gain: ccDb(x[DYN_GAIN]), range: dynDb24(x[DYN_RANGE])};
  });
}
// What the block does at a frequency while its bands stand at `gains` (dB): each adds (g - 1) x its band-pass to the sound (dyneq.c)
function dynResponse(bands, gains, level = 0) {
  const parts = bands.map((x, i) => {
    if (!x.on || (!x.gain && !x.range)) return null;
    const w0 = 2 * Math.PI * x.f / RATE, al = Math.sin(w0) / (2 * clamp(x.q, 0.4, 10)), k = 1 / (1 + al);
    return {g: 10 ** (clamp(gains[i], -36, 18) / 20) - 1, b0: al * k, a1: -2 * Math.cos(w0) * k, a2: (1 - al) * k};
  }).filter(Boolean);
  return f => {
    const w = 2 * Math.PI * f / RATE, c1 = Math.cos(w), s1 = Math.sin(w), c2 = Math.cos(2 * w), s2 = Math.sin(2 * w);
    let re = 1, im = 0;
    for (const p of parts) {                 // b0 (1 - z^-2) / (1 + a1 z^-1 + a2 z^-2)
      const nr = p.b0 * (1 - c2), ni = p.b0 * s2, dr = 1 + p.a1 * c1 + p.a2 * c2, di = -p.a1 * s1 - p.a2 * s2, d = dr * dr + di * di;
      re += p.g * (nr * dr + ni * di) / d;
      im += p.g * (ni * dr - nr * di) / d;
    }
    return level + 10 * Math.log10(Math.max(re * re + im * im, 1e-9));
  };
}

// What each band does right now, from the pedal's level messages (desk.js asks): null when it isn't known
let dynNow = null;
const dynBox = () => eqBoxes.find(x => x.live && x.box.isConnected && x.box.offsetParent);
const dynAsk = () => { const x = editing() && dynBox(); return x ? '&dyn=' + x.src.block() : ''; };
function takeDyn(d) {
  const x = dynBox(), was = dynNow;
  dynNow = x && d && fx(x.src.block())[0] ? d.map(v => (v - 64) / 2) : null;
  if (x && (dynNow || was)) x.live();
}

function dynExtras(b) {
  const out = [], e = dynBands(ed.st, b);
  const start = ([name, hover, bands]) => h('button', {type: 'button', title: hover, 'aria-pressed': String(bands.every((x, i) => x === e[i])),
    onclick: () => change(() => { dynBands(ed.st, b).set(bands); fx(b).set([127, 64, 64], 2); dynSel = 0; })}, name);
  out.push(h('div', {className: 'row wrap seg', role: 'group', 'aria-label': 'Start from'}, h('span', {className: 'small'}, 'Start from'), DYN_STARTS.map(start)), dynGraph(b));
  if (!pedalAtLeast(1, 3, 68)) out.push(h('p', {className: 'warn'}, `The pedal has firmware ${now.pedal}: it has no Dynamic EQ until it gets 1.3.68 or later (OpenRig 1.5.11).`));
  else if (!pedalAtLeast(1, 3, 73) && effectBlocks(15).filter(o => fx(o)[1] === DYNEQ).length > 1) {
    out.push(h('p', {className: 'warn'}, `The pedal has firmware ${now.pedal}: until it gets 1.3.73 or later (OpenRig 1.5.15) all Dynamic EQs play the bands of the first one that is on. Each one's own are kept.`));
  }
  return out;
}

function dynGraph(b) {
  const svg = svgEl('svg', {role: 'img', class: 'param tall', 'aria-label': 'What the Dynamic EQ does. Drag a band\'s dot sideways for its frequency, up or down for its gain, and its arrow for how far it moves when the sound is loud. The mouse wheel over a band sets its width (Q)'});
  const picker = h('div', {className: 'row wrap picker'}), rows = h('div', {className: 'eqrows'}), says = h('span', {className: 'small', 'data-live': ''});
  const H = 240, L = 34, R = 8, TOP = 8, BOT = H - 20, NEAR = 20;
  let W = 800, drag = null, lastDown = {};
  const specG = svgEl('g', {'aria-hidden': 'true'}), liveG = svgEl('g', {'aria-hidden': 'true'});
  const X = f => L + Math.log(f / 20) / Math.log(1000) * (W - L - R), F = x => 20 * 1000 ** clamp((x - L) / (W - L - R), 0, 1);
  const Y = d => TOP + (DYN_SPAN - clamp(d, -DYN_SPAN, DYN_SPAN)) / (2 * DYN_SPAN) * (BOT - TOP), D = y => DYN_SPAN - (y - TOP) / (BOT - TOP) * 2 * DYN_SPAN;
  const own = () => dynBands(ed.st, b), amount = () => fx(b)[2] / 127, level = () => ccDb(fx(b)[3]);
  const points = f => { const p = []; for (let x = L; x <= W - R + 1; x += 2) p.push(x.toFixed(1) + ',' + Y(f(F(x))).toFixed(1)); return p; };
  // Where a band's arrow is: at its full range, though never on top of the dot
  const tip = x => { const from = Y(x.gain), to = Y(x.gain + x.range); return Math.abs(to - from) >= NEAR ? to : from + (x.range > 0 ? -NEAR : NEAR); };
  const does = i => { const x = dynOf(b)[i]; return x.on && dynNow ? signed(dynNow[i], 1).replace('-0.0', '0.0') + ' dB now' : ''; };

  function draw() {
    svg.setAttribute('viewBox', `0 0 ${W} ${H}`);
    const bands = dynOf(b), kids = [];
    for (const d of [24, 12, 0, -12, -24]) {
      kids.push(svgEl('line', {x1: L, x2: W - R, y1: Y(d), y2: Y(d), stroke: d ? '#20262e' : '#3a434f'}),
        svgEl('text', {x: L - 5, y: Y(d) + (d === 24 ? 9 : d === -24 ? 0 : 4), 'text-anchor': 'end'}, d ? (d > 0 ? '+' : '') + d : '0 dB'));
    }
    for (const f of GRID_HZ) kids.push(svgEl('line', {x1: X(f), x2: X(f), y1: TOP, y2: BOT, stroke: '#20262e'}),
      svgEl('text', {x: X(f), y: H - 5, 'text-anchor': 'middle'}, shortHz(f)));
    const quiet = points(dynResponse(bands, bands.map(x => x.gain), level())), loud = points(dynResponse(bands, bands.map(x => x.gain + x.range * amount()), level()));
    kids.push(specG, svgEl('path', {d: `M${quiet.join('L')}L${loud.slice().reverse().join('L')}Z`, fill: 'rgba(69,208,197,.18)', class: 'dyn-area'}),
      svgEl('path', {d: 'M' + loud.join('L'), fill: 'none', stroke: DYN_LIVE, 'stroke-opacity': 0.55, 'stroke-width': 1.2, 'stroke-dasharray': '4 3', class: 'dyn-loud'}),
      svgEl('path', {d: 'M' + quiet.join('L'), fill: 'none', stroke: '#a9b3bf', 'stroke-width': 1.6, class: 'dyn-quiet'}), liveG);
    for (const i of bands.map((_, i) => i).filter(i => i !== dynSel).concat(dynSel)) {
      const x = bands[i], hue = DYN_HUE[i], on = i === dynSel, cx = X(x.f), cy = Y(x.gain), to = tip(x), up = to < cy ? 1 : -1;
      if (x.on || on) kids.push(svgEl('line', {x1: cx, x2: cx, y1: cy, y2: to, stroke: hue, 'stroke-width': 2, 'stroke-opacity': x.on ? 0.9 : 0.4}),
        svgEl('path', {d: `M${cx - 6},${to + 5 * up}L${cx},${to - 4 * up}L${cx + 6},${to + 5 * up}Z`, fill: hue, 'fill-opacity': x.on ? 1 : 0.4, class: 'dyn-arrow'}));
      kids.push(svgEl('circle', {cx, cy, r: on ? 10 : 8, fill: x.on ? hue : '#1a1f26', stroke: on ? '#f1f4f7' : hue, 'stroke-width': on ? 2 : 1.5}),
        svgEl('text', {x: cx, y: cy + 4, 'text-anchor': 'middle', style: `fill:${x.on ? '#0c0e11' : hue};font-weight:700`}, i + 1));
    }
    svg.replaceChildren(...kids);
    paintSpec();
    paintLive();
  }
  const paintSpec = () => specG.replaceChildren(...specShapes(b, dynShow, X, L, W - R, TOP, BOT));
  function paintLive() {
    const bands = dynOf(b);
    liveG.replaceChildren(...dynNow ? [svgEl('path', {d: 'M' + points(dynResponse(bands, dynNow, level())).join('L'), fill: 'none', stroke: DYN_LIVE, 'stroke-width': 2.6, class: 'dyn-live'})] : []);
    says.textContent = does(dynSel);
  }

  function pick() {                          // the band buttons; a dot on each band that is on
    const bands = dynOf(b);
    picker.replaceChildren(h('span', {className: 'small'}, 'Band'), ...bands.map((x, i) => {
      const on = i === dynSel;
      return h('button', {type: 'button', 'aria-pressed': String(on), 'aria-label': `Edit band ${i + 1}`, title: `Band ${i + 1}: ${hz(x.f)}, ${x.on ? 'on' : 'off'}`,
        style: on ? `background:${DYN_HUE[i]};color:#0c0e11;border-color:${DYN_HUE[i]}` : `color:${DYN_HUE[i]}`,
        onclick: () => { dynSel = i; paint(true); }}, String(i + 1), x.on && h('i', {style: `background:${on ? '#0c0e11' : DYN_HUE[i]}`}));
    }), check(`Band ${dynSel + 1} on`, bands[dynSel].on, on => { const e = own(), at = dynSel * 8 + DYN_FLAGS; e[at] = e[at] & ~1 | on; }), says);
  }
  function bandRows() {
    const e = own(), i = dynSel, name = `Band ${i + 1}`;
    const row = (title, k, show, label, v = e[i * 8 + k], set = x => { own()[i * 8 + k] = x; }, max = 127) =>
      named(range(title, v, show, x => change(() => set(x), `${name} ${label}`), () => { if (ed) ed.gesture = null; }, max), `${name} ${label}`);
    const tell = (r, text) => { r.title = text; return r; };
    const hover = {[DYN_RANGE]: 'How far it moves when the sound is loud: down cuts, up lifts',
      [DYN_THR]: 'How loud this range has to be before the band moves: lower means it moves sooner', [DYN_GAIN]: 'What the band does all the time, loud or not',
      [DYN_ATT]: 'How quickly it moves when the sound gets loud', [DYN_REL]: 'How quickly it lets go again'};
    const list = DYN_ROWS.map(([k, label, show, title]) => {
      const r = row(title, k, show, label);
      return movable(hover[k] ? tell(r, hover[k]) : r, b, 32 + i * 8 + k);
    });
    list.splice(5, 0, tell(row('Knee', DYN_FLAGS, v => (1 + 0.5 * v).toFixed(1) + ' dB', 'knee', e[i * 8 + DYN_FLAGS] >> 1, x => { const o = own(), at = i * 8 + DYN_FLAGS; o[at] = o[at] & 1 | x << 1; }, 63), 'How gradually it starts: small is sudden'));
    return list;
  }
  function paint(all) {
    dynSel = clamp(dynSel, 0, DYN_BANDS - 1);
    draw();
    pick();
    if (all) rows.replaceChildren(...bandRows());
  }

  const at = e => { const r = svg.getBoundingClientRect(); return [(e.clientX - r.left) * W / r.width, (e.clientY - r.top) * H / r.height]; };
  const closest = list => list.filter(x => x.d < NEAR).sort((x, y) => x.d - y.d)[0];
  const turnOn = (e, i) => { e[i * 8 + DYN_FLAGS] |= 1; };            // what you drag you want to hear
  svg.addEventListener('pointerdown', e => {
    const [px, py] = at(e), bands = dynOf(b);
    const hit = closest(bands.flatMap((x, i) => [{i, d: Math.hypot(X(x.f) - px, Y(x.gain) - py)},
      ...x.on || i === dynSel ? [{i, arrow: true, d: Math.hypot(X(x.f) - px, tip(x) - py)}] : []]));
    if (!hit) return;
    e.preventDefault();
    svg.setPointerCapture(e.pointerId);
    const x = bands[hit.i], again = !hit.arrow && lastDown.i === hit.i && e.timeStamp - lastDown.t < 400;
    lastDown = {i: hit.arrow ? -1 : hit.i, t: e.timeStamp};
    dynSel = hit.i;
    if (again) return change(() => { own()[hit.i * 8 + DYN_GAIN] = 64; });
    drag = {...hit, dx: px - X(x.f), dy: py - Y(x.gain), from: D(py), range: x.range, gesture: 'dyneq drag ' + ++dynDrags};
    paint(true);
  });
  svg.addEventListener('pointermove', e => {
    if (!drag) return;
    const [px, py] = at(e), i = drag.i;
    change(() => {
      const o = own();
      turnOn(o, i);
      if (drag.arrow) o[i * 8 + DYN_RANGE] = dynCc24(clamp(drag.range + D(py) - drag.from, -DYN_SPAN, DYN_SPAN));
      else { o[i * 8 + DYN_FREQ] = freqCc(F(px - drag.dx)); o[i * 8 + DYN_GAIN] = dbCc(clamp(D(py - drag.dy), -12, 12)); }
    }, drag.gesture);
    paint(true);
  });
  const stop = () => { if (drag) { drag = null; if (ed) ed.gesture = null; paint(true); } };
  svg.addEventListener('pointerup', stop);
  svg.addEventListener('pointercancel', stop);
  svg.addEventListener('wheel', e => {       // over a band (near it sideways): its Q. Elsewhere the page scrolls
    const [px] = at(e), i = dynOf(b).map((x, i) => [i, Math.abs(X(x.f) - px)]).filter(([, d]) => d < 40).sort((x, y) => x[1] - y[1])[0]?.[0] ?? -1;
    if (i < 0 || !e.deltaY) return;
    e.preventDefault();
    const gesture = 'dyneq wheel ' + i, step = (e.deltaY < 0 ? 1 : -1) * (e.shiftKey ? 1 : 3);
    dynSel = i;
    change(() => { const o = own(); o[i * 8 + DYN_Q] = clamp(o[i * 8 + DYN_Q] + step, 0, 127); }, gesture);
    paint(true);
    clearTimeout(dynWheel);
    dynWheel = setTimeout(() => { if (ed && ed.gesture === gesture) ed.gesture = null; }, 800);
  }, {passive: false});
  new ResizeObserver(() => { if (svg.clientWidth && svg.clientWidth !== W) { W = svg.clientWidth; draw(); } }).observe(svg);

  const setShow = v => { dynShow = v; localStorage.setItem('dynspectrum', v); paintSpec(); };
  const box = h('div', {className: 'eqbox wide'}, svg, h('p', {className: 'hint'},
    'Grey is the sound while you play softly, dashed is as far as it can go when you play hard, and the thick line is what it does now. ' +
    'Drag a dot for its frequency and gain, its arrow for how far it moves.' + (desk() ? ' The mouse wheel over a band sets its width (Q).' : '')),
    spectrumRow(() => dynShow, setShow), picker, rows);
  eqBoxes.push({box, paint, src: {block: () => b, live: () => ed && ed.hear}, spec: paintSpec, live: paintLive, shows: () => dynShow, setShow});
  paint(true);
  return box;
}
