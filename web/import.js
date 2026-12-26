// Captures, cab recordings (IRs) and OpenRig's export files, turned into what the pedal stores.
// Same rules, and the same bytes, as OpenRig 1.4.96 (pod-midi/src/tonex.rs, tonex_bundle.rs,
// resample.rs). Uses the helpers in index.html.
'use strict';
const NAM_WEIGHTS = 1871, NAM_BYTES = NAM_WEIGHTS * 4, IR = 1024;
const DILATIONS = [1, 3, 7, 17, 41, 101, 239, 1, 3, 7, 17, 41, 101, 239, 1, 13, 1, 3, 7, 17, 41, 101, 239];
const KERNELS = DILATIONS.map((_, i) => i === 14 || i === 15 ? 15 : 6);
const FACTORY = '5ef62164ce945723';                 // the capture OpenRig plays when a preset has none
const f32 = Math.fround;
class Unfit extends Error {}                 // the message is for the player

// ---- names: the controller's screen and the pedal keep 23 plain characters

function shortName(s) {
  s = plain(s.replace(/→/g, '>')).replace(/\s+/g, ' ').trim() || 'Unnamed';
  // Packs number their files at the end: keep both ends
  return s.length <= MAX.part ? s : s.slice(0, 11).trim() + '..' + s.slice(-10).trim();
}
function fileTitle(file, inside) {           // TONE3000 calls its files model-123456-Some-Name.nam
  let s = file.replace(/^.*[\\/]/, '').replace(/\.(nam|namb|wav)$/i, '');
  if (/^model-\d+/.test(s)) return inside || s.replace(/^model-\d+-?/, '').replace(/-/g, ' ') || s;
  if (/\.namb$/i.test(file)) s = s.replace(/_[0-9a-f]{8}$/, '').replace(/_/g, ' ');       // read back from a pedal
  return s;
}

// ---- amp captures

const NOT_A2 = 'It isn\'t a NAM A2 capture. The pedal can only run those ("A2 only" on TONE3000).';
const eq = (a, b) => Array.isArray(a) && a.length === b.length && a.every((x, i) => x === b[i]);
const every = (x, ok) => x === undefined || x === null || (Array.isArray(x) ? x : [x]).every(ok);

function checkLayout(m) {                    // another layout with as many weights would load, and sound wrong
  const l = m.config?.layers?.length === 1 && m.config.layers[0];
  const relu = a => a === 'LeakyReLU' || (a?.type === 'LeakyReLU' && (a.negative_slope === undefined || Math.abs(a.negative_slope - 0.01) < 1e-6));
  return l && (l.input_size ?? 1) === 1 && l.channels === 3 && (l.bottleneck ?? 3) === 3 && eq(l.dilations, DILATIONS)
    && (l.kernel_sizes === undefined || eq(l.kernel_sizes, KERNELS)) && (l.head?.kernel_size ?? 16) === 16
    && l.head1x1?.active !== true && l.layer1x1?.active !== false && every(l.activation, relu)
    && every(l.gating_mode, g => g === 'none') && l.gated !== true;
}
function findA2(m, rate) {                   // itself, or in the container TONE3000 puts around it
  if (!m || typeof m !== 'object' || typeof m.architecture !== 'string') return null;
  rate = m.sample_rate ?? rate;
  if (m.architecture === 'WaveNet') {
    if (!Array.isArray(m.weights) || m.weights.length !== NAM_WEIGHTS || !m.weights.every(Number.isFinite)) return null;
    if (!checkLayout(m)) throw new Unfit('It is a NAM capture of the right size, but of a kind the pedal can\'t run.');
    return {weights: Float32Array.from(m.weights), rate};
  }
  let odd = null;
  for (const item of [...m.config?.submodels || [], ...m.config?.models || []]) {
    try {
      const f = findA2(item.model || item, rate);
      if (f) return f;
    } catch (e) { odd ||= e; }
  }
  if (odd) throw odd;
  return null;
}

