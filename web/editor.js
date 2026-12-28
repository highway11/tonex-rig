// The sound editor. Uses the helpers in index.html and the effect list in effects.js. On a wide
// window desk.js draws it, with the same functions.
//
// `ed.st` is the preset as the pedal stores it (offsets: orl_preset.h). Every change sends the whole
// sound to the controller, which works out what to tell the pedal. Nothing is kept until "Save".
'use strict';
const AT = {order: 4, fx: 18, lane: 102, split: 116, div: 252};
const AMP = [3, 4], CAB = [12, 13], LONG_IR = 4096, MAX_IR = 4096;
const CATS = [1, 2, 3, 13, 4, 5, 8, 6, 7, 9, 10, 15, 11, 12, 14];   // in the order they are offered
const OWN_CAT = [1, 2, 3, 0, 0, 4, 6, 9, 10, 8, 5, 7, 0, 0];        // what a block is when its model doesn't say
const LIMIT = {8: 2, 9: 2, 10: 2, 11: 1, 14: 1};
// How many of an effect the pedal runs in one sound: [how many, which models of the kind count together]
const limitOf = (cat, m) => cat === 7 && m === 5 ? [2, x => x === 5] : cat === 12 && m < 2 ? [1, x => x < 2] : cat === 12 && m === 3 ? [2, x => x === 3]
  : cat === 6 && m < 5 ? [2, x => x < 5] : cat === 15 ? [m && m !== 7 ? 2 : 99, x => x === m] : LIMIT[cat] ? [LIMIT[cat], () => true] : [99, () => true];
const DYNEQ = 15 << 3;                       // the Dynamic EQ: dyneq.js
const LANES = ['Before the split', 'Path A', 'Path B', 'After the split'];
const SYNC = ['Set by hand', '1/4', 'Dotted 1/8', '1/8', '1/8 triplet', '1/2', '1/16'];
let ed = null;

const fx = b => ed.st.subarray(AT.fx + b * 6, AT.fx + b * 6 + 6);   // on, model, 4 settings
const split = () => ed.st.subarray(AT.split, AT.split + 9);         // on, crossover?, its frequency, levels, pans, phase, blend
const order = () => [...ed.st.subarray(AT.order, AT.order + 14)];
const isAmp = b => AMP.includes(b), isCab = b => CAB.includes(b);
const kindOf = b => isAmp(b) ? b - 3 : isCab(b) ? b - 10 : -1;      // its place in ed.a
// The Twin Echo is the Delay's ninth type and goes by a number the Gate doesn't use (orl_sub)
const TWIN = 11, subOf = model => model === TWIN ? 8 : model & 7, typeOf = (cat, sub) => cat === 9 && sub === 8 ? TWIN : cat << 3 | sub;
const kindIn = model => model === TWIN ? 9 : model >> 3 & 15;         // the kind a type's number names, 0: the block's own
const catOf = (b, model) => isAmp(b) ? 32 : isCab(b) ? 33 : kindIn(model) || OWN_CAT[b];
const modelOf = b => sitarAt(b) ? SITAR : EFFECTS[catOf(b, fx(b)[1])][1][isAmp(b) || isCab(b) ? fx(b)[1] : subOf(fx(b)[1])];
const hex = a => [...a].map(x => x.toString(16).padStart(2, '0')).join('');
const unhex = s => Uint8Array.from(s.match(/../g), x => parseInt(x, 16));
const snapshot = () => ({st: hex(tidyEqs(ed.st)), a: [...ed.a], bpm: ed.bpm, exp: [...ed.exp]});
const expOf = s => [0, 1].map(i => s.exp?.[i] || 0);                 // a draft from before 3.35 has none
const same = (x, y) => x.st === y.st && x.a.join() === y.a.join() && (x.bpm || 0) === (y.bpm || 0) && expOf(x).join() === expOf(y).join();

// ---- what a setting means

