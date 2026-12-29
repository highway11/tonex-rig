// The songs in the left column of the Sounds page (desk.js), for a wide window with a mouse. A click on a song
// plays it and shows its parts under it, a click on a part plays that one; either opens the part's sound. A right
// click opens a menu, for what otherwise needs the song's own page (index.html, which has the shared pieces).
'use strict';
let sideSongs = localStorage.getItem('side') === 'songs';       // the list shows the songs. Else the sounds or amp presets
let openSong;                                // whose parts show. undefined: the one that plays, 0: none
let songSeek = '';
function showSongs(on) {
  sideSongs = on;
  localStorage.setItem('side', on ? 'songs' : '');
}

// ---- playing a part and opening its sound

let playEdits = 0, playBusy = false;         // for poll(): what it asked before our last click is out of date
let playTurn = 0, playLine = Promise.resolve(), going = null;      // going: [song, part] on its way
async function openPart(id, part) {
  const s = song(id), p = s?.parts[part], turn = ++playTurn;
  if (!p) return;
  const sound = partSound(p);
  opening++;                                 // a sound still on its way would be heard over this part
  openSong = id;
  going = [id, part];
  wanted = sound || 0;
  const row = () => sideList?.querySelector(`[data-song="${id}"]`), y = row()?.offsetTop;
  fillSide();
  if (y !== undefined && row()) sideList.scrollTop += row().offsetTop - y;         // stays under the mouse as another song folds up
  const parts = sideList?.querySelectorAll('.part');
  for (const x of [parts?.[parts.length - 1], row()]) x?.scrollIntoView({block: 'nearest'});     // the song and all its parts can be seen
  playBusy = true;
  playLine = playLine.then(async () => {     // one at a time, and only the last one clicked
    while (sending || keeping) await sleep(10);
    if (turn !== playTurn) return;
    const ok = await play(-1, sorted().findIndex(x => x.id === id), part) !== null;
    playEdits++;
    if (ok) Object.assign(now, {song: id, part, jam: undefined, bpm: song(id)?.bpm, tempo: 'song'});
    if (ok && ed) ed.hear = false;           // until the part's own sound is open
    if (turn !== playTurn) return;
    playBusy = false;
    if (ok && sound && ['sounds', 'edit'].includes(view.tab)) await openEditor(sound, {song: id, part, side: true});
    if (turn !== playTurn) return;
    going = null;
    wanted = 0;
    if (ok && !sound) toast(`"${p.name}" has no sound yet. Right-click it to choose one.`);
    if (ok && !sound && editing()) render();
    markSide();
    showNow();
    tempoNow();
  });
  return playLine;
}
function openTheSong(id) {
  if (openSong === id) {                     // only folds it up: what plays goes on
    openSong = 0;
    return fillSide();
  }
  return openPart(id, now.song === id && !now.jam && song(id).parts[now.part] ? now.part : 0);
}
let partTimer;
function stepPart(by, held) {                // up and down: the next part of the song that is open
  const s = song(openSong);
  if (!s) return;
  const [is, at] = here(), next = is === s.id ? at + by : 0;
  if (!s.parts[next]) return;
  going = [s.id, next];
  markSide();
  clearTimeout(partTimer);
  partTimer = setTimeout(openPart, held ? 200 : 0, s.id, next);        // held down: only where it stops
}

// ---- the list