function readNamb(u) {                       // the same capture as a binary file, format 1
  const v = new DataView(u.buffer, u.byteOffset, u.byteLength), bad = new Unfit('The file is damaged.');
  const total = u.length >= 80 ? v.getUint32(8, true) : 0, at = total && v.getUint32(12, true);
  if (total < 80 || total > u.length || v.getUint16(4, true) !== 1) throw bad;
  if (crc32(u.subarray(0, 24), u.subarray(28, total)) !== v.getUint32(24, true)) throw bad;
  const la = 88, n = 23;
  if (v.getUint32(16, true) !== NAM_WEIGHTS || at + NAM_BYTES > total || u[80] !== 3) throw new Unfit(NOT_A2);
  const list = (o, k, size) => Array.from({length: k}, (_, i) => size === 4 ? v.getInt32(o + i * 4, true) : v.getUint16(o + i * 2, true));
  let ok = u[84] === 1 && u[86] === 1 && u[87] === 0 && eq([0, 6, 8, 10].map(o => v.getUint16(la + o, true)), [1, 3, 3, 16])
    && u[la + 13] === n && u[la + 18] === 1 && u[la + 22] === 0 && eq(list(la + 60, n, 4), DILATIONS) && eq(list(la + 60 + n * 4, n, 2), KERNELS);
  let o = la + 60 + n * 6;
  for (let i = 0; ok && i < n; i++) {
    ok = u[o] === 4 && u[o + 1] <= 1 && (u[o + 1] === 0 || Math.abs(v.getFloat32(o + 2, true) - 0.01) < 1e-6);
    o += 2 + u[o + 1] * 4;
  }
  if (!ok || u.subarray(o, o + n).some(x => x)) throw new Unfit(NOT_A2);
  const rate = v.getFloat64(36, true);
  return {weights: new Float32Array(u.slice(at, at + NAM_BYTES).buffer), rate, lufs: u[35] & 1 ? v.getFloat64(44, true) : null};
}

function readAmp(u, file) {
  let found, lufs, inside = '';
  if (u.length > 4 && u[0] === 0x42 && u[1] === 0x4d && u[2] === 0x41 && u[3] === 0x4e) {
    found = readNamb(u);
    lufs = found.lufs;
  } else {
    let j;
    try { j = JSON.parse(new TextDecoder().decode(u)); } catch { throw new Unfit('The file is damaged, or isn\'t a NAM capture.'); }
    found = findA2(j);
    if (!found) throw new Unfit(NOT_A2);
    lufs = j.metadata?.loudness;
    if (typeof j.metadata?.name === 'string') inside = j.metadata.name.trim();
  }
  const data = new Uint8Array(found.weights.buffer);
  if (!found.weights.every(Number.isFinite)) throw new Unfit('The file is damaged.');
  return {amp: true, name: shortName(fileTitle(file, inside)), lufs: Number.isFinite(lufs) ? lufs : null, short: {data, scale: 0},
    note: found.rate > 0 && Math.abs(found.rate - 48000) > 0.5 ? `Made at ${found.rate / 1000} kHz; the pedal plays it at 48, so its tone shifts a little` : ''};
}
// OpenRig's Auto-Level Match: an amp Level that brings captures to -18 dB. 64 is 0 dB.
const levelFor = lufs => Math.min(127, Math.max(12, Math.round(64 * 10 ** (Math.min(9, Math.max(-9, -18 - lufs)) / 20))));

// ---- cab recordings