function delayMs(sub, v) {                   // fx_curves.h
  if (sub === 5) return 35 + v * 115 / 127;
  const t = v / 127;
  return 20 + (sub === 7 ? 980 : 1980) * (0.2 * t + 0.8 * t * t);
}
const percent = v => Math.round(v * 100 / 127) + '%';
const db = v => v ? (20 * Math.log10(v / 96)).toFixed(1).replace('-0.0', '0.0') + ' dB' : 'off';
const pan = v => v === 64 ? 'centre' : v < 64 ? Math.round((64 - v) / 0.64) + '% left' : Math.round((v - 64) / 0.63) + '% right';
const step = (v, n) => Math.min(n, Math.floor((v * n + 63) / 127));   // a setting with n + 1 choices
const signed = (x, digits = 0) => (x > 0 ? '+' : '') + x.toFixed(digits);
const KEYS = ['C', 'C#', 'D', 'Eb', 'E', 'F', 'F#', 'G', 'Ab', 'A', 'Bb', 'B'];
const SCALES = ['Major', 'Nat Minor', 'Harm Minor', 'Dorian', 'Mixolydian', 'Pent Minor'];
const HARMONY = ['-6th', '-5th', '-4th', '-3rd', '+3rd', '+4th', '+5th', '+6th'];
const DROP = ['Std (0)', '-1 (Eb)', '-2 (D)', '-3 (C#)', '-4 (C)', '-5 (B)', '-6 (Bb)', '-7 (A)', '-8 st', '-9 st', '-10 st', '-11 st', '-12 (-1 oct)'];
function pitch(sub, i, v) {                  // fx.c pitch_block, shown as the OpenRig app shows it
  if (sub === 3 && i === 0) return '±' + Math.round(5 + v * 30 / 127) + ' cents';
  if (sub === 4 && i === 0) return signed((v - 64) * 12 / (v < 64 ? 64 : 63), 1) + ' st';
  if (sub === 5 && i === 0) return DROP[step(v, 12)];
  if (sub === 5 && i === 1) return percent(v);   // not ms: the pedal's old and new Drop Tune count them differently
  if (sub === 6) return i === 0 ? KEYS[step(v, 11)] : i === 1 ? SCALES[step(v, 5)] : i === 2 ? HARMONY[step(v, 7)]
    : step(v, 100) === 50 ? '50% (dual)' : step(v, 100) + '%';
  if (sub === 7 && i === 0) {
    const st = Math.max(-24, Math.min(24, Math.floor((v * 48 + 63.5) / 127) - 24));
    return st && st % 12 === 0 ? signed(st / 12) + ' oct' : signed(st) + ' st';
  }
  if (sub === 7 && (i === 1 || i === 2)) {
    const ms = 5 + 1995 * (v / 127) ** 2;
    return ms < 1000 ? Math.round(ms) + ' ms' : (ms / 1000).toFixed(2) + ' s';
  }
  return percent(v);
}
const time = ms => ms < 1000 ? Math.round(ms) + ' ms' : (ms / 1000).toFixed(2) + ' s';
const NEW_MEANING = {                        // pedal firmware 1.4.1's effects, as OpenRig 1.6 shows them: kind/model/setting
  '7/6/0': v => (0.5 + v * 11.5 / 127).toFixed(1) + ' Hz', '7/6/3': v => 'P' + (step(v, 15) + 1),
  '12/2/1': v => time(20 * 2 ** (v * 6.643856 / 127)),
  '12/3/0': v => time(15 * 2 ** (v * 6.058894 / 127)), '12/3/1': v => signed(-12 + v * 24 / 127, 1) + ' st',
  '5/4/0': v => (0.25 + v * 7.5 / 127).toFixed(1) + ' Hz',
  '13/0/0': v => gainDb(1 + 9 * (v / 127) ** 2), '13/0/1': v => dbs((v - 64) * 15 / 63), '13/0/3': v => dbs((v - 64) * 15 / 63),
  '15/0/1': v => twelve(v), '15/0/2': v => twelve(v),
  '13/3/0': v => Math.max(2, 16 - step(v, 14)) + ' bits', '13/3/1': v => hz(48000 * 2 ** (-v * 6.321928 / 127)), '13/3/3': v => hz(600 * 2 ** (v * 4.736966 / 127)),
  '13/5/2': v => time(10 * 2 ** (v * 6.321928 / 127)),
  '15/3/0': v => time(20 + 1480 * (v / 127) ** 2), '15/3/1': v => Math.floor(v * 95 / 127) + '%', '15/3/2': v => v <= 42 ? 'Crush' : v <= 84 ? 'Pitch' : 'Stutter',
  '15/4/0': v => (0.4 + v * 9.6 / 127).toFixed(1) + ' s',
  '15/5/1': v => { const n = step(v, 23); return KEYS[n % 12] + (2 + Math.floor(n / 12)); },
  '15/6/1': v => time(2 * 2 ** (v * 7.965784 / 127)),
  // 1.4.18's: the wideners, the Stereo Expander and the Attack Doubler (tonex_stereo.rs)
  '15/7/0': v => (3 + v * 17 / 127).toFixed(1) + ' ms', '15/7/1': v => dbs(-12 + v * 18 / 127), '15/7/2': v => v < 64 ? 'Guitar' : 'Block',
  '6/5/0': v => (2 + 18 * half(v)).toFixed(1) + ' ms', '6/5/2': v => hz(20 + 380 * half(v)), '6/5/3': v => hz(20000 - 18000 * Math.sqrt(half(v))),
  '6/6/0': v => (20 * half(v)).toFixed(1) + ' ms', '6/6/1': v => ['None', 'Left', 'Right', 'Both'][step(v, 3)],
  '6/7/0': v => Math.round(v <= 42 ? v * 100 / 42 : v <= 85 ? 100 + (v - 42) * 100 / 43 : 200 + (v - 85) * 100 / 42) + '%',
};
const half = v => v <= 64 ? v / 128 : 0.5 + (v - 64) / 126;                  // 64 is the exact middle
// The rest as OpenRig's own app says it (views/tonex.rs, tonex_comp.rs). rig_ctl.c has the same for the touchscreen
const dbs = x => Math.abs(x) < 0.05 ? '0.0 dB' : signed(x, 1) + ' dB', gainDb = gain => dbs(20 * Math.log10(gain));
const twelve = v => dbs((v - 64) * 12 / (v < 64 ? 64 : 63));
const fineMs = ms => ms < 10 ? ms.toFixed(1) + ' ms' : time(ms);
const curveDb = (v, steep) => { const t = v / 127, up = 2 * t - 1; return v === 64 ? '0.0 dB' : gainDb(t <= 0.5 ? 0.25 + 1.5 * t : 1 + (steep ? 3 * up * up : 1.5 * up)); };
const hertz = f => f < 1000 ? Math.round(f) + ' Hz' : (f / 1000).toFixed(f < 9950 ? 1 : 0) + ' kHz';
function gateSays(sub, i, v) {
  const t = v / 127;
  if (i === 0) return (-80 + 60 * t).toFixed(0) + ' dB';
  if (sub === 2) return i === 1 ? v === 127 ? 'Limiter' : (1.5 + 18.5 * (v / 126) ** 2).toFixed(1) + ':1' : i === 2 ? (20 * t).toFixed(1) + ' dB' : fineMs(2 ** (6.90689 * t));
  return i === 1 ? time(20 + 480 * t) : i === 2 ? time(148 * t) : v ? percent(v) : 'Mute';
}
function compSays(sub, i, v) {
  const t = v / 127, log = (from, to) => from * (to / from) ** t;
  if (i === 3) return dbs((v - 64) * (sub === 1 ? 12 : 15) / 63);
  if (i === 0) return sub === 1 ? (-10 - 40 * t).toFixed(0) + ' dB' : '+' + ([30, 0, 30, 30, 30, 36, 36, 24][sub] * t).toFixed(0) + ' dB';
  switch (sub + '/' + i) {
    case '0/1': return fineMs(log(2000, 300));
    case '1/1': return v === 127 ? 'Limiter' : (1.5 + 18.5 * t * t).toFixed(1) + ':1';
    case '1/2': return fineMs(log(0.3, 60));
    case '2/1': case '3/1': return fineMs(log(1, 25));
    case '2/2': return v ? hertz(log(4500, 12000)) : 'Stock';
    case '3/2': return v ? hertz(log(6000, 14000)) : 'Stock';
    case '4/2': return dbs((v - 64) * 8 / 63);
    case '5/1': return fineMs(log(0.5, 40));
    case '5/2': return dbs((v - 64) * 10 / 63);
    case '6/1': return ['4:1', '8:1', '12:1', '20:1', 'All'][Math.floor(v * 5 / 128)];
    case '6/2': return fineMs(log(50, 1100));
    case '7/1': return hertz(log(2500, 10000));
  }
  return percent(v);
}
function ampSays(cab, model, i, v) {
  const t = v / 127;
  if (cab) return i === 0 ? v <= 1 ? 'Off' : hertz(20 * 15 ** t) : i === 1 ? v >= 126 ? 'Off' : hertz(2000 * 9 ** t) : i === 2 ? twelve(v) : (5 * t).toFixed(2) + ' ms';
  if (model) return i === 2 ? dbs((v - 64) * 6 / 64) : i === 3 ? twelve(v) : percent(v);
  return i === 0 ? curveDb(v, true) : i === 1 ? v ? gainDb(v / 64) : 'Mute' : i === 2 ? percent(v) : (v <= 80 ? v * 5 / 80 : 5 + (v - 80) * 35 / 47).toFixed(2) + ' ms';
}
const meaning = (b, i, v) => isAmp(b) || isCab(b) ? ampSays(isCab(b), fx(b)[1], i, v) : sitarAt(b) ? percent(v) : meaningOf(catOf(b, fx(b)[1]), subOf(fx(b)[1]), i, v);
function meaningOf(cat, sub, i, v) {
  const t = v / 127;
  if (cat === 1) return gateSays(sub, i, v);
  if (cat === 2) return compSays(sub, i, v);
  if (cat === 4) return i < 3 ? curveDb(v) : gainDb(0.5 + 1.5 * t);
  if (cat === 14 && i < 3) return i === 0 ? (160 * t * t).toFixed(0) + '%' : i === 1 ? time(100 * 2 ** (5 * t)) : (-12 - 48 * t).toFixed(0) + ' dB';
  if (cat === 12 && sub < 2 && i < 3) return i === 0 ? (150 * t).toFixed(0) + '%' : fineMs(i === 1 ? 5 * 2 ** (8.2288 * t) : 20 * 2 ** (7.2288 * t));
  if (cat === 11 && i === 1) return v === 64 ? 'Centre' : v < 64 ? 'Dark ' + Math.round((64 - v) / 0.64) + '%' : 'Bright ' + Math.round((v - 64) / 0.63) + '%';
  if (cat === 11 && i === 3) return twelve(v);
  const own = NEW_MEANING[[cat, sub, i].join('/')];
  if (own) return own(v);
  if (cat === 8) return pitch(sub, i, v);
  if (cat === 9 && i === 0) return Math.round(delayMs(sub, v)) + ' ms';
  if (cat === 6 && sub < 5 && i === 0) return (0.12 + v * (sub === 4 ? 8.5 : 5.5) / 127).toFixed(1) + ' Hz';
  if (cat === 7 && i === 0) return (sub === 5 ? 0.8 + v * 7.2 / 127 : 0.15 + v * (sub === 3 || sub === 4 ? 10.5 : 6.5) / 127).toFixed(1) + ' Hz';
  return percent(v);
}

