// Settings outside a block's four knobs, kept in the sound's state (orl_preset.h): the 4-tap
// delay's own taps, the delays' and reverbs' wet cuts, Kill Dry and ducking, the gate's key, the
// EQs' bands and cuts, the Freeze's motion and the Shimmer Plate's interval. Most of them are one
// per sound, not one per block; each EQ has its own bands and cuts. At the end what pedal firmware 1.4.1
// added: each block's output level and further settings, and two switches for the sound.

Object.assign(AT, {eqExt: 151, eqCut: 195, rev: 197, tone: 202, mark: 207, mtap: 208, duck: 266, motion: 267, eqOwn: 275, fxx: 695, vol: 697, ext: 711, dyn: 767});
const EQ_OWN = 35, STATE = 1151, CUT_SET = 0x40;   // each block's 32 bytes of bands, low cut, high cut, slopes
const LIB_MARK = 3;
const KILL_DRY = 1, GATE_KEY = 2, LO_SLOPE = 2, HI_SLOPE = 4;     // fx_tone flags: bits, and where the slopes start
const DIVQ = [0, 1, 0.75, 0.5, 1 / 3, 2, 0.25];                    // SYNC, in quarter notes

const eqModel = (st, b) => { const m = st[AT.fx + b * 6 + 1]; return !isAmp(b) && !isCab(b) && catOf(b, m) === 4 ? m & 7 : -1; };   // -1: not an EQ
const bandEq = (st, b) => eqModel(st, b) >= 4;                     // a graphic or parametric: it has bands
const ownBands = (st, b) => st.subarray(AT.eqOwn + b * EQ_OWN, AT.eqOwn + b * EQ_OWN + 32);     // 10 x {frequency, gain, Q}, level, flags
const ownCut = (st, b) => st.subarray(AT.eqOwn + b * EQ_OWN + 32, AT.eqOwn + (b + 1) * EQ_OWN);   // low, high, slopes | CUT_SET; not block 5's
const dynEq = (st, b) => !isAmp(b) && !isCab(b) && st[AT.fx + b * 6 + 1] === DYNEQ;
const dynBands = (st, b) => st.subarray(AT.dyn + b * 32, AT.dyn + b * 32 + 32);     // a Dynamic EQ's 4 x 8 (dyneq.js)
const DYN_USUAL = [31, 36, 64, 48, 97, 50, 61, 29, 65, 91, 64, 53, 70, 60, 49, 20, 98, 52, 64, 51, 78, 33, 44, 12, 46, 43, 64, 53, 80, 55, 57, 28];
const EQ_SLOTS = [0, 1, 2, 5, 6, 7, 8, 9, 10, 11];
// While a sound is edited each of its band EQs has its own copy of its bands. What is sent and saved is
// tidy (orl_eq_tidy): the first one's in the chain are the sound's, the others have theirs if they differ. A Dynamic EQ's
// bands are all zeros there when they are the usual ones.
function spreadEqs(old) {
  const st = new Uint8Array(STATE), ext = st.subarray(AT.eqExt, AT.eqExt + 32);
  st.set(old);
  for (const b of EQ_SLOTS) if (bandEq(st, b) && !(ownBands(st, b)[31] & VALID)) ownBands(st, b).set(ext[31] & VALID ? ext : eqStart('g10'));
  for (const b of EQ_SLOTS) if (dynEq(st, b) && !dynBands(st, b).some(Boolean)) dynBands(st, b).set(DYN_USUAL);
  return st;
}
function tidyEqs(old) {
  const st = old.slice(), ext = st.subarray(AT.eqExt, AT.eqExt + 32), first = [...st.subarray(AT.order, AT.order + 14)].find(b => bandEq(st, b));
  if (first !== undefined) ext.set(ownBands(st, first));
  for (let b = 0; b < 12; b++) {
    const own = ownBands(st, b), c = ownCut(st, b);
    if (!bandEq(st, b) || own.every((x, i) => x === ext[i])) own.fill(0);
    if (eqModel(st, b) < 0 || b === 5 || !(c[2] & CUT_SET) || (c[0] === 0 && c[1] === 127)) c.fill(0);
    const dyn = dynBands(st, b);
    if (!dynEq(st, b) || dyn.every((x, i) => x === DYN_USUAL[i])) dyn.fill(0);
    else if (!dyn.some(Boolean)) dyn[0] = 1;             // all of it off, which isn't the usual
  }
  st[AT.fxx] &= LOG_MIX | UNITY;
  st[AT.fxx + 1] &= 1;                      // the looper before the chain: no control for it here, kept as it came
  for (let b = 0; b < 14; b++) {
    if (st[AT.vol + b] === 64) st[AT.vol + b] = 0;
    if (!isAmp(b) && !isCab(b) && catOf(b, st[AT.fx + b * 6 + 1]) === 9) st[AT.ext + b * 4] = 0;      // a delay's own Kill Dry: here it is the sound's
    st.fill(0, AT.ext + b * 4 + further(b, st[AT.fx + b * 6 + 1]).length, AT.ext + b * 4 + 4);
  }
  return st;
}
// ---- pedal firmware 1.4.1 (OpenRig 1.6)

const LOG_MIX = 1, UNITY = 2;                // bits of the sound's switches
const has14 = () => pedalAtLeast(1, 4, 1), hasTwin = () => now.twin !== false;
// The two wideners, the Stereo Expander and the Attack Doubler (tone_widens): since 1.4.18
const widens = model => (kindIn(model) === 6 && subOf(model) > 4) || (kindIn(model) === 15 && subOf(model) === 7), hasWide = () => pedalAtLeast(1, 4, 18);
const isNew = model => { const cat = model >> 3, m = model & 7; return (cat === 7 && m > 5) || (cat === 12 && m > 1) || (cat === 13 && m > 2) || (cat === 15 && m > 0); };
const isLofi = model => (model >> 3 & 15) === 15 && (model & 7) === 3;
// An effect's settings beyond its four knobs: [name, what 0 stands for, how to show it or the choices, hover]. A row of
// choices stores 0, 1, 2...; a slider whose 0 stands for something else starts at 1.
const SHAPE = [['Shape', 64, v => v < 43 ? 'Triangle' : v < 85 ? 'Sine' : 'Square', 'The shape of the tremolo\'s movement, from triangle through sine to square']];
const NEWER = [1, 4, 4];                      // settings with this at the end came with that pedal firmware
const BODY = [['Body chamber', 64, v => percent(v), 'How big the guitar\'s body sounds'],
  ['Pick attack', 64, v => Math.round((v - 1) * 200 / 126) + '%', 'How much the pick\'s snap is brought out', NEWER]];
const REV_MOD = [['Modulation', 0, v => v ? Math.round((v - 1) * 100 / 126) + '%' : 'Usual', 'How much the reverb\'s tail moves', NEWER]];
// The Pickup: the pedal counts what it becomes on from the Soapbar (MORE in rig_ctl.c)
const PICKUPS = ['S-Type SC', 'Hot S-Type', 'T-Type SC', 'JM-Type SC', 'Stacked SC', 'Soapbar', 'Hot Soapbar', 'Vintage HB', 'Modern HB', 'Hot HB', 'Ceramic HB', 'Active HB',
  'FT-Type HB', 'Mini HB', 'FB-Type HB', 'WR-Type HB'];