function bessel(q) {                         // of 2 * sqrt(q)
  let term = 1, sum = 1;
  for (let k = 1; k < 64; k++) {
    term *= q / (k * k);
    sum += term;
    if (term < sum * 1e-16) break;
  }
  return sum;
}
function resample(x, from, to, max) {        // windowed sinc; nothing above the new limit folds back
  if (from === to) return x.slice(0, max);
  const cutoff = 0.5 * Math.min(1, to / from) * 0.94, half = 64 / (2 * cutoff), b0 = bessel(8.6 * 8.6 / 4), filters = new Map();
  const filter = frac => {                   // for a sample this far past an input sample; they repeat
    const first = Math.ceil(frac - half), w = new Float64Array(Math.floor(frac + half) - first + 1);
    for (let i = 0; i < w.length; i++) {
      const d = frac - first - i, r = d / half, s = Math.PI * (2 * cutoff * d);
      w[i] = 2 * cutoff * (Math.abs(s) < 3e-12 ? 1 : Math.sin(s) / s) * (bessel(8.6 * 8.6 / 4 * Math.max(0, 1 - r * r)) / b0);
    }
    return [first, w];
  };
  const out = new Float32Array(Math.min(Math.ceil(x.length * to / from), max));
  for (let i = 0; i < out.length; i++) {
    const past = i * from % to, at = (i * from - past) / to;
    if (!filters.has(past)) filters.set(past, filter(past / to));
    const [first, w] = filters.get(past), lo = Math.max(0, -first - at), hi = Math.min(w.length, x.length - first - at);
    let acc = 0;
    for (let k = lo; k < hi; k++) acc += x[at + first + k] * w[k];
    out[i] = acc;
  }
  return out;
}
const energy = (x, a, b) => { let e = 0; for (let i = a; i < Math.min(b, x.length); i++) e = f32(e + f32(x[i] * x[i])); return e; };
function shapeIr(x, n) {                     // n samples, faded out, as loud as the built-in cabs
  const ir = new Float32Array(n), data = new Uint8Array(n * 2), v = new DataView(data.buffer);
  ir.set(x.subarray(0, n));
  for (let i = n - 32; i < n; i++) ir[i] *= f32((n - 1 - i) / 31);
  const e = energy(ir, 0, n), norm = f32(f32(0.85) / f32(Math.sqrt(e)));
  if (e > 1e-12) for (let i = 0; i < n; i++) ir[i] *= norm;
  const peak = Math.max(ir.reduce((m, s) => Math.max(m, Math.abs(s)), 0), f32(1e-6)), up = f32(32767 / peak);
  ir.forEach((s, i) => { const y = f32(s * up); v.setInt16(i * 2, Math.sign(y) * Math.min(32767, Math.floor(Math.abs(y) + 0.5)), true); });
  return {data, scale: f32(peak / 32767)};
}
function readCab(u, file) {
  const v = new DataView(u.buffer, u.byteOffset, u.byteLength), tag = o => String.fromCharCode(...u.subarray(o, o + 4));
  if (u.length < 44 || tag(0) !== 'RIFF' || tag(8) !== 'WAVE') throw new Unfit('It isn\'t a WAV file.');
  let kind = 0, channels = 0, rate = 0, bits = 0, data = null;
  for (let at = 12; at + 8 <= u.length;) {
    const size = v.getUint32(at + 4, true), id = tag(at), end = Math.min((at += 8) + size, u.length);
    if (id === 'fmt ' && end - at >= 16) {
      [kind, channels, rate, bits] = [v.getUint16(at, true), v.getUint16(at + 2, true), v.getUint32(at + 4, true), v.getUint16(at + 14, true)];
      if (kind === 0xfffe && end - at >= 26) kind = v.getUint16(at + 24, true);
    } else if (id === 'data') data = [at, end];
    at = end + (size & 1);
  }
  const read = {'1/16': o => v.getInt16(o, true) / 32768, '1/24': o => (v.getUint8(o) | v.getInt16(o + 1, true) << 8) / 8388608,
    '1/32': o => f32(v.getInt32(o, true)) / 2147483648, '3/32': o => v.getFloat32(o, true)}[`${kind}/${bits}`];
  if (!data || !channels || !rate || !read) throw new Unfit('This kind of WAV isn\'t supported. Use 16, 24 or 32 bit.');
  const frame = channels * bits / 8, frames = Math.floor((data[1] - data[0]) / frame);
  if (frames > rate * 10) throw new Unfit(`It is ${Math.round(frames / rate)} seconds long: that is a recording, not a cab IR.`);
  const x = new Float32Array(Math.min(frames, 48000));           // the left channel
  for (let i = 0; i < x.length; i++) { const s = read(data[0] + i * frame); x[i] = Number.isFinite(s) ? s : 0; }
  const y = resample(x, rate, 48000, IR * 4), peak = y.reduce((m, s) => Math.max(m, Math.abs(s)), 0);
  if (peak < 1e-7) throw new Unfit('It is silent.');
  const first = y.findIndex(s => Math.abs(s) >= f32(peak * f32(1e-4))), z = y.subarray(first > 8 ? first - 4 : 0);
  const head = energy(z, 0, IR), tail = energy(z, IR, IR * 2);
  return {amp: false, name: shortName(fileTitle(file)), lufs: null, note: '', short: shapeIr(z, IR),
    long: tail > f32(f32(head + tail) * f32(10 ** -3.5)) ? shapeIr(z, IR * 2) : null};
}

