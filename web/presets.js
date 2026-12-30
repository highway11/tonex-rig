// Favourite effects and amp presets.
//
// A favourite is one effect block with all it has of its own: `lib.favs`, as store.c keeps it (fav_t in rig_jam.h).
// An amp preset is a sound marked `amp` that holds only amps, cabs, gate, EQs and the two paths' mixer. Both are copied
// into a sound: changing one later doesn't change the sounds it was used in.
'use strict';
const TONE_CATS = [1, 4];                    // what goes with the amps: gate and EQs
const FAVS_MAX = 60, UNIT = 22, NO_BLOCK = 0x7F;
const EMPTY = 4 << 3;                        // an unused block: an EQ that is off and flat (jam_empty)
let sideAmps = false;                        // the list on the left shows the amp presets (desk.js)
const sounds = () => tones.filter(t => !t.amp), amps = () => tones.filter(t => t.amp);

// ---- one block of any state `st` (with each EQ's own bands: spreadEqs)

const blockOf = (st, b) => st.subarray(AT.fx + b * 6, AT.fx + b * 6 + 6);
const catIn = (st, b) => catOf(b, blockOf(st, b)[1]);
const unitIn = (st, b) => [0, 1].map(u => st.subarray(AT.mtap + u * UNIT, AT.mtap + (u + 1) * UNIT)).find(u => u[0] === b);
const isTap = (st, b) => b < 14 && !isAmp(b) && !isCab(b) && catIn(st, b) === 9 && subOf(blockOf(st, b)[1]) === 6;
function freeUnit(u) { u.fill(0); u[0] = NO_BLOCK; for (let i = 0; i < 4; i++) u[2 + i * 5 + 3] = 64; }
function cutsIn(st, b) {                     // [low, high, slopes | CUT_SET]. Block 5's are the sound's
  return b === 5 ? [st[AT.eqCut], st[AT.eqCut + 1], st[AT.tone + 4] >> LO_SLOPE & 15 | CUT_SET] : [...ownCut(st, b)];
}
function setCutsIn(st, b, c) {
  const none = !(c[2] & CUT_SET);
  if (b !== 5) return ownCut(st, b).set(none ? [0, 0, 0] : c);
  st.set(none ? [0, 127] : c.slice(0, 2), AT.eqCut);
  st[AT.tone + 4] = st[AT.tone + 4] & ~(15 << LO_SLOPE) | (none ? 0 : (c[2] & 15) << LO_SLOPE);
}
function blank(st, b) {
  const u = unitIn(st, b);
  if (u) freeUnit(u);
  blockOf(st, b).set([0, EMPTY, 64, 64, 64, 64]);
  st[AT.div + b] = st[AT.vol + b] = 0;
  st.fill(0, AT.ext + b * 4, AT.ext + b * 4 + 4);
  st.fill(0, AT.eqOwn + b * EQ_OWN, AT.eqOwn + b * EQ_OWN + 32);
  if (b < 12) dynBands(st, b).fill(0);
  setCutsIn(st, b, [0, 0, 0]);
}
const isBlank = (st, b) => blockOf(st, b).every((x, i) => x === [0, EMPTY, 64, 64, 64, 64][i]);
// What the pedal has one of for all delays, all reverbs or all freezes (fav_t.wide): [low cut, 127 - high cut, ducking or the
// Shimmer Plate's interval], or the motion. null: nothing for this kind
function wideIn(st, b) {
  const cat = catIn(st, b), sub = subOf(blockOf(st, b)[1]), wet = AT.tone + (cat === 10 ? 2 : 0);
  if (cat === 9 || cat === 10) return [st[wet], 127 - st[wet + 1], cat === 9 ? st[AT.duck] : sub === 7 ? st[AT.rev] & 3 : 0];
  return cat === 12 && sub < 2 ? [st[AT.motion], 0, 0] : null;
}
function setWide(st, b, [low, high, more] = [0, 0, 0]) {
  const cat = catIn(st, b), wet = AT.tone + (cat === 10 ? 2 : 0);
  if (!wideIn(st, b)) return;
  if (cat === 12) { st[AT.motion] = low; return; }
  st.set([low, 127 - high], wet);
  if (cat === 9) st[AT.duck] = more; else st[AT.rev] = st[AT.rev] & ~3 | more & 3;
}
function take(st, b) {                       // as a favourite has it
  const x = blockOf(st, b), cat = catIn(st, b), f = {m: typeOf(cat, subOf(x[1])), p: [...x.slice(2)]}, u = isTap(st, b) && unitIn(st, b);
  f.ext = [...st.slice(AT.ext + b * 4, AT.ext + b * 4 + 4)];
  f.own = cat === 4 ? [...(bandEq(st, b) ? ownBands(st, b) : Array(32).fill(0)), ...cutsIn(st, b)] : u ? [...u.slice(1)] : dynEq(st, b) ? [...dynBands(st, b)].map((x, i, all) => all.every((y, k) => y === DYN_USUAL[k]) ? 0 : x) : [];
  if (cat === 4 && f.own[32] === 0 && f.own[33] === 127) f.own.fill(0, 32);
  for (const k of ['ext', 'own']) if (!f[k].some(Boolean)) delete f[k];
  if (st[AT.vol + b] && st[AT.vol + b] !== 64) f.vol = st[AT.vol + b];
  if (st[AT.div + b]) f.div = st[AT.div + b];
  const wide = wideIn(st, b);
  if (wide?.some(Boolean)) f.wide = wide;
  return f;
}
function give(st, b, f, on) {
  blank(st, b);
  blockOf(st, b).set([on ? 1 : 0, f.m, ...f.p || [0, 0, 0, 0]]);
  st.set(f.ext || [0, 0, 0, 0], AT.ext + b * 4);
  st[AT.vol + b] = f.vol || 0;
  st[AT.div + b] = f.div || 0;
  if (dynEq(st, b)) dynBands(st, b).set(f.own?.some(Boolean) ? f.own : DYN_USUAL);
  if (kindIn(f.m) === 4) {
    if (bandEq(st, b)) ownBands(st, b).set(f.own?.[31] & VALID ? f.own.slice(0, 32) : eqStart(START[subOf(f.m)]));
    if (f.own?.[34] & CUT_SET) setCutsIn(st, b, f.own.slice(32));
  } else if (isTap(st, b) && f.own) {        // a unit that is free, or that another block let go of
    const u = [0, 1].map(n => st.subarray(AT.mtap + n * UNIT, AT.mtap + (n + 1) * UNIT)).find(x => x[0] === b || x[0] >= 14 || !isTap(st, x[0]));
    if (u) u.set([b, ...f.own]);
  }
}