const FURTHER = {
  '11/6': [['Your pickup', 0, PICKUPS, 'The pickup you play. SC is a single coil, HB a humbucker'],
    ['Becomes', 0, [...PICKUPS.slice(5), ...PICKUPS.slice(0, 5)], 'The pickup it is made to sound like. Soapbar is a P-90']],
  '1/2': [['Max reduction', 0, v => v ? Math.round((v - 1) * 54 / 126 - 60) + ' dB' : 'No limit', 'The most it turns down: less makes for a smoother decay', NEWER]],
  '9/8': [null, ['Mod rate', 45, v => (0.1 * 100 ** ((v - 1) / 126)).toFixed(v < 65 ? 2 : 1) + ' Hz', 'How fast Mod Depth sways the two echoes'],
    ['Saturation', 39, v => Math.round((v - 1) * 100 / 126) + '%', 'Presses loud notes together and darkens the echoes, as tape does'],
    ['Spacing', 0, ['3/4', '2/3', '1/2', 'Golden'], 'Where the first echo falls before the second, which is at the delay time. Golden is 0.618']],
  '10/2': REV_MOD, '10/5': REV_MOD, '10/6': REV_MOD, '10/7': REV_MOD,
  '7/3': SHAPE, '7/4': SHAPE,
  '7/6': [['Attack', 64, v => percent(v), 'How hard each slice starts and stops: low is smooth, high is sharp']],
  '8/6': [['Voice 2', 0, ['Off', ...HARMONY], 'A second harmony in the same key and scale. Both voices follow the guitar itself, not each other'],
    ['Balance', 64, v => v === 64 ? 'equal' : v < 64 ? 'voice 2 at ' + Math.round((v - 1) * 100 / 63) + '%' : 'voice 1 at ' + Math.round((127 - v) * 100 / 63) + '%',
      'The two voices against each other: both at full level in the middle'],
    ['Spread', 0, v => percent(v), '0% keeps both voices in the centre, 100% puts voice 1 left and voice 2 right']],
  '12/2': [['Curve', 0, ['Violin', 'Straight', 'S-curve'], 'How the note swells in']],
  '12/3': [['Grab', 0, ['Every attack', 'Always, slipping', 'While Freeze is held'], 'When it catches a piece of what you play']],
  '13/3': [['Clock jitter', 0, v => percent(v), 'Unsteadiness of the converter: more grit']],
  '13/4': [['Hiss and crackle', 0, v => percent(v), ''], ['Tape', 0, ['Studio', 'Warm cassette', 'Worn VHS'], 'What the tape and the machine are like']],
  '13/5': [['What sags', 0, ['Voltage', 'Filter', 'Fuzz and gate'], 'What a hard note pulls down'],
    ['Volume collapse', 77, v => Math.round((v - 1) * 100 / 126) + '%', 'How far a hard note drops the volume too', NEWER]],
  '15/1': [['Bigness', 64, v => percent(v), 'The size of the space']],
  '15/2': [['Voicing', 0, ['kCyberCity Neon', 'kRockstar Hall'], '']],
  '15/3': [['Pitch interval', 64, v => { const st = Math.round((v - 64) * 12 / 63); return (st > 0 ? '+' : '') + st + ' st'; }, 'How far the Pitch glitches jump'],
    ['Degradation', 0, v => percent(v), 'Flutter and lost bits in the repeats']],
  '15/4': [['Pre-delay', 0, v => Math.floor(v * 120 / 127) + ' ms', 'How long until the reverb starts']],
  '15/5': [['Chord', 0, ['Fifths', 'Major', 'Minor', 'Sus4', 'Octaves', 'Whole tones', 'Sitar'], 'What the strings are tuned to, from the root note. Sitar is another effect: your own string as an electric sitar'],
    ['Key', 0, ['C', 'C#', 'D', 'D#', 'E', 'F', 'F#', 'G', 'G#', 'A', 'A#', 'B'], 'What the strings that ring along with the sitar are tuned to. Heard with Strings up']],
  '15/6': [['Loop', 0, ['Warm tape', 'Inverted, hollow', 'Resonant chaos'], 'What the sound goes through on each pass']],
};
// The String Resonator with its chord at Sitar has other knobs (SITAR in rig_ctl.c)
const RESONATOR = 15 << 3 | 5, SITAR = ['Electric Sitar', 'Sitar', [['Buzz', 64], ['Strings', 0], ['Tone', 64], ['Mix', 127]]];
const isSitar = (model, ext) => model === RESONATOR && ext === 6, sitarAt = b => isSitar(fx(b)[1], ed.st[AT.ext + b * 4]);
const PICKUP = 11 << 3 | 6, HARMONIZER = 8 << 3 | 6, EXPANDER = 6 << 3 | 7;
function further(b, model) {
  if (isAmp(b) || isCab(b)) return [];
  const cat = catOf(b, model);
  return cat === 11 && subOf(model) !== 6 ? BODY : FURTHER[cat + '/' + subOf(model)] || [];
}
function from1(slide) { slide.querySelector('input').min = 1; return slide; }
function furtherRows(b) {
  const cat = catOf(b, fx(b)[1]), m = subOf(fx(b)[1]), model = typeOf(cat, m), at = AT.ext + b * 4, fresh = isNew(model), twin = model === TWIN, ok = has14(), ok4 = pedalAtLeast(...NEWER), lost = [], lost4 = [];
  const oneVoice = model === HARMONIZER && !ed.st[at];
  const rows = further(b, fx(b)[1]).map((what, i) => {
    if (!what) return null;                                  // the pedal keeps something here that has its control elsewhere
    const [name, usual, show, hover, since] = what;
    if (oneVoice && i) return null;                          // Balance and Spread: only with a second voice
    if (model === RESONATOR && i && !sitarAt(b)) return null;
    if (!(since ? ok4 : ok || fresh || twin)) {                      // an older pedal: only what is set already
      if (!ed.st[at + i]) return null;
      (since ? lost4 : lost).push(name);
    }
    const set = v => {
      const was = sitarAt(b);
      ed.st[at + i] = v;
      if (sitarAt(b) !== was) fx(b).set((was ? EFFECTS[15][1][5] : SITAR)[2].map(p => p[1]), 2);
    };
    const row = Array.isArray(show) ? choice(name, show.map((t, v) => [v, t, hover]), ed.st[at + i], v => change(() => set(v))) : slider(name, ed.st[at + i] || usual, show, set);
    if (hover) row.title = hover;
    return movable(usual ? from1(row) : row, b, 5 + i);
  });
  if (model === HARMONIZER && !oneVoice) rows.push(h('p', {}, 'Voice 2 needs pedal firmware that has it (a test build for now). Any other plays voice 1 alone.'));
  if (sitarAt(b)) rows.push(h('p', {}, 'Sitar needs pedal firmware that has it (a test build for now). Any other plays the strings in fifths.'));
  if (model === PICKUP) rows.push(h('p', {}, 'Put it first, or right after the gate. It needs pedal firmware that has it (a test build for now): any other plays an acoustic guitar body instead.'));
  const flag = (bit, name, hover) => {
    if (!ok && !(ed.st[AT.fxx] & bit)) return;
    if (!ok) lost.push(name);
    const row = check(name, !!(ed.st[AT.fxx] & bit), on => { ed.st[AT.fxx] = ed.st[AT.fxx] & ~bit | (on ? bit : 0); });
    row.title = hover;
    rows.push(row);
  };
  if (cat === 9 || cat === 10 || (cat === 15 && m >= 1 && m <= 4)) {
    flag(LOG_MIX, 'Fine Mix (log taper)', 'Mix goes up like a volume knob, with much finer steps at the low end. The same number is quieter than without it. One switch for every delay and reverb in this sound');
  }
  if (cat === 3 || (cat === 13 && m < 3)) {
    flag(UNITY, 'Unity level', 'Level (or Volume) at half gives back about the loudness that came in. One switch for every drive and boost in this sound');
  }
  if (ok || ed.st[AT.vol + b]) {
    if (!ok) lost.push('Output level');
    const row = slider('Output level', ed.st[AT.vol + b] || 64, outDb, v => { ed.st[AT.vol + b] = v === 64 ? 0 : v; });
    row.title = 'This block\'s level while it is on, -18 to +12 dB: to match it with the sound when it is off';
    rows.push(movable(from1(row), b, 9));
  }
  if (twin && !hasTwin()) rows.unshift(h('p', {className: 'warn'}, `The pedal has firmware ${now.pedal}, which has no Twin Echo: it plays this as a Modulated Delay until it gets 1.4.16 or later (OpenRig 1.6.2).`));
  if (model === EXPANDER) rows.push(h('p', {}, 'It widens the stereo that is there already: put it after a stereo delay, reverb or chorus, or after two amps. A sound that is the same left and right only gets a little quieter.'));
  else if (cat === 6 && m > 4) rows.push(h('p', {}, 'It makes a mono sound wide with a very short delay on one side. Put it after the amps: they take left and right together.'));
  if (widens(model) && !hasWide()) rows.unshift(h('p', {className: 'warn'}, `The pedal has firmware ${now.pedal}: it leaves this effect out until it gets 1.4.18 or later (OpenRig 1.6.3).`));
  else if (!ok && fresh) rows.unshift(h('p', {className: 'warn'}, `The pedal has firmware ${now.pedal}: it leaves this effect out until it gets 1.4.1 or later (OpenRig 1.6).`));
  if (lost.length) rows.push(h('p', {className: 'warn'}, `The pedal has firmware ${now.pedal}: until it gets 1.4.1 or later (OpenRig 1.6) it plays this without ${lost.join(', ')}.`));
  if (lost4.length) rows.push(h('p', {className: 'warn'}, `The pedal has firmware ${now.pedal}: until it gets 1.4.4 or later it plays this without ${lost4.join(', ')}.`));
  return rows.filter(Boolean);
}
const outDb = v => v === 64 ? '0 dB' : signed((v - 64) * (v < 64 ? 18 : 12) / 63, 1) + ' dB';

