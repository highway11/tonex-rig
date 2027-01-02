// The Sounds page on a wide window with a mouse: every sound on the left, the chain as tiles, the
// settings of the chosen tile under it. The editing itself is in editor.js, phones keep that layout.
//
// A sound that is left with unsaved changes stays here as a draft, in this browser only, until it
// is saved or its changes are discarded.
'use strict';
const WIDE = matchMedia('(min-width: 1100px) and (hover: hover) and (pointer: fine)');
const desk = () => WIDE.matches;
WIDE.addEventListener('change', () => { if (lib && !paused) redraw(); });

const HUE = {1: '#e0b040', 2: '#e0b040', 3: '#ff8550', 13: '#ff8550', 4: '#5fcf80', 5: '#e58fd0', 6: '#6aa5ff', 7: '#6aa5ff', 8: '#c5a3ff',
  9: '#45d0c5', 10: '#b794ff', 11: '#d8b08a', 12: '#8fd3ff', 14: '#ff9d9d', 15: '#7fd6a8', 32: '#ff7373', 33: '#d0a980'};
const UNDO_KEPT = 30;
let shown = 3;                               // the tile whose settings are open: a block, 'mix', 'pedals', 'master' or 'out'. Stays between sounds

// ---- drafts: {s: the changed sound, base: what was saved then, name, undo, own, from, part}

let drafts = {};
function readDrafts() { try { drafts = JSON.parse(localStorage.getItem('drafts')) || {}; } catch { drafts = {}; } }
readDrafts();
addEventListener('storage', e => { if (e.key === 'drafts') { readDrafts(); markSide(); } });       // another tab
addEventListener('pagehide', stash);
function writeDrafts() {
  try { localStorage.setItem('drafts', JSON.stringify(drafts)); } catch { toast('This browser has no room to keep the unsaved changes'); }
}
function dropDraft(id) {
  if (!drafts[id]) return;
  delete drafts[id];
  writeDrafts();
}
function stash() {                           // keeps the open sound's changes, if it has any
  if (!ed || !desk()) return;
  const s = snapshot();
  if (same(ed.saved, s) || (ed.start && same(ed.start, s))) return dropDraft(ed.id);
  drafts[ed.id] = {s, base: ed.saved, name: tone(ed.id)?.name, undo: ed.undo.slice(-UNDO_KEPT), own: ed.own, from: ed.from,
    part: ed.from && song(ed.from.song)?.parts[ed.from.part]?.name};
  writeDrafts();
}
function renameDraft(id, name) {
  if (!drafts[id]) return;
  drafts[id].name = name;
  writeDrafts();
}
function pruneDrafts() {                     // after loading the library
  for (const id of Object.keys(drafts)) if (!tone(+id)) dropDraft(id);
}
function draftOf(id, saved) {               // saved: in the layout of today (fixLayout), as the draft's base must be
  const d = drafts[id], changed = d && !same(fixLayout(d.base), saved);
  if (!d) return null;
  if (changed && d.name !== tone(id)?.name) { dropDraft(id); return null; }        // another sound got this number
  if (d.s.a.some(x => x && !caps.some(c => c[0] === x))) {
    dropDraft(id);
    toast('The unsaved changes to this sound used a capture that is gone, so they were dropped', 8000);
    return null;
  }
  if (changed) toast('This sound was also changed somewhere else. You see your unsaved version.', 8000);
  const p = d.from && song(d.from.song)?.parts[d.from.part];
  if (!p || p.name !== d.part || partSound(p) !== id) d.from = undefined;          // that part is no longer what it was
  return d;
}
const draftUses = hash => Object.values(drafts).some(d => d.s.a.includes(hash));

// ---- the sounds on the left

let seek = '', sideList, wanted = 0;         // wanted: being opened
const isChanged = id => ed?.id === id ? !same(ed.saved, snapshot()) : !!drafts[id];
const partsText = n => n ? `Used by ${n} ${n === 1 ? 'part' : 'parts'}` : 'Not used by any part';

const TIP_ROWS = 24;                         // songs in a column
let tip;                                     // which song parts use a sound, while the mouse is on its number
function hideTip() { tip?.remove(); tip = null; }
function showTip(at) {
  hideTip();
  const id = +at.closest('li').dataset.tone, r = at.getBoundingClientRect();
  const rows = sorted().map(s => [s.name, s.parts.filter(p => partSound(p) === id).map(p => p.name)]).filter(x => x[1].length);
  const cols = Math.max(1, Math.min(Math.ceil(rows.length / TIP_ROWS), Math.floor((innerWidth - r.right - 60) / 290)));
  tip = h('div', {id: 'tip', role: 'tooltip'}, h('b', {}, partsText(usedBy(id))),
    rows.length > 0 && h('ul', {style: `columns:${cols};width:${cols * 290}px`}, rows.map(([s, ps]) => h('li', {}, s, h('span', {}, ps.join(', '))))));
  document.body.append(tip);
  tip.style.left = r.right + 18 + 'px';
  tip.style.top = Math.max(8, Math.min(r.top - 10, innerHeight - tip.offsetHeight - 8)) + 'px';
}
function fillSide() {
  hideTip();
  if (sideSongs) return fillSongs();
  sideList.replaceChildren(...(sideAmps ? amps() : sounds()).filter(t => lower(t.name).includes(lower(seek))).map(t =>
    h('li', {'data-tone': t.id}, h('button', {type: 'button', onclick: () => choose(t.id)}, h('span', {}, t.name), h('i', {title: 'Unsaved changes'}),
      !t.amp && h('small', {title: '', onmouseenter: e => showTip(e.target), onmouseleave: hideTip}, usedBy(t.id))))));
  markSide();
}
function markSide() {
  if (sideSongs) return markSongs();
  for (const li of sideList?.children || []) {
    const id = +li.dataset.tone, here = id === (wanted || (editing() ? ed.id : 0)), changed = isChanged(id);
    li.classList.toggle('here', here);
    li.classList.toggle('on', editing() && ed.id === id && ed.hear);
    li.classList.toggle('changed', changed);
    li.firstChild.setAttribute('aria-label', `${tone(id)?.name}. ${tone(id)?.amp ? 'Amp preset' : partsText(usedBy(id))}${changed ? '. Unsaved changes' : ''}`);
    if (here) li.firstChild.setAttribute('aria-current', 'true'); else li.firstChild.removeAttribute('aria-current');
  }
}