// ---- changing and hearing

let sending = false, again = false;
async function send() {                      // always the newest; one at a time. False = it didn't arrive
  let ok = true;
  again = true;
  if (sending) return false;
  sending = true;
  while (again && ed) {
    again = false;
    const {id, hear} = ed, s = ed.compare ? ed.saved : snapshot(), solo = soloNow();     // solo: only what plays has it (desk.js)
    try { await api('POST', 'edit', JSON.stringify({id, hear, own: !ed.from, ...s, solo})); } catch (e) {
      if (e.status !== 401) toast(e.status ? e.message : 'Not heard yet: ' + e.message);
      ok = false;
      break;
    }
  }
  sending = false;
  stash();
  return ok;
}

// `gesture`: the same one again is one step for Undo
function change(f, gesture) {
  if (!gesture || ed.gesture !== gesture) ed.undo.push(snapshot());
  ed.gesture = gesture;
  ed.compare = false;
  ed.hear = true;
  f();
  send();
  if (gesture) { bar(); eqLive(); }
  else redraw();
}
function undo() {
  const s = ed.undo.pop();
  ed.st = libLayout(unhex(s.st));
  ed.a = s.a;
  ed.bpm = s.bpm || 0;
  ed.exp = expOf(s);
  ed.gesture = null;
  ed.compare = false;
  ed.hear = true;
  send();
  redraw();
}