// One control of a block, as a song part's tweaks have it: they are made on the touchscreen (ctl_set in rig_ctl.c, whose field
// numbers these are). `st` with each EQ's own bands.
const MIX = 14, TAPS = [0, 16, 0, 127, 35, 123, 32, 0, 127, 92, 127, 48, 0, 127, 30, 123, 64, 0, 127, 97, 127];
function ctlSet(st, b, field, v) {
  const bit = (at, mask) => { st[at] = v ? st[at] | mask : st[at] & ~mask; };
  if (b === MIX) return field === 87 ? bit(AT.split + 7, 1) : void (st[AT.split + field - 80] = v);
  if (field < 5) return void (blockOf(st, b)[field ? 1 + field : 0] = v);
  if (field < 9) return void (st[AT.ext + b * 4 + field - 5] = v);
  const cat = catIn(st, b), wet = AT.tone + (cat === 10 ? 2 : 0), e = ownBands(st, b);
  if (field >= 20 && field <= 23) {          // an EQ's cuts and their slopes: 0-3 = 6, 12, 18, 24 dB
    const c = cutsIn(st, b), at = field === 22 ? 0 : 2;
    if (!(c[2] & CUT_SET)) c.splice(0, 3, 0, 127, 0);
    if (field < 22) c[field - 20] = v; else c[2] = c[2] & ~(3 << at) | (v < 2 ? v ^ 1 : v) << at;
    return setCutsIn(st, b, [c[0], c[1], c[2] | CUT_SET]);
  }
  switch (field) {
    case 9: st[AT.vol + b] = v === 64 ? 0 : v; return;
    case 10: st[AT.div + b] = v; return;
    case 11: case 12: st[wet + field - 11] = v; return;
    case 13: st[AT.duck] = v; return;
    case 14: st[AT.rev] = st[AT.rev] & ~3 | v; return;
    case 15: st[AT.motion] = v; return;
    case 16: return bit(AT.tone + 4, KILL_DRY);
    case 17: return bit(AT.fxx, LOG_MIX);
    case 18: return bit(AT.fxx, UNITY);
    case 19: return bit(AT.tone + 4, GATE_KEY);
  }
  if (isTap(st, b)) {
    const unit = n => st.subarray(AT.mtap + n * UNIT, AT.mtap + (n + 1) * UNIT);
    let u = unitIn(st, b);
    if (!u) {
      u = [unit(0), unit(1)].find(x => x[0] >= 14 || !isTap(st, x[0]));
      if (!u) return;
      u.set([b, ...TAPS]);
    }
    if (field < 72) u[field - 32] = v;
    else {
      const time = Math.min(MTAP_MAX, u[1] & 1 ? Math.floor((v * MTAP_MAX + 63) / 127) : Math.floor(v * MTAP_ONE / 48));
      u.set([time >> 7, time & 127], 2 + (field - 72) * 5);
    }
    return;
  }
  if (dynEq(st, b)) {
    const d = dynBands(st, b);
    if (!d.some(Boolean)) d.set(DYN_USUAL);
    return void (d[field - 32] = v);
  }
  if (!bandEq(st, b)) return;
  if (!(e[31] & VALID)) { const s = st.subarray(AT.eqExt, AT.eqExt + 32); e.set(s[31] & VALID ? s : eqStart('g10')); }
  if (field === 24 || field === 25) e[31] = v ? e[31] | field - 23 : e[31] & ~(field - 23);
  else if (field === 26) fiveBands(e, !!v);
  else e[field - 32] = v;
}

