// Settings outside a block's four knobs, kept in the sound's state (orl_preset.h): the 4-tap
// delay's own taps, the delays' and reverbs' wet cuts, Kill Dry and ducking, the gate's key, the
// EQ's bands and cuts, the Freeze's motion and the Shimmer Plate's interval. Most of them are one
// per sound, not one per block.

Object.assign(AT, {eqExt: 151, eqCut: 195, rev: 197, tone: 202, mark: 207, mtap: 208, duck: 266, motion: 267});
const LIB_MARK = 3;
const KILL_DRY = 1, GATE_KEY = 2, LO_SLOPE = 2, HI_SLOPE = 4;     // fx_tone flags: bits, and where the slopes start
const DIVQ = [0, 1, 0.75, 0.5, 1 / 3, 2, 0.25];                    // SYNC, in quarter notes

function libLayout(st) {                     // orl_lib_layout: a sound kept before 3.9 (mark 2) or 3.7
  if (st[AT.mark] !== LIB_MARK) {
    if (st[AT.mark] !== 2) st[AT.duck] = st[AT.motion] = 0;
    st[AT.rev] = 0;
    st[AT.mark] = LIB_MARK;
  }
  return st;
}

// "1.3.68" < "1.3.71"; true while the pedal isn't connected (then we can't know)
const pedalAtLeast = (...v) => { const p = (now.pedal || '').split('.').map(Number); return p.length !== 3 || p.reduce((r, x, i) => r || x - v[i], 0) >= 0; };
const fixLayout = s => s && {...s, st: hex(libLayout(unhex(s.st)))};

const clamp = (v, lo, hi) => Math.min(hi, Math.max(lo, v));
const effectBlocks = cat => [...Array(14).keys()].filter(o => !isAmp(o) && !isCab(o) && catOf(o, fx(o)[1]) === cat);
const hz = f => f >= 1000 ? +(f / 1000).toFixed(f >= 10000 ? 1 : 2) + ' kHz' : Math.round(f) + ' Hz';
const cutText = (offAt, f) => v => v === offAt ? 'off' : hz(f(v));
const wetLow = cutText(0, v => 20 * 50 ** (v / 127)), wetHigh = cutText(127, v => 800 * 20 ** (v / 126));
const eqLow = cutText(0, v => 20 * 30 ** (v / 127)), eqHigh = cutText(127, v => 1500 * (20000 / 1500) ** (v / 126));
const signedDb = v => v === 64 ? '0 dB' : ((v - 64) * 12 / (v < 64 ? 64 : 63)).toFixed(1).replace(/^(\d)/, '+$1') + ' dB';
const toneAt = i => AT.tone + i;               // 0, 1: delay wet cuts; 2, 3: reverb's; 4: flags

const named = (slide, label) => { slide.querySelector('input').setAttribute('aria-label', label); return slide; };
function check(text, on, set, title = text) {
  const c = h('input', {type: 'checkbox', checked: on, 'aria-label': title, onchange: () => change(() => set(c.checked))});
  return h('label', {className: 'check'}, c, text);
}
function choice(title, items, value, set) {  // items: [value, text, hover]
  return h('div', {className: 'row wrap seg', role: 'group', 'aria-label': title}, h('span', {className: 'small'}, title),
    items.map(([v, t, hover]) => h('button', {type: 'button', 'aria-pressed': String(v === value), title: hover || t,
      onclick: () => { if (v !== value) set(v); }}, t)));
}

// What setType did to block b: an EQ with bands nobody has touched gets the new model's, and a
// block that is no longer a 4-tap delay lets go of its taps.
function retyped(b, model) {
  const cat = model >> 3, m = model & 7;
  if (cat === 4 && m >= 4 && untouched()) {
    const s = eqStart(START[m]);
    eqExt().set([...s.slice(0, 30), eqNow()[30], s[31]]);
  }
  if (!(cat === 9 && m === 6) && unitOf(b) >= 0) clearUnit(unitOf(b));
}

