// What the two expression pedals move in a sound. Besides the volume and the wah (`ed.exp`): any slider of any block, each
// from its own value with the heel down to its own value with the toe down, and as many as wanted on one pedal.
// `ed.mv`: [pedal 1 or 2, block, type, field, heel, toe], as rig_tone.h's tone_move_t. The fields are rig_ctl.h's (ctlSet).
// They are set here on two pedal cards, or by a right-click on the slider itself.
'use strict';

const MOVES_MAX = 16, PEDAL = ['Pedal A', 'Pedal B'];
const mvOf = s => (s.mv || []).map(m => [...m]);                     // a sound or draft from before 3.56 has none
const SHARED = [11, 12, 13, 15];             // one setting for all delays, reverbs or freezes
const blendText = v => v === 64 ? 'both' : v === 0 ? 'only A' : v === 127 ? 'only B' : v < 64 ? 'B ' + Math.round(v / 0.64) + '%' : 'A ' + Math.round((127 - v) / 0.63) + '%';
const splitText = v => Math.round(80 * 50 ** (v / 127)) + ' Hz';

// All that a pedal can move in a block (or the mixer): {field, name, value, show, low, mid: 64 is neither up nor down,
// full: usually moved the whole way}. No
// switches or choices, and no time that follows the tempo: ctl_sweeps in rig_ctl.c says the same
function controlsIn(b) {
  const out = [], add = (field, name, value, show, more) => out.push({field, name, value, show, low: 0, ...more});
  if (b === MIX) {
    const s = split();
    if (!s[0]) return out;
    add(88, 'Blend', s[8], blendText, {full: true});
    if (s[1]) add(82, 'Split at', s[2], splitText);
    add(83, 'A level', s[3], db);
    add(85, 'A pan', s[5], pan, {mid: true});
    add(84, 'B level', s[4], db);
    add(86, 'B pan', s[6], pan, {mid: true});
    return out;
  }
  if (empty(b)) return out;
  const model = fx(b)[1], cat = catOf(b, model), sub = subOf(model), st = ed.st, amp = isAmp(b) || isCab(b);
  const timed = !amp && (cat === 9 || (cat === 6 && !widens(model)) || cat === 7 || isLofi(model));
  modelOf(b)[2].forEach(([name], i) => {
    if (name && !(i === 0 && (fourTap(b) || (timed && st[AT.div + b])))) add(1 + i, name, fx(b)[2 + i], v => meaning(b, i, v));
  });
  if (amp) return out;
  further(b, model).forEach((what, i) => {
    if (!what || Array.isArray(what[2]) || (i && model === HARMONIZER && !st[AT.ext + b * 4]) || (i && model === RESONATOR && !sitarAt(b))) return;
    add(5 + i, what[0], st[AT.ext + b * 4 + i] || what[1], what[2], {low: what[1] ? 1 : 0});
  });
  add(9, 'Output level', st[AT.vol + b] || 64, outDb, {low: 1});
  if (cat === 9 || cat === 10) {
    const at = toneAt(cat === 9 ? 0 : 2);
    add(11, 'Wet low cut', st[at], wetLow);
    add(12, 'Wet high cut', st[at + 1], wetHigh);
  }
  if (cat === 9) add(13, 'Ducking', st[AT.duck], v => v ? percent(v) : 'off');
  if (cat === 12 && sub < 2) add(15, 'Motion', st[AT.motion] || MOTION_25, motionText, {low: 1});
  if (cat === 4) {
    const src = soundEq(b), [lo, hi] = src.cuts(), e = src.ext(), n = BAND_N[src.panel] || 0;
    for (let i = 0; i < n; i++) {
      if (src.panel[0] !== 'p') { add(33 + i * 3, hz(src.panel === 'mesa' ? MESA[i] : ISO[i]) + ' gain', e[i * 3 + 1], signedDb, {mid: true}); continue; }
      add(33 + i * 3, `Band ${i + 1} gain`, e[i * 3 + 1], signedDb, {mid: true});
      add(32 + i * 3, `Band ${i + 1} frequency`, e[i * 3], v => hz(bandHz(v)));
      add(34 + i * 3, `Band ${i + 1} Q`, e[i * 3 + 2], v => bandQ(v).toFixed(2));
    }
    if (n) add(62, 'EQ level', e[30], signedDb, {mid: true});
    add(20, 'Low cut', lo, eqLow);
    add(21, 'High cut', hi, eqHigh);
  }
  if (model === DYNEQ) {
    const e = dynBands(st, b);
    for (let i = 0; i < DYN_BANDS; i++) for (const [k, name, show] of DYN_ROWS) add(32 + i * 8 + k, `Band ${i + 1} ${name}`, e[i * 8 + k], show, {mid: k === DYN_GAIN || k === DYN_RANGE});
  }
  if (fourTap(b)) {
    const u = readUnit(b);
    u.taps.forEach((t, i) => {
      add(38 + i * 5, `Tap ${i + 1} level`, t.lvl, v => tapLevel(v, u.loud));
      add(37 + i * 5, `Tap ${i + 1} pan`, t.pan, pan, {mid: true});
      add(36 + i * 5, `Tap ${i + 1} feedback`, t.fb, v => Math.round(v / 1.27) + '% of Feedback');
    });
  }
  return out;
}
const controlAt = (b, field) => controlsIn(b).find(c => c.field === field);