function readCapture(u, file) { return (u[0] === 0x52 && u[1] === 0x49) || /\.wav$/i.test(file) ? readCab(u, file) : readAmp(u, file); }

// ---- checksums

const CRC = Uint32Array.from({length: 256}, (_, i) => { for (let k = 0; k < 8; k++) i = i & 1 ? i >>> 1 ^ 0xedb88320 : i >>> 1; return i; });
function crc32(...parts) {
  let c = -1;
  for (const p of parts) for (const b of p) c = CRC[(c ^ b) & 255] ^ c >>> 8;
  return ~c >>> 0;
}
const scaleBytes = d => new Uint8Array(new Float32Array([d.scale]).buffer);
function captureHash(d) {                    // the controller's name for it: FNV-1a, 64 bit
  let a = 0xcbf29ce4, b = 0x84222325;
  for (const p of [scaleBytes(d), d.data]) for (const x of p) {
    b = (b ^ x) >>> 0;
    const lo = b * 0x1b3;                    // the prime is 2^40 + 0x1b3
    a = (Math.imul(a, 0x1b3) + Math.floor(lo / 2 ** 32) + (b << 8)) >>> 0;
    b = lo >>> 0;
  }
  return [a, b].map(x => x.toString(16).padStart(8, '0')).join('');
}

// ---- OpenRig's presets