function hasRoom(b, model) {                 // for one more of these, in block b
  const cat = kindIn(model), [most, counts] = limitOf(cat, subOf(model));
  return effectBlocks(cat).filter(o => o !== b && counts(subOf(fx(o)[1]))).length < most;
}
function firstOf(b, cat) {                   // the first type of a kind; with two choruses in the sound that is a widener
  const type = EFFECTS[cat][1].findIndex((_, i) => hasRoom(b, typeOf(cat, i)));
  return typeOf(cat, Math.max(0, type));
}
function noRoom(b, model) {
  if (hasRoom(b, model)) return false;
  const [most] = limitOf(kindIn(model), subOf(model));
  toast(`The pedal can't run more than ${most} of those in one sound`);
  redraw();
  return true;
}
function setType(b, model) {                 // an effect block; `model` with its category
  const cat = kindIn(model), was = catOf(b, fx(b)[1]);
  if (noRoom(b, model)) return;
  change(() => {
    fx(b).set([1, model, ...EFFECTS[cat][1][subOf(model)][2].map(p => p[1])]);
    if (cat !== was || cat === 15 || widens(model)) ed.st[AT.div + b] = 0;
    if (cat !== was) ed.st[AT.vol + b] = 0;
    if (fourTap(b) && !ed.st[AT.div + b]) ed.st[AT.div + b] = 1;       // its taps are notes
    retyped(b, model);
  });
}

function setSource(b, v) {                   // amp or cab: 'c' + capture, 'm' + built-in, or '' = none
  if (b === 13 && v && noCab2()) {
    toast('Cab 1 plays a full-length recording, which also takes the room of Cab 2. Choose another one there first.', 8000);
    return redraw();
  }
  const k = kindOf(b), defaults = m => EFFECTS[isAmp(b) ? 32 : 33][1][m][2].map(p => p[1]);
  change(() => {
    if (v[0] === 'c') {
      if (fx(b)[1] !== 0) fx(b).set([1, 0, ...defaults(0)], 0);
      fx(b)[0] = 1;
      ed.a[k] = v.slice(1);
      const lufs = caps.find(c => c[0] === ed.a[k])?.[3];
      if (isAmp(b) && Number.isFinite(lufs)) fx(b)[3] = levelFor(lufs);
      if (b === 12 && noCab2() && (ed.a[3] || fx(13)[0])) {
        ed.a[3] = '';
        fx(13)[0] = 0;
        toast('That full-length recording also takes the room of Cab 2, so Cab 2 is off now');
      }
    } else {
      if (k) ed.a[k] = '';                   // Amp 1 keeps its capture: the pedal can't do without
      const m = +v.slice(1) || 0;
      fx(b).set([v ? 1 : 0, m, ...defaults(m)]);
    }
  });
}
const size = h => (caps.find(c => c[0] === h) || [])[2] || 0;
const captureName = h => (caps.find(c => c[0] === h) || [])[1] || '?';
const noCab2 = () => size(ed.a[2]) === LONG_IR;
const empty = b => kindOf(b) >= 0 && fx(b)[1] === 0 && !ed.a[kindOf(b)];

// ---- the page

function range(title, value, show, oninput, onchange, max = 127) {
  const out = h('span', {className: 'small'}, show(value));
  const s = h('input', {type: 'range', min: 0, max, value, 'aria-label': title,
    oninput: () => { out.textContent = show(+s.value); oninput(+s.value); }, onchange});
  return h('div', {className: 'slide'}, h('span', {}, title), s, out);
}
const slider = (title, value, show, set) => range(title, value, show, v => change(() => set(v), title), () => { ed.gesture = null; });

function blockTitle(b) {
  const k = kindOf(b);
  if (k < 0) return [EFFECTS[catOf(b, fx(b)[1])][0], modelOf(b)[1]];
  return [(isAmp(b) ? 'Amp ' : 'Cab ') + (k % 2 + 1), empty(b) ? 'none' : fx(b)[1] === 0 ? captureName(ed.a[k]) : modelOf(b)[1]];
}