function extras(b) {
  const cat = catOf(b, fx(b)[1]);
  if (isAmp(b) || isCab(b)) return [];
  if (cat === 9) return delayExtras(b);
  if (cat === 10) return reverbExtras(b);
  if (cat === 1) return [choice('Opens on', [[0, 'What reaches it', 'The level right where the gate sits in the chain'],
    [GATE_KEY, 'Guitar in', 'The clean guitar input, before the chain (gating after the amp, like a 4-cable rig)']],
  ed.st[toneAt(4)] & GATE_KEY, v => change(() => { ed.st[toneAt(4)] = ed.st[toneAt(4)] & ~GATE_KEY | v; }))];
  if (cat === 4) return eqExtras(b);
  if (cat === 12) return [freezeMotion()];
  return [];
}

function delayExtras(b) {
  const two = effectBlocks(9).length > 1, st = () => ed.st;
  return [
    (fx(b)[1] & 7) === 6 && taps(b),
    slider('Wet low cut', ed.st[toneAt(0)], wetLow, v => { st()[toneAt(0)] = v; }),
    slider('Wet high cut', ed.st[toneAt(1)], wetHigh, v => { st()[toneAt(1)] = v; }),
    slider('Ducking', ed.st[AT.duck], v => v ? percent(v) : 'off', v => { st()[AT.duck] = v; }),
    check('Kill Dry (100% wet)', !!(ed.st[toneAt(4)] & KILL_DRY), on => { st()[toneAt(4)] = st()[toneAt(4)] & ~KILL_DRY | (on ? KILL_DRY : 0); }),
    h('p', {}, two ? 'Wet cuts, ducking and Kill Dry are one setting for both delays in this sound.'
      : 'Ducking lowers the repeats while you play. Kill Dry takes the guitar out of the delay\'s output, for wet/dry rigs.'),
  ].filter(Boolean);
}

// The Shimmer Plate's interval (OpenRig's SHIMMER_INTERVALS): bits 0-1 of the reverb extras
const INTERVALS = [[0, '+1 oct', 'Each pass round the reverb adds a copy an octave up: the classic shimmer'],
  [1, '+5th', 'Each pass adds a copy a fifth up: an open, organ-like bloom'],
  [2, '+1 oct & +5th', 'One half climbs in octaves, the other in fifths: a big, choral pad'],
  [3, '-1 oct', 'Each pass adds a copy an octave down: a dark swell under the note']];

function reverbExtras(b) {
  const st = () => ed.st, two = effectBlocks(10).length > 1, shimmer = (fx(b)[1] & 7) === 7;
  return [shimmer && choice('Interval', INTERVALS, ed.st[AT.rev] & 3, v => change(() => { st()[AT.rev] = st()[AT.rev] & ~3 | v; })),
    shimmer && !pedalAtLeast(1, 3, 71) && h('p', {className: 'warn'}, `The pedal has firmware ${now.pedal}: it plays the Shimmer Plate as a Hall until it gets 1.3.71 or later (OpenRig 1.5.14).`),
    slider('Wet low cut', ed.st[toneAt(2)], wetLow, v => { st()[toneAt(2)] = v; }),
    slider('Wet high cut', ed.st[toneAt(3)], wetHigh, v => { st()[toneAt(3)] = v; }),
    two && h('p', {}, shimmer ? 'The interval and the wet cuts are one setting for both reverbs in this sound.'
      : 'The wet cuts are one setting for both reverbs in this sound.')].filter(Boolean);
}

const MOTION_25 = 33;                        // 1..127 = 0..100%; 0, the pedal's default, plays 25%
function freezeMotion() {
  const v = ed.st[AT.motion] || MOTION_25;
  const r = range('Motion', v, x => Math.round((x - 1) * 100 / 126) + '%', x => change(() => { ed.st[AT.motion] = x; }, 'Motion'), () => { ed.gesture = null; });
  r.querySelector('input').min = 1;
  r.title = 'How much the frozen chord moves: low is still, high a chorus-like swirl';
  return r;
}

