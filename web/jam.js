// The jam boards: what the ten footswitches and the expression pedals do in Jam mode. `lib.boards`, as store.c keeps
// them (board_t in rig_jam.h): {id, name, amp, sw: [[job, favourite] x 10], exp: [[job, favourite, control, heel, toe] x 2]}.
'use strict';
const BOARDS_MAX = 20;
const SW = {none: 0, fav: 1, ampDown: 2, ampUp: 3, tap: 4, tuner: 5};                                   // jam_job_t
const SW_NAME = {2: 'Amp down', 3: 'Amp up', 4: 'Tap tempo', 5: 'Tuner'};
const JEXP = {fav: 8, amp1: 9, amp2: 10, amps: 11, blend: 12};
const JEXP_NAME = {9: 'Amp 1', 10: 'Amp 2', 11: 'Both amps', 12: 'Blend of the amps'};
// Not the fourth: for a capture that is Align Delay, nothing to sweep
const AMP_CONTROLS = [[0, 'Input (Preamp Gain of a built-in amp)'], [1, 'Output (Master of a built-in amp)'], [2, 'Mix (Presence of a built-in amp)']];
// The switches as they are on the floor: place in a board's sw (foot.h), column, row, and the number the player knows it by
// (JAM_NUMBER in rig_jam.c)
const FLOOR = [[8, 3, 1, 9], [9, 4, 1, 10], [0, 1, 2, 5], [1, 2, 2, 6], [2, 3, 2, 7], [6, 4, 2, 8], [3, 1, 3, 1], [4, 2, 3, 2], [5, 3, 3, 3], [7, 4, 3, 4]];
const favOf = id => lib.favs.find(f => f.id === id);
const board = id => lib.boards.find(b => b.id === id);
const noPedal = () => [0, 0, 0, 0, 127];

function newBoard() {                        // as the controller's own (board_default)
  const sw = Array.from({length: 10}, () => [SW.none, 0]);
  for (const [i, , , number] of FLOOR) if (number <= 8 && lib.favs[number - 1]) sw[i] = [SW.fav, lib.favs[number - 1].id];
  sw[8] = [SW.ampDown, 0];
  sw[9] = [SW.ampUp, 0];
  return {id: newId(lib.boards), name: 'New board', sw, exp: [noPedal(), noPedal()]};
}
function addBoard(b) {
  if (lib.boards.length >= BOARDS_MAX) return toast(`${BOARDS_MAX} jam boards is the limit`);
  lib.boards.push(b);
  view = {tab: 'jam', id: b.id};
  edited();
}
function dropFromBoards(fav) {               // it was deleted
  for (const b of lib.boards) {
    b.sw = b.sw.map(s => s[0] === SW.fav && s[1] === fav ? [SW.none, 0] : s);
    b.exp = b.exp.map(e => e[0] === JEXP.fav && e[1] === fav ? noPedal() : e);
  }
}
const jam = b => attempt(async () => {
  await save();
  await api('POST', 'jam?board=' + b.id);
  toast(`"${b.name}" is on the controller`);
});

function viewBoards() {
  const count = b => b.sw.filter(([job, f]) => job === SW.fav && favOf(f)).length;
  return [h('div', {className: 'row'}, h('h1', {className: 'grow'}, 'Jam boards'), btn('New board', () => addBoard(newBoard()), 'go')),
    h('p', {}, 'In Jam mode each footswitch turns an effect on or off, over a pair of amps you can change with one press. A board says which switch does what. Start Jam mode with Play here, or on the controller: Menu > Jam mode.'),
    h('ul', {className: 'list'}, lib.boards.map(b => h('li', {'data-board': b.id}, h('button', {className: 'name', onclick: () => show({tab: 'jam', id: b.id})}, b.name),
      h('span', {className: 'small'}, `${count(b)} ${count(b) === 1 ? 'effect' : 'effects'}`), btn('▶', () => jam(b), 'icon', 'Play ' + b.name)))),
    !lib.boards.length && h('p', {}, 'None yet. Until you make one, Jam mode has your first eight favorites.'),
    ...needs()];
}
function needs() {                           // what to do first
  const how = [];
  if (!lib.favs.length) how.push('Effects: open a sound under Sounds, choose an effect and press "Save as a favorite".');
  if (!amps().length) how.push('Amps: open a sound, choose one of its amps and press "Save these amps as a preset". Until then Jam mode has the amps of the sound that was on.');
  return how.length ? [h('h2', {}, 'To put on a board'), ...how.map(t => h('p', {}, t))] : [];
}