function typePicker(b) {
  const k = kindOf(b), model = fx(b)[1];
  if (k >= 0) {
    const fits = c => isAmp(b) ? c[2] > MAX_IR : c[2] <= MAX_IR && (b === 12 || c[2] < LONG_IR);
    return select([b !== 3 && opt('', 'None'),
      h('optgroup', {label: isAmp(b) ? 'Captures' : 'Cab recordings (IR)'}, caps.filter(fits).map(c => opt('c' + c[0], c[1]))),
      h('optgroup', {label: 'Built into the pedal'}, EFFECTS[isAmp(b) ? 32 : 33][1].slice(1).map((m, i) => opt('m' + (i + 1), m[0])))].filter(Boolean),
    empty(b) ? '' : model ? 'm' + model : 'c' + ed.a[k], v => setSource(b, v), 'Type');
  }
  const cat = catOf(b, model), now = typeOf(cat, subOf(model));
  const kinds = select([...ed.amp ? [opt(0, 'Nothing')] : [], ...CATS.filter(c => !ed.amp || TONE_CATS.includes(c)).map(c => opt(c, EFFECTS[c][0]))], cat,
    v => +v ? setType(b, firstOf(b, +v)) : change(() => blank(ed.st, b)), 'Kind of effect');
  const models = select(EFFECTS[cat][1].map((m, i) => [typeOf(cat, i), m[0]])
    .map(([v, name]) => opt(v, name + (widens(v) ? hasWide() ? '' : ' (needs OpenRig 1.6.3)' : isNew(v) && !has14() ? ' (needs OpenRig 1.6)' : v === TWIN && !hasTwin() ? ' (needs OpenRig 1.6.2)' : ''))),
    now, v => setType(b, +v), 'Type');
  return [h('div', {className: 'row'}, h('div', {className: 'grow'}, kinds), h('div', {className: 'grow'}, models)), ...favRow(b)];
}

function settings(b) {
  const cat = catOf(b, fx(b)[1]), sync = ed.st[AT.div + b], out = [typePicker(b)].flat();
  const echo = !isAmp(b) && !isCab(b) && (cat === 9 || isLofi(fx(b)[1])), timed = echo || (cat === 6 && !widens(fx(b)[1])) || cat === 7, s = song(now.song);
  const bySong = echo && s && s.delay, tapped = fourTap(b);             // a 4-tap's times are in its timeline
  if (isAmp(b) || isCab(b)) out.push(h('div', {className: 'row'}, btn(isAmp(b) ? 'Load a capture (.nam)' : 'Load a cab recording (.wav)', () => loadInto(b))));
  if (isAmp(b) && !ed.amp) out.push(ampRow());
  if (empty(b)) return out;
  if (timed && !tapped) {
    out.push(h('label', {}, echo ? 'Delay time' : 'Speed', select(SYNC.map((t, i) => opt(i, i ? t + ' of the song\'s tempo' : t)), sync,
      v => change(() => { ed.st[AT.div + b] = +v; }), echo ? 'Delay time' : 'Speed')));
    if (bySong) out.push(h('p', {}, `"${s.name}" sets its own delay time: ${DIVS[s.delay]}.`));
  }
  out.push(...eqTop(b));
  modelOf(b)[2].forEach(([name], i) => {
    if (name && !(i === 0 && timed && (sync || bySong || tapped))) out.push(slider(name, fx(b)[2 + i], v => meaning(b, i, v), v => { fx(b)[2 + i] = v; }));
  });
  out.push(...extras(b));
  if (isCab(b) && fx(b)[1]) out.push(h('p', {}, 'Its microphones are edited in OpenRig for now.'));
  return out;
}

function blockRow(b) {
  const [kind, type] = blockTitle(b), on = fx(b)[0] && !empty(b), open = ed.open === b;
  return h('li', {className: 'block' + (on ? '' : ' off') + (open ? ' open' : ''), 'data-block': b},
    h('div', {className: 'top'}, h('span', {className: 'grip', title: 'Drag to move'}, '≡'),
      h('button', {className: 'name', 'aria-expanded': String(open), onclick: () => { ed.open = open ? -1 : b; render(); }}, h('b', {}, kind), ' ' + type),
      btn(on ? 'ON' : 'off', () => change(() => { fx(b)[0] = on ? 0 : 1; }), on ? 'go' : '', `${on ? 'Turn off' : 'Turn on'} ${kind} ${type}`, empty(b) || (b === 13 && noCab2()))),
    open && h('div', {className: 'body'}, settings(b)));
}

function chain() {
  const list = h('ul', {className: 'list'}), two = split()[0];
  for (const lane of two ? [0, 1, 2, 3] : [-1]) {
    if (two) list.append(h('li', {className: 'break', 'data-lane': lane}, LANES[lane]));
    list.append(...order().filter(b => lane < 0 || ed.st[AT.lane + b] === lane).filter(b => !hidden(b)).map(blockRow));
  }
  dragging(list, () => {                     // the rows are in their new places already
    const rows = [...list.children].map(li => li.dataset);
    change(() => {
      let lane = 0;
      ed.st.set(withHidden(rows.filter(d => d.block).map(d => +d.block)), AT.order);
      for (const d of rows) { if (d.lane) lane = +d.lane; else if (two) ed.st[AT.lane + +d.block] = lane; }
    });
  });
  return list;
}