// ---- favourites

const favKind = f => EFFECTS[kindIn(f.m)][0], favType = f => EFFECTS[kindIn(f.m)][1][subOf(f.m)][0];
function beforeAmps(b) {                     // where the block sits now
  const lane = split()[0] ? ed.st[AT.lane + b] : -1, line = order().filter(o => lane < 0 || ed.st[AT.lane + o] === lane), amp = line.findIndex(o => isAmp(o) && fx(o)[0]);
  return amp >= 0 ? line.indexOf(b) < amp : lane === 0;
}
function favRow(b) {                         // in the settings of an effect block
  const cat = catOf(b, fx(b)[1]), list = lib.favs.filter(f => !ed.amp || TONE_CATS.includes(kindIn(f.m)));
  const kinds = CATS.filter(c => list.some(f => kindIn(f.m) === c));
  const load = list.length > 0 && select([opt('', 'Load a favorite...'), ...kinds.map(c => h('optgroup', {label: EFFECTS[c][0]},
    list.filter(f => kindIn(f.m) === c).map(f => opt(f.id, f.name))))], '', v => v && loadFav(b, +v), 'Load a favorite');
  const save = cat !== 1 && !isBlank(ed.st, b) && btn('Save as a favorite', () => saveFav(b));
  return load || save ? [h('div', {className: 'row favs'}, load && h('div', {className: 'grow'}, load), save)] : [];
}
function loadFav(b, id) {
  const f = lib.favs.find(x => x.id === id);
  if (!f || noRoom(b, f.m)) return;
  change(() => {
    give(ed.st, b, f, true);
    if (effectBlocks(kindIn(f.m)).length === 1) setWide(ed.st, b, f.wide);      // else they are another one's too
  });
  ed.favs[b] = f.id;
}
function saveFav(b) {
  const f = take(ed.st, b), from = lib.favs.find(x => x.id === ed.favs[b] && x.m === f.m);
  const typed = prompt('Name of the favorite', from ? from.name : favType(f).slice(0, MAX.part).trim());
  const name = typed && plain(typed).trim().slice(0, MAX.part).trim();
  if (!name) return;
  const was = lib.favs.find(x => x.name === name);
  if (was && !confirm(`Replace the favorite "${name}" with these settings?\nSounds it was used in don't change.`)) return;
  if (!was && lib.favs.length >= FAVS_MAX) return toast(`${FAVS_MAX} favorites is the limit`);
  if (beforeAmps(b)) f.before = true;
  const now = {id: was ? was.id : newId(lib.favs), name, ...f};
  if (was) lib.favs[lib.favs.indexOf(was)] = now; else lib.favs.push(now);
  ed.favs[b] = now.id;
  edited();
  toast(`"${name}" is a favorite`);
}
function viewFavs() {
  const row = f => h('li', {className: 'fav', style: '--hue:' + HUE[kindIn(f.m)]}, h('div', {className: 'favname'}, text(f.name, MAX.part, 'Name of the favorite', v => {
    if (lib.favs.some(x => x !== f && x.name === v)) toast('Another favorite has that name'); else f.name = v;
    edited();
  })), h('span', {className: 'small'}, `${favKind(f)}: ${favType(f)}`),
  select([opt(1, 'Before the amps'), opt(0, 'After the amps')], f.before ? 1 : 0, v => { if (+v) f.before = true; else delete f.before; edited(); }, 'Where Jam mode puts ' + f.name),
  btn('✕', () => { if (confirm(`Delete the favorite "${f.name}"?\nSounds it was used in don't change.${lib.boards.some(b => b.sw.some(s => s[0] === 1 && s[1] === f.id)) ? ' It also goes from your jam boards.' : ''}`)) { lib.favs = lib.favs.filter(x => x !== f); dropFromBoards(f.id); edited(); } }, 'icon del', 'Delete the favorite ' + f.name));
  return [h('h2', {}, 'Favorite effects'),
    h('p', {}, 'An effect with its settings, to load into any sound. To make one, open a sound, choose an effect and press "Save as a favorite". To change one, load it, adjust it and save it under the same name.'),
    lib.favs.length > 0 && h('ul', {className: 'list'}, lib.favs.map(row))].filter(Boolean);
}