const num7 = (x, or = 0) => Number.isInteger(x) && x >= 0 ? x & 127 : or;
const CHAIN = [0, 1, 9, 10, 2, 4, 3, 12, 13, 5, 6, 11, 7, 8];
// OpenRig 1.5.20 (pedal firmware 1.3.77 on) keeps bands for each band EQ; before, and where one has none of
// its own, they are the preset's. The low and high cut of every EQ but block 5 are apart (1.5.11 on).
const blockBands = (p, b) => p.eq_ext?.blocks?.[b] || p.eq_ext;
const eqBytes = q => [...q.bands.flatMap(b => [b.freq_cc, b.gain_cc, b.q_cc]), q.level_cc, (q.flags || 0) | VALID];
function presetState(p, globalKnobs) {       // the bytes of orl_preset.h, in the library's layout
  const st = new Uint8Array(STATE);
  if (p.fx?.length !== 14 || (p.chain_order && p.chain_order.length !== 14)) throw new Unfit('It was made with an old version of OpenRig. Open and save it there first.');
  const put = (at, list) => list.forEach((x, i) => { st[at + i] = num7(x); });
  st[3] = 14;
  put(4, p.chain_order || CHAIN);
  p.fx.forEach((f, b) => put(18 + b * 6, [f.enabled ? 1 : 0, f.model, ...f.p]));
  put(102, (p.block_lane || [0, 0, 0, 1, 2, 1, 3, 3, 3, 0, 0, 3, 1, 2]).map(x => x & 3));
  const s = p.split || {split_type: 0, xover_cc: 44, level_a: 96, level_b: 96, pan_a: 64, pan_b: 64, flags: 0, blend_cc: 64};
  put(116, [s.enabled ? 1 : 0, s.split_type, s.xover_cc, s.level_a, s.level_b, s.pan_a, s.pan_b, s.flags, s.blend_cc]);
  const MIC = ['mic1_type', 'mic1_pos', 'mic1_angle', 'mic1_dist', 'mic2_type', 'mic2_pos', 'mic2_angle', 'mic2_dist', 'mic_blend', 'mic2_phase', 'room_mix', 'flags'];
  const mics = p.cab_mics?.map(m => MIC.map(k => m[k])) || [[0, 32, 0, 8, 2, 72, 1, 24, 44, 0, 18, 0], [2, 44, 0, 12, 0, 64, 1, 32, 48, 0, 18, 0]];
  put(127, mics.flat());
  put(AT.eqExt, p.eq_ext ? eqBytes(p.eq_ext) : eqStart('g10'));
  for (const b of EQ_SLOTS) if (p.eq_ext?.blocks?.[b]) put(AT.eqOwn + b * EQ_OWN, eqBytes(p.eq_ext.blocks[b]));
  // Each Dynamic EQ's bands (OpenRig 1.5.15, pedal firmware 1.3.73 on), else the preset's one set for all of them
  const DYN = ['freq_cc', 'q_cc', 'gain_cc', 'range_cc', 'thr_cc', 'att_cc', 'rel_cc', 'flags'];
  for (const b of EQ_SLOTS) {
    const d = p.dyneq?.blocks?.[b] || p.dyneq;
    if (dynEq(st, b) && d?.bands?.length === 4) put(AT.dyn + b * 32, d.bands.flatMap(x => DYN.map(k => x[k])));
  }
  for (const c of p.eq_cut_ext?.entries || []) {
    if (c && c.blk !== 5 && EQ_SLOTS.includes(c.blk)) put(AT.eqOwn + c.blk * EQ_OWN + 32, [c.lo_cc, c.hi_cc, c.lo_slope & 3 | (c.hi_slope & 3) << 2 | CUT_SET]);
  }
  const first = blockBands(p, 5);
  const own = p.knob_mode ? p.knob_mode === 'Custom' : true, knobs = (own ? p.knobs : p.knob_mode === 'Global' ? globalKnobs : null)?.layers;
  const job = (l, k) => { const t = knobs?.[l]?.[k]; return t ? [t.block, t.pidx] : [127, 0]; };
  put(183, [0, 1].flatMap(l => [0, 1, 2].flatMap(k => job(l, k))));
  put(195, [first?.low_cut_cc ?? 0, first?.high_cut_cc ?? 127]);
  put(198, [...job(0, 3), ...job(1, 3)]);
  const t = p.fx_tone || {dly_lo_cc: 0, dly_hi_cc: 127, rev_lo_cc: 0, rev_hi_cc: 127, flags: 0};
  put(202, [t.dly_lo_cc, t.dly_hi_cc, t.rev_lo_cc, t.rev_hi_cc, t.flags]);
  st[207] = LIB_MARK;
  for (const i of [0, 1]) {
    const u = p.mtap?.units?.[i] || {block: 127, flags: 0, taps: Array(4).fill({time: 0, fb: 0, pan: 64, lvl: 0})};
    // OpenRig 1.6 writes levels on a louder scale (flag bit 1). The controller brings them back for a pedal from before 1.4.2.
    put(208 + i * 22, [u.block, u.flags & 3, ...u.taps.flatMap(x => [x.time >> 7, x.time & 127, x.fb, x.pan, x.lvl])]);
  }
  put(252, p.tempo || []);
  put(266, [t.dly_duck_cc, t.frz_motion_cc]);                // the library keeps these here
  st[197] = num7(t.rev_ext) & 15;                            // and the reverb extras (Shimmer Plate interval) here
  const x = p.v16_extras;                    // OpenRig 1.6 (pedal firmware 1.4.1)
  if (x) {
    st[AT.fxx] = x.flags & (LOG_MIX | UNITY);
    st[AT.fxx + 1] = x.looper_pos & 1;
    put(AT.vol, (x.fx_out_vol || []).slice(0, 14));
    put(AT.ext, (x.fx_ext_p || []).slice(0, 14).flatMap(e => e.slice(0, 4)));
  }
  // The output mode: a flag bit the pedal expects, and two older ways of writing it
  const r = p.route_mode || 0, route = r & 128 ? r & 63 : r & 64 ? r & 63 : r === 1 ? 0x35 : 0;
  put(268, [p.gain, p.bass, p.mid, p.treble, p.volume, p.color_idx & 7, route | 64]);
  st[20 + 18] = st[268];                     // Amp 1's Input and the first EQ exist twice, and these count
  st.set(st.subarray(269, 272), 18 + 30 + 2);
  return tidyEqs(spreadEqs(st));
}