// ---- EQ: one set of bands for every band EQ in the sound; cuts only on the EQ in its own block

const LOW_SHELF = 1, HIGH_SHELF = 2, PARAM5 = 4, VALID = 0x40;
const ISO = [31.25, 62.5, 125, 250, 500, 1000, 2000, 4000, 8000, 16000], MESA = [80, 240, 750, 2200, 6600];
const START = {4: 'p3', 5: 'g10', 6: 'p10', 7: 'mesa'};
const freqCc = f => clamp(Math.round(Math.log10(f / 20) / 3 * 127), 0, 127);
const eqExt = () => ed.st.subarray(AT.eqExt, AT.eqExt + 32);  // 10 x {frequency, gain, Q}, level, flags
function eqStart(panel) {                    // settings::eq_start
  const e = [...[8, 21, 34, 46, 59, 72, 85, 97, 110, 123].flatMap(f => [f, 64, 50]), 64, VALID];
  const set = (hzs, qs) => hzs.forEach((f, i) => e.splice(i * 3, 3, freqCc(f), 64, qs[i]));
  if (panel === 'p3') { set([120, 800, 4000], [24, 38, 24]); e[31] |= LOW_SHELF | HIGH_SHELF; }
  if (panel === 'p5') { set([80, 250, 800, 2400, 6500], [24, 42, 42, 42, 24]); e[31] |= LOW_SHELF | HIGH_SHELF | PARAM5; }
  if (panel === 'mesa') set(MESA, [50, 50, 50, 50, 50]);
  return e;
}
const eqNow = () => eqExt()[31] & VALID ? eqExt() : Uint8Array.from(eqStart('g10'));   // without VALID the pedal plays its defaults
const sameBands = (a, s) => a.slice(0, 30).every((x, i) => x === s[i]);
const untouched = () => { const e = eqNow(); return ['p3', 'p5', 'g10', 'mesa'].some(p => sameBands(e, eqStart(p))) || [...Array(10).keys()].every(i => e[i * 3 + 1] === 64); };
function panelOf(model) {
  const m = model & 7, five = eqNow()[31] & PARAM5;
  return m === 4 ? 'p3' : m === 5 ? 'g10' : m === 6 ? (five ? 'p5' : 'p10') : m === 7 ? (five ? 'p5' : 'mesa') : '';
}
function ownEq() {                           // before a change: the bands the pedal plays, as the sound's own
  if (!(eqExt()[31] & VALID)) eqExt().set(eqStart('g10'));
  return eqExt();
}
function setFive(five) {                     // eq::set_param5: bands still at one layout's start move to the other's
  const e = ownEq(), [from, to] = five ? ['p10', 'p5'] : ['p5', 'p10'];
  if (sameBands(e, eqStart(from))) { const s = eqStart(to); e.set(s.slice(0, 30)); e[31] = s[31]; }
  e[31] = five ? e[31] | PARAM5 : e[31] & ~PARAM5;
}

function eqExtras(b) {
  const out = [], panel = panelOf(fx(b)[1]);
  if (panel) {
    if ((fx(b)[1] & 7) === 6) out.push(choice('Bands', [[5, '5'], [10, '10']], panel === 'p5' ? 5 : 10, v => change(() => setFive(v === 5))));
    out.push(...eqBands(panel));
    if (effectBlocks(4).filter(o => panelOf(fx(o)[1])).length > 1) out.push(h('p', {}, 'These bands are one setting for every band EQ in this sound.'));
  }
  if (b === 5) {
    const flags = () => ed.st[toneAt(4)], slope = (at, title) => h('label', {}, title,
      select([[1, '6 dB/oct'], [0, '12 dB/oct'], [2, '18 dB/oct'], [3, '24 dB/oct']].map(([v, t]) => opt(v, t)), flags() >> at & 3,
        v => change(() => { ed.st[toneAt(4)] = flags() & ~(3 << at) | +v << at; }), title));
    out.push(slider('Low cut', ed.st[AT.eqCut], eqLow, v => { ed.st[AT.eqCut] = v; }), slope(LO_SLOPE, 'Low cut slope'),
      slider('High cut', ed.st[AT.eqCut + 1], eqHigh, v => { ed.st[AT.eqCut + 1] = v; }), slope(HI_SLOPE, 'High cut slope'));
  } else out.push(h('p', {}, 'Low and high cut are kept only for the EQ in its own place in the chain (the one a new sound has).'));
  return out;
}