const plainTitle = b => b === MIX ? 'Mixer' : isAmp(b) || isCab(b) ? blockTitle(b)[0] : modelOf(b)[1] || modelOf(b)[0];
function moveTitle(b) {                      // two of the same in a sound get a number
  const t = plainTitle(b), alike = b === MIX ? [] : order().filter(o => !hidden(o) && !isBlank(ed.st, o) && plainTitle(o) === t);
  return alike.length > 1 ? `${t} ${alike.indexOf(b) + 1}` : t;
}
const sameControl = (m, b, field) => m[3] === field && (m[1] === b || (SHARED.includes(field) && m[1] !== MIX && b !== MIX && catOf(m[1], fx(m[1])[1]) === catOf(b, fx(b)[1])));
const moveOf = (b, field) => ed.mv.find(m => sameControl(m, b, field));

function putMove(b, field, pedal) {          // on this pedal (1, 2), or on none (0)
  const m = moveOf(b, field), c = controlAt(b, field);
  if (!pedal) return m && change(() => { ed.mv = ed.mv.filter(x => x !== m); });
  if (m) return m[0] !== pedal && change(() => { m[0] = pedal; });
  if (!c) return;
  if (ed.mv.length >= MOVES_MAX) return toast(`${MOVES_MAX} controls on the pedals is the most one sound can have`);
  if ((field === 20 || field === 21) && b !== 5 && !isCutting(b) && effectBlocks(4).filter(o => o !== 5 && isCutting(o)).length >= CUTS_MAX) {
    return toast(`The pedal keeps low and high cuts for ${CUTS_MAX} EQs besides the one a new sound has`, 8000);
  }
  // The heel down is its lowest and the toe down is as the sound has it; one that has a middle goes up from where it is
  const ends = c.full ? [0, 127] : c.mid ? [c.value, 127] : [c.low, c.value > c.low ? c.value : 127];
  if (ends[0] === ends[1]) ends[0] = c.low;
  change(() => { ed.mv.push([pedal, b, b === MIX ? 0 : fx(b)[1], field, ...ends]); });
}

// After a change: a block that has another type now takes its controls along if they are still there by the same name
function tidyMoves() {
  if (!ed.mv.length) return;
  const nameOf = (b, model, f) => isAmp(b) || isCab(b) ? EFFECTS[isAmp(b) ? 32 : 33][1][model]?.[2][f - 1]?.[0]
    : f < 5 ? EFFECTS[catOf(b, model)][1][subOf(model)]?.[2][f - 1]?.[0] : f < 9 ? further(b, model)[f - 5]?.[0] : '';
  const gone = [];
  ed.mv = ed.mv.filter(m => {
    const [, b, model, f] = m;
    if (b === MIX || fx(b)[1] === model) return true;
    const now = fx(b)[1];
    if (catOf(b, now) === catOf(b, model) && nameOf(b, now, f) === nameOf(b, model, f) && controlAt(b, f)) { m[2] = now; return true; }
    gone.push(PEDAL[m[0] - 1]);
    return false;
  });
  if (gone.length) toast(`${[...new Set(gone)].sort().join(' and ')} no longer ${gone.length > 1 ? `move ${gone.length} controls` : 'moves one control'} of the effect that was here. Undo brings it back.`, 6000);
}