// OpenRig 1.5 (pedal firmware 1.3.61 on) settings the library doesn't keep yet: copied without them.
function newerSettings(p) {
  const out = [], plain = m => m === undefined || m === null || m === 0 || m === 'Raw';
  if (p.nam_cal?.units?.some(u => u && (u.in_cal_on || !plain(u.out_mode)))) out.push('NAM calibration');
  return out;
}

async function readBundle(j) {               // .txpreset, .txsetlist, .txbackup
  const lists = j.kind === 'preset' ? [{name: 'Preset', slots: [j.preset]}] : j.kind === 'setlist' ? [j.setlist] : j.kind === 'full_backup' ? j.setlists : null;
  if (!lists) throw new Unfit('This OpenRig file is of a newer kind.');
  const files = {}, seen = new Set(), out = [], active = j.kind === 'full_backup' ? lists[j.active_setlist] : null;
  const load = path => {
    const k = path?.startsWith('embedded://') ? path.slice(11) : null, f = k && j.files?.[k];
    if (!f) return null;
    if (!files[k]) {
      try { files[k] = readCapture(un64(f.data_b64), f.filename.replace(/^[0-9a-f]{8}_/, '')); } catch (e) { files[k] = {bad: e instanceof Unfit ? e.message : 'The file is damaged.'}; }
    }
    return files[k];
  };
  for (const l of active ? [active, ...lists.filter(x => x !== active)] : lists) {
    const group = {title: l.name, on: !active || l === active, items: []};
    for (const p of l.slots || []) {
      if (!p || !(p.name?.trim() || p.capture_path || p.nam2_capture_path || p.cab1_ir_path || p.cab2_ir_path)) continue;
      const it = {sound: true, name: shortName(p.name || 'Preset'), on: group.on, use: [null, null, null, null]};
      try {
        it.st = hex(presetState(p, j.global_knobs));
        const lost = newerSettings(p);
        if (lost.length) it.lost = 'Copied without ' + lost.join(', ') + ': newer OpenRig settings this controller doesn\'t keep yet';
        [p.capture_path, p.nam2_capture_path, p.cab1_ir_path, p.cab1_ir_long ? null : p.cab2_ir_path].forEach((path, k) => {
          const c = load(path), kind = ['amp 1', 'amp 2', 'cab 1', 'cab 2'][k], played = p.fx[[3, 4, 12, 13][k]].model === 0;
          if (c && !c.bad && c.amp === k < 2) {
            const long = k === 2 && p.cab1_ir_long && c.long;
            it.use[k] = {c, d: long || c.short, name: long ? longName(c.name) : c.name};
          } else if (path && played) throw new Unfit(`Its ${kind} recording is missing from the file${c?.bad ? ': ' + c.bad : '.'}`);
        });
        if (!it.use[0]) {                    // the pedal always wants one, heard or not
          const own = caps.find(c => c[0] === FACTORY), any = caps.find(c => c[2] === NAM_BYTES);
          if (p.fx[3].model === 0 && !own) throw new Unfit('It plays OpenRig\'s built-in capture, which isn\'t in the file. Copy it from the pedal instead.');
          if (!own && !any) throw new Unfit('Add an amp capture first: the pedal wants one in every sound.');
          it.use[0] = {hash: (own || any)[0]};
        }
      } catch (e) {
        if (!(e instanceof Unfit)) it.bad = 'The file is damaged.';
        else it.bad = e.message;
      }
      const same = JSON.stringify([it.name, it.st, it.bad, it.use.map(x => x && (x.hash || x.name))]);
      if (seen.has(same)) continue;          // OpenRig keeps copies of what it read from the pedal
      seen.add(same);
      const twins = group.items.filter(x => x.name.replace(/ \(\d+\)$/, '') === it.name).length;
      if (twins) it.name = it.name.slice(0, MAX.part - 4).trim() + ` (${twins + 1})`;
      group.items.push(it);
    }
    if (group.items.length) out.push(group);
    await sleep(0);
  }
  return out;
}
const longName = n => n.slice(0, MAX.part - 5).trim() + ' long';