// Rows dragged up or down: rowsOf(row) are those it can be moved among, done(row, whether it moved)
function dragRows(list, rowsOf, done) {
  list.addEventListener('pointerdown', e => {
    const li = e.target.closest('li'), rows = li && !e.button && rowsOf(li);
    if (!rows || rows.length < 2) return;
    const end1 = rows.at(-1).nextElementSibling, was = [...list.children];
    let moving = false;
    const step = m => {
      if (!moving && Math.abs(m.clientY - e.clientY) < 6) return;
      moving = paused = true;
      hideTip();
      li.classList.add('drag');
      const before = rows.filter(x => x !== li).sort((a, b) => a.offsetTop - b.offsetTop).find(x => { const r = x.getBoundingClientRect(); return m.clientY < r.top + r.height / 2; }) || end1;
      if (before !== li.nextElementSibling) list.insertBefore(li, before);
      const r = list.getBoundingClientRect();
      if (m.clientY < r.top + 30) list.scrollTop -= 12;
      if (m.clientY > r.bottom - 30) list.scrollTop += 12;
    };
    const end = () => {
      removeEventListener('pointermove', step);
      removeEventListener('pointerup', end);
      removeEventListener('pointercancel', end);
      if (!moving) return;
      const stop = c => { c.stopPropagation(); c.preventDefault(); };                // the click that ends a drag
      addEventListener('click', stop, true);
      setTimeout(() => removeEventListener('click', stop, true));
      paused = false;
      li.classList.remove('drag');
      done(li, was.some((x, i) => x !== list.children[i]));
    };
    addEventListener('pointermove', step);
    addEventListener('pointerup', end);
    addEventListener('pointercancel', end);
  });
}
function dragSounds(list) {                  // a sound keeps its new place, on the controller's screen too
  dragRows(list, () => [...list.children], li => {
    const t = tone(+li.dataset.tone), place = x => x ? rest.findIndex(o => o.id === +x.dataset.tone) : -1;
    const rest = tones.filter(x => x !== t), next = place(li.nextElementSibling), was = tones.map(x => x.id).join();
    if (t) rest.splice(next >= 0 ? next : place(li.previousElementSibling) + 1, 0, t);           // a search shows only some: next to those
    tones = rest;
    fillSide();
    if (tones.map(x => x.id).join() === was) return;
    lib.order = tones.map(x => x.id);
    edited(!editing());
  });
}
function choose(id) {
  if (wanted || !editing() || ed.id !== id) return openEditor(id);
  if (!ed.hear) { ed.hear = true; send(); render(); }
}
function side() {
  const is = sideSongs ? 'songs' : sideAmps ? 'amps' : 'sounds';
  const which = (k, t) => h('button', {type: 'button', 'aria-pressed': String(is === k), onclick: () => { showSongs(k === 'songs'); sideAmps = k === 'amps'; render(); if (sideSongs) seeSong(); }}, t);
  const top = h('div', {className: 'row seg', role: 'group', 'aria-label': 'What the list shows'}, which('sounds', 'Sounds'), which('songs', 'Songs'), which('amps', 'Amp presets'));
  if (sideSongs) return songSide(top);
  const box = h('input', {type: 'search', placeholder: sideAmps ? 'Search amp presets' : `Search ${sounds().length} sounds`, value: seek, 'aria-label': sideAmps ? 'Search amp presets' : 'Search sounds',
    oninput: () => { seek = box.value; fillSide(); }});
  sideList = h('ul', {className: 'names', title: 'Drag a sound to sort the list'});
  dragSounds(sideList);
  fillSide();
  return h('aside', {}, top, box,
    sideAmps && !amps().length ? h('p', {className: 'small'}, 'None yet. Open a sound, click one of its amps, then "Save these amps as a preset".')
      : h('div', {className: 'cols'}, h('span', {}, sideAmps ? 'Amp preset' : 'Sound'), !sideAmps && h('span', {}, 'Parts')), sideList, btn('Files and all sounds', () => show({tab: 'sounds'})));
}

// ---- the left column's width, kept in this browser. The page's style has its limits

const sideWidth = px => { if (px) document.documentElement.style.setProperty('--side', px + 'px'); else document.documentElement.style.removeProperty('--side'); };
sideWidth(parseInt(localStorage.getItem('sidewidth')));
function leftColumn() {
  const box = side(), width = () => Math.round(box.getBoundingClientRect().width);
  const keep = px => {
    sideWidth(px);
    if (px) localStorage.setItem('sidewidth', width()); else localStorage.removeItem('sidewidth');
    if (px) sideWidth(width());              // not what was asked beyond the limits
  };
  box.append(h('div', {className: 'edge', role: 'separator', tabIndex: 0, title: 'Drag for the width, double-click for the usual one', 'aria-label': 'Width of the list', 'aria-orientation': 'vertical',
    ondblclick: () => keep(0),
    onkeydown: e => {
      if (!['ArrowLeft', 'ArrowRight'].includes(e.key)) return;
      e.preventDefault();
      keep(width() + (e.key === 'ArrowLeft' ? -20 : 20));
    },
    onpointerdown: e => {
      if (e.button) return;
      e.preventDefault();
      const edge = e.currentTarget, from = width(), at = e.clientX;
      let moved = false;
      paused = true;                         // the page isn't drawn again meanwhile
      edge.setPointerCapture(e.pointerId);
      edge.classList.add('drag');
      edge.onpointermove = m => { if (m.clientX !== at) moved = true; if (moved) sideWidth(Math.max(1, from + m.clientX - at)); };
      edge.onlostpointercapture = () => {
        edge.onpointermove = edge.onlostpointercapture = null;
        edge.classList.remove('drag');
        paused = false;
        if (moved) keep(width());
      };
    }}));
  return box;
}

let stepTimer;
addEventListener('keydown', e => {           // up and down: the next sound
  if (!desk() || paused || covered || menu || pop || e.ctrlKey || e.altKey || e.metaKey || !['ArrowUp', 'ArrowDown'].includes(e.key)) return;
  if (!(editing() || view.tab === 'sounds') || document.activeElement.matches('input:not([type=search]),select')) return;
  if (sideSongs) { e.preventDefault(); return stepPart(e.key === 'ArrowUp' ? -1 : 1, e.repeat); }
  const rows = [...sideList.children], at = rows.findIndex(r => r.classList.contains('here'));
  const row = rows[at < 0 ? 0 : at + (e.key === 'ArrowUp' ? -1 : 1)];
  e.preventDefault();
  if (!row) return;
  wanted = +row.dataset.tone;
  markSide();
  row.scrollIntoView({block: 'nearest'});
  clearTimeout(stepTimer);
  stepTimer = setTimeout(choose, e.repeat ? 200 : 0, wanted);          // held down: only where it stops
});

// ---- the master EQ: on every sound, kept by the controller. `now.eq` is what it has, master_eq_t (rig_tone.h)
// as hex: the pedal's band set (OpenRig's Param EQ 5/10 with 5 bands), then the low and high cut and their slopes.
// It edits like a sound's parametric EQ (extras.js), with masterSrc as the source. `now.eqOn` false: switched
// off to compare, every sound plays as if it were flat and the settings stay.

const M_LEN = 35, M_CUT = 32, M_SLOPES = 34;
let master = null, masterEdits = 0, seenEq = '', masterGesture = null;     // master: ours, until the controller has it
let masterSending = false, masterAgain = false;
const masterEq = () => master || (now.eq && now.eq.length === M_LEN * 2 ? unhex(now.eq) : null);
const masterFlat = e => [0, 1, 2, 3, 4].every(i => e[i * 3 + 1] === 64) && e[30] === 64 && e[M_CUT] === 0 && e[M_CUT + 1] === 127;
const masterOn = () => now.eqOn !== false;
const eqSeen = () => JSON.stringify([now.eq, now.eqFits, now.eqOn, now.limiter, now.trim]);
function masterState() {
  const eq = masterEq();
  return !eq ? '...' : !masterOn() ? 'Off' : masterFlat(eq) ? 'Flat' : now.eqFits ? 'On' : 'No room here';
}
async function masterSwitch() {             // on and off to hear the difference
  const on = !masterOn();
  now.eqOn = on;
  seenEq = eqSeen();
  render();
  try {
    await api('POST', 'master', on ? 'on' : 'off');
  } catch (e) {
    if (e.status !== 401) toast('The master EQ was not switched: ' + e.message);
    now.eqOn = !on;
    seenEq = '';
    render();
  }
}
async function sendMaster() {                // always the newest; one at a time
  masterAgain = true;
  if (masterSending) return;
  masterSending = true;
  while (masterAgain && master) {
    masterAgain = false;
    const sent = hex(master);
    try {
      await api('POST', 'master', sent);
      now.eq = sent;
      seenEq = eqSeen();
    } catch (e) {
      if (e.status !== 401) { toast('The master EQ was not changed: ' + e.message); seenEq = ''; }
      break;
    }
  }
  masterSending = false;
  masterEdits++;
  if (!masterGesture) master = null;
}
function editMaster(f, gesture) {
  if (!masterEq()) return;
  masterGesture = gesture || null;
  f();
  masterEdits++;
  if ($('#master')) $('#master').textContent = masterState();
  sendMaster();
  if (gesture) eqLive(); else render();
}
const masterSrc = {
  panel: 'p5', ext: masterEq, own: () => (master ||= masterEq()), edit: editMaster, gesture: () => masterGesture,
  done: () => { masterGesture = null; if (!masterSending) master = null; },
  cuts: () => { const e = masterEq(); return [e[M_CUT], e[M_CUT + 1], e[M_SLOPES] & 3, e[M_SLOPES] >> 2 & 3]; },
  setCut: (i, v) => {
    const e = masterSrc.own();
    if (i < 2) e[M_CUT + i] = v;
    else { const at = i === 2 ? 0 : 2; e[M_SLOPES] = e[M_SLOPES] & ~(3 << at) | v << at; }
  },
  block: () => now.eqFits && now.eqBlock >= 0 ? now.eqBlock : -1, live: () => true,
};
function deskNow() {                         // after each look at the controller: its touchscreen changes the EQ too
  const eq = eqSeen();
  if (!desk() || !editing() || master || eq === seenEq || pressed || (typing() && document.activeElement.type !== 'range')) return;
  seenEq = eq;
  render();
}
function masterPanel() {
  const eq = masterEq(), src = masterSrc;
  const why = 'it has no free effect block' +
    (pedalAtLeast(1, 3, 77) ? ', or the master EQ has a low or high cut and three EQs in this sound have one too (the pedal keeps three)' : ', or a parametric or graphic EQ of its own (pedal firmware before 1.3.77 keeps one set of bands per sound)') +
    (pedalAtLeast(1, 3, 68) ? '' : ', or with pedal firmware 1.3.60 another EQ while either has a low or high cut');
  return h('div', {className: 'panel', style: '--hue:#5fcf80'},
    h('div', {className: 'row'}, h('h2', {className: 'grow'}, h('b', {}, 'Every sound'), 'Master EQ'),
      btn(masterOn() ? 'ON' : 'off', masterSwitch, masterOn() ? 'go' : '',
        masterOn() ? 'Turn the master EQ off to hear every sound without it. The settings stay' : 'Turn the master EQ back on', !eq),
      btn('Flat', () => editMaster(() => { const e = src.own(); for (let i = 0; i < 5; i++) e[i * 3 + 1] = 64; e[30] = 64; e[M_CUT] = 0; e[M_CUT + 1] = 127; }),
        '', 'Make the master EQ flat: every gain, the level and both cuts. The bands stay where they are', !eq)),
    h('p', {}, 'Five bands and a low and high cut at the very end of every sound. The gains are on the controller\'s screen too. ' +
      'It isn\'t part of this sound and is saved by itself. The pedal only works on the bands that boost or cut.'),
    eq && masterOn() && !now.eqFits && !masterFlat(eq) && h('p', {className: 'warn'}, `The master EQ doesn't reach this sound: ${why}.`),
    eq && h('div', {className: 'knobs'}, eqGraph(src), eqSlider(src, 'EQ level', eq[30], signedDb, v => { src.own()[30] = v; }), ...cutRows(src)));
}