// ---- amp presets: in the editor

const hidden = b => !!ed?.amp && Number.isInteger(b) && !isAmp(b) && !isCab(b) && isBlank(ed.st, b);
const withHidden = list => [...list, ...order().filter(b => !list.includes(b))];
const ampHelp = () => h('p', {className: 'amphelp'}, 'Amp preset: amps, cabs, gate and EQs. Sounds made with it don\'t change when you change it.');
function addTone(cat, lane) {                // a gate in front, or an EQ behind the amp and cab of that path (-1: there is one path)
  const b = EQ_SLOTS.find(hidden);
  if (b === undefined) return toast('Every block is used');
  change(() => {
    const line = order().filter(o => o !== b), mine = o => lane < 0 || ed.st[AT.lane + o] === lane;
    const at = cat === 1 ? 0 : line.findLastIndex(o => mine(o) && (isAmp(o) || isCab(o)) && fx(o)[0]) + 1;
    line.splice(at || (cat === 1 ? 0 : line.length), 0, b);
    ed.st.set(line, AT.order);
    ed.st[AT.lane + b] = Math.max(lane, 0);
    give(ed.st, b, cat === 4 ? {m: typeOf(4, 6), p: [64, 64, 64, 64], own: [...eqStart('p5'), 0, 0, 0]} : {m: typeOf(1, 0), p: EFFECTS[1][1][0][2].map(p => p[1])}, true);
  });
  shown = ed.open = b;
  render();
}
function addRow() {
  const gate = EQ_SLOTS.some(b => catOf(b, fx(b)[1]) === 1);
  return h('div', {className: 'row wrap'}, split()[0] ? [btn('Add an EQ to path A', () => addTone(4, 1)), btn('Add an EQ to path B', () => addTone(4, 2))] : btn('Add an EQ', () => addTone(4, -1)),
    !gate && btn('Add a gate', () => addTone(1, split()[0] ? 0 : -1)));
}

// ---- amp presets: from and into a sound