const here = () => going || (editing() && ed.from ? [ed.from.song, ed.from.part] : [0, 0]);
function fillSongs() {
  if (openSong === undefined && song(now.song)) openSong = now.song;
  sideList.replaceChildren(...sorted().filter(s => lower(s.name).includes(lower(songSeek))).flatMap(s => {
    const open = s.id === openSong, menuFor = part => e => { e.preventDefault(); openMenu(e, s.id, part); };
    return [h('li', {'data-song': s.id, className: open ? 'open' : ''}, h('button', {type: 'button', 'aria-expanded': String(open), onclick: () => openTheSong(s.id), oncontextmenu: menuFor()},
      h('span', {}, s.name), silent(s) ? h('small', {className: 'warn', title: silentText(s)}, `${silent(s)} silent`) : h('small', {title: 'BPM'}, s.bpm))),
    ...open ? s.parts.map((p, i) => h('li', {className: 'part', 'data-at': `${s.id}/${i}`}, h('button', {type: 'button', onclick: () => openPart(s.id, i), oncontextmenu: menuFor(i)},
      h('span', {}, p.name), h('i', {title: 'Its sound has unsaved changes'}), h('small', {className: partSound(p) ? '' : 'warn', title: soundName(p)}, soundName(p))))) : []];
  }));
  markSongs();
}
function nowSongs() {                        // after each look at the controller
  if (openSong !== undefined || !song(now.song)) return markSongs();
  fillSongs();                               // the first one: only now is it known what plays
  seeSong();
}
function markSongs() {
  const at = here().join('/');
  for (const li of sideList?.children || []) {
    if (li.dataset.song) { li.classList.toggle('on', !now.jam && +li.dataset.song === now.song); continue; }
    if (!li.dataset.at) continue;
    const [id, i] = li.dataset.at.split('/').map(Number), p = song(id)?.parts[i], is = li.dataset.at === at;
    if (!p) continue;
    li.classList.toggle('here', is);
    li.classList.toggle('on', !now.jam && id === now.song && i === now.part);
    li.classList.toggle('changed', !!partSound(p) && isChanged(partSound(p)));
    if (is) li.firstChild.setAttribute('aria-current', 'true'); else li.firstChild.removeAttribute('aria-current');
  }
}
function seeSong() {
  const li = sideList?.querySelector('.open');
  if (li) sideList.scrollTop = li.offsetTop - sideList.firstChild.offsetTop - 80;
}
function songSide(top) {
  const box = h('input', {type: 'search', placeholder: `Search ${lib.songs.length} songs`, value: songSeek, 'aria-label': 'Search songs', oninput: () => { songSeek = box.value; fillSide(); }});
  sideList = h('ul', {className: 'names songs'});
  dragParts(sideList);
  fillSide();
  return h('aside', {}, top, box, h('div', {className: 'cols'}, h('span', {}, 'Song'), h('span', {}, 'BPM')), sideList,
    h('div', {className: 'small'}, 'Drag a part to move it. Right-click a song or part for more.'), btn('New song', e => full() || openMenu(e, 0, undefined, 'song')));
}

// ---- the menu. It is drawn again after each change, and closes on a click beside it or Escape