function libLayout(st) {                     // orl_lib_layout: a sound kept before 3.9 (mark 2) or 3.7
  if (st[AT.mark] !== LIB_MARK) {
    if (st[AT.mark] !== 2) st[AT.duck] = st[AT.motion] = 0;
    st[AT.rev] = 0;
    st[AT.mark] = LIB_MARK;
  }
  return spreadEqs(st);
}

// "1.3.68" < "1.3.71"; true while the pedal isn't connected (then we can't know)
const pedalAtLeast = (...v) => { const p = (now.pedal || '').split('.').map(Number); return p.length !== 3 || p.reduce((r, x, i) => r || x - v[i], 0) >= 0; };
const fixLayout = s => s && {...s, st: hex(tidyEqs(libLayout(unhex(s.st))))};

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
  const cat = kindIn(model), m = subOf(model);
  ed.st.fill(0, AT.ext + b * 4, AT.ext + b * 4 + 4);
  if (model === DYNEQ) dynBands(ed.st, b).set(DYN_USUAL); else dynBands(ed.st, b).fill(0);
  if (cat !== 4) ed.st.fill(0, AT.eqOwn + b * EQ_OWN, AT.eqOwn + (b + 1) * EQ_OWN);
  else if (m >= 4 && untouched(b)) {
    const s = eqStart(START[m]), e = eqExt(b);
    e.set([...s.slice(0, 30), e[31] & VALID ? e[30] : s[30], s[31]]);
  }
  if (!(cat === 9 && m === 6) && unitOf(b) >= 0) clearUnit(unitOf(b));
}

const extras = b => isAmp(b) || isCab(b) ? [] : [...kindExtras(b), ...furtherRows(b)];
function kindExtras(b) {
  const cat = catOf(b, fx(b)[1]);
  if (cat === 9) return delayExtras(b);
  if (cat === 10) return reverbExtras(b);
  if (cat === 1) return [choice('Opens on', [[0, 'What reaches it', 'The level right where the gate sits in the chain'],
    [GATE_KEY, 'Guitar in', 'The clean guitar input, before the chain (gating after the amp, like a 4-cable rig)']],
  ed.st[toneAt(4)] & GATE_KEY, v => change(() => { ed.st[toneAt(4)] = ed.st[toneAt(4)] & ~GATE_KEY | v; }))];
  if (cat === 4) return eqExtras(b);
  if (fx(b)[1] === DYNEQ) return dynExtras(b);
  if (cat === 12 && (fx(b)[1] & 7) < 2) return [freezeMotion(b)];
  return [];
}

function delayExtras(b) {
  const two = effectBlocks(9).length > 1, st = () => ed.st;
  return [
    (fx(b)[1] & 7) === 6 && taps(b),
    movable(slider('Wet low cut', ed.st[toneAt(0)], wetLow, v => { st()[toneAt(0)] = v; }), b, 11),
    movable(slider('Wet high cut', ed.st[toneAt(1)], wetHigh, v => { st()[toneAt(1)] = v; }), b, 12),
    movable(slider('Ducking', ed.st[AT.duck], v => v ? percent(v) : 'off', v => { st()[AT.duck] = v; }), b, 13),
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
    movable(slider('Wet low cut', ed.st[toneAt(2)], wetLow, v => { st()[toneAt(2)] = v; }), b, 11),
    movable(slider('Wet high cut', ed.st[toneAt(3)], wetHigh, v => { st()[toneAt(3)] = v; }), b, 12),
    two && h('p', {}, shimmer ? 'The interval and the wet cuts are one setting for both reverbs in this sound.'
      : 'The wet cuts are one setting for both reverbs in this sound.')].filter(Boolean);
}

const MOTION_25 = 33;                        // 1..127 = 0..100%; 0, the pedal's default, plays 25%
const motionText = x => Math.round((x - 1) * 100 / 126) + '%';
function freezeMotion(b) {
  const v = ed.st[AT.motion] || MOTION_25;
  const r = range('Motion', v, motionText, x => change(() => { ed.st[AT.motion] = x; }, 'Motion'), () => { ed.gesture = null; });
  r.querySelector('input').min = 1;
  r.title = 'How much the frozen chord moves: low is still, high a chorus-like swirl';
  return movable(r, b, 15);
}

// ---- EQ: each block has its own bands and cuts

const LOW_SHELF = 1, HIGH_SHELF = 2, PARAM5 = 4, VALID = 0x40;
const ISO = [31.25, 62.5, 125, 250, 500, 1000, 2000, 4000, 8000, 16000], MESA = [80, 240, 750, 2200, 6600];
const START = {4: 'p3', 5: 'g10', 6: 'p10', 7: 'mesa'};
const freqCc = f => clamp(Math.round(Math.log10(f / 20) / 3 * 127), 0, 127);
const eqExt = b => ownBands(ed.st, b);
function eqStart(panel) {                    // settings::eq_start
  const e = [...[8, 21, 34, 46, 59, 72, 85, 97, 110, 123].flatMap(f => [f, 64, 50]), 64, VALID];
  const set = (hzs, qs) => hzs.forEach((f, i) => e.splice(i * 3, 3, freqCc(f), 64, qs[i]));
  if (panel === 'p3') { set([120, 800, 4000], [24, 38, 24]); e[31] |= LOW_SHELF | HIGH_SHELF; }
  if (panel === 'p5') { set([80, 250, 800, 2400, 6500], [24, 42, 42, 42, 24]); e[31] |= LOW_SHELF | HIGH_SHELF | PARAM5; }
  if (panel === 'mesa') set(MESA, [50, 50, 50, 50, 50]);
  return e;
}
const sameBands = (a, s) => a.slice(0, 30).every((x, i) => x === s[i]);
const untouched = b => { const e = eqExt(b); return !(e[31] & VALID) || ['p3', 'p5', 'g10', 'mesa'].some(p => sameBands(e, eqStart(p))) || [...Array(10).keys()].every(i => e[i * 3 + 1] === 64); };
function panelOf(b) {
  const m = fx(b)[1] & 7, five = eqExt(b)[31] & PARAM5;
  return m === 4 ? 'p3' : m === 5 ? 'g10' : m === 6 ? (five ? 'p5' : 'p10') : m === 7 ? (five ? 'p5' : 'mesa') : '';
}
function setFive(b, five) {                     // eq::set_param5: bands still at one layout's start move to the other's
  fiveBands(eqExt(b), five);
}
function fiveBands(e, five) {
  const [from, to] = five ? ['p10', 'p5'] : ['p5', 'p10'];
  if (sameBands(e, eqStart(from))) { const s = eqStart(to); e.set(s.slice(0, 30)); e[31] = s[31]; }
  e[31] = five ? e[31] | PARAM5 : e[31] & ~PARAM5;
}