// ---- the pedal's output limiter: the last thing every sound goes through. `now.limiter`: [on, ceiling in steps of
// 0.1 dB, 127 = 0 dB], null while the controller doesn't know (never set here, and no pedal connected).

let limEdits = 0, limBusy = false;
const limiterName = () => now.limiter && now.limiter[0] ? 'Limiter on' : 'Pedal';
async function setLimiter(on, ceiling, dragging) {
  now.limiter = [on ? 1 : 0, ceiling];
  seenEq = eqSeen();
  limEdits++;
  if (dragging) { if ($('#outname')) $('#outname').textContent = limiterName(); } else render();
  if (limBusy) return;
  limBusy = true;
  try {
    for (let sent; sent !== '' + now.limiter;) {             // always the newest; one at a time
      sent = '' + now.limiter;
      await api('POST', `limiter?on=${now.limiter[0]}&ceil=${now.limiter[1]}`);
    }
  } catch (e) {
    if (e.status !== 401) toast('The limiter was not changed: ' + e.message);
    seenEq = '';                                             // the next look at the controller puts it back
  }
  limBusy = false;
  limEdits++;
}
function outPanel() {
  const [on, ceiling] = now.limiter || [0, 117];
  return h('div', {className: 'panel', style: '--hue:#8fa3b5'},
    h('div', {className: 'row'}, h('h2', {className: 'grow'}, h('b', {}, 'Every sound'), 'Output limiter'),
      btn(on ? 'ON' : 'off', () => setLimiter(!on, now.limiter[1]), on ? 'go' : '', on ? 'Turn the limiter off' : 'Turn the limiter on', !now.limiter)),
    h('p', {}, 'Catches peaks at the pedal\'s output that would clip, like echoes piling up at high feedback. Meanwhile it turns everything down, ' +
      'not only the echoes. If the output still says CLIPPING, lower the ceiling. It can\'t undo distortion made earlier, in an amp or inside a delay.'),
    metersOn && h('div', {className: 'level'}, 'Output level', meter(OUT), meterNumber(OUT)),
    now.limiter ? h('div', {className: 'knobs'}, range('Ceiling', ceiling, v => ((v - 127) / 10).toFixed(1) + ' dB', v => setLimiter(now.limiter[0], v, true), () => {}))
      : h('p', {className: 'warn'}, 'Connect the pedal to set the limiter.'));
}

// ---- the input level: the pedal's Input Trim, the guitar's level into every sound. `now.trim`: 0-127, 64 = 0 dB, or null
// while the controller doesn't know (never set here, and no pedal connected). The input meter is measured after it.

let trimEdits = 0, trimBusy = false, inTop = 0, inFrom = 0;              // inTop: the highest level since it was changed
const trimDb = v => (v - 64) * 15 / (v <= 64 ? 64 : 63);
const trimText = v => { const t = trimDb(v).toFixed(1).replace(/^-0\.0$/, '0.0'); return (t > 0 ? '+' : '') + t + ' dB'; };
const trimName = () => now.trim == null || now.trim === 64 ? 'Guitar' : trimText(now.trim);
function inputSays() {                       // [text, is it bad], as orl_input and the controller's own page have it
  if (!inTop) return ['Play as hard as you ever do. The peak should stay below 0 dB.', false];
  const db = (inTop - TOP) / 2, guitar = db - trimDb(now.trim ?? 64);
  if (guitar >= -0.5) return ['Your guitar overloads the pedal\'s input. Turning this down can\'t undo that: turn down the guitar, or a boost before the pedal.', true];
  if (inTop >= TOP - 1) return ['Too loud with this setting. Turn it down until the peak stays below 0 dB.', true];
  return [`Peak ${db.toFixed(1)} dB: good, below 0 dB. Before this setting the guitar reaches ${guitar > 0 ? '+' : ''}${guitar.toFixed(1)} dB.`, false];
}
function drawInput() {
  const e = $('#insays');
  if (!e) return;
  const [text, bad] = inputSays();
  if (e.textContent !== text) e.textContent = text;
  e.classList.toggle('warn', bad);
}
function clearInput() {                      // what comes in for a moment is still from before the change
  inTop = 0;
  inFrom = performance.now() + 300;
  held[IN] = [0, 0];
  levels[IN] = 0;
  drawMeters();
}
async function setTrim(v, dragging) {
  now.trim = v;
  seenEq = eqSeen();
  trimEdits++;
  clearInput();
  if (dragging) { if ($('#inname')) $('#inname').textContent = trimName(); } else render();
  if (trimBusy) return;
  trimBusy = true;
  try {
    for (let sent; sent !== now.trim;) {                     // always the newest; one at a time
      sent = now.trim;
      await api('POST', 'trim?v=' + sent);
    }
  } catch (e) {
    if (e.status !== 401) toast('The input level was not changed: ' + e.message);
    seenEq = '';                                             // the next look at the controller puts it back
  }
  trimBusy = false;
  trimEdits++;
}
function inPanel() {
  const known = now.trim != null;
  return h('div', {className: 'panel', style: '--hue:#8fa3b5'},
    h('div', {className: 'row'}, h('h2', {className: 'grow'}, h('b', {}, 'Every sound'), 'Input level'),
      btn('0 dB', () => setTrim(64), '', 'Back to 0 dB', !known)),
    h('p', {}, 'How hard your guitar hits the amps and effects, for guitars that are louder or softer than the one you made your sounds with. ' +
      'It isn\'t part of this sound and is saved by itself. It is on the controller\'s screen too.'),
    known ? h('div', {className: 'knobs'}, range('Input level', now.trim, trimText, v => setTrim(v, true), () => {}))
      : h('p', {className: 'warn'}, 'Connect the pedal to set the input level.'),
    metersOn && known && [h('div', {className: 'level'}, 'Guitar', meter(IN), meterNumber(IN), btn('Clear the peak', clearInput)),
      h('p', {id: 'insays', className: inputSays()[1] ? 'warn' : ''}, inputSays()[0])]);
}