let menu = null, menuAt = null;              // menuAt: {song, part, page, x, y}
function closeMenu(focus) {
  if (!menu) return;
  if (!focus && menu.contains(document.activeElement)) document.activeElement.blur();         // keeps what was typed
  if (!menu) return;
  const e = menu, at = menuAt;
  menu = menuAt = null;
  if (focus) e.addEventListener('change', c => c.stopPropagation(), true);         // Escape: taking the field away would still keep it
  e.remove();
  if (focus) sideList?.querySelector(at.part === undefined ? `[data-song="${at.song}"] button` : `[data-at="${at.song}/${at.part}"] button`)?.focus();
}
function openMenu(e, id, part, page = '') {
  closeMenu();
  const r = e.currentTarget.getBoundingClientRect(), mouse = e.clientX || e.clientY;
  menuAt = {song: id, part, page, x: mouse ? e.clientX : r.left + 40, y: mouse ? e.clientY : r.bottom};
  menu = h('div', {id: 'menu', role: 'dialog', onkeydown: k => {
    if (k.key === 'Escape') { k.stopPropagation(); return closeMenu(true); }
    const l = [...menu.querySelectorAll('.item:not(:disabled)')], i = l.indexOf(document.activeElement);
    if (i < 0 || !['ArrowUp', 'ArrowDown'].includes(k.key)) return;
    k.preventDefault();
    l[(i + (k.key === 'ArrowUp' ? l.length - 1 : 1)) % l.length].focus();
  }});
  document.body.append(menu);
  drawMenu();
  menu?.querySelector(page ? 'input' : '.item:not(:disabled)')?.focus();
}
addEventListener('pointerdown', e => { if (menu && !menu.contains(e.target)) closeMenu(); }, true);
addEventListener('resize', () => closeMenu());
function drawMenu() {
  if (!menu) return;
  const {song: id, part, page} = menuAt, s = song(id), p = s?.parts[part];
  if ((id && !s) || (part !== undefined && !p) || !desk()) return closeMenu();
  if (menu.querySelector('form') && ['song', 'part'].includes(page)) return;       // half filled in
  const controls = () => [...menu.querySelectorAll('button,input,select')], was = controls(), at = was.indexOf(document.activeElement);
  const body = page === 'song' ? newSong() : page === 'part' ? newPart(s) : page === 'switches' ? switchesMenu(s) : page === 'tempo' ? tempoMenu(s) : p ? partMenu(s, p, part) : songMenu(s);
  menu.className = page === 'switches' ? 'broad' : '';
  menu.setAttribute('aria-label', p ? `${p.name}, ${s.name}` : s ? s.name : 'New song');
  menu.replaceChildren(...body.flat().filter(Boolean));
  if (at >= 0 && controls().length === was.length) controls()[at].focus({preventScroll: true});
  menu.style.left = Math.max(8, Math.min(menuAt.x, innerWidth - menu.offsetWidth - 8)) + 'px';
  menu.style.top = Math.max(8, Math.min(menuAt.y, innerHeight - menu.offsetHeight - 8)) + 'px';
}
function turnTo(page) {
  menuAt.page = page;
  drawMenu();
  menu.querySelector('input,select,button')?.focus();
}
const item = (text, f, cls = '', off = false) => btn(text, f, 'item ' + cls, text, off);
const back = () => h('div', {className: 'row'}, btn('←', () => turnTo(''), 'icon', 'Back to the menu'), btn('Done', () => closeMenu(true), 'go'));
const nameField = (label, value, max) => h('label', {}, label, h('input', {value, maxLength: max, autocomplete: 'off', 'aria-label': label, onfocus: e => e.target.select()}));
const typed = (label, instead) => plain(label.querySelector('input').value).trim() || instead;

function songEdited(draw = true) {
  edited(draw);
  if (!draw) fillSide();
  drawMenu();
}
// order as for arrangeParts. The part that plays goes on, at its new place
async function reorder(id, order) {
  await playLine;                            // a part just clicked goes by its place
  const s = song(id), gone = now.song === id && !now.jam && !order.includes(now.part);
  if (!s || order.some(i => !s.parts[i])) return;
  arrangeParts(s, order);
  songEdited();
  if (gone) await openPart(id, Math.min(now.part, s.parts.length - 1));
}
function dragParts(list) {                   // within their song
  const at = li => li.dataset.at?.split('/').map(Number);
  const partsOf = li => at(li) && [...list.children].filter(x => at(x)?.[0] === at(li)[0]);
  dragRows(list, partsOf, (li, moved) => { if (moved) reorder(at(li)[0], partsOf(li).map(x => at(x)[1])); });
}