// The EQ page, laid out as in OpenRig: the voicings as buttons, the curve the pedal plays (worked out
// as fx.c does: eq_ext_update_coeffs' RBJ biquads, the tone stacks' crossovers, the cuts), handles to
// drag on a parametric's bands with the mouse wheel for Q, and upright sliders for a graphic's bands.

const VOICINGS = [['Tone stacks', [0, 1, 2, 3]], ['Multi-band', [4, 5, 6, 7]]];
const BAND_HUE = ['#ff9d6a', '#f5b041', '#e6d84e', '#b8e05a', '#5fcf80', '#45d0c5', '#6aa5ff', '#9b8cff', '#e58fd0', '#ff7373'];
const RATE = 48000, DB_SPAN = 15, GRID_HZ = [50, 100, 250, 500, 1000, 2000, 4000, 8000, 16000];
const BAND_N = {p3: 3, p5: 5, p10: 10, g10: 10, mesa: 5};
const ccDb = v => v === 64 ? 0 : (v - 64) * 12 / (v < 64 ? 64 : 63);     // eq_cc_to_db
const dbCc = d => clamp(Math.round(64 + d * (d < 0 ? 64 : 63) / 12), 0, 127);
const bandHz = v => 20 * 1000 ** (v / 127), bandQ = v => 0.4 * 25 ** (v / 127);
const gainText = v => v === 64 ? '0.0' : (ccDb(v) > 0 ? '+' : '') + ccDb(v).toFixed(1);
const shortHz = f => f >= 1000 ? f / 1000 + 'k' : String(Math.floor(f));
let eqSel = 0, eqDrags = 0, eqBoxes = [], wheelTimer;
function eqLive() {                          // after a change made while a slider moves: the curves follow it
  eqBoxes = eqBoxes.filter(x => x.box.isConnected);
  for (const x of eqBoxes) x.paint(false);
}

// ---- the live spectrum of the EQ's input and output, as OpenRig shows it (eq_spectrum.rs): the pedal
// analyses the block (1.3.54 and later) and sends 64 bands from 20 Hz to 20 kHz about 25 times a second
// while asked; the controller keeps the highest since the page last asked. Levels rise at once and fall
// at 36 dB a second, on their own scale: 0 to -84 dBFS.

const SPEC_BANDS = 64, SPEC_TOP = 0, SPEC_BOTTOM = -84, SPEC_FALL = 36, SPEC_MS = 100;
const SHOWS = [['off', 'Off'], ['in', 'Input'], ['out', 'Output'], ['both', 'Both']];
let specShow = localStorage.getItem('spectrum') || 'both';
const spec = {block: -1, at: -1, t: 0, lv: [new Float32Array(SPEC_BANDS).fill(-120), new Float32Array(SPEC_BANDS).fill(-120)]};
const specHz = k => 20 * 1000 ** ((k + 0.5) / SPEC_BANDS);
function takeSpectrum(m) {
  const t = performance.now(), fall = SPEC_FALL * Math.min(1, (t - spec.t) / 1000);
  spec.t = t;
  [m.in, m.out].forEach((hexed, side) => {
    const lv = spec.lv[side];
    for (let k = 0; k < SPEC_BANDS; k++) {
      const v = m.f ? parseInt(hexed.substr(k * 2, 2), 16) : 0;
      lv[k] = Math.max(v ? v * 96 / 127 - 96 : -120, lv[k] - fall);
    }
  });
}
// The EQ that wants the pedal's analyser: one shows, is seen, and its sound plays. The level column's
// loudness (desk.js) uses the same analyser, so it waits meanwhile.
function eqSpectrumBox() {
  eqBoxes = eqBoxes.filter(x => x.box.isConnected);
  const box = eqBoxes.find(x => x.box.offsetParent);
  return box && box.shows() !== 'off' && key && lib && !covered && !document.hidden && editing() && box.src.live() && box.src.block() >= 0 ? box : null;
}
async function watchSpectrum() {
  const box = eqSpectrumBox(), t = performance.now(), run = !!box, b = box && box.src.block();
  let wait = 250;
  if (run) {
    try {
      if (spec.block !== b) { spec.block = b; spec.at = -1; spec.lv.forEach(x => x.fill(-120)); }
      const m = await api('GET', `spectrum?block=${b}&since=${spec.at < 0 ? 4294967295 : spec.at}`);
      spec.at = m.n;
      if (spec.block === b) { takeSpectrum(m); box.spec(); }
      wait = Math.max(20, SPEC_MS - (performance.now() - t));
    } catch { wait = 2000; }
  } else if (spec.block >= 0) {
    spec.block = spec.at = -1;
    spec.lv.forEach(x => x.fill(-120));
    for (const x of eqBoxes) x.spec();
  }
  setTimeout(watchSpectrum, wait);
}
setTimeout(watchSpectrum, 500);

function specShapes(b, show, X, left, right, top, bottom) {     // block b's, for a graph. Input: a dim fill; output: a line
  const y = d => top + (SPEC_TOP - clamp(d, SPEC_BOTTOM, SPEC_TOP)) / (SPEC_TOP - SPEC_BOTTOM) * (bottom - top);
  const pts = lv => [...lv].map((d, k) => `${X(specHz(k)).toFixed(1)},${y(d).toFixed(1)}`).join('L');
  if (spec.block !== b || !spec.lv.some(lv => lv.some(d => d > SPEC_BOTTOM))) return [];
  return [
    (show === 'in' || show === 'both') && svgEl('path', {d: `M${left},${bottom}L${pts(spec.lv[0])}L${right},${bottom}Z`, fill: 'rgba(169,179,191,.16)', class: 'spec-in'}),
    (show === 'out' || show === 'both') && svgEl('path', {d: 'M' + pts(spec.lv[1]), fill: 'none', stroke: '#8fd3ff', 'stroke-opacity': 0.75, 'stroke-width': 1.5, class: 'spec-out'}),
  ].filter(Boolean);
}
function spectrumRow(show, set) {            // show(): 'off', 'in', 'out' or 'both'; set(v) keeps and draws it
  const row = () => choice('Live spectrum', SHOWS.map(([v, t]) => [v, t, v === 'off' ? 'No spectrum'
    : `What the pedal hears ${v === 'in' ? 'going into' : v === 'out' ? 'coming out of' : 'going into (grey) and coming out of (blue)'} this EQ, while you play`]),
  show(), v => { set(v); const x = row(); shown.replaceWith(x); shown = x; });
  let shown = row();
  return shown;
}

// ---- the curve: each filter as [b0, b1, b2, a0, a1, a2], its level at w (radians a sample) in dB