function eqBands(panel) {
  const e = eqNow(), n = {p3: 3, p5: 5, p10: 10, g10: 10, mesa: 5}[panel], graphic = panel === 'g10' || panel === 'mesa';
  const at = (i, k) => i * 3 + k, set = (i, k) => v => { ownEq()[at(i, k)] = v; };
  const out = [];
  for (let i = 0; i < n; i++) {
    const name = graphic ? hz((panel === 'mesa' ? MESA : ISO)[i]) : `Band ${i + 1}`;
    const gain = slider(graphic ? name : 'Gain', e[at(i, 1)], signedDb, set(i, 1));
    if (graphic) { out.push(named(gain, `${name} gain`)); continue; }
    const edge = i === 0 ? LOW_SHELF : i === n - 1 ? HIGH_SHELF : 0;
    const shape = edge && select([opt(0, 'Bell'), opt(edge, i ? 'High shelf' : 'Low shelf')], e[31] & edge,
      v => change(() => { const x = ownEq(); x[31] = x[31] & ~edge | +v; }), `Band ${i + 1} shape`);
    out.push(h('div', {className: 'band'}, h('div', {className: 'row'}, h('b', {className: 'grow'}, name), shape),
      named(gain, `${name} gain`), named(slider('Frequency', e[at(i, 0)], v => hz(20 * 1000 ** (v / 127)), set(i, 0)), `${name} frequency`),
      named(slider('Q', e[at(i, 2)], v => (0.4 * 25 ** (v / 127)).toFixed(2), set(i, 2)), `${name} Q`)));
  }
  out.push(slider('EQ level', e[30], signedDb, v => { ownEq()[30] = v; }));
  return out;
}

// ---- the 4-tap delay: one delay line read at four places. A block without taps of its own plays
// the original ones (25 / 50 / 75 / 100% of Time); the first change makes them its own.

const MTAP_ONE = 8192, MTAP_MAX = 16383, MEMORY = 2000, TAP_GAIN = 0.6;
const ORIGINAL = [[2048, 127, 35, 123], [4096, 127, 92, 127], [6144, 127, 30, 123], [8192, 127, 97, 127]];   // time, feedback, pan, level
const DUAL = [[6144, 127, 12, 120], [8192, 127, 115, 120], [0, 0, 64, 0], [0, 0, 64, 0]];
const NOTES = [                              // quarters, name, short name, s(traight) d(otted) t(riplet)
  [1 / 8, '1/32', '1/32', 's'], [1 / 6, '1/16 triplet', '1/16t', 't'], [1 / 4, '1/16', '1/16', 's'], [1 / 3, '1/8 triplet', '1/8t', 't'],
  [3 / 8, 'Dotted 1/16', '1/16d', 'd'], [1 / 2, '1/8', '1/8', 's'], [2 / 3, '1/4 triplet', '1/4t', 't'], [3 / 4, 'Dotted 1/8', '1/8d', 'd'],
  [1, '1/4', '1/4', 's'], [4 / 3, '1/2 triplet', '1/2t', 't'], [3 / 2, 'Dotted 1/4', '1/4d', 'd'], [2, '1/2', '1/2', 's'],
  [3, 'Dotted 1/2', '1/2d', 'd'], [4, 'Whole note', '1/1', 's']];