const goesWithAmps = (st, b) => blockOf(st, b)[0] === 1 && TONE_CATS.includes(catIn(st, b));      // a gate or EQ that is on
function ampsOf(old) {                       // what an amp preset keeps of a sound
  const st = old.slice();
  for (const b of EQ_SLOTS) if (!goesWithAmps(st, b)) blank(st, b);
  st.set([0, 127, 0, 127], AT.tone);         // the delays' and reverbs' settings for the whole sound
  st[AT.tone + 4] &= ~KILL_DRY;
  st[AT.duck] = st[AT.motion] = st[AT.rev] = st[AT.fxx] = 0;
  return st;
}
// The preset's amps, cabs, gate, EQs and mixer in the place of the sound's; its other effects stay. An EQ goes into the
// block it has in the preset, or else one that is free, or that an effect has that is off: `lost` names those.
function withAmps(cur, p) {
  const st = cur.slice(), lost = [], tones = [...p.subarray(AT.order, AT.order + 14)].filter(b => EQ_SLOTS.includes(b) && goesWithAmps(p, b));
  const gate = tones.some(b => catIn(p, b) === 1), line = [...cur.subarray(AT.order, AT.order + 14)], wasTwo = cur[AT.split], two = p[AT.split];
  const lane = b => cur[AT.lane + b], place = b => {                                   // of an effect that stays
    const mine = line.filter(o => !wasTwo || lane(o) === lane(b)), amp = mine.findIndex(o => isAmp(o) && blockOf(cur, o)[0]);
    return amp >= 0 ? mine.indexOf(b) < amp : !!wasTwo && lane(b) === 0;
  };
  for (const b of EQ_SLOTS) if (catIn(cur, b) === 4 ? goesWithAmps(cur, b) : gate && catIn(cur, b) === 1) blank(st, b);
  const to = new Map();
  for (const q of tones) {
    const free = b => ![...to.values()].includes(b), off = b => !blockOf(st, b)[0];
    const b = [q, ...EQ_SLOTS].find(x => free(x) && isBlank(st, x)) ?? EQ_SLOTS.find(x => free(x) && off(x));
    if (b === undefined) { lost.push(`its ${EFFECTS[catIn(p, q)][0]} (no free block)`); continue; }
    if (!isBlank(st, b)) lost.push(`${EFFECTS[catIn(st, b)][1][subOf(blockOf(st, b)[1])][0]} (was off)`);
    to.set(q, b);
  }
  for (const [q, b] of to) { give(st, b, take(p, q), true); st[AT.lane + b] = p[AT.lane + q]; }
  for (const b of [...AMP, ...CAB]) {
    blockOf(st, b).set(blockOf(p, b));
    for (const a of [AT.lane, AT.div, AT.vol]) st[a + b] = p[a + b];
    st.set(p.subarray(AT.ext + b * 4, AT.ext + b * 4 + 4), AT.ext + b * 4);
  }
  st.set(p.subarray(AT.split, AT.split + 9), AT.split);
  st.set(p.subarray(MICS, MICS + 24), MICS);
  if (gate) st[AT.tone + 4] = st[AT.tone + 4] & ~GATE_KEY | p[AT.tone + 4] & GATE_KEY;
  const own = [...p.subarray(AT.order, AT.order + 14)].filter(b => !EQ_SLOTS.includes(b) || to.has(b)).map(b => to.get(b) ?? b);
  const rest = line.filter(b => !own.includes(b)), front = rest.filter(place), back = rest.filter(b => !front.includes(b));
  for (const b of rest) st[AT.lane + b] = two && wasTwo ? lane(b) : front.includes(b) ? 0 : 3;
  const first = own.findIndex(isAmp), gates = own.filter((b, i) => i < first && catIn(st, b) === 1);
  st.set([...gates, ...front, ...own.filter(b => !gates.includes(b)), ...back], AT.order);
  return {st, lost};
}
const MICS = 127;                            // ORL_ST_MICS: the built-in cabs' microphones

function ampRow() {                          // in the settings of an amp
  const list = amps();
  return h('div', {className: 'row favs'},
    list.length > 0 && h('div', {className: 'grow'}, select([opt('', 'Load an amp preset...'), ...list.map(t => opt(t.id, t.name))], '', v => v && loadAmps(+v), 'Load an amp preset')),
    btn('Save these amps as a preset', saveAmps));
}
async function loadAmps(id) {
  const me = ed, d = await attempt(() => api('GET', 'edit?id=' + id));
  if (!d || ed !== me) return;
  const {st, lost} = withAmps(ed.st, libLayout(unhex(d.st)));
  change(() => { ed.st = st; ed.a = [...d.a]; });
  toast(`Amps of "${d.name}"` + (lost.length ? `. Not in this sound now: ${lost.join(', ')}` : ''), lost.length ? 9000 : 5000);
}
async function saveAmps() {
  const typed = prompt('Name of the amp preset', (tone(ed.id)?.name || '').slice(0, MAX.part));
  const name = typed && plain(typed).trim().slice(0, MAX.part).trim(), was = amps().find(t => t.name === name);
  if (!name || (was && !confirm(`Replace the amp preset "${name}"?\nSounds made with it don't change.`))) return;
  const s = {name, amp: 1, st: hex(tidyEqs(ampsOf(ed.st))), a: ed.a};
  await save();
  if (!await attempt(() => api('PUT', 'tone', JSON.stringify(s)))) return;
  if (was) dropDraft(was.id);
  await attempt(load);
  redraw();
  toast(`"${name}" is an amp preset`);
}
function viewAmps() {
  return [h('h2', {}, 'Amp presets'),
    h('p', {}, 'A pair of amps with their cabs, gate, EQs and mix, to load into any sound. To make one, open a sound, choose one of its amps and press "Save these amps as a preset".'),
    amps().length > 0 && h('ul', {className: 'list'}, amps().map(t => h('li', {}, h('div', {className: 'grow'}, text(t.name, MAX.part, 'Name of the amp preset', name => toneChange('POST', t, name))),
      btn('Edit', () => openEditor(t.id), '', 'Edit amp preset ' + t.name), btn('✕', () => deleteSound(t), 'icon del', 'Delete amp preset ' + t.name))))].filter(Boolean);
}