function biquadDb(c, w) {
  const c1 = Math.cos(w), s1 = Math.sin(w), c2 = Math.cos(2 * w), s2 = Math.sin(2 * w);
  const n = (c[0] + c[1] * c1 + c[2] * c2) ** 2 + (c[1] * s1 + c[2] * s2) ** 2;
  const d = (c[3] + c[4] * c1 + c[5] * c2) ** 2 + (c[4] * s1 + c[5] * s2) ** 2;
  return 10 * Math.log10(n / d);
}
function bandFilter({f, q, gain, kind}) {    // 0 bell, 1 low shelf, 2 high shelf
  if (Math.abs(gain) < 0.05) return null;
  const A = 10 ** (gain / 40), w0 = 2 * Math.PI * clamp(f, 20, 21000) / RATE, cs = Math.cos(w0);
  const al = Math.sin(w0) / (2 * clamp(q, 0.4, 10)), be = 2 * Math.sqrt(A) * al;
  if (kind === 1) return [A * ((A + 1) - (A - 1) * cs + be), 2 * A * ((A - 1) - (A + 1) * cs), A * ((A + 1) - (A - 1) * cs - be),
    (A + 1) + (A - 1) * cs + be, -2 * ((A - 1) + (A + 1) * cs), (A + 1) + (A - 1) * cs - be];
  if (kind === 2) return [A * ((A + 1) + (A - 1) * cs + be), -2 * A * ((A - 1) + (A + 1) * cs), A * ((A + 1) + (A - 1) * cs - be),
    (A + 1) - (A - 1) * cs + be, 2 * ((A - 1) - (A + 1) * cs), (A + 1) - (A - 1) * cs - be];
  return [1 + al * A, -2 * cs, 1 - al * A, 1 + al / A, -2 * cs, 1 - al / A];
}
function bandsOf(src) {                      // the bands as the pedal plays them
  const e = src.ext(), panel = src.panel, n = BAND_N[panel], geq = panel === 'g10' || panel === 'mesa';
  return [...Array(n).keys()].map(i => {
    const [fc, gc, qc] = [e[i * 3], e[i * 3 + 1], e[i * 3 + 2]];
    const kind = geq ? 0 : i === 0 && e[31] & LOW_SHELF ? 1 : i === n - 1 && e[31] & HIGH_SHELF ? 2 : 0;
    return {f: panel === 'mesa' ? MESA[i] : geq ? ISO[i] : bandHz(fc), gain: ccDb(gc), q: geq ? 1.414 : bandQ(qc), kind, edge: !geq && (i === 0 ? LOW_SHELF : i === n - 1 ? HIGH_SHELF : 0)};
  });
}
function cutFilters([lo, hi, loSlope, hiSlope]) {   // cut_design_pair
  const out = [];
  const first = (f0, hp) => {
    const w = 2 * Math.PI * f0 / RATE, k = Math.sin(w) / (1 + Math.cos(w)), inv = 1 / (1 + k);
    return [hp ? inv : k * inv, hp ? -inv : k * inv, 0, 1, (k - 1) * inv, 0];
  };
  const second = (f0, hp, q) => {
    const w = 2 * Math.PI * f0 / RATE, c = Math.cos(w), al = Math.sin(w) / (2 * q), inv = 1 / (1 + al), k = hp ? 1 + c : 1 - c;
    return [0.5 * k * inv, (hp ? -k : k) * inv, 0.5 * k * inv, 1, -2 * c * inv, (1 - al) * inv];
  };
  const pair = (f0, hp, slope) => slope === 1 ? [first(f0, hp)] : slope === 2 ? [second(f0, hp, 1), first(f0, hp)]
    : slope === 3 ? [second(f0, hp, 0.5411961), second(f0, hp, 1.306563)] : [second(f0, hp, Math.SQRT1_2)];
  if (lo) out.push(...pair(20 * 30 ** (lo / 127), true, loSlope));
  if (hi < 127) out.push(...pair(1500 * (20000 / 1500) ** (hi / 126), false, hiSlope));
  return out;
}
function stackDb(b, w) {                     // fx_process_eq's tone stacks: one-pole crossovers, presence after
  const m = fx(b)[1] & 7, p = fx(b), curve = v => { const n = v / 127; return n <= 0.5 ? 0.25 + n * 1.5 : 1 + (n - 0.5) * 3; };
  const [cl, ch, cp] = [[0.0233, 0.28, 0.45], [0.016, 0.22, 0.5], [0.032, 0.32, 0.4], [0.045, 0.36, 0.55]][m];
  const gb = curve(p[2]), gm = curve(p[3]) * (m === 1 ? 0.72 : m === 2 ? 1.15 : 1), gt = curve(p[4]), gp = 0.5 + p[5] * 1.5 / 127;
  const lp = c => { const re = 1 - (1 - c) * Math.cos(w), im = (1 - c) * Math.sin(w), d = re * re + im * im; return [c * re / d, -c * im / d]; };
  const [lr, li] = lp(cl), [hr, hi] = lp(ch), [pr, pi] = lp(cp);
  const yr = lr * gb + (hr - lr) * gm + (1 - hr) * gt, yi = li * gb + (hi - li) * gm - hi * gt;
  const kr = pr + (1 - pr) * gp, ki = pi - pi * gp;                     // pr + (1 - pr) * presence
  return 10 * Math.log10((yr * kr - yi * ki) ** 2 + (yr * ki + yi * kr) ** 2);
}
function response(src) {                     // frequency -> dB, for the whole block
  const panel = src.panel, parts = src.cuts() ? cutFilters(src.cuts()) : [];
  let flat = 0;
  if (panel) { parts.push(...bandsOf(src).map(bandFilter).filter(Boolean)); flat = ccDb(src.ext()[30]); }
  return f => { const w = 2 * Math.PI * f / RATE; return flat + parts.reduce((s, c) => s + biquadDb(c, w), 0) + (panel ? 0 : src.stack(w)); };
}

// An EQ the page shows: an EQ block of the sound being edited (soundEq), or the master EQ (desk.js).
//   panel: 'p3', 'p5', 'p10', 'g10', 'mesa', or '' for a tone stack (stack(w): its dB at w)
//   ext(): its bands as the pedal plays them: 10 x {frequency, gain, Q}, level, flags. own(): the same, to change
//   edit(f, gesture): makes change f and lets it be heard; done(): a slider or a drag let go; gesture(): the one going on
//   cuts(): [low cut, high cut, low slope, high slope] or null; setCut(i, v) changes one of them
//   tag(row, field): a slider an expression pedal can have (moves.js); not the master EQ's
//   block(): the block the pedal plays it in (its spectrum), -1 = none; live(): it is heard now
const CUTS_MAX = 3, isCutting = b => { const c = ownCut(ed.st, b); return !!(c[2] & CUT_SET) && (c[0] !== 0 || c[1] !== 127); };
function soundEq(b) {
  const flags = () => ed.st[toneAt(4)], bands = () => eqExt(b);
  const cutOf = c => c[2] & CUT_SET ? [c[0], c[1], c[2] & 3, c[2] >> 2 & 3] : [0, 127, 0, 0];
  return {panel: panelOf(b), ext: bands, own: bands, edit: change, done: () => { if (ed) ed.gesture = null; }, gesture: () => ed && ed.gesture,
    cuts: () => b === 5 ? [ed.st[AT.eqCut], ed.st[AT.eqCut + 1], flags() >> LO_SLOPE & 3, flags() >> HI_SLOPE & 3] : cutOf(ownCut(ed.st, b)),
    setCut: (i, v) => {
      if (b !== 5) {
        const c = cutOf(ownCut(ed.st, b)), others = effectBlocks(4).filter(o => o !== b && o !== 5 && isCutting(o)).length;
        c[i] = v;
        if (others >= CUTS_MAX && (c[0] !== 0 || c[1] !== 127)) return toast(`The pedal keeps low and high cuts for ${CUTS_MAX} EQs besides the one a new sound has`, 8000);
        ownCut(ed.st, b).set([c[0], c[1], c[2] | c[3] << 2 | CUT_SET]);
      } else if (i < 2) ed.st[AT.eqCut + i] = v;
      else { const at = i === 2 ? LO_SLOPE : HI_SLOPE; ed.st[toneAt(4)] = flags() & ~(3 << at) | v << at; }
    },
    stack: w => stackDb(b, w), block: () => b, live: () => ed.hear, tag: (row, field) => movable(row, b, field)};
}
const eqSlider = (src, title, value, show, set) => range(title, value, show, v => src.edit(() => set(v), title), () => src.done());
const tagged = (src, row, field) => src.tag ? src.tag(row, field) : row;
const SLOPES = [[1, '6 dB/oct'], [0, '12 dB/oct'], [2, '18 dB/oct'], [3, '24 dB/oct']];
function cutRows(src) {                      // the low and high cut, each with its slope
  const c = src.cuts(), slope = (i, title) => h('label', {}, title,
    select(SLOPES.map(([v, t]) => opt(v, t)), c[i], v => src.edit(() => src.setCut(i, +v)), title));
  return [tagged(src, eqSlider(src, 'Low cut', c[0], eqLow, v => src.setCut(0, v)), 20), slope(2, 'Low cut slope'),
    tagged(src, eqSlider(src, 'High cut', c[1], eqHigh, v => src.setCut(1, v)), 21), slope(3, 'High cut slope')];
}

// ---- the page