// ---- level meters. What the pedal sends is in steps of 0.5 dB: 127 = 0 dB or more, 0 = -63.5 dB or less.
// Places: guitar in, pedal out, after each of the 14 blocks, and what the pedal's output limiter takes off.
// Then for each effect slot (the blocks but the amps and cabs) what a compressor there does to the level,
// as 64 + 2 x dB, and its level in and out (orl_codec.h).

const IN = 0, OUT = 1, AFTER = 2, LIMITER = 16, TOP = 127, FALL = 80, KEEP_MS = 2000, METER_MS = 100;       // FALL: steps per second
const COMP_GAIN = 17, COMP_IN = 27, COMP_OUT = 37, PLACES = 47, SLOT = [0, 1, 2, -1, -1, 3, 4, 5, 6, 7, 8, 9, -1, -1];
const GAIN_SPAN = 24, GAIN_FALL = 40;        // dB each way on the gain meter, and dB per second back to 0 (OpenRig's)
// The output is rounded off from 0.45 dB below the top, see limit_clean in OpenRig's dsp.c
const tooHot = i => i < AFTER ? TOP - 1 : TOP;
let metersOn = localStorage.getItem('meters') !== 'off';
let meterAt = -1, meterOf = 0, levels, held, gains;                     // held: [highest, until when]; gains: dB per slot
function noLevels() { levels = Array(PLACES).fill(0); held = levels.map(() => [0, 0]); gains = Array(10).fill(0); }
noLevels();
const levelText = v => v ? ((v - TOP) / 2).toFixed(1) + ' dB' : '-';
const meter = i => metersOn && h('div', {className: 'meter', 'data-m': i}, h('i'));
const meterNumber = i => metersOn && h('small', {className: 'num', 'data-n': i});
function drawMeters() {
  for (const e of main.querySelectorAll('[data-m]')) {
    const i = +e.dataset.m;
    e.firstChild.style.transform = `scaleX(${1 - Math.max(0, levels[i] - 19) / (TOP - 19)})`;           // it covers the part above the level; 19 = -54 dB
    e.classList.toggle('hot', held[i][0] >= tooHot(i));
  }
  for (const e of main.querySelectorAll('[data-n]')) {
    const i = +e.dataset.n, v = held[i][0], hot = v >= tooHot(i);
    e.textContent = i === OUT && hot ? 'CLIPPING' : i === OUT && held[LIMITER][0] ? levelText(v) + ', limited' : i === IN && hot ? 'TOO HOT' : levelText(v);
    e.classList.toggle('hot', hot);
  }
  for (const e of main.querySelectorAll('[data-g]')) {            // two ways from the middle: down orange, up green
    const g = gains[+e.dataset.g], f = Math.min(1, Math.abs(g) / GAIN_SPAN) * 50;
    e.firstChild.style.left = (g < 0 ? 50 - f : 50) + '%';
    e.firstChild.style.width = f + '%';
    e.classList.toggle('up', g > 0);
  }
  for (const e of main.querySelectorAll('[data-gn]')) {
    const g = gains[+e.dataset.gn];
    e.textContent = Math.abs(g) < 0.25 ? '0 dB' : (g > 0 ? '+' : '-') + Math.abs(g).toFixed(1) + ' dB';
    e.className = 'num' + (Math.abs(g) < 0.25 ? '' : g < 0 ? ' down' : ' up');
  }
  drawInput();
  drawLevels();
}
let meterTime = 0;
function takeLevels(v) {
  const t = performance.now(), fall = FALL * Math.min(1, (t - meterTime) / 1000);
  meterTime = t;
  polls.push({t, v});
  while (polls[0].t < t - HOLD_S.at(-1) * 1000) polls.shift();
  for (let i = 0; i < PLACES; i++) {
    if (i === COMP_GAIN) i = COMP_IN;
    const x = v[i] || 0;
    levels[i] = Math.max(x, levels[i] - fall);
    if (x >= held[i][0] || t > held[i][1]) held[i] = [x, t + KEEP_MS];
  }
  const back = GAIN_FALL * Math.min(1, fall / FALL);               // OpenRig's CompMeter::follow
  gains = gains.map((g, s) => {
    const n = ((v[COMP_GAIN + s] ?? 64) - 64) / 2;
    return Math.abs(n) >= Math.abs(g) || n * g < 0 || Math.abs(n - g) <= back ? n : g + back * Math.sign(n - g);
  });
  if (t > inFrom) inTop = Math.max(inTop, v[IN] || 0);
  drawMeters();
}
async function watchLevels() {               // only while they can be seen, and this is the sound that plays
  const run = (metersOn && desk() || dynAsk()) && key && lib && !covered && !document.hidden && editing() && ed.hear && !wanted, t = performance.now();
  let wait = 200;
  if (run) {
    try {
      const of = ed.id, m = await api('GET', 'meters?since=' + (meterAt < 0 ? 4294967295 : meterAt) + specAsk() + dynAsk());
      meterAt = m.n;
      if (ed?.id === of) { takeLoud(m.s); takeLevels(m.v); takeDyn(m.d); }
      wait = Math.max(20, METER_MS - (performance.now() - t));
    } catch { wait = 2000; }
  } else if (dynNow || levels.some(x => x)) { noLevels(); drawMeters(); takeDyn(null); meterAt = -1; }
  setTimeout(watchLevels, wait);
}
const meterSwitch = () => btn(metersOn ? 'Meters: on' : 'Meters: off', () => {
  metersOn = !metersOn;
  localStorage.setItem('meters', metersOn ? 'on' : 'off');
  render();
}, '', 'Level meters');

// ---- the level column, beside the chain: hear one amp alone, left against right, and the loudness.
//
// Left against right: the pedal measures each path at its end (its levels after each block). The mixer's
// level, blend and pan are known, so each amp's share is worked out as the pedal's merge does it (dsp.c).
// Loudness: the pedal's analyser (the EQ graph's) gives the energy of 43 ms of a block's input or output, and
// the controller weighs it as LUFS does (BS.1770's K filter, orl_spectrum_kdb). The page moves the analyser
// between the ends of path A and B, the mixer and the end of the chain, 0.4 s each (longer when a busy pedal
// has sent less than two pieces by then), and works out the
// loudness of the whole sound from them: L = A x its left gain + B x its left gain, the share A and B have in
// common taken from what the mixer measures. All of it before the pedal's volume, so sounds compare
// whatever the volume knob does.

const HOLD_S = [3, 5, 10, 20], DWELL_MS = 400, DWELL_MAX_MS = 2000, DEAF_MS = 5000, GATE = -60, RELATIVE = 10, ENOUGH = 6, EVEN = 0.5;
const LEVEL_DB = 4 * 20 * Math.log10(2) / 127;                         // a built-in amp's Level: dB a step (amp_sim.c)
let holdS = HOLD_S.includes(+localStorage.getItem('memory')) ? +localStorage.getItem('memory') : 5;     // the memory, seconds
let target = parseFloat(localStorage.getItem('target'));                // the loudness all sounds should have; NaN = none
let polls = [], frames = [];                                            // {t, v}: the levels; {t, b, i, o}: loudness, dB
const rot = {b: -1, since: 0, until: 0, got: 0, heard: 0};              // the block being analysed; how much of it came; when the pedal last sent any
function forget() { polls = []; frames = []; noAdvice(); drawLevels(); }