const pathsPicker = () => select([opt(0, 'One path'), opt(1, 'Two paths, each with the full sound'), opt(2, 'Two paths: lows to A, highs to B')],
  split()[0] ? 1 + split()[1] : 0, v => { if (+v) shown = 'mix'; change(() => { split()[0] = +v ? 1 : 0; if (+v) split()[1] = v - 1; }); }, 'Paths');
function pathSettings() {                    // with two paths
  const s = split(), set = i => v => { split()[i] = v; };
  const pans = (a, b) => () => change(() => { split().set([a, b], 5); });
  return [
      h('div', {className: 'row wrap'}, btn(s[7] & 1 ? 'Phase of B: reversed' : 'Phase of B: normal', () => change(() => { split()[7] ^= 1; })),
        btn('Pan L / R', pans(12, 115), '', 'Pan A left and B right'), btn('Centre both', pans(64, 64))),   // as in OpenRig
      s[1] ? slider('Split at', s[2], v => Math.round(80 * 50 ** (v / 127)) + ' Hz', set(2)) : null,
      slider('Blend', s[8], v => v === 64 ? 'both' : v === 0 ? 'only A' : v === 127 ? 'only B' : v < 64 ? 'B ' + Math.round(v / 0.64) + '%' : 'A ' + Math.round((127 - v) / 0.63) + '%', set(8)),
      slider('A level', s[3], db, set(3)), slider('A pan', s[5], pan, set(5)),
      slider('B level', s[4], db, set(4)), slider('B pan', s[6], pan, set(6)),
  ].filter(Boolean);
}
const paths = () => h('div', {className: 'card'}, pathsPicker(), split()[0] ? pathSettings() : []);

const partSound = p => p.tone === NO_SOUND ? undefined : (tone(p.tone) || tone(lib.roles[p.role]) || tone(lib.roles[0]) || {}).id;
const usedBy = id => lib.songs.flatMap(s => s.parts.filter(p => partSound(p) === id)).length;
const editing = () => ed && view.tab === 'edit';
const unkept = () => editing() && ed.undo.length > 0 && !same(ed.saved, snapshot());

let barBox;
function bar() {                             // updated without redrawing the sliders
  if (!barBox || !ed) return;
  const n = usedBy(ed.id), dirty = !same(ed.saved, snapshot());
  const listen = [h('span', {className: 'small grow', id: 'heard'}, heardNow()),
      !ed.hear && btn('Hear it', () => { ed.hear = true; ed.compare = false; send(); render(); }),
      btn(ed.compare ? 'Hearing: before' : 'Hearing: edited', () => { ed.compare = !ed.compare; ed.hear = true; send(); bar(); }, ed.compare ? 'warn' : '', 'Compare with the saved sound', !dirty),
      btn('Undo', undo, '', 'Undo', !ed.undo.length),
      desk() && btn('Discard changes', () => change(() => { ed.st = libLayout(unhex(ed.saved.st)); ed.a = [...ed.saved.a]; ed.bpm = ed.saved.bpm; ed.exp = expOf(ed.saved); ed.own = false; }), '', 'Discard changes', !dirty)].filter(Boolean);
  const saves = [btn(n > 1 ? `Save for all ${n} parts` : 'Save', () => keep(), 'go grow', 'Save', !dirty),
      btn(ed.from ? 'Save for this part only' : ed.amp ? 'Save as a new amp preset' : 'Save as a new sound', keepNew, 'grow')];
  if (desk()) barBox.replaceChildren(...listen, ...saves);
  else barBox.replaceChildren(h('div', {className: 'row'}, listen), h('div', {className: 'row'}, saves));
  markSide();
}
const heardText = () => `${ed.hear ? 'You hear this sound' : 'The pedal plays the song\'s part'}${now.cpu ? `. CPU ${now.cpu}%` : ''}`;
function heardNow() {                        // with the pedal's temperature (firmware 1.3.81 on), coloured as in OpenRig
  const t = now.temp, hot = t >= 85 ? 'hot' : t >= 75 ? 'warn' : '';
  return [heardText(), t ? ', ' : '', t ? h('span', {id: 'temp', className: hot, title: 'How hot the pedal\'s processor is: orange from 75 °C, red from 85 °C'}, `${t} °C`) : ''];
}
function editorNow() {                       // after each look at the controller
  deskNow();
  tempoNow();
  tapsNow();
  if (!ed || sending) return;
  const hears = now.edit === ed.id;
  if (hears !== ed.hear && !again) { ed.hear = hears; bar(); } else if ($('#heard')) $('#heard').replaceChildren(...heardNow());
}

// ---- the tempo it is heard at. Opened by itself: the sound's own BPM, kept with it as a reference, or the
// playing song's while it has none. Opened from a song part: the song's, or one set here until another song
// starts. Only the song page changes a song's tempo, and songs never use a sound's.

const ownBpm = () => ed && !ed.from;         // the field is the sound's
const heardBpm = () => ownBpm() && ed.bpm && !(ed.hear && now.tempo === 'tapped') ? ed.bpm : now.bpm;