function eqTop(b) {                          // above the knobs: the voicing, the bands, the curve
  if (isAmp(b) || isCab(b) || catOf(b, fx(b)[1]) !== 4) return [];
  const m = fx(b)[1] & 7, panel = panelOf(b);
  const voicing = ([t, list]) => { const c = choice(t, list.map(x => [x, EFFECTS[4][1][x][0]]), m, v => setType(b, 4 << 3 | v)); c.classList.add('voicing'); return c; };
  return [...VOICINGS.map(voicing),
    m === 6 && choice('Bands', [[5, '5-Band'], [10, '10-Band']], panel === 'p5' ? 5 : 10, v => change(() => setFive(b, v === 5))),
    eqGraph(soundEq(b))].filter(Boolean);
}

function eqExtras(b) {
  const out = [], panel = panelOf(b);
  if (panel) {
    out.push(movable(slider('EQ level', eqExt(b)[30], signedDb, v => { eqExt(b)[30] = v; }), b, 62),
      h('div', {className: 'row'}, btn('Flat all', () => change(() => { const e = eqExt(b); for (let i = 0; i < 10; i++) e[i * 3 + 1] = 64; e[30] = 64; }),
        '', 'Every band and the EQ level to 0 dB')));
    const others = effectBlocks(4).filter(o => o !== b && bandEq(ed.st, o));
    if (others.some(o => eqExt(o).some((x, i) => x !== eqExt(b)[i])) && !pedalAtLeast(1, 3, 77)) {
      out.push(h('p', {className: 'warn'}, `The pedal has firmware ${now.pedal}: until it gets 1.3.77 or later (OpenRig 1.5.20) it plays the bands of one EQ in all of this sound's EQs, the first in the chain that is on. Each one's own are kept.`));
    }
  }
  out.push(...cutRows(soundEq(b)));
  if (b !== 5 && isCutting(b) && !pedalAtLeast(1, 3, 68)) {
    out.push(h('p', {className: 'warn'}, `The pedal has firmware ${now.pedal}: it plays these cuts only from 1.3.68 on (OpenRig 1.5.11).`));
  }
  return out;
}

function eqGraph(src) {
  const panel = src.panel, param = panel === 'p3' || panel === 'p5' || panel === 'p10', n = BAND_N[panel] || 0;
  const svg = svgEl('svg', {role: 'img', class: param ? 'param' : '', 'aria-label': param
    ? 'The EQ curve: drag a band sideways for its frequency, up or down for its gain. The mouse wheel over a band sets its width (Q)' : 'The EQ curve'});
  const picker = h('div', {className: 'row wrap picker'}), rows = h('div', {className: 'eqrows'});
  const H = 180, L = 34, R = 8, TOP = 8, BOT = H - 20;
  let W = 800, drag = null, lastDown = {};
  const specG = svgEl('g', {'aria-hidden': 'true'});
  const X = f => L + Math.log(f / 20) / Math.log(1000) * (W - L - R), F = x => 20 * 1000 ** clamp((x - L) / (W - L - R), 0, 1);
  const Y = d => TOP + (DB_SPAN - clamp(d, -DB_SPAN, DB_SPAN)) / (2 * DB_SPAN) * (BOT - TOP), D = y => DB_SPAN - (y - TOP) / (BOT - TOP) * 2 * DB_SPAN;
  eqSel = Math.min(eqSel, Math.max(n - 1, 0));

  const curvePath = f => { let d = ''; for (let x = L; x <= W - R + 1; x += 2) d += (d ? 'L' : 'M') + x.toFixed(1) + ',' + Y(f(F(x))).toFixed(1); return d; };
  function draw() {
    svg.setAttribute('viewBox', `0 0 ${W} ${H}`);
    const kids = [];
    for (const d of [12, 6, 0, -6, -12]) {
      kids.push(svgEl('line', {x1: L, x2: W - R, y1: Y(d), y2: Y(d), stroke: d ? '#20262e' : '#3a434f'}));
      if (d % 12 === 0) kids.push(svgEl('text', {x: L - 5, y: Y(d) + 4, 'text-anchor': 'end'}, d ? (d > 0 ? '+' : '') + d : '0 dB'));
    }
    for (const f of GRID_HZ) kids.push(svgEl('line', {x1: X(f), x2: X(f), y1: TOP, y2: BOT, stroke: '#20262e'}),
      svgEl('text', {x: X(f), y: H - 5, 'text-anchor': 'middle'}, shortHz(f)));
    kids.push(specG);
    const line = curvePath(response(src));
    kids.push(svgEl('path', {d: `${line}L${W - R},${Y(0)}L${L},${Y(0)}Z`, fill: 'rgba(95,207,128,.20)'}),
      svgEl('path', {d: line, fill: 'none', stroke: '#5fcf80', 'stroke-width': 2}));
    if (param) {
      const bands = bandsOf(src), sel = bands[eqSel], own = bandFilter(sel);
      if (own) kids.push(svgEl('path', {d: curvePath(f => biquadDb(own, 2 * Math.PI * f / RATE)), fill: 'none', stroke: BAND_HUE[eqSel], 'stroke-width': 1.2, 'stroke-dasharray': '4 3'}));
      for (const i of bands.map((_, i) => i).filter(i => i !== eqSel).concat(eqSel)) {
        const x = bands[i], hue = BAND_HUE[i], on = i === eqSel, lit = Math.abs(x.gain) >= 0.05;
        kids.push(svgEl('circle', {cx: X(x.f), cy: Y(x.gain), r: on ? 10 : 8, fill: lit || on ? hue : '#1a1f26', stroke: on ? '#f1f4f7' : hue, 'stroke-width': on ? 2 : 1.5}),
          svgEl('text', {x: X(x.f), y: Y(x.gain) + 4, 'text-anchor': 'middle', style: `fill:${lit || on ? '#0c0e11' : hue};font-weight:700`}, i + 1));
      }
      const kind = sel.kind === 1 ? 'low shelf' : sel.kind === 2 ? 'high shelf' : `Q ${sel.q.toFixed(2)}`;
      kids.push(svgEl('text', {x: W - R - 6, y: TOP + 12, 'text-anchor': 'end', style: `fill:${BAND_HUE[eqSel]}`},
        `Band ${eqSel + 1} · ${hz(sel.f)} · ${gainText(src.ext()[eqSel * 3 + 1])} dB · ${kind}`));
    }
    svg.replaceChildren(...kids);
    paintSpec();
  }

  const paintSpec = () => specG.replaceChildren(...specShapes(src.block(), specShow, X, L, W - R, TOP, BOT));

  function pick() {                          // the band buttons; a dot on each band that does something
    const e = src.ext();
    picker.replaceChildren(h('span', {className: 'small'}, 'Band'), ...[...Array(n).keys()].map(i => {
      const on = i === eqSel;
      return h('button', {type: 'button', 'aria-pressed': String(on), 'aria-label': `Edit band ${i + 1}`, title: `Band ${i + 1}`,
        style: on ? `background:${BAND_HUE[i]};color:#0c0e11;border-color:${BAND_HUE[i]}` : `color:${BAND_HUE[i]}`,
        onclick: () => { eqSel = i; paint(true); }}, String(i + 1), e[i * 3 + 1] !== 64 && h('i', {style: `background:${on ? '#0c0e11' : BAND_HUE[i]}`}));
    }), btn('Reset band', () => src.edit(() => {
      const s = eqStart(panel), e = src.own(), i = eqSel, edge = bandsOf(src)[i].edge;
      e.set(s.slice(i * 3, i * 3 + 3), i * 3);
      if (edge) e[31] = e[31] & ~edge | s[31] & edge;
    }), '', `Band ${eqSel + 1} back to where it starts`));
  }

  function bandRows() {
    const e = src.ext(), i = eqSel, at = k => i * 3 + k, set = k => v => { src.own()[at(k)] = v; }, edge = bandsOf(src)[i].edge;
    const name = `Band ${i + 1}`;
    return [
      edge && h('label', {}, 'Shape', select([opt(0, 'Bell'), opt(edge, i ? 'High shelf' : 'Low shelf')], e[31] & edge,
        v => src.edit(() => { const x = src.own(); x[31] = x[31] & ~edge | +v; }), `${name} shape`)),
      tagged(src, named(eqSlider(src, 'Frequency', e[at(0)], v => hz(bandHz(v)), set(0)), `${name} frequency`), 32 + at(0)),
      tagged(src, named(eqSlider(src, 'Gain', e[at(1)], signedDb, set(1)), `${name} gain`), 32 + at(1)),
      tagged(src, named(eqSlider(src, 'Q (width)', e[at(2)], v => bandQ(v).toFixed(2), set(2)), `${name} Q`), 32 + at(2))].filter(Boolean);
  }

  function paint(all) {
    draw();
    if (!param) return;
    pick();
    if (all) rows.replaceChildren(...bandRows());
  }

  const point = e => { const r = svg.getBoundingClientRect(); return [(e.clientX - r.left) * W / r.width, (e.clientY - r.top) * H / r.height]; };
  const nearest = (px, py, reach) => bandsOf(src).map((x, i) => [i, py === null ? Math.abs(X(x.f) - px) : Math.hypot(X(x.f) - px, Y(x.gain) - py)])
    .filter(([, d]) => d < reach).sort((a, c) => a[1] - c[1])[0]?.[0] ?? -1;
  if (param) {
    svg.addEventListener('pointerdown', e => {
      const [px, py] = point(e), i = nearest(px, py, 20);
      if (i < 0) return;
      e.preventDefault();
      svg.setPointerCapture(e.pointerId);
      const x = bandsOf(src)[i], again = lastDown.i === i && e.timeStamp - lastDown.t < 400;
      lastDown = {i, t: e.timeStamp};
      eqSel = i;
      if (again) return src.edit(() => { src.own()[i * 3 + 1] = 64; });     // a double press: 0 dB (each paint replaces
      drag = {i, dx: px - X(x.f), dy: py - Y(x.gain), gesture: 'eq drag ' + ++eqDrags};   // the circles, so no dblclick)
      paint(true);
    });
    svg.addEventListener('pointermove', e => {
      if (!drag) return;
      const [px, py] = point(e), i = drag.i;
      src.edit(() => { const x = src.own(); x[i * 3] = freqCc(F(px - drag.dx)); x[i * 3 + 1] = dbCc(clamp(D(py - drag.dy), -12, 12)); }, drag.gesture);
      paint(true);
    });
    const stop = () => { if (drag) { drag = null; src.done(); paint(true); } };
    svg.addEventListener('pointerup', stop);
    svg.addEventListener('pointercancel', stop);
    svg.addEventListener('wheel', e => {     // over a band (near it sideways): its Q. Elsewhere the page scrolls
      const [px] = point(e), i = nearest(px, null, 40);
      if (i < 0 || !e.deltaY) return;
      e.preventDefault();
      const gesture = 'eq wheel ' + i, step = (e.deltaY < 0 ? 1 : -1) * (e.shiftKey ? 1 : 3);
      eqSel = i;
      src.edit(() => { const x = src.own(); x[i * 3 + 2] = clamp(x[i * 3 + 2] + step, 0, 127); }, gesture);
      paint(true);
      clearTimeout(wheelTimer);
      wheelTimer = setTimeout(() => { if (src.gesture() === gesture) src.done(); }, 800);
    }, {passive: false});
  }
  new ResizeObserver(() => { if (svg.clientWidth && svg.clientWidth !== W) { W = svg.clientWidth; draw(); } }).observe(svg);

  const setShow = v => { specShow = v; localStorage.setItem('spectrum', v); paintSpec(); };
  const box = h('div', {className: 'eqbox wide'}, svg, spectrumRow(() => specShow, setShow),
    param && h('p', {className: 'hint'}, 'Drag a band: sideways for its frequency, up or down for its gain. ' +
      (desk() ? 'The mouse wheel over a band sets its width (Q). ' : '') + 'Double-click a band for 0 dB.'),
    param && picker, param && rows, (panel === 'g10' || panel === 'mesa') && geqSliders(src));
  eqBoxes.push({box, paint, src, spec: paintSpec, shows: () => specShow, setShow});
  paint(true);
  return box;
}