function switchTile(b, [n, col, row, place]) {
  const [job, id] = b.sw[n], f = job === SW.fav && favOf(id), kinds = CATS.filter(c => lib.favs.some(x => kindIn(x.m) === c));
  const pick = select([opt('0,0', 'Nothing'), h('optgroup', {label: 'Amp presets'}, opt('2,0', 'Amp down'), opt('3,0', 'Amp up')),
    h('optgroup', {label: 'Tools'}, opt('4,0', 'Tap tempo'), opt('5,0', 'Tuner')),
    ...kinds.map(c => h('optgroup', {label: 'Favorites: ' + EFFECTS[c][0]}, lib.favs.filter(x => kindIn(x.m) === c).map(x => opt('1,' + x.id, x.name))))],
  f ? '1,' + id : job === SW.fav ? '0,0' : job + ',0', v => {
    const to = v.split(',').map(Number), other = to[0] === SW.fav ? b.sw.findIndex((s, i) => i !== n && s[0] === SW.fav && s[1] === to[1]) : -1;
    if (other >= 0) b.sw[other] = b.sw[n];   // an effect is on one switch: they trade places
    b.sw[n] = to;
    edited();
  }, `Switch ${place}`);
  const kind = f ? EFFECTS[kindIn(f.m)][0] : SW_NAME[job] ? (job < SW.tap ? 'Amps' : 'Tool') : '';
  return h('div', {className: 'switch' + (kind ? '' : ' none'), style: `grid-area:${row}/${col};--hue:${f ? HUE[kindIn(f.m)] : job === SW.ampDown || job === SW.ampUp ? HUE[32] : 'var(--soft)'}`},
    h('b', {}, `${place}${kind ? '  ' + kind : ''}`), h('span', {}, f ? f.name : SW_NAME[job] || 'Nothing'), pick);
}

// The controls of a favourite a pedal can move: not a time that follows the tempo, or that a 4-tap has in its timeline
// Numbered as the controller has them: 0-3, then its further settings (not a choice), 8 = its output level
const sitarFav = f => isSitar(f.m, f.ext?.[0]);
const controlsOf = f => [...(sitarFav(f) ? SITAR : EFFECTS[kindIn(f.m)][1][subOf(f.m)])[2].map((p, i) => [i, p[0]]).filter(([i, name]) => name && !(i === 0 && (f.div || f.m === (9 << 3 | 6)))),
  ...further(0, f.m).map((x, i) => [4 + i, x && !Array.isArray(x[2]) && x[0]]).filter(x => x[1]), [8, 'Output level']];