let tempoBox, typedAt;
function tempoRow() {
  const field = h('input', {type: 'number', min: 20, max: 400, step: 0.1, inputMode: 'decimal', 'aria-label': 'Tempo (BPM)',
    oninput: () => {                         // the sound's: also while typing, so Save is there at once
      clearTimeout(typedAt);
      typedAt = setTimeout(() => { if (ownBpm() && field.isConnected && +field.value >= 20 && +field.value <= 400) setTempo(+field.value); }, 500);
    },
    onchange: () => { clearTimeout(typedAt); setTempo(+field.value, true); }, onkeydown: e => { if (e.key === 'Enter') field.blur(); }});
  tempoBox = h('div', {className: 'row tempo'}, h('span', {}, 'Tempo (BPM)'), field, btn('Tap', tapper(setTempo), '', 'Tap the tempo'),
    h('span', {className: 'small'}), h('span', {className: 'row tempo'}));
  tempoBox.dataset.k = '';
  tempoNow();
  return tempoBox;
}
function tempoNow() {                        // only what changed, so a button isn't taken away under the pointer
  if (!tempoBox?.isConnected) return;
  const [, field, tap, note, keeps] = tempoBox.children, s = song(now.song);
  if (ownBpm()) {
    const tapped = ed.hear && now.tempo === 'tapped', k = ['own', ed.bpm, s?.id, tapped && now.bpm].join();
    if (document.activeElement !== field) field.value = ed.bpm || '';
    field.placeholder = s ? now.bpm : '';
    field.title = 'The BPM you usually play this sound at. Saved with the sound, and only used here: in a song the song\'s tempo counts';
    if (k === tempoBox.dataset.k) return;
    tempoBox.dataset.k = k;
    field.disabled = tap.disabled = false;
    note.textContent = tapped ? `tapped: ${now.bpm}` : ed.bpm ? 'this sound\'s' : s ? 'the song\'s: this sound has none' : 'this sound has none';
    return keeps.replaceChildren(...ed.bpm ? [btn('Clear', () => setTempo(0, true), '', 'Clear this sound\'s BPM')] : []);
  }
  const own = s && Math.abs(now.bpm - s.bpm) >= 0.05;
  if (document.activeElement !== field) field.value = s ? now.bpm : '';
  const k = [s?.id, s?.name, s?.bpm, own && now.tempo].join();
  if (k === tempoBox.dataset.k) return;
  tempoBox.dataset.k = k;
  field.disabled = tap.disabled = !s;
  note.textContent = (!s ? 'No song is playing' : own ? (now.tempo === 'tapped' ? 'tapped' : 'for now') : 'the song\'s') + (ed.bpm ? `. This sound's own: ${ed.bpm}` : '');
  keeps.replaceChildren(...own ? [btn(`Back to ${s.bpm}`, () => setTempo(0), '', 'Back to the song\'s tempo')] : []);
}
async function setTempo(bpm, typed) {        // 0 = the song's own again, or none for the sound
  const s = song(now.song);
  if (!s && !ownBpm()) return;
  bpm = Math.round(bpm * 10) / 10;
  if (bpm && !(bpm >= 20 && bpm <= 400)) { toast('A tempo is between 20 and 400 BPM'); tempoBox.dataset.k = ''; return tempoNow(); }
  if (ownBpm()) {
    if (bpm !== ed.bpm || now.tempo === 'tapped') change(() => { ed.bpm = bpm; Object.assign(now, {bpm: bpm || s?.bpm || 0, tempo: bpm ? 'sound' : 'song'}); }, 'tempo');
    if (typed) ed.gesture = null;            // a row of taps is one step for Undo
    tempoNow();
    return tapsNow();
  }
  if (bpm === s.bpm) bpm = 0;
  if (await attempt(() => api('POST', 'tempo?x10=' + Math.round(bpm * 10)))) Object.assign(now, {bpm: bpm || s.bpm, tempo: bpm ? 'set' : 'song'});
  tempoBox.dataset.k = '';
  tempoNow();
}

// ---- the expression pedals: what each one moves while this sound plays

const EXP = [[0, 'Nothing'], [1, 'Volume'], [4, 'Volume, slower start'], [3, 'Volume, linear'], [2, 'Wah']];
// As the controller does it (tone_exp_mixer): two paths without a delay, reverb or freeze inside
const mixerVolume = () => split()[0] && !order().some(b => [1, 2].includes(ed.st[AT.lane + b]) && [9, 10, 12].includes(catOf(b, fx(b)[1])));
const isWah = b => !isAmp(b) && !isCab(b) && catOf(b, fx(b)[1]) === 5 && (fx(b)[1] & 7) === 2;
function loudPaths() {                       // where the guitar passes no amp the volume could turn down
  if (mixerVolume()) return [];
  const amps = AMP.filter(b => fx(b)[0] && !empty(b) && fx(b)[4] === 127).map(b => ed.st[AT.lane + b]);
  if (!split()[0]) return amps.length ? [] : ['this sound'];
  return amps.some(l => l === 0 || l === 3) ? [] : [1, 2].filter(l => !amps.includes(l)).map(l => LANES[l]);
}
function pedalRow() {
  const volume = ed.exp.some(job => job && job !== 2), wah = ed.exp.includes(2);
  const loud = volume ? loudPaths() : [];
  const why = wah && !order().some(isWah) ? 'This sound has no CryBaby Wah for the pedal to move: add one under Filter.'
    : loud.length ? `The volume can't silence ${loud.join(' and ')}: that takes an amp that is on, with Mix at 100%.`
    : volume ? `Volume, at ${mixerVolume() ? 'the mixer' : "the amps' Output"}: heel down is silent, toe down is the level this sound has.` : '';
  return h('div', {className: 'row tempo pedals'},
    ed.exp.map((job, i) => h('label', {className: 'row'}, `Pedal ${'AB'[i]}`,
      select(EXP.map(([v, t]) => opt(v, t)), job, v => change(() => { ed.exp[i] = +v; }), `Expression pedal ${'AB'[i]}`))),
    why && h('span', {className: 'small'}, why));
}