// How much to turn the amps up or down to reach the target. It is worked out while you play and stays when you
// stop, so there is time to reach for the button: `steady` is the loudness it comes from, `advice` the dB shown
// (half a dB at a time), `handDb` the dB the player picked instead (null = follow the advice).
const ADVICE_MAX = 20, FADED = 2 * 6;                                   // FADED: 6 dB below the loudest, in the meters' steps
let steady = null, advice = null, handDb = null, adviceOf = '', adviceFrom = 0;   // the sound it is for, and since when
function noAdvice() { steady = null; advice = null; }
function playing() {                          // not fading out: that would ask for more and more
  const P = points(), bs = (P.two ? [P.aPeak, P.bPeak] : [P.end.b]).filter(b => b >= 0), t = performance.now();
  const top = since => polls.reduce((m, x) => x.t >= since ? Math.max(m, ...bs.map(b => x.v[AFTER + b] || 0)) : m, 0), all = top(adviceFrom);
  return all > 0 && top(Math.max(adviceFrom, t - 700)) >= all - FADED;
}
function advise(whole, held) {
  const st = ed.id + ' ' + hex(ed.st);
  if (st !== adviceOf) {                      // another sound, or this one was changed: measured again
    adviceOf = st;
    adviceFrom = performance.now();
    noAdvice();
  }
  if (whole != null && playing()) steady = whole;
  if (steady == null || isNaN(target)) { advice = null; return; }
  if (held && advice) return;                 // the mouse is on it: what it says is what it does
  const want = clamp(target - steady, -ADVICE_MAX, ADVICE_MAX);
  if (advice == null || Math.abs(want - advice) > 0.35) advice = Math.abs(want) < EVEN ? 0 : Math.round(want * 2) / 2;
}

const auditionable = () => !!ed && !!split()[0] && !split()[1];         // two paths with the full sound each
const soloNow = () => auditionable() && ed.solo || 0;                   // sent with the sound (editor.js)
function audition(v) {
  ed.solo = v;
  forget();
  send();
  render();
}

// Where to listen, from the sound as it is now: {b, side} (side 1 = the block's output), b -1 = nowhere
function points() {
  const lane = b => ed.st[AT.lane + b], on = b => !!fx(b)[0] && !empty(b), ord = order();
  const last = (bs, f = () => true) => ({b: bs.filter(f).at(-1) ?? -1, side: 1});
  if (!split()[0]) return {two: false, end: last(ord, on)};
  const path = l => ord.filter(b => lane(b) === l), after = path(3);
  const mix = {b: after[0] ?? -1, side: 0};                             // its input is what the mixer makes
  const end = last(after, on);
  return {two: true, a: last(path(1)), b: last(path(2)), aPeak: last(path(1), on).b, bPeak: last(path(2), on).b, mix,
    end: end.b < 0 ? mix : end};
}
const isTime = b => [9, 10].includes(catOf(b, fx(b)[1]));
// The pedal puts part of its volume in just before the first delay or reverb when it can (volume_before_time_fx
// and run_block_dsp in dsp.c). How much of it is in at point p, in dB: taken out again
function volumeIn(p) {
  if (p.b < 0) return 0;
  const lane = b => ed.st[AT.lane + b], ord = order(), two = !!split()[0];
  const seq = two ? [0, 1, 2, 3].flatMap(l => ord.filter(b => lane(b) === l)) : ord;
  let seen = false;
  for (const b of seq) {
    if (isTime(b)) seen = true;
    else if (seen && fx(b)[0] && !(isCab(b) || [4, 6, 7].includes(catOf(b, fx(b)[1])))) return 0;
  }
  if (!seen) return 0;
  const l = two ? lane(p.b) : -1, upTo = two ? seq.filter(b => l === 3 || lane(b) === 0 || lane(b) === l) : seq;
  let reached = false;
  for (const b of upTo) {
    if (b === p.b) { reached ||= p.side === 1 && isTime(b); break; }
    reached ||= isTime(b);
  }
  if (!reached) return 0;
  const v = (now.volume ?? 64) / 127, og = v <= 0.002 ? 0 : v >= 1 ? 2 : v <= 0.5 ? (2 * v) ** 2 * (0.4 + 0.6 * 2 * v) : 1 + (v - 0.5) * 2;
  return 20 * Math.log10(Math.max(1e-3, og / 2));                       // master_vol_curve / VOL_POST_GAIN
}
// The mixer's gains (dsp.c's merge): each path's, then [left, right] of each, with the phase of B
function mixer() {
  const s = split();
  let ga = s[3] / 96, gb = s[4] / 96;
  if (s[8] > 64) ga *= (127 - s[8]) / 63; else if (s[8] < 64) gb *= s[8] / 64;
  if (s[7] & 1) gb = -gb;
  const lr = (g, p) => { p /= 127; return [g * (p <= 0.5 ? 1 : 2 * (1 - p)), g * (p >= 0.5 ? 1 : 2 * p)]; };
  return {ga, gb, a: lr(ga, s[5]), b: lr(gb, s[6])};
}
const dbOf = g => 20 * Math.log10(Math.abs(g));

// The loudness at point p over the memory, in dB (K-weighted, before the volume): the 43 ms pieces above
// -60 dB, then those within 10 dB of their mean, as LUFS gates. null until there are enough: a busy pedal
// sends only a few a second, so the last ones of three times the memory do too.
function loudAt(p, since) {
  if (p.b < 0 || loudWaits()) return null;
  const from = t => frames.filter(f => f.b === p.b && f.t >= t).map(f => (p.side ? f.o : f.i) / 10).filter(x => x > GATE);
  let xs = from(since);
  if (xs.length < ENOUGH) xs = from(since - 2 * holdS * 1000).slice(-ENOUGH);
  const mean = ys => 10 * Math.log10(ys.reduce((s, x) => s + 10 ** (x / 10), 0) / ys.length);
  if (xs.length < ENOUGH) return null;
  const m = mean(xs);
  return mean(xs.filter(x => x > m - RELATIVE)) - volumeIn(p);
}
// The highest level at the end of block b over the memory, and now, in dB before the volume; null: nothing yet
function peakAt(b, since) {
  if (b < 0) return null;
  const v = polls.reduce((m, x) => x.t >= since ? Math.max(m, x.v[AFTER + b] || 0) : m, 0);
  return v ? (v - TOP) / 2 - volumeIn({b, side: 1}) : null;
}

function measure() {
  const P = points(), since = performance.now() - holdS * 1000, out = {P};
  const lufs = p => p == null ? null : -0.691 + p;
  if (!P.two) {
    out.whole = lufs(loudAt(P.end, since));
    return out;
  }
  const m = mixer(), path = (pt, peakB, g) => {
    const l = loudAt(pt, since), pk = peakAt(peakB, since), live = peakB < 0 ? 0 : levels[AFTER + peakB];
    if (!g) return {g, off: true, loud: null, peak: null, now: null, p: 0};              // nothing of it in the mixer
    return {g, off: false, loud: l == null ? null : lufs(l + dbOf(g)), peak: pk == null ? null : pk + dbOf(g),
      now: live ? (live - TOP) / 2 - volumeIn({b: peakB, side: 1}) + dbOf(g) : null, p: l == null ? null : 10 ** (l / 10)};
  };
  out.a = path(P.a, P.aPeak, m.ga);
  out.b = path(P.b, P.bPeak, m.gb);
  const [x, y] = [out.a, out.b];
  if (x.loud != null && y.loud != null) out.diff = {db: x.loud - y.loud, by: 'loudness'};
  else if (x.peak != null && y.peak != null) out.diff = {db: x.peak - y.peak, by: 'peaks'};
  if (soloNow()) return out;                                            // the whole sound isn't what plays
  const pA = x.p, pB = y.p, mix = loudAt(P.mix, since), end = loudAt(P.end, since);
  if (pA == null || pB == null) return out;
  const [al, ar] = m.a, [bl, br] = m.b, ca = (al + ar) / 2, cb = (bl + br) / 2, most = Math.sqrt(pA * pB);
  if (P.mix.b >= 0 && (mix == null || end == null)) return out;          // not all of it heard yet
  const pM = mix == null ? null : 10 ** (mix / 10);
  const c = pM != null && Math.abs(ca * cb) > 1e-3 ? clamp((pM - ca * ca * pA - cb * cb * pB) / (2 * ca * cb), -most, most) : 0;
  const both = (al * al * pA + bl * bl * pB + 2 * al * bl * c + ar * ar * pA + br * br * pB + 2 * ar * br * c) / 2;
  const after = pM && end != null ? 10 ** (end / 10) / pM : 1;           // what the effects after the mixer add
  if (both > 0) out.whole = lufs(10 * Math.log10(both * after));
  return out;
}