const controlNow = (f, i) => i < 4 ? f.p[i] : i < 8 ? f.ext?.[i - 4] || further(0, f.m)[i - 4]?.[1] : f.vol || 64;
const controlText = (f, i, v) => i < 4 ? sitarFav(f) ? percent(v) : meaningOf(kindIn(f.m), subOf(f.m), i, v) : i === 8 ? outDb(v || 1) : (([, usual, show]) => show(v || (usual ? 1 : 0)))(further(0, f.m)[i - 4] || [, , percent]);
function pedalCard(b, n) {
  const e = b.exp[n], [job, id, i, lo, hi] = e, f = job === JEXP.fav && favOf(id), on = id => b.sw.some(s => s[0] === SW.fav && s[1] === id), P = 'Pedal ' + 'AB'[n];
  const favs = lib.favs.filter(x => x === f || (on(x.id) && controlsOf(x).length));
  const start = (job, x) => {                // toe down: as the favourite has it
    const c = x ? controlsOf(x)[0][0] : 0;
    return [job, x ? x.id : 0, c, 0, (x && controlNow(x, c)) || 127];
  };
  const what = select([...EXP.map(([v, t]) => opt(v + ',0', t)), h('optgroup', {label: 'Amps'}, Object.entries(JEXP_NAME).map(([v, t]) => opt(v + ',0', t))),
    favs.length > 0 && h('optgroup', {label: 'Effects on this board'}, favs.map(x => opt(JEXP.fav + ',' + x.id, x.name)))].filter(Boolean),
  f ? JEXP.fav + ',' + id : job === JEXP.fav ? '0,0' : job + ',0', v => {
    const [j, x] = v.split(',').map(Number);
    b.exp[n] = start(j, j === JEXP.fav && favOf(x));
    edited();
  }, P + ' moves');
  const list = f ? controlsOf(f) : job >= JEXP.amp1 && job <= JEXP.amps ? AMP_CONTROLS : null;
  const which = list && select(list.map(([k, t]) => opt(k, t)), i, v => { e[2] = +v; e[3] = 0; e[4] = (f && controlNow(f, +v)) || 127; edited(); }, P + ' control');
  const value = v => f ? controlText(f, i, v) : job === JEXP.blend ? (v < 64 ? `${percent(127 - v)} amp 1` : `${percent(v)} amp 2`) : percent(v);
  const end = (k, name) => range(name, e[k], value, v => { e[k] = v; edited(false); });
  return h('div', {className: 'card'}, h('div', {className: 'row'}, h('b', {}, P), h('div', {className: 'grow'}, what), which && h('div', {className: 'grow'}, which)),
    (list || job === JEXP.blend) && [end(3, `${P}, heel down`), end(4, `${P}, toe down`)],
    f && !on(id) && h('p', {className: 'warn'}, `"${f.name}" isn't on a switch of this board, so the pedal has nothing to move.`),
    job === 2 && h('p', {}, 'Moves a CryBaby Wah on this board.'));
}

function viewBoard(b) {
  while (b.sw.length < 10) b.sw.push([SW.none, 0]);
  while (b.exp.length < 2) b.exp.push(noPedal());
  return [h('div', {className: 'row'}, btn('←', () => show({tab: 'jam'}), 'icon', 'All jam boards'),
    h('div', {className: 'grow'}, text(b.name, MAX.part, 'Name of the board', v => { b.name = v; edited(); })), btn('Play', () => jam(b), 'go')),
  h('label', {}, 'Starts with the amps', select([opt(0, 'The last ones used'), ...amps().map(t => opt(t.id, t.name))], tone(b.amp)?.amp ? b.amp : 0,
    v => { if (+v) b.amp = +v; else delete b.amp; edited(); }, 'Starts with the amps')),
  h('h2', {}, 'Footswitches'),
  h('p', {}, 'As they are on the floor, with their numbers. Click one to choose what it does.'),
  h('div', {className: 'floor'}, FLOOR.map(s => switchTile(b, s))),
  ...needs(),
  h('h2', {}, 'Expression pedals'), pedalCard(b, 0), pedalCard(b, 1),
  h('h2', {}, 'This board'),
  h('div', {className: 'row wrap'},
    btn('Duplicate', () => addBoard({...structuredClone(b), id: newId(lib.boards), name: b.name.slice(0, MAX.part - 7) + ' (copy)'})),
    btn('Delete', () => {
      if (!confirm(`Delete the jam board "${b.name}"? Its favorites and amp presets stay.`)) return;
      lib.boards = lib.boards.filter(x => x !== b);
      view = {tab: 'jam'};
      edited();
    }, 'del'))];
}