function geqSliders(src) {                   // a graphic EQ's bands, upright as on the pedal's own page
  const e = src.ext(), panel = src.panel;
  return h('div', {className: 'geq'}, h('div', {className: 'scale'}, h('span', {}, '+12'), h('span', {}, '0'), h('span', {}, '-12')),
    (panel === 'mesa' ? MESA : ISO).map((f, i) => {
      const out = h('span', {className: 'num'}), title = `${hz(f)} gain`;
      const show = v => { out.textContent = gainText(v); out.classList.toggle('lit', v !== 64); };
      const s = h('input', {type: 'range', min: 0, max: 127, value: e[i * 3 + 1], 'aria-label': title, title: `${hz(f)}: double-click for 0 dB`,
        oninput: () => { show(+s.value); src.edit(() => { src.own()[i * 3 + 1] = +s.value; }, title); },
        onchange: () => src.done(),
        ondblclick: () => src.edit(() => { src.own()[i * 3 + 1] = 64; })});
      show(e[i * 3 + 1]);
      return tagged(src, h('div', {}, h('span', {className: 'small'}, shortHz(f)), s, out), 33 + i * 3);
    }));
}

// ---- the 4-tap delay: one delay line read at four places. A block without taps of its own plays
// the original ones (25 / 50 / 75 / 100% of Time); the first change makes them its own.
// The pedal keeps a tap as a share of the block's Time (up to twice that) or, Free, in milliseconds. Here a tap
// is a note of the song's tempo or a fixed time, and Time is looked after: a quarter, or a half when a tap needs it.

const MTAP_ONE = 8192, MTAP_MAX = 16383, MEMORY = 2000, TAP_GAIN = [0.6, 2];    // the loudest tap: usually, and on OpenRig 1.6's louder scale
const ORIGINAL = [[2048, 127, 35, 123], [4096, 127, 92, 127], [6144, 127, 30, 123], [8192, 127, 97, 127]];   // time, feedback, pan, level
const DUAL = [[3 / 4, 127, 12, 120], [1, 127, 115, 120], [0, 0, 64, 0], [0, 0, 64, 0]];      // in quarter notes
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

const unitAt = u => ed.st.subarray(AT.mtap + u * 22, AT.mtap + u * 22 + 22);   // block, flags (1 = Free, 2 = the louder scale), 4 x {time hi, lo, feedback, pan, level}
const unitOf = b => [0, 1].find(u => unitAt(u)[0] === b) ?? -1;
const clearUnit = u => unitAt(u).set([0x7F, 0, ...[0, 0, 0, 64, 0], ...[0, 0, 0, 64, 0], ...[0, 0, 0, 64, 0], ...[0, 0, 0, 64, 0]]);
const fourTap = o => o < 14 && !isAmp(o) && !isCab(o) && catOf(o, fx(o)[1]) === 9 && (fx(o)[1] & 7) === 6;
const tapsOf = list => list.map(([time, fb, pan, lvl]) => ({time, fb, pan, lvl}));
function readUnit(b) {
  const u = unitOf(b);
  const T = delayTime(b), a = u < 0 ? [] : unitAt(u), free = !!(a[1] & 1), follow = !free && !!T.q;
  const raw = u < 0 ? tapsOf(ORIGINAL) : [0, 1, 2, 3].map(i => {
    const [hi, lo, fb, pan, lvl] = a.subarray(2 + i * 5, 7 + i * 5);
    return {time: (hi & 127) << 7 | lo & 127, fb, pan, lvl};
  });
  // at: quarter notes when they follow the tempo, else milliseconds
  return {own: u >= 0, follow, loud: !!(a[1] & 2), taps: raw.map(({time, ...t}) => ({at: free ? time * MEMORY / MTAP_MAX : time / MTAP_ONE * (follow ? T.q : T.ms), ...t}))};
}
function writeUnit(b, unit) {                // into its own unit, else a free one, else one another block let go of
  let u = unitOf(b);
  if (u < 0) u = [0, 1].find(x => unitAt(x)[0] === 0x7F) ?? [0, 1].find(x => !fourTap(unitAt(x)[0])) ?? 1;
  const div = Math.max(...unit.taps.map(t => t.at)) > 2.001 ? 5 : 1;      // 1/2 or 1/4
  if (unit.follow) ed.st[AT.div + b] = div;
  unitAt(u).set([b, (unit.follow ? 0 : 1) | (unit.loud ? 2 : 0), ...unit.taps.flatMap(t => {
    const time = clamp(Math.round(unit.follow ? t.at / DIVQ[div] * MTAP_ONE : t.at / MEMORY * MTAP_MAX), 0, MTAP_MAX);
    return [time >> 7, time & 127, t.fb, t.pan, t.lvl];
  })]);
}
function editUnit(b, f, gesture) {
  change(() => { const u = readUnit(b); f(u); writeUnit(b, u); }, gesture);
}