// Turning path `l` (1 = A, 2 = B; 0 = the only one) down or up by dB: its amp's Output (a capture) or Level
// (a built-in amp), or else its level in the mixer. {name, from, to, got, set}; null when nothing moves.
function turn(l, dB) {
  const lane = b => ed.st[AT.lane + b], on = b => !!fx(b)[0] && !empty(b);
  const amp = order().find(b => isAmp(b) && on(b) && (l === 0 || lane(b) === l));
  let put, name, to, got, from, low = 1;                               // low: as far down as it goes
  if (amp >= 0) {
    const nam = fx(amp)[1] === 0, i = nam ? 1 : 3;
    from = fx(amp)[2 + i];
    low = nam ? 1 : 0;
    to = clamp(Math.round(nam ? from * 10 ** (dB / 20) : from + dB / LEVEL_DB), low, 127);
    got = nam ? dbOf(to / from) : (to - from) * LEVEL_DB;
    name = `${blockTitle(amp)[0]}'s ${nam ? 'Output' : 'Level'}`;
    put = () => { fx(amp)[2 + i] = to; };
  } else if (l) {
    from = split()[2 + l];
    to = clamp(Math.round(from * 10 ** (dB / 20)), low, 127);
    got = from ? dbOf(to / from) : 0;
    name = `${l === 1 ? 'A' : 'B'} level`;
    put = () => { split()[2 + l] = to; };
  } else return null;
  return from > 0 ? {name, from, to, got, set: put, end: to === (dB > 0 ? 127 : low)} : null;
}
// The whole sound by dB: {what, moves, short}. Both amps move alike, so when one reaches its end first, both
// stop there: `short` is how far they go then.
function turnAll(dB) {
  const all = d => (split()[0] ? [1, 2] : [0]).map(l => turn(l, d)).filter(Boolean);
  let moves = all(dB), short = null;
  const ends = moves.filter(m => m.end && Math.abs(m.got) < Math.abs(dB) - 0.1);
  if (ends.length) {
    short = Math.min(...ends.map(m => Math.abs(m.got)));
    moves = all(Math.sign(dB) * short);
  }
  const what = moves.length > 1 ? 'both amps' : moves[0]?.name || 'the amp';
  return {what, moves: moves.filter(m => m.to !== m.from), short};
}
const signedDb1 = x => (x > 0 ? '+' : x < 0 ? '−' : '') + Math.abs(x).toFixed(1) + ' dB';
function apply(moves) {
  change(() => moves.forEach(m => m.set()));
  forget();
}

let lv = null;                                // the column's parts that change as levels come in
function levelsBox() {
  if (!auditionable()) ed.solo = 0;
  const P = points(), lane = b => ed.st[AT.lane + b];
  const ampIn = l => order().find(b => isAmp(b) && !empty(b) && lane(b) === l);
  const who = l => { const amp = ampIn(l); return amp >= 0 ? blockTitle(amp) : [`Path ${l === 1 ? 'A' : 'B'}`, '']; };
  const side = p => p < 64 ? 'L' : p > 64 ? 'R' : 'C';
  const parts = [h('div', {className: 'row lvtop'}, h('h2', {className: 'grow'}, 'Levels'),
    btn('Clear', forget, '', 'Forget what was measured and start again')),
    choice('Memory', HOLD_S.map(s => [s, s + ' s', `Peaks and loudness over the last ${s} seconds`]), holdS, v => {
      holdS = v;
      localStorage.setItem('memory', v);
      render();
    })];
  lv = {};
  if (auditionable()) {
    const [a, b] = [who(1)[0], who(2)[0]], s = soloNow();
    parts.push(h('div', {className: 'lvsec aud'}, choice('Audition', [
      [1, a, `Hear only ${a}, in the centre. The mixer stays as it is, and is saved as it is.`],
      [0, 'Both', 'Hear the mixer as it is'],
      [2, b, `Hear only ${b}, in the centre. The mixer stays as it is, and is saved as it is.`]], s, audition),
      s ? h('p', {className: 'warn'}, `You hear ${s === 1 ? a : b} alone, in the centre. The mixer is kept as it is: Both brings it back.`) : null));
  }
  if (!metersOn) {
    parts.push(h('p', {}, 'The meters are off.'));
    return h('div', {className: 'levels', role: 'complementary', 'aria-label': 'Levels'}, parts);
  }
  if (!ed.hear) parts.push(h('p', {}, 'The pedal plays the song\'s part, not this sound.'));
  const row = (l, title, name) => {
    const box = h('div', {className: 'lvrow'}, h('div', {className: 'row'}, h('b', {className: 'side'}, side(split()[4 + l])),
      h('span', {className: 'grow'}, title, name && h('small', {}, ' ' + name))),
    h('div', {className: 'meter'}, h('i'), h('b', {className: 'hold'})), h('div', {className: 'row nums'}, h('span', {className: 'pk'}), h('span', {className: 'lu'})));
    box.dataset.path = l;
    return box;
  };
  if (P.two && !split()[1]) {
    lv.a = row(1, ...who(1));
    lv.b = row(2, ...who(2));
    lv.diff = h('p', {className: 'diff'});
    lv.fix = h('div', {className: 'fix'});
    parts.push(h('div', {className: 'lvsec', title: 'Each amp\'s path as it leaves the mixer, with its level, blend and pan: the highest level over the memory, and the loudness (LUFS, as if that path were alone in the centre)'},
      h('h3', {}, 'Left and right'), lv.a, lv.b, lv.diff, lv.fix));
  }
  lv.whole = h('div', {className: 'big'});
  lv.vs = h('p', {className: 'diff'});
  lv.wake = btn('Measure the loudness', measureLoud, '', 'Turn the live spectrum off and measure the loudness');
  lv.by = select([...Array(4 * ADVICE_MAX + 1).keys()].map(i => opt(ADVICE_MAX - i / 2, '')), 0, v => {
    handDb = +v === 0 || +v === advice ? null : +v;                     // the measured one, or Auto: it follows again
    drawLevels();
  }, 'How much to raise or lower');
  lv.by.title = 'Follows what is measured. Pick another to use that instead; Auto follows again.';
  lv.go = btn('', () => {
    const {moves} = turnAll(handDb ?? advice ?? 0);
    handDb = null;
    fixPressed = true;
    apply(moves);
  }, 'grow');
  lv.turn = h('div', {className: 'row turn'}, lv.by, lv.go);
  const field = h('input', {type: 'number', step: 0.5, min: -60, max: 0, value: isNaN(target) ? '' : target, 'aria-label': 'Target loudness (LUFS)',
    onchange: () => { target = field.value === '' ? NaN : clamp(+field.value, -60, 0); localStorage.setItem('target', target); advice = null; drawLevels(); }});
  lv.field = field;
  parts.push(h('div', {className: 'lvsec', title: 'The whole sound, as LUFS measures it (K-weighted, over the memory, the quiet moments left out), before the pedal\'s volume. Play the same thing on each sound and match them.'},
    h('h3', {}, 'Loudness'), h('div', {className: 'row whole'}, lv.whole, lv.wake),
    h('div', {className: 'row target'}, h('span', {}, 'Target'), field, h('span', {className: 'small'}, 'LUFS'),
      btn('Use this sound\'s', () => { const w = measure().whole; if (w != null) { target = Math.round(w * 2) / 2; localStorage.setItem('target', target); field.value = target; advice = null; drawLevels(); } }, '', 'Make this sound\'s loudness the target')),
    lv.vs, lv.turn));
  return h('div', {className: 'levels', role: 'complementary', 'aria-label': 'Levels'}, parts);
}