function viewEditor() {
  const t = tone(ed.id), from = ed.from;
  barBox = h('div', {className: 'bar'});
  bar();
  return [
    h('div', {className: 'row'}, btn('←', () => show(from ? {tab: 'songs', id: from.song, back: from.back} : {tab: 'sounds'}), 'icon', 'Back'),
      h('div', {className: 'grow'}, h('h1', {}, t ? t.name : '?'), from && h('span', {className: 'small'}, `${song(from.song)?.parts[from.part]?.name}, ${song(from.song)?.name}`))),
    ...ed.amp ? [ampHelp(), addRow()] : [tempoRow(), pedalRow()],
    ed.own && h('p', {}, 'Includes the settings this part had of its own.'),
    chain(), h('h2', {}, 'Paths'), paths(), barBox];
}

// ---- opening and keeping

let opening = 0, keeping = false;            // opening: counts, so only the last one clicked opens
async function openEditor(id, from) {        // from: {song, part, back} = opened from that part
  const turn = ++opening;
  wanted = id;
  markSide();
  while (keeping) await sleep(30);           // the controller saves the sound it has open
  await save();
  const d = turn === opening && await attempt(() => api('GET', 'edit?id=' + id));
  if (turn !== opening) return;
  wanted = 0;
  if (!d) return markSide();
  stash();                                   // the one we leave
  if (ed?.id === id) d.draft = null;         // the same sound for another part: what the controller has open is ours, see stash
  const saved = fixLayout({st: d.st, a: d.a, bpm: d.bpm || 0, exp: expOf(d)}), mine = draftOf(id, saved), start = fixLayout(mine?.s || d.draft) || saved, was = editing();
  const again = mine?.from && from && mine.from.song === from.song && mine.from.part === from.part;
  from ||= mine?.from;
  if (tone(id)?.amp) from = undefined;
  sideAmps = !!tone(id)?.amp;
  if (from) openSong = from.song;
  ed = {id, from, saved, amp: sideAmps, favs: {}, st: libLayout(unhex(start.st)), a: [...start.a], bpm: start.bpm || 0, exp: expOf(start), undo: mine ? mine.undo : d.draft && !same(d.draft, saved) ? [saved] : [], hear: true, open: -1, own: mine?.own};
  const p = from && song(from.song).parts[from.part];
  if (p?.tweaks && (mine ? !again && from !== mine.from : !d.draft)) {
    const before = snapshot();
    for (let i = 0; i + 3 < p.tweaks.length; i += 4) {
      const [b, model, field, v] = p.tweaks.slice(i, i + 4);
      if (b === MIX ? split()[0] : fx(b)[1] === model) ctlSet(ed.st, b, field, v);
    }
    ed.own = true;
    if (!same(before, snapshot())) ed.undo.push(before);
    if (!mine) ed.start = snapshot();        // nothing of the player's own in it yet
  }
  if (was) render();                         // from one sound to the next: stay where we are
  else show({tab: 'edit'});
  send();
}

async function keep(name) {
  if (keeping) return;
  const me = ed;
  let s, r = null;
  keeping = true;                            // nothing else is opened meanwhile
  while (sending) await sleep(30);
  if (ed === me) {
    ed.compare = false;
    ed.hear = true;
    s = snapshot();
    if (await send() && ed === me) r = await attempt(() => api('POST', 'keep', name));       // the controller keeps what it has
  }
  keeping = false;
  if (!r) return;
  if (!drafts[me.id] || same(drafts[me.id].s, s)) dropDraft(me.id);
  me.saved = s;
  me.undo = [];
  me.id = r.id;
  me.start = null;
  await attempt(load);
  const p = me.from && song(me.from.song)?.parts[me.from.part];
  if (p && (p.tweaks || name)) {             // its own settings are in the sound now
    delete p.tweaks;
    if (name) p.tone = r.id;
    edited(false);
    await save();
  }
  me.own = false;
  if (ed === me) render();
  toast('Saved');
}
function keepNew() {
  const p = ed.from && song(ed.from.song), was = tone(ed.id).name;
  const first = p ? `${p.name} ${p.parts[ed.from.part].name}` : was + ' 2';
  const name = prompt(ed.amp ? 'Name of the new amp preset' : 'Name of the new sound', first.slice(0, MAX.part).trim());
  if (name && plain(name).trim()) keep(plain(name).trim().slice(0, MAX.part));
}

function leaveEditor() {                     // false = stay
  opening++;
  wanted = 0;
  if (!ed) return true;
  if (desk()) stash();
  else if (unkept() && !confirm('Leave without saving the changes to this sound?')) return false;
  if (!desk()) dropDraft(ed.id);
  ed = null;
  (async () => {
    while (sending || keeping) await sleep(20);         // or it would open the sound again
    if (!ed) attempt(() => api('DELETE', 'edit'));
  })();
  return true;
}