// ---- sending

const capAt = hash => caps.find(c => c[0] === hash);
async function putCapture(c, d, name) {      // its hash
  const head = new Uint8Array(32), v = new DataView(head.buffer);
  head.set(new TextEncoder().encode(name));
  v.setFloat32(24, d.scale, true);
  v.setFloat32(28, c.lufs ?? NaN, true);
  return (await api('PUT', 'capture', new Blob([head, d.data]))).hash;
}

// ---- choosing what to add

let chosen = null;                           // [{title, items}]
const LIMIT_FILE = 60 * 1024 * 1024;
function addFiles() { askMany(openFiles); }

async function openFiles(files) {
  const loose = {title: 'Captures and cab recordings', on: true, items: []}, groups = [];
  for (const [i, f] of files.entries()) {
    if (files.length > 1) toast(`Reading ${i + 1} of ${files.length}...`, 60000);
    await sleep(0);
    try {
      if (/\.zip$/i.test(f.name)) throw new Unfit('Unpack the zip file first.');
      if (f.size > LIMIT_FILE) throw new Unfit('It is too big to be one.');
      const u = new Uint8Array(await f.arrayBuffer());
      let j = null;
      if (u[0] === 0x7b && /\.(tx\w+|json)$/i.test(f.name)) { try { j = JSON.parse(new TextDecoder().decode(u)); } catch { throw new Unfit('The file is damaged.'); } }
      if (j?.format === 'tonex-one-open-bundle') {
        const g = await readBundle(j);
        if (!g.length) throw new Unfit('There are no presets in it.');
        groups.push(...g);
        continue;
      }
      const c = readCapture(u, f.name), here = capAt(captureHash(c.short)) || (c.long && capAt(captureHash(c.long)));
      loose.items.push({c, name: c.name, full: false, on: !here, here: here?.[1]});
    } catch (e) { loose.items.push({name: f.name, bad: e instanceof Unfit ? e.message : 'The file can\'t be read.'}); }
  }
  toast('');
  chosen = [...loose.items.length ? [loose] : [], ...groups];
  show({tab: 'import'});
}

function chosenRow(it) {
  if (it.bad) return h('li', {className: 'block off'}, h('b', {}, it.name), h('p', {className: 'warn'}, it.bad));
  const clash = it.sound && sounds().some(t => t.name === it.name);
  const notes = [!it.sound && (it.c.amp ? 'Amp capture' : 'Cab recording'), it.c?.note, it.lost, it.here && `You have this one already: "${it.here}"`,
    clash && 'Replaces your sound with this name'].filter(Boolean).join('. ');
  const tick = h('input', {type: 'checkbox', checked: it.on, 'aria-label': 'Add ' + it.name, onchange: () => { it.on = tick.checked; render(); }});
  return h('li', {className: 'block' + (it.on ? '' : ' off')},
    h('div', {className: 'top'}, tick, h('div', {className: 'grow'}, text(it.name, MAX.part, 'Name', v => { it.name = v; redraw(); }))),
    notes && h('p', {className: clash ? 'warn' : ''}, notes),
    it.c?.long && select([opt('', 'Standard length (21 ms): for either cab'), opt('1', 'Full length (43 ms): only for Cab 1, and at most 4 parts can be ready at once')], it.full ? '1' : '', v => { it.full = !!v; render(); }, 'Length of ' + it.name));
}
function viewImport() {
  const all = chosen.flatMap(g => g.items), on = all.filter(it => it.on && !it.bad);
  return [
    h('div', {className: 'row'}, btn('←', () => show({tab: 'sounds'}), 'icon', 'Back'), h('h1', {className: 'grow'}, 'Add to the controller')),
    ...chosen.flatMap(g => {
      const good = g.items.filter(it => !it.bad), any = good.some(it => it.on);
      return [h('div', {className: 'row'}, h('h2', {className: 'grow'}, g.title), good.length > 1 && btn(any ? 'None' : 'All', () => { for (const it of good) it.on = !any; render(); }, '', `${any ? 'None' : 'All'} of ${g.title}`)),
        h('ul', {className: 'list'}, g.items.map(chosenRow))];
    }),
    h('div', {className: 'bar row'}, btn(on.length ? `Add ${on.length}` : 'Nothing chosen', () => addChosen(on), 'go grow', 'Add', !on.length))];
}