const dbText = x => x == null ? '–' : x.toFixed(1);
// The EQ graph's live spectrum has the pedal's analyser, so nothing new comes in. What was measured before would
// go on fading from the memory and look alive: it is forgotten instead.
const loudWaits = () => !!eqSpectrumBox();
function measureLoud() {                      // gives the analyser back, by turning the spectrum off
  eqSpectrumBox()?.setShow('off');
  render();
}
// The mouse is on its way to press this, so it keeps still. Not after a press, until the mouse comes back
let fixPressed = false;
addEventListener('pointermove', e => { if (fixPressed && !e.target.closest?.('.fix, .turn')) fixPressed = false; });
const aimed = box => !fixPressed && box.matches(':hover');
function fixButton(box, moves, text) {        // the same button stays while it says the same, or the mouse is on it
  if (box.dataset.k && aimed(box)) return;
  const k = moves ? text + moves.map(m => m.to).join() : '';
  if (box.dataset.k === k) return;
  box.dataset.k = k;
  box.replaceChildren(...moves ? [btn(text, () => { fixPressed = true; apply(moves); }, 'grow', text)] : []);
}
function drawLevels() {
  if (!lv?.whole?.isConnected || !editing()) return;
  const m = measure(), names = l => (ampName(l) || `Path ${l === 1 ? 'A' : 'B'}`);
  const bar = (box, x) => {
    const at = y => y == null ? 0 : clamp((y + 54) / 54, 0, 1), [cover, hold] = box.querySelector('.meter').children;
    cover.style.transform = `scaleX(${1 - at(x.now)})`;
    hold.style.left = `calc(${at(x.peak) * 100}% - 1px)`;
    hold.hidden = x.peak == null;
    box.querySelector('.pk').textContent = x.off ? 'off in the mixer' : `peak ${dbText(x.peak)} dB`;
    box.querySelector('.lu').textContent = x.off ? '' : `${dbText(x.loud)} LUFS`;
  };
  if (lv.a && m.a) {
    bar(lv.a, m.a);
    bar(lv.b, m.b);
    const d = m.diff, louder = d && (d.db > 0 ? 1 : 2), by = d && Math.abs(d.db);
    lv.diff.textContent = m.a.off || m.b.off ? `${names(m.a.off ? 1 : 2)} is off in the mixer.` : !d ? 'Play to compare them.' : by < EVEN ? `Even, within ${EVEN} dB (${d.by}).`
      : `${names(louder)} is ${by.toFixed(1)} dB louder (${d.by}).`;
    lv.diff.title = lv.diff.textContent;         // the box keeps two lines: a long amp name is cut, in full here
    const t = d && by >= EVEN && turn(louder, -by), mv = t && t.to !== t.from && t;
    fixButton(lv.fix, mv && [mv], mv && `Lower ${mv.name}: ${mv.from} → ${mv.to} (${signedDb1(mv.got)})`);
  }
  const waits = loudWaits();
  lv.whole.textContent = waits ? 'Paused' : soloNow() ? 'Shows with Both' : m.whole == null ? '– LUFS' : `${m.whole.toFixed(1)} LUFS`;
  lv.whole.classList.toggle('dim', m.whole == null || !!soloNow());
  const off = m.whole != null && !isNaN(target) ? m.whole - target : null;
  if (waits) noAdvice();
  advise(waits ? null : m.whole, aimed(lv.turn) || CSS.supports('selector(:open)') && lv.by.matches(':open'));
  const dB = handDb ?? advice ?? 0, {what, moves, short} = turnAll(dB || 1), up = dB >= 0;
  lv.vs.textContent = dB && short != null ? short < 0.1 ? `No room left: an amp is as ${up ? 'high' : 'low'} as it goes.` : `Only ${short.toFixed(1)} dB of room left: the button does that much.`
    : waits ? 'The EQ\'s live spectrum is on. The pedal can measure only one of them.' : soloNow() ? 'You hear one amp alone.' : m.whole == null && deaf() ? 'The pedal sends no measurements. It may be too busy.' : isNaN(target) ? 'Set a target to match your sounds to.'
    : off == null ? 'Play to measure.' : Math.abs(off) < EVEN ? 'On the target.' : `${Math.abs(off).toFixed(1)} dB ${off > 0 ? 'above' : 'below'} the target.`;
  lv.vs.title = lv.vs.textContent;
  lv.wake.hidden = !waits;
  for (const o of lv.by.options) {            // only what changes: the list may be open
    const v = +o.value, num = v ? signedDb1(v) : '0 dB', say = v === advice ? 'Auto: ' + num : v ? num : 'Auto';
    if (o.text !== say) o.text = say;
  }
  if (+lv.by.value !== dB) lv.by.value = dB;
  const say = `${up ? 'Raise' : 'Lower'} ${what}`;
  if (lv.go.textContent !== say) { lv.go.textContent = lv.go.title = say; lv.go.setAttribute('aria-label', say); }
  lv.go.disabled = !dB || !moves.length;
}
function ampName(l) {
  const amp = order().find(b => isAmp(b) && !empty(b) && ed.st[AT.lane + b] === l);
  return amp >= 0 ? blockTitle(amp)[0] : '';
}

// The pedal is asked and sends nothing: its analyser only gets the time the sound leaves over
const deaf = () => rot.b >= 0 && performance.now() - rot.heard > DEAF_MS;
// Which block the analyser looks at now: each in turn, DWELL_MS each, while nothing else needs it
function listenTo() {
  const P = points(), pts = !P.two ? [P.end] : soloNow() ? [P.a, P.b] : [P.a, P.b, P.mix, P.end];
  return [...new Set(pts.map(p => p.b).filter(b => b >= 0))];
}
function specAsk() {
  const bs = metersOn && desk() && !eqSpectrumBox() ? listenTo() : [];
  if (!bs.length) { rot.b = -1; frames = []; return ''; }
  const t = performance.now();
  if (rot.b < 0) rot.heard = t;
  if (!bs.includes(rot.b) || (bs.length > 1 && t >= rot.until + (rot.got > 1 ? 0 : DWELL_MAX_MS - DWELL_MS))) {
    rot.b = bs[(bs.indexOf(rot.b) + 1) % bs.length];
    rot.since = 0;
    rot.until = t + DWELL_MS;
    rot.got = 0;
  }
  return `&spec=${rot.b}&ss=${rot.since}`;
}
function takeLoud(s) {
  if (!s || s.b !== rot.b) return;
  const t = performance.now(), keep = t - HOLD_S.at(-1) * 1000;
  if (s.n) rot.since = s.n;
  if (s.e.length) { rot.got += s.e.length; rot.heard = t; }
  for (const [i, o] of s.e) frames.push({t, b: s.b, i, o});
  while (frames.length && frames[0].t < keep) frames.shift();
}

// ---- the chain

const chosenTile = () => (shown === 'mix' && !split()[0]) || (shown === 'pedals' && ed.amp) || hidden(shown) ? 3 : shown;
function pick(x) { shown = x; render(); }
function fixed(id, kind, name, hue, end) {   // a tile that stays where it is; `id`: what it opens, if anything
  const at = id === 'out' ? OUT : id === 'in' ? IN : -1;                                       // the level it shows
  return h(id ? 'button' : 'div', {className: 'node fixed' + (end ? ' end' : '') + (id && chosenTile() === id ? ' here' : ''), style: '--hue:' + hue,
    ...id && {type: 'button', onclick: () => pick(id)}}, h('b', {}, kind), name, at < 0 ? '' : [meterNumber(at), meter(at)]);
}
function tile(b) {
  const [kind, name] = blockTitle(b), on = !!fx(b)[0] && !empty(b);
  return h('div', {className: 'node tile' + (on ? '' : ' off') + (chosenTile() === b ? ' here' : ''), 'data-block': b, style: '--hue:' + HUE[catOf(b, fx(b)[1])]},
    h('button', {type: 'button', className: 'face', title: name, onclick: () => pick(b)}, h('b', {}, kind), h('span', {}, name)),
    onOff(b, on ? 'led lit' : 'led', ''), on && meter(AFTER + b));
}
const onOff = (b, cls, text) => {
  const on = !!fx(b)[0] && !empty(b);
  return btn(text, () => change(() => { fx(b)[0] = on ? 0 : 1; }), cls, `${on ? 'Turn off' : 'Turn on'} ${blockTitle(b).join(' ')}`, empty(b) || (b === 13 && noCab2()));
};