// The block's Time as it plays: the note it follows at the tempo now, else its Time knob
function delayTime(b) {
  const s = song(now.song), bpm = heardBpm() || s?.bpm || 120;
  const div = ed.st[AT.div + b] || (now.tempo === 'tapped' ? 1 : 0);      // as division() in rig_tone.c
  return div ? {ms: 60000 / bpm * DIVQ[div], q: DIVQ[div], bpm} : {ms: delayMs(6, fx(b)[2]), q: 0, bpm};
}
const quarter = T => 60000 / T.bpm;
const tapMs = (u, i, T) => u.taps[i].at * (u.follow ? quarter(T) : 1);
const atFor = (u, ms, T) => u.follow ? ms / quarter(T) : ms;
const noteMs = (n, T) => n[0] * quarter(T);
const longest = (u, T) => Math.min(u.follow ? 4 * quarter(T) : MEMORY, MEMORY);
// How far the timeline and the Time slider go: a 1/2 note, or a whole one when a tap is longer than a 1/2
function tapSpan(u, T) {
  const far = Math.max(...[0, 1, 2, 3].map(i => tapMs(u, i, T)));
  return u.follow ? (far > 2.001 * quarter(T) ? 4 : 2) * quarter(T) : clamp(far * 1.25, 250, MEMORY);
}
const snapNotes = (u, T) => NOTES.filter(n => (snap === 'all' || snap === 'off' || n[3] === 's' || n[3] === snap[1]) && noteMs(n, T) <= longest(u, T) + 0.5);
const noteNear = (ms, T, by) => NOTES.find(n => Math.abs(noteMs(n, T) - ms) <= by);
function timeText(ms, T) {
  const n = noteNear(ms, T, 0.5);
  return (n ? n[1] + ' · ' : '') + Math.round(ms) + ' ms' + (ms > MEMORY + 0.5 ? ` (plays at ${MEMORY})` : '');
}
const tapLevel = (v, loud) => v ? (20 * Math.log10(v / 127 * TAP_GAIN[+loud])).toFixed(1) + ' dB' : 'off';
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
    const span = drag ? drag.span : tapSpan(u, T);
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
    const why = u.follow || snap === 'off' ? '' : `These times stay the same at any tempo. The notes shown are at ${Math.round(T.bpm)} BPM.`;
    const follow = on => {                   // where they are now: on the note when it's as good as there
      if (on && !u.own) return change(() => { ed.st[AT.div + b] = 1; });
      editUnit(b, x => {
        const ms = [0, 1, 2, 3].map(i => Math.min(tapMs(x, i, T), longest({follow: on}, T)));
        x.follow = on;
        ms.forEach((m, i) => { x.taps[i].at = on ? noteNear(m, T, 3)?.[0] ?? atFor(x, m, T) : m; });
      });
    };
    top.replaceChildren(
      h('div', {className: 'row wrap'},
        choice('Taps', [[true, 'Follow the song\'s tempo', 'A tap on a 1/8 is a 1/8 at any tempo'], [false, 'Fixed milliseconds', 'The same times whatever the tempo is']], u.follow, follow),
        btn('Dual delay (2 taps)', () => editUnit(b, x => { x.follow = true; x.loud = false; x.taps = DUAL.map(([at, fb, pan, lvl]) => ({at, fb, pan, lvl})); }), '',
          'Two taps: a dotted 1/8 on the left and a 1/4 on the right; taps 3 and 4 off, for less CPU'),
        u.own ? btn('Reset taps', () => change(() => { clearUnit(unitOf(b)); ed.st[AT.div + b] = 1; }), '', 'Back to the pedal\'s own pattern: 1/16, 1/8, dotted 1/8 and 1/4')
          : h('span', {className: 'small'}, 'The pedal\'s own pattern · drag a tap to make it yours')),
      h('label', {className: 'row'}, h('span', {}, 'Snap to'), select(SNAPS.map(([v, t]) => opt(v, t)), snap,
        v => { snap = v; localStorage.setItem('snap', v); redraw(); }, 'Snap to')),
      why && h('p', {}, why));
    picker.replaceChildren(h('span', {className: 'small'}, 'Edit tap'), ...[0, 1, 2, 3].map(i => {
      const t = u.taps[i], c = panColour(t.pan);
      return h('button', {type: 'button', 'aria-pressed': String(i === sel), style: i === sel ? `background:${c};color:#0c0e11;border-color:${c}` : `color:${c}`,
        title: `Tap ${i + 1}: ${timeText(tapMs(u, i, T), T)}, ${tapLevel(t.lvl, u.loud)}, ${pan(t.pan)}`, 'aria-label': `Edit tap ${i + 1}`,
        onclick: () => { tapSel[b] = i; paint(true); }}, i + 1);
    }));
  }

  function tapRows() {
    const u = readUnit(b), T = delayTime(b), i = tapSel[b] || 0, t = u.taps[i];
    const after = () => { head(); draw(); };
    const knob = (title, value, show, set) => named(range(title, value, show, v => { editUnit(b, x => set(x.taps[i], v), `tap ${i} ${title}`); after(); }, () => { ed.gesture = null; }), `Tap ${i + 1} ${title.toLowerCase()}`);
    const fine = u.follow ? MTAP_ONE : MTAP_MAX / MEMORY, ms = v => v / fine * (u.follow ? quarter(T) : 1);      // the slider's steps
    const most = u.follow ? Math.min(tapSpan(u, T), MEMORY) / quarter(T) : MEMORY;
    const time = named(range('Time', Math.round(t.at * fine), v => timeText(ms(v), T), v => { editUnit(b, x => { x.taps[i].at = v / fine; }, `tap ${i} time`); after(); },
      () => { ed.gesture = null; }, Math.round(most * fine)), `Tap ${i + 1} time`);
    const n = noteNear(tapMs(u, i, T), T, 0.5), notes = snapNotes(u, T);
    return [
      snap !== 'off' && h('label', {}, 'Time as a note', select([!n && opt('', 'Between notes'), ...NOTES.map((x, k) => (x === n || notes.includes(x)) && opt(k, x[1]))].filter(Boolean),
        n ? NOTES.indexOf(n) : '', v => { if (v !== '') editUnit(b, x => { x.taps[i].at = atFor(x, noteMs(NOTES[+v], T), T); }); }, `Tap ${i + 1} time as a note`)),
      time,
      movable(knob('Level', t.lvl, v => tapLevel(v, u.loud), (x, v) => { x.lvl = v; }), b, 38 + i * 5),
      movable(knob('Pan', t.pan, pan, (x, v) => { x.pan = v; }), b, 37 + i * 5),
      movable(knob('Feedback', t.fb, v => Math.round(v / 1.27) + '% of Feedback', (x, v) => { x.fb = v; }), b, 36 + i * 5),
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
        const best = snapNotes(u, T).filter(n => noteMs(n, T) <= g.span + 0.5).map(n => [noteMs(n, T), Math.abs(g.x(noteMs(n, T)) - px)]).sort((a, c) => a[1] - c[1])[0];
        if (best) ms = best[0];
      }
      u.taps[i].at = atFor(u, ms, T);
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