const SNAPS = [['off', 'Off'], ['all', 'All notes'], ['sd', 'Straight and dotted'], ['st', 'Straight and triplets']];
let snap = localStorage.getItem('snap') || 'all';
const tapSel = {};                           // block: the tap picked
let drags = 0, tapBoxes = [];                // the timelines on the page: redrawn when the tempo changes
function tapsNow() {                         // after each look at the controller
  tapBoxes = tapBoxes.filter(t => t.box.isConnected);
  for (const t of tapBoxes) if (t.ms !== delayTime(t.b).ms && !t.busy()) t.paint(!t.box.contains(document.activeElement));
}

const unitAt = u => ed.st.subarray(AT.mtap + u * 22, AT.mtap + u * 22 + 22);   // block, flags (1 = Free), 4 x {time hi, lo, feedback, pan, level}
const unitOf = b => [0, 1].find(u => unitAt(u)[0] === b) ?? -1;
const clearUnit = u => unitAt(u).set([0x7F, 0, ...[0, 0, 0, 64, 0], ...[0, 0, 0, 64, 0], ...[0, 0, 0, 64, 0], ...[0, 0, 0, 64, 0]]);
const fourTap = o => o < 14 && !isAmp(o) && !isCab(o) && catOf(o, fx(o)[1]) === 9 && (fx(o)[1] & 7) === 6;
const tapsOf = list => list.map(([time, fb, pan, lvl]) => ({time, fb, pan, lvl}));
function readUnit(b) {
  const u = unitOf(b);
  if (u < 0) return {own: false, free: false, taps: tapsOf(ORIGINAL)};
  const a = unitAt(u);
  return {own: true, free: !!(a[1] & 1), taps: [0, 1, 2, 3].map(i => {
    const [hi, lo, fb, pan, lvl] = a.subarray(2 + i * 5, 7 + i * 5);
    return {time: (hi & 127) << 7 | lo & 127, fb, pan, lvl};
  })};
}
function writeUnit(b, unit) {                // into its own unit, else a free one, else one another block let go of
  let u = unitOf(b);
  if (u < 0) u = [0, 1].find(x => unitAt(x)[0] === 0x7F) ?? [0, 1].find(x => !fourTap(unitAt(x)[0])) ?? 1;
  unitAt(u).set([b, unit.free ? 1 : 0, ...unit.taps.flatMap(t => [t.time >> 7 & 127, t.time & 127, t.fb, t.pan, t.lvl])]);
}
function editUnit(b, f, gesture) {
  change(() => { const u = readUnit(b); f(u); writeUnit(b, u); }, gesture);
}

// The block's Time as it plays: the note it follows at the tempo now, else its Time knob
function delayTime(b) {
  const s = song(now.song), bpm = now.bpm || s?.bpm || 120;
  const div = (s && s.delay) || ed.st[AT.div + b] || (now.tempo === 'tapped' ? 1 : 0);
  return div ? {ms: 60000 / bpm * DIVQ[div], q: DIVQ[div], bpm} : {ms: delayMs(6, fx(b)[2]), q: 0, bpm};
}
const tapMs = (u, i, T) => Math.min(u.taps[i].time, MTAP_MAX) * (u.free ? MEMORY / MTAP_MAX : T.ms / MTAP_ONE);
const timeFor = (u, ms, T) => clamp(Math.round(u.free ? ms / MEMORY * MTAP_MAX : ms / Math.max(T.ms, 1) * MTAP_ONE), 0, MTAP_MAX);
const noteMs = (n, T) => n[0] * 60000 / T.bpm;
const longest = (u, T) => Math.min(u.free ? MEMORY : MTAP_MAX * T.ms / MTAP_ONE, MEMORY);
const snapNotes = (u, T) => NOTES.filter(n => (snap === 'all' || snap === 'off' || n[3] === 's' || n[3] === snap[1]) && noteMs(n, T) <= longest(u, T) + 0.5);
const noteOf = (u, i, T) => NOTES.find(n => Math.abs(timeFor(u, noteMs(n, T), T) - u.taps[i].time) <= 1);
function timeText(u, i, T, time = u.taps[i].time) {
  const v = {...u, taps: u.taps.map((t, k) => k === i ? {...t, time} : t)}, ms = tapMs(v, i, T), n = noteOf(v, i, T);
  const far = ms > MEMORY + 0.5 ? ` (plays at ${MEMORY})` : '';
  return (n ? n[1] + ' · ' : u.free ? '' : Math.round(time / MTAP_ONE * 100) + '% · ') + Math.round(ms) + ' ms' + far;
}
const tapLevel = v => v ? (20 * Math.log10(v / 127 * TAP_GAIN)).toFixed(1) + ' dB' : 'off';
function panColour(p) {                      // left cyan, centre white, right orange: as in OpenRig
  const [a, c, t] = p <= 64 ? [[75, 200, 235], [230, 232, 236], p / 64] : [[230, 232, 236], [245, 160, 70], (p - 64) / 63];
  return `rgb(${a.map((x, k) => Math.round(x + (c[k] - x) * t)).join()})`;
}