function flow() {
  const two = !!split()[0], lane = (n, name, kids) => h('div', {className: 'lane l' + n, 'data-lane': n}, two && h('b', {}, name), h('div', {className: 'nodes'}, kids));
  const tiles = n => order().filter(b => n < 0 || ed.st[AT.lane + b] === n).filter(b => !hidden(b)).map(tile);
  const input = fixed('in', 'Input', h('span', {id: 'inname'}, trimName()), '#8fa3b5'), eq = fixed('master', 'Master EQ', h('span', {id: 'master'}, masterState()), '#5fcf80', true);
  eq.classList.toggle('off', !masterOn());
  const out = fixed('out', 'Output', h('span', {id: 'outname'}, limiterName()), '#8fa3b5', true);
  out.classList.add('out');
  const box = h('div', {className: 'flow'}, two ? [
    lane(0, 'Before', [input, ...tiles(0), fixed('mix', 'Split', split()[1] ? 'Lows / highs' : 'A + B', '#45d0c5', true)]),
    h('div', {className: 'fork'}, lane(1, 'Path A', tiles(1)), lane(2, 'Path B', tiles(2))),
    lane(3, 'After', [fixed('mix', 'Mixer', soloNow() ? h('span', {className: 'warn'}, `${soloNow() === 1 ? 'A' : 'B'} only`) : 'A + B', '#e0b040'), ...tiles(3), eq, out])]
    : lane(-1, '', [input, ...tiles(-1), eq, out]));
  dragTiles(box, two);
  return box;
}

function dragTiles(box, two) {
  box.addEventListener('pointerdown', e => {
    const t = e.target.closest('.tile');
    if (!t || e.button || e.target.closest('.led')) return;
    let moving = false;
    const was = [...box.querySelectorAll('.tile')].map(x => x.dataset.block + x.closest('.lane').dataset.lane).join();
    const step = m => {
      if (!moving && Math.hypot(m.clientX - e.clientX, m.clientY - e.clientY) < 6) return;
      moving = paused = true;
      t.classList.add('drag');
      const far = l => { const r = l.getBoundingClientRect(); return Math.max(r.top - m.clientY, m.clientY - r.bottom, 0); };
      const lane = [...box.querySelectorAll('.lane')].reduce((a, l) => far(l) < far(a) ? l : a);
      const others = [...lane.querySelectorAll('.tile')].filter(x => x !== t), rects = others.map(x => x.getBoundingClientRect());
      const y = rects.length && Math.min(Math.max(m.clientY, rects[0].top + 1), rects.at(-1).bottom - 1);
      const at = rects.findIndex(r => y < r.top || (y <= r.bottom && m.clientX < r.left + r.width / 2));
      const row = lane.querySelector('.nodes'), before = others[at] || row.querySelector('.end');
      if (t.parentNode !== row || t.nextElementSibling !== before) row.insertBefore(t, before);
      if (m.clientY < 80) scrollBy(0, -12);
      if (m.clientY > innerHeight - 40) scrollBy(0, 12);
    };
    const end = () => {
      removeEventListener('pointermove', step);
      removeEventListener('pointerup', end);
      removeEventListener('pointercancel', end);
      if (!moving) return;
      const stop = c => { c.stopPropagation(); c.preventDefault(); };                // the click that ends a drag
      addEventListener('click', stop, true);
      setTimeout(() => removeEventListener('click', stop, true));
      paused = false;
      t.classList.remove('drag');
      const now = [...box.querySelectorAll('.tile')];
      if (now.map(x => x.dataset.block + x.closest('.lane').dataset.lane).join() === was) return;
      shown = +t.dataset.block;
      change(() => {
        ed.st.set(withHidden(now.map(x => +x.dataset.block)), AT.order);
        if (two) for (const x of now) ed.st[AT.lane + +x.dataset.block] = +x.closest('.lane').dataset.lane;
      });
    };
    addEventListener('pointermove', step);
    addEventListener('pointerup', end);
    addEventListener('pointercancel', end);
  });
}

// ---- the page

function detail() {
  const x = chosenTile();
  if (x === 'master') return masterPanel();
  if (x === 'out') return outPanel();
  if (x === 'in') return inPanel();
  if (x === 'pedals') return pedalPanel();
  if (x === 'mix') {
    return h('div', {className: 'panel', style: '--hue:#e0b040'}, h('h2', {}, h('b', {}, 'Two paths'), 'Mixer'), h('div', {className: 'knobs'}, pathSettings()));
  }
  const [kind, name] = blockTitle(x), on = !!fx(x)[0] && !empty(x);
  return h('div', {className: 'panel', style: '--hue:' + HUE[catOf(x, fx(x)[1])]},
    h('div', {className: 'row'}, h('h2', {className: 'grow'}, h('b', {}, kind), name), onOff(x, on ? 'go' : '', on ? 'ON' : 'off')),
    on && metersOn && (catOf(x, fx(x)[1]) === 2 ? compMeters(SLOT[x]) : h('div', {className: 'level'}, 'Level after this block', meter(AFTER + x), meterNumber(AFTER + x))),
    h('div', {className: 'knobs'}, settings(x)));
}

// A compressor's meters, as in OpenRig's compressor card: what it does to the level against bypass, and its levels in and out
const compMeters = s => h('div', {className: 'compmeters'},
  h('div', {className: 'level', title: `What the compressor does to your level right now, against bypass: orange to the left is turning it down (a hard pick), green to the right is lifting it (a fading note, the sustain). Marks every 6 dB, up to ${GAIN_SPAN} dB each way.`},
    h('span', {}, 'Gain'), h('div', {className: 'gmeter', 'data-g': s}, h('i')), h('small', {className: 'num', 'data-gn': s})),
  h('div', {className: 'level', title: 'The level going into the compressor (peak)'}, h('span', {}, 'In'), meter(COMP_IN + s), meterNumber(COMP_IN + s)),
  h('div', {className: 'level', title: 'The level coming out of the compressor (peak): even picking shows as a steady Out'}, h('span', {}, 'Out'), meter(COMP_OUT + s), meterNumber(COMP_OUT + s)));

function soundTitle(t) {                     // with a pencil to rename it, and Delete
  const name = h('h1', {}, t ? t.name : '?'), box = h('div', {className: 'row title'}, name);
  const back = () => box.replaceChildren(name, pen, del);
  const del = btn('Delete', () => deleteSound(t), 'del', t?.amp ? 'Delete this amp preset' : 'Delete this sound', !t);
  const pen = btn('✎', () => {
    let done = false;
    const end = save => {                    // taking the field away makes it lose the focus too
      if (done) return;
      done = true;
      const now = plain(i.value).trim();
      back();
      if (save && now && now !== t.name) toneChange('POST', t, now);
    };
    const i = h('input', {value: t.name, maxLength: MAX.part, autocomplete: 'off', 'aria-label': 'Name of the sound', onblur: () => end(true),
      onkeydown: e => { if (e.key === 'Enter') end(true); if (e.key === 'Escape') end(false); }});
    box.replaceChildren(i);
    i.focus();
    i.select();
  }, 'icon', 'Rename this sound', !t);
  back();
  return box;
}

function viewDesk() {
  const t = tone(ed.id), from = ed.from, s = from && song(from.song);
  if (meterOf !== ed.id) { meterOf = ed.id; noLevels(); polls = []; frames = []; noAdvice(); handDb = null; }
  barBox = h('div', {className: 'tools'});
  bar();
  return [
    h('div', {className: 'row'},
      s && !from.side && btn('← ' + s.name, () => show({tab: 'songs', id: from.song, back: from.back}), '', 'Back'),
      h('div', {className: 'grow'}, soundTitle(t), s && h('span', {className: 'small'}, `${s.parts[from.part]?.name}, ${s.name}`), ed.amp && ampHelp()), ed.amp ? null : tempoRow()),
    barBox,
    ed.own && h('p', {}, 'Includes the settings this part had of its own.'),
    h('div', {className: 'row paths'}, pathsPicker(), h('span', {className: 'small'}, ed.amp ? 'Drag a tile to move it, click it for its settings' : 'Drag a tile to move it, click it for its settings. Right-click a slider to put it on a pedal'), ed.amp ? addRow() : pedalButtons(), h('span', {className: 'grow'}), meterSwitch()),
    h('div', {className: 'work'}, flow(), levelsBox(), detail())];
}