async function addChosen(list) {
  const names = list.filter(it => it.sound).map(it => it.name), twice = names.find((n, i) => names.indexOf(n) !== i);
  if (twice) return toast(`Two of these sounds are called "${twice}". Change one name, or leave one out.`);
  await save();
  const b = busy('Adding'), failed = [], have = new Set(caps.map(c => c[0]));
  let captures = 0, sounds = 0;
  for (const [i, it] of list.entries()) {
    b.at(i / list.length, `${i + 1} of ${list.length}: ${it.name}`);
    try {
      if (it.sound) {
        const a = [];
        for (const u of it.use) {
          const hash = u && (u.hash || captureHash(u.d));
          if (u?.c && !have.has(hash)) { await putCapture(u.c, u.d, u.name); have.add(hash); captures++; }
          a.push(hash || '');
        }
        await api('PUT', 'tone', JSON.stringify({name: it.name, st: it.st, a}));
        sounds++;
      } else {
        have.add(await putCapture(it.c, it.full ? it.c.long : it.c.short, it.name));
        captures++;
      }
    } catch (e) {
      failed.push(`${it.name}: ${e.message}`);
      if (!e.status || e.status === 401) break;                  // gone: no use in trying the rest
    }
  }
  if (!key) return;
  const count = (n, one) => `${n} ${one}${n === 1 ? '' : 's'}`;
  chosen = null;
  view = {tab: 'sounds'};
  b.end(`Added: ${[captures && count(captures, 'capture'), sounds && count(sounds, 'sound')].filter(Boolean).join(' and ') || 'nothing'}.`
    + (failed.length ? ` Not added: ${failed.join('; ')}` : ''));
}

// From the sound editor: straight into that amp or cab
function loadInto(b) {
  askMany(async ([f]) => {
    try {
      const c = readCapture(new Uint8Array(await f.arrayBuffer()), f.name);
      if (c.amp !== isAmp(b)) throw new Unfit(c.amp ? 'This is an amp capture: load it into an amp.' : 'This is a cab recording: load it into a cab.');
      let hash = captureHash(c.short);
      if (!capAt(hash)) {
        await save();
        hash = await putCapture(c, c.short, c.name);
        await load();
      }
      if (ed) setSource(b, 'c' + hash);
      toast(`Loaded "${capAt(hash)?.[1]}"` + (c.note ? '. ' + c.note : ''));
    } catch (e) { toast(e.message, 8000); }
  }, false);
}

// ---- the list of captures, on the Sounds page

function viewCaptures() {
  const row = c => {
    const n = tones.filter(t => t.a.includes(c[0])).length, draft = !n && draftUses(c[0]);
    const change = (method, name) => attempt(async () => { await save(); await api(method, 'capture?a=' + c[0], name); }).then(() => attempt(load)).then(redraw);
    return h('li', {}, h('div', {className: 'grow'}, text(c[1], MAX.part, 'Name of the capture', name => change('POST', name))),
      h('span', {className: 'small'}, n ? `${n} ${n === 1 ? 'sound' : 'sounds'}` : draft ? 'in unsaved changes' : 'unused'),
      btn('✕', () => { if (confirm(`Delete "${c[1]}" from the controller?`)) change('DELETE'); }, 'icon del', 'Delete capture ' + c[1], n > 0 || draft || !c[4]));
  };
  const byName = (a, b) => lower(a[1]) < lower(b[1]) ? -1 : 1, group = (title, list) => [h('h2', {}, title), h('ul', {className: 'list'}, list.sort(byName).map(row))];
  const amps = caps.filter(c => c[2] === NAM_BYTES), cabs = caps.filter(c => c[2] < NAM_BYTES);
  return [...group('Amp captures', amps), ...cabs.length ? group('Cab recordings (IR)', cabs) : []];
}
