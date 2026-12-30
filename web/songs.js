// The songs in the left column of the Sounds page (desk.js), for a wide window with a mouse. A click on a song
// plays it and shows its parts under it, a click on a part plays that one; either opens the part's sound. A right
// click on a song opens a panel with its tempo and footswitches, on a part a small menu with its sound. What they
// share with the song's own page is in index.html.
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
    btn('New song', e => full() || openMenu(e, 0)));
}

// ---- the panel of a song, the menu of a part, or the form for a new song. It closes on a click beside it or Escape

let menu = null, menuAt = null;              // menuAt: {song, part, x, y}. song 0: a new one; part: its menu, else the song's panel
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
function openMenu(e, id, part) {
  closeMenu();
  const r = e.currentTarget.getBoundingClientRect(), mouse = e.clientX || e.clientY;
  // a song's panel is beside the list, where its changes show too
  menuAt = {song: id, part, x: id && part === undefined ? sideList.getBoundingClientRect().right + 8 : mouse ? e.clientX : r.left + 40, y: mouse ? e.clientY : r.bottom};
  menu = h('div', {id: 'menu', role: 'dialog', tabIndex: -1, onkeydown: k => {
    if (k.key === 'Escape') { k.stopPropagation(); return closeMenu(true); }
    const l = [...menu.querySelectorAll('.item:not(:disabled)')], i = l.indexOf(document.activeElement);
    if (i < 0 || !['ArrowUp', 'ArrowDown'].includes(k.key)) return;
    k.preventDefault();
    l[(i + (k.key === 'ArrowUp' ? l.length - 1 : 1)) % l.length].focus();
  }});
  document.body.append(menu);
  drawMenu();
  (!id ? menu?.querySelector('input') : part === undefined ? menu : menu?.querySelector('.item:not(:disabled)'))?.focus();
}
addEventListener('pointerdown', e => { if (menu && !menu.contains(e.target)) closeMenu(); }, true);
addEventListener('resize', () => closeMenu());
function drawMenu() {
  if (!menu) return;
  const {song: id, part} = menuAt, s = song(id), p = s?.parts[part];
  if ((id && !s) || (part !== undefined && !p) || !desk()) return closeMenu();
  if (menu.querySelector('form')) return;    // half filled in
  const controls = () => [...menu.querySelectorAll('button,input,select')], was = controls(), y = menu.scrollTop;
  const at = was.indexOf(document.activeElement), label = was[at]?.getAttribute('aria-label');
  menu.className = s && !p ? 'broad' : '';
  menu.setAttribute('aria-label', p ? `${p.name}, ${s.name}` : s ? s.name : 'New song');
  menu.replaceChildren(...(p ? partMenu(s, p, part) : s ? songPanel(s) : newSong()).flat().filter(Boolean));
  const again = controls().length === was.length ? controls()[at] : label && controls().find(c => c.getAttribute('aria-label') === label);
  if (at >= 0) again?.focus({preventScroll: true});
  if (at >= 0 && !menu.contains(document.activeElement)) menu.focus({preventScroll: true});         // else Escape goes elsewhere
  menu.style.left = Math.max(8, Math.min(menuAt.x, innerWidth - menu.offsetWidth - 8)) + 'px';
  menu.style.top = Math.max(8, Math.min(menuAt.y, innerHeight - menu.offsetHeight - 8)) + 'px';
  menu.scrollTop = y;
}
const item = (text, f, cls = '', off = false) => btn(text, f, 'item ' + cls, text, off);
const nameField = (label, value, max) => h('label', {}, label, h('input', {value, maxLength: max, autocomplete: 'off', 'aria-label': label, onfocus: e => e.target.select()}));
const typed = (label, instead) => plain(label.querySelector('input').value).trim() || instead;

// Typing doesn't draw the panel again: the click that ends it may be on one of its buttons or lists
function songTyped(draw = true) {
  edited(draw);
  if (!draw) fillSide();
}
function songEdited(draw) {
  songTyped(draw);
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

function songPanel(s) {
  return [
    h('div', {className: 'row top'}, h('label', {className: 'grow'}, 'Song', text(s.name, MAX.name, 'Name of the song', v => { s.name = v; songTyped(); })), songTempo(s, songTyped)),
    h('h2', {}, 'Footswitches'), h('p', {className: 'small'}, 'As they are on the floor'), ...songSwitches(s, songEdited),
    h('div', {className: 'row foot'}, btn('Add a part', () => newPart(s), '', 'Add a part', s.parts.length >= MAX.parts),
      btn('Duplicate', () => { if (full()) return; const c = copyOf(s); lib.songs.push(c); closeMenu(); edited(false); openPart(c.id, 0); }),
      btn('Open the song\'s page', () => { closeMenu(); show({tab: 'songs', id: s.id}); }),
      btn('Delete', () => {
        if (!removeSong(s)) return;
        if (openSong === s.id) openSong = 0;
        if (ed?.from?.song === s.id) ed.from = undefined;
        closeMenu();
        songTyped();
      }, 'del'),
      h('span', {className: 'grow'}), btn('Done', () => closeMenu(true), 'go'))];
}
function partMenu(s, p, i) {
  const n = s.parts.length, order = s.parts.map((_, k) => k);
  const move = d => { const o = [...order]; [o[i], o[i + d]] = [o[i + d], o[i]]; menuAt.part = i + d; reorder(s.id, o); };
  return [text(p.name, MAX.part, 'Name of the part', v => { p.name = v; songTyped(); }),
    h('label', {}, 'Sound', soundChoice(p, async () => {          // heard at once where it plays, or was open
      const again = (now.song === s.id && !now.jam && now.part === i) || here().join() === [s.id, i].join();
      if (ed?.from?.song === s.id && ed.from.part === i) ed.from = undefined;            // the open one isn't this part's any more
      songEdited();
      if (again) await openPart(s.id, i);
    })),
    p.tweaks && h('div', {className: 'row'}, h('span', {className: 'small grow'}, 'Has settings of its own'), btn('Drop them', () => { delete p.tweaks; songEdited(); })),
    cutChoice(p, songTyped), h('hr'),
    item('Move up', () => move(-1), '', i === 0), item('Move down', () => move(1), '', i === n - 1),
    item('Remove', () => { if (confirm(`Remove "${p.name}"?`)) { closeMenu(); reorder(s.id, order.filter(k => k !== i)); } }, 'del', n === 1)];
}
function newPart(s) {                        // plays at once, with its menu open for a name and another sound
  const i = s.parts.length, p = firstSound(), {x, y} = menuAt;
  p.name = 'Part ' + (i + 1);
  addPart(s, p);
  closeMenu();
  edited(false);
  openPart(s.id, i);                         // the list shows it from here on
  const row = sideList.querySelector(`[data-at="${s.id}/${i}"] button`), r = row?.getBoundingClientRect();
  openMenu({currentTarget: row || sideList, clientX: r ? r.right + 8 : x, clientY: r ? r.top : y}, s.id, i);
  const name = menu.querySelector('input');
  name.focus();
  name.select();
}

// The sound that is open is proposed: often a new part starts as a variation of it
function firstSound() {
  const p = {name: 'the new part', role: 0};
  if (editing() && !ed.amp) p.tone = ed.id;
  return p;
}
const form = (title, fields, go, done) => [h('form', {onsubmit: e => { e.preventDefault(); done(); }}, h('h2', {}, title), fields,
  h('div', {className: 'row'}, btn('Cancel', () => closeMenu(true)), h('button', {className: 'go grow'}, go)))];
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