// ---- on the pedal cards

function moveEnds(m, c, label) {             // what it is with the heel down and with the toe down
  const end = (k, name) => {
    const r = range(name, Math.max(m[k], c.low), c.show, v => change(() => { m[k] = v; }, `${label} ${name}`), () => { ed.gesture = null; redraw(); drawPop(); });
    r.querySelector('input').min = c.low;
    r.querySelector('input').value = Math.max(m[k], c.low);
    return named(r, `${label}, ${name.toLowerCase()}`);
  };
  return h('div', {className: 'ends'}, end(4, 'Heel down'), end(5, 'Toe down'));
}
function moveRow(m) {
  const [pedal, b, , field] = m, c = controlAt(b, field), title = moveTitle(b), P = PEDAL[pedal - 1];
  const name = c ? c.name : b === MIX ? 'one path now' : field === 1 ? modelOf(b)[2][0]?.[0] || 'Time' : 'not there now';
  const why = b === MIX ? 'This sound has one path now, so there is no mixer to move.' : field === 1 ? 'It follows the tempo now, so the pedal leaves it alone.' : 'This effect doesn\'t have it with its settings as they are now.';
  return h('div', {className: 'move'}, h('div', {className: 'row'}, h('span', {className: 'grow'}, h('b', {}, title), ' ' + name),
    btn('✕', () => change(() => { ed.mv = ed.mv.filter(x => x !== m); }), 'icon', `Take ${title} ${name} off ${P}`)),
  c ? moveEnds(m, c, `${P}, ${title} ${c.name}`) : h('p', {className: 'warn'}, why));
}
function addMove(p) {
  const blocks = order().filter(b => !hidden(b) && !isBlank(ed.st, b));
  const groups = [...split()[0] ? [MIX] : [], ...blocks].map(b => [b, controlsIn(b).filter(c => moveOf(b, c.field)?.[0] !== p + 1)]).filter(([, l]) => l.length);
  return select([opt('', '+ Add a control...'), ...groups.map(([b, l]) => h('optgroup', {label: moveTitle(b)}, l.map(c => opt(`${b}/${c.field}`, c.name))))], '',
    v => v && putMove(...v.split('/').map(Number), p + 1), `Add a control to ${PEDAL[p]}`);
}
function pedalNote(job) {                    // what is worth knowing about the volume or the wah
  if (job === 2) return order().some(isWah) ? '' : 'This sound has no CryBaby Wah for the pedal to move: add one under Filter.';
  if (!job) return '';
  const loud = loudPaths();
  return loud.length ? `The volume can't silence ${loud.join(' and ')}: that takes an amp that is on, with Mix at 100%.`
    : `Volume, at ${mixerVolume() ? 'the mixer' : "the amps' Output"}: heel down is silent, toe down is the level this sound has.`;
}
function soundPedal(p) {
  const mine = ed.mv.filter(m => m[0] === p + 1), at = [...order(), MIX], note = pedalNote(ed.exp[p]);
  return h('div', {className: 'card pedal'},
    h('div', {className: 'row'}, h('b', {}, PEDAL[p]), h('label', {className: 'row grow'}, 'Volume or wah',
      select(EXP.map(([v, t]) => opt(v, t)), ed.exp[p], v => change(() => { ed.exp[p] = +v; }), `Expression pedal ${'AB'[p]}`))),
    note && h('p', {className: 'small'}, note),
    mine.sort((x, y) => at.indexOf(x[1]) - at.indexOf(y[1]) || x[3] - y[3]).map(moveRow), addMove(p));
}
const soundPedals = () => h('div', {className: 'pedals'}, soundPedal(0), soundPedal(1));
const PEDAL_HELP = 'One sweep moves everything on a pedal together, each control between its own heel and toe settings. Without the pedal connected each one is as its slider in the sound.';
function pedalPanel() {
  return h('div', {className: 'panel', style: '--hue:#8fd3ff'}, h('h2', {}, h('b', {}, 'This sound'), 'Expression pedals'),
    h('p', {}, PEDAL_HELP + ' The quick way: right-click any slider in this sound.'), soundPedals());
}
function pedalButtons() {                    // beside the paths: what each does, and the way to change it
  const says = p => {
    const list = [EXP.find(([v]) => v && v === ed.exp[p])?.[1].split(',')[0], ...ed.mv.filter(m => m[0] === p + 1).map(m => { const c = controlAt(m[1], m[3]); return c && `${moveTitle(m[1])} ${c.name}`; })].filter(Boolean);
    return [!list.length ? 'nothing yet' : list.length === 1 ? list[0] : `${list.length} controls`, list.join('\n') || 'Click to choose what it moves in this sound'];
  };
  return h('div', {className: 'row pedalbuttons'}, PEDAL.map((name, p) => {
    const [t, tip] = says(p), b = btn(`${name}: ${t}`, () => pick('pedals'), shown === 'pedals' ? 'open' : '', `${name}: ${t}`);
    b.title = tip;
    return b;
  }));
}