function songMenu(s) {
  const name = text(s.name, MAX.name, 'Name of the song', v => { s.name = v; songEdited(); });
  return [name, h('hr'),
    item('New part...', () => turnTo('part'), '', s.parts.length >= MAX.parts),
    item('Footswitches...', () => turnTo('switches')),
    item('Tempo and delay time...', () => turnTo('tempo')), h('hr'),
    item('Duplicate', () => { if (full()) return; const c = copyOf(s); lib.songs.push(c); closeMenu(); edited(false); openPart(c.id, 0); }),
    item('Open the song\'s page', () => { closeMenu(); show({tab: 'songs', id: s.id}); }),
    item('Delete', () => {
      if (!removeSong(s)) return;
      if (openSong === s.id) openSong = 0;
      if (ed?.from?.song === s.id) ed.from = undefined;
      closeMenu();
      songEdited();
    }, 'del')];
}
const switchesMenu = s => [h('h2', {}, s.name + ': footswitches'), h('p', {className: 'small'}, 'As they are on the floor'), ...songSwitches(s, songEdited), back()];
const tempoMenu = s => [h('h2', {}, s.name), songTempo(s, songEdited), back()];
function partMenu(s, p, i) {
  const n = s.parts.length, order = s.parts.map((_, k) => k);
  const move = d => { const o = [...order]; [o[i], o[i + d]] = [o[i + d], o[i]]; menuAt.part = i + d; reorder(s.id, o); };
  return [text(p.name, MAX.part, 'Name of the part', v => { p.name = v; songEdited(); }),
    h('label', {}, 'Sound', soundChoice(p, async () => {          // heard at once where it plays, or was open
      const again = (now.song === s.id && !now.jam && now.part === i) || here().join() === [s.id, i].join();
      if (ed?.from?.song === s.id && ed.from.part === i) ed.from = undefined;            // the open one isn't this part's any more
      if (!again) return songEdited();
      edited();
      drawMenu();
      await openPart(s.id, i);
    })),
    p.tweaks && h('div', {className: 'row'}, h('span', {className: 'small grow'}, 'Has settings of its own'), btn('Drop them', () => { delete p.tweaks; songEdited(); })),
    cutChoice(p, songEdited), h('hr'),
    item('Move up', () => move(-1), '', i === 0), item('Move down', () => move(1), '', i === n - 1),
    item('Remove', () => { if (confirm(`Remove "${p.name}"?`)) { closeMenu(); reorder(s.id, order.filter(k => k !== i)); } }, 'del', n === 1)];
}

// The sound that is open is proposed: often a new part starts as a variation of it
function firstSound() {
  const p = {name: 'the new part', role: 0};
  if (editing() && !ed.amp) p.tone = ed.id;
  return p;
}
const form = (title, fields, go, done) => [h('form', {onsubmit: e => { e.preventDefault(); done(); }}, h('h2', {}, title), fields,
  h('div', {className: 'row'}, btn('Cancel', () => closeMenu(true)), h('button', {className: 'go grow'}, go)))];
function newPart(s) {
  const name = nameField('Name', 'Part ' + (s.parts.length + 1), MAX.part), p = firstSound();
  const id = s.id;
  return form(`New part in ${s.name}`, [name, h('label', {}, 'Sound', soundChoice(p, () => {}))], 'Add and play', () => {
    const s = song(id);                      // the library may have been loaded again
    if (s.parts.length >= MAX.parts) return toast(`${MAX.parts} parts is the limit`);
    p.name = typed(name, 'Part ' + (s.parts.length + 1));
    addPart(s, p);
    closeMenu();
    edited(false);
    openPart(s.id, s.parts.length - 1);
  });
}
function newSong() {
  const name = nameField('Name', 'New song', MAX.name), part = nameField('Its first part', 'Main', MAX.part), p = firstSound();
  const bpm = h('input', {type: 'number', min: 20, max: 400, step: 0.1, value: 120, inputMode: 'decimal', 'aria-label': 'Tempo (BPM)'});
  return form('New song', [name, h('label', {}, 'Tempo (BPM)', bpm), part, h('label', {}, 'Sound', soundChoice(p, () => {}))], 'Add and play', () => {
    if (full()) return;
    p.name = typed(part, 'Main');
    const s = {id: newId(lib.songs), name: typed(name, 'New song'), bpm: Math.round(+bpm.value * 10) / 10 || 120, parts: [p]};
    lib.songs.push(s);
    songSeek = '';
    closeMenu();
    edited(false);
    openPart(s.id, 0).then(seeSong);
    render();
  });
}