const SVG = 'http://www.w3.org/2000/svg';
function svgEl(tag, attrs, text) {
  const e = document.createElementNS(SVG, tag);
  for (const [k, v] of Object.entries(attrs)) e.setAttribute(k, v);
  if (text !== undefined) e.textContent = text;
  return e;
}

function taps(b) {
  const svg = svgEl('svg', {role: 'img', 'aria-label': 'The four taps: drag one sideways for its time, up or down for its level'});
  const top = h('div', {}), picker = h('div', {className: 'row wrap picker'}), rows = h('div', {className: 'taprows'});
  let W = 600, g = null, drag = null;
  const H = 140, L = 14, R = 14, TOP = 28, BOT = H - 22;

  function draw() {
    const u = readUnit(b), T = delayTime(b), sel = tapSel[b] || 0;
    const far = Math.max(...[0, 1, 2, 3].map(i => tapMs(u, i, T)));
    const span = drag ? drag.span : u.free ? clamp(Math.max(far, T.ms) * 1.25, 250, MEMORY) : Math.max(T.ms * 2, 50);
    const x = ms => L + clamp(ms / span, 0, 1) * (W - L - R), y = lvl => BOT - lvl / 127 * (BOT - TOP);
    g = {span, x, ms: px => clamp((px - L) / (W - L - R), 0, 1) * span, lvl: py => Math.round(clamp((BOT - py) / (BOT - TOP), 0, 1) * 127)};
    svg.setAttribute('viewBox', `0 0 ${W} ${H}`);
    const kids = [];
    if (span > MEMORY) kids.push(svgEl('rect', {x: x(MEMORY), y: TOP, width: W - R - x(MEMORY), height: BOT - TOP, fill: 'rgba(224,160,64,.10)'}));
    if (snap !== 'off') {
      let last = -99;
      for (const n of snapNotes(u, T)) {
        const nx = x(noteMs(n, T));
        if (noteMs(n, T) > span) break;
        kids.push(svgEl('line', {x1: nx, x2: nx, y1: TOP, y2: BOT, stroke: '#2c343e', 'stroke-width': n[3] === 's' ? 1.5 : 1}));
        if (nx - last >= 30) { kids.push(svgEl('text', {x: nx, y: 13, 'text-anchor': 'middle'}, n[2])); last = nx; }
      }
    }
    kids.push(svgEl('line', {x1: L, x2: W - R, y1: BOT, y2: BOT, stroke: '#a9b3bf', 'stroke-opacity': 0.5}));
    if (T.ms <= span) {
      kids.push(svgEl('line', {x1: x(T.ms), x2: x(T.ms), y1: TOP, y2: BOT, stroke: '#a9b3bf', 'stroke-dasharray': '3 3'}));
      kids.push(svgEl('text', {x: x(T.ms), y: H - 6, 'text-anchor': 'middle'}, `Time ${Math.round(T.ms)} ms`));
    }
    kids.push(svgEl('text', {x: L, y: H - 6}, '0'), svgEl('text', {x: W - R, y: H - 6, 'text-anchor': 'end'}, `${Math.round(span)} ms`));
    for (const i of [0, 1, 2, 3].filter(i => i !== sel).concat(sel)) {
      const t = u.taps[i], hx = x(Math.min(tapMs(u, i, T), MEMORY)), hy = y(t.lvl), c = panColour(t.pan), on = i === sel;
      const grp = svgEl('g', {opacity: t.lvl ? 1 : 0.4});
      grp.append(svgEl('line', {x1: hx, x2: hx, y1: BOT, y2: hy, stroke: c, 'stroke-width': on ? 3 : 2}),
        svgEl('circle', {cx: hx, cy: hy, r: on ? 9 : 8, fill: on ? c : '#0c0e11', stroke: c, 'stroke-width': 1.5}),
        svgEl('text', {x: hx, y: hy + 4, 'text-anchor': 'middle', style: `fill:${on ? '#0c0e11' : c};font-weight:700`}, i + 1));
      kids.push(grp);
    }
    svg.replaceChildren(...kids);
    g.at = i => [x(Math.min(tapMs(u, i, T), MEMORY)), y(u.taps[i].lvl)];
  }

  function head() {                          // what a change of one setting can change above the rows
    const u = readUnit(b), T = delayTime(b), sel = tapSel[b] || 0;
    const preset = (list, free) => () => editUnit(b, x => { x.free = free; x.taps = tapsOf(list); });
    const why = snap === 'off' ? '' : u.free ? `Free taps keep their milliseconds: the notes are at ${Math.round(T.bpm)} BPM.`
      : !T.q ? `Time is set by hand, so the notes are at ${Math.round(T.bpm)} BPM and stay there if the tempo changes. With Delay time on a note, the taps follow the tempo.` : '';
    top.replaceChildren(
      h('div', {className: 'row wrap'},
        choice('Taps', [[false, 'Sync', 'Tap times are shares of Time, and follow it'], [true, 'Free', 'Tap times in milliseconds, whatever Time is']], u.free,
          free => editUnit(b, x => { const ms = [0, 1, 2, 3].map(i => tapMs(x, i, T)); x.free = free; ms.forEach((m, i) => { x.taps[i].time = timeFor(x, m, T); }); })),
        btn('Dual delay (2 taps)', preset(DUAL, false), '', 'Two stereo taps at 75% (left) and 100% (right) of Time; taps 3 and 4 off, for less CPU'),
        u.own ? btn('Original taps', () => change(() => clearUnit(unitOf(b))), '', 'Back to the original 25 / 50 / 75 / 100% taps')
          : h('span', {className: 'small'}, 'Original · drag a tap to make it yours')),
      h('label', {className: 'row'}, h('span', {}, 'Snap to'), select(SNAPS.map(([v, t]) => opt(v, t)), snap,
        v => { snap = v; localStorage.setItem('snap', v); redraw(); }, 'Snap to')),
      why && h('p', {}, why));
    picker.replaceChildren(h('span', {className: 'small'}, 'Edit tap'), ...[0, 1, 2, 3].map(i => {
      const t = u.taps[i], c = panColour(t.pan);
      return h('button', {type: 'button', 'aria-pressed': String(i === sel), style: i === sel ? `background:${c};color:#0c0e11;border-color:${c}` : `color:${c}`,
        title: `Tap ${i + 1}: ${timeText(u, i, T)}, ${tapLevel(t.lvl)}, ${pan(t.pan)}`, 'aria-label': `Edit tap ${i + 1}`,
        onclick: () => { tapSel[b] = i; paint(true); }}, i + 1);
    }));
  }

  function tapRows() {
    const u = readUnit(b), T = delayTime(b), i = tapSel[b] || 0, t = u.taps[i];
    const after = () => { head(); draw(); };
    const knob = (title, value, show, set) => named(range(title, value, show, v => { editUnit(b, x => set(x.taps[i], v), `tap ${i} ${title}`); after(); }, () => { ed.gesture = null; }), `Tap ${i + 1} ${title.toLowerCase()}`);
    const time = named(range('Time', t.time, v => timeText(u, i, T, v), v => { editUnit(b, x => { x.taps[i].time = v; }, `tap ${i} time`); after(); }, () => { ed.gesture = null; }, MTAP_MAX), `Tap ${i + 1} time`);
    const n = noteOf(u, i, T), notes = snapNotes(u, T);
    return [
      snap !== 'off' && h('label', {}, 'Time as a note', select([opt('', n ? n[1] : 'Between notes'), ...notes.filter(x => x !== n).map(x => opt(NOTES.indexOf(x), x[1]))], '',
        v => editUnit(b, x => { x.taps[i].time = timeFor(x, noteMs(NOTES[+v], T), T); }), `Tap ${i + 1} time as a note`)),
      time,
      knob('Level', t.lvl, tapLevel, (x, v) => { x.lvl = v; }),
      knob('Pan', t.pan, pan, (x, v) => { x.pan = v; }),
      knob('Feedback', t.fb, v => Math.round(v / 1.27) + '% of Feedback', (x, v) => { x.fb = v; }),
      h('p', {className: 'wide'}, 'All four taps read one delay line, and each sends its share of Feedback back into it, so every tap also repeats the others\' echoes. ' +
        'A tap at 0% plays once: for a 1/4 into a dotted 1/8, set a 1/4 tap to 0% and a dotted 1/8 tap to 100%.'),
    ].filter(Boolean);
  }

  function paint(all) {
    me.ms = delayTime(b).ms;
    head();
    draw();
    if (all) rows.replaceChildren(...tapRows());
  }

  const point = e => { const r = svg.getBoundingClientRect(); return [e.clientX - r.left, e.clientY - r.top]; };
  svg.addEventListener('pointerdown', e => {
    const [px, py] = point(e);
    const near = [0, 1, 2, 3].map(i => { const [hx, hy] = g.at(i); return [i, Math.min(Math.hypot(hx - px, hy - py), Math.abs(hx - px) + 4)]; })
      .filter(([, d]) => d < 18).sort((a, c) => a[1] - c[1])[0];
    if (!near) return;
    e.preventDefault();
    svg.setPointerCapture(e.pointerId);
    tapSel[b] = near[0];
    drag = {i: near[0], span: g.span, gesture: 'tap drag ' + ++drags};
    paint(true);
  });
  svg.addEventListener('pointermove', e => {
    if (!drag) return;
    const [px, py] = point(e), T = delayTime(b), i = drag.i;
    editUnit(b, u => {
      let ms = Math.min(g.ms(px), longest(u, T));
      if (snap !== 'off' && !e.altKey) {
        const best = snapNotes(u, T).map(n => [noteMs(n, T), Math.abs(g.x(noteMs(n, T)) - px)]).sort((a, c) => a[1] - c[1])[0];
        if (best) ms = best[0];
      }
      u.taps[i].time = timeFor(u, ms, T);
      u.taps[i].lvl = g.lvl(py);
    }, drag.gesture);
    paint(true);
  });
  const stop = () => { if (drag) { drag = null; ed.gesture = null; paint(true); } };
  svg.addEventListener('pointerup', stop);
  svg.addEventListener('pointercancel', stop);
  new ResizeObserver(() => { if (svg.clientWidth && svg.clientWidth !== W) { W = svg.clientWidth; draw(); } }).observe(svg);

  const box = h('div', {className: 'taps wide'}, top, svg,
    h('p', {className: 'hint'}, snap === 'off' ? 'Drag a tap: sideways for its time, up or down for its level.' : 'Drag a tap: sideways for its time, up or down for its level. Hold Alt to place it between notes.'),
    picker, rows);
  const me = {b, box, paint, busy: () => !!drag, ms: 0};
  tapBoxes.push(me);
  paint(true);
  return box;
}