// ---- on the slider itself: a right-click, or its badge

let pop = null, popAt = null;                // popAt: {b, field, x, y}
function closePop() { pop?.remove(); pop = popAt = null; }
function drawPop() {
  if (!pop) return;
  const {b, field, x, y} = popAt, c = editing() && !ed.amp && controlAt(b, field);
  if (!c) return closePop();
  const m = moveOf(b, field), title = `${moveTitle(b)} ${c.name}`, was = [...pop.querySelectorAll('button,input')].indexOf(document.activeElement);
  pop.setAttribute('aria-label', 'Expression pedal for ' + title);
  pop.replaceChildren(...[h('h2', {}, title), choice('Moved by', [[0, 'No pedal'], [1, PEDAL[0]], [2, PEDAL[1]]], m ? m[0] : 0, v => { putMove(b, field, v); drawPop(); }),
    m && moveEnds(m, c, `${PEDAL[m[0] - 1]}, ${title}`),
    m && desk() && h('div', {className: 'row'}, btn('Both pedals...', () => { closePop(); pick('pedals'); }, 'grow'), btn('Done', closePop, 'go'))].filter(Boolean));
  pop.style.left = Math.max(8, Math.min(x, innerWidth - pop.offsetWidth - 8)) + 'px';
  pop.style.top = Math.max(8, Math.min(y, innerHeight - pop.offsetHeight - 8)) + 'px';
  (pop.querySelectorAll('button,input')[was] || pop.querySelector('button')).focus({preventScroll: true});
}
function openPop(b, field, x, y) {
  closePop();
  popAt = {b, field, x, y};
  pop = h('div', {id: 'pop', role: 'dialog', onkeydown: e => { if (e.key === 'Escape') { e.stopPropagation(); closePop(); } }});
  document.body.append(pop);
  drawPop();
}
addEventListener('pointerdown', e => { if (pop && !pop.contains(e.target)) closePop(); }, true);
addEventListener('resize', closePop);

function movable(row, b, field) {            // a slider of the sound being edited
  if (ed.amp) return row;
  const m = moveOf(b, field), c = controlAt(b, field);
  if (!c) return row;
  row.classList.add('movable');
  row.addEventListener('contextmenu', e => {
    e.preventDefault();
    const r = row.getBoundingClientRect();
    openPop(b, field, e.clientX || r.left + 20, e.clientY || r.bottom);
  });
  if (!row.title && desk()) row.title = 'Right-click to put this on an expression pedal';
  if (m) {
    const says = `${PEDAL[m[0] - 1]}: ${c.show(Math.max(m[4], c.low))} to ${c.show(Math.max(m[5], c.low))}`;
    const badge = h('button', {type: 'button', className: 'badge', title: says, 'aria-label': `${c.name}, ${says}`, onclick: e => { e.preventDefault(); openPop(b, field, e.clientX, e.clientY); }}, 'AB'[m[0] - 1]);
    row.classList.add('moved');
    row.firstChild.append(' ', badge);
  }
  return row;
}
