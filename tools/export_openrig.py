"""Song parts or sounds of a controller backup, as OpenRig preset files (.txpreset), to load in OpenRig's
ToneX One app (or to send to someone who uses it). Each file has its amp captures in it, as .namb (the
form OpenRig's app gives the captures it reads off a pedal), and its cab IRs as .wav.

    python tools/export_openrig.py tonex-rig-2026-12-22.backup --list
    python tools/export_openrig.py tonex-rig-2026-12-22.backup "Some Song/Intro" "Some Song/Solo" --as A,B --out out
    python tools/export_openrig.py tonex-rig-2026-12-22.backup "sound:Clean Plexi"

A song part is what the pedal plays for it: the part's own changes to the sound, the song's tempo worked
into delay times and rates, fitted for pedal firmware 1.4.x, and the master EQ, by the controller's own
code (firmware/components/rig, compiled here). The master EQ isn't in a backup, so it goes in flat: it costs
the pedal as much as yours does, and sounds a little different. Delays and modulations that the pedal itself
keeps on the beat follow OpenRig's tempo: the song's is written in the preset's notes.

Every file is read back with the web page's own importer (web/import.js, run by Node) and has to give the
same sound, or nothing is written. --no-check skips that.

Needs tools/probe/.venv (ziglang compiles the C).
"""
import argparse
import base64
import ctypes as ct
import json
import math
import re
import struct
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
FW = ROOT / "firmware/components"
STATE, U8 = 1151, ct.c_uint8
VALID, CUT_SET, NONE = 0x40, 0x40, 0x7F
EQ_SLOTS = [0, 1, 2, 5, 6, 7, 8, 9, 10, 11]
EQ_OWN_BANDS = 2                                         # eq_own_t, rig_tone.h: pedal firmware 1.3.81 on
SONG_BUTTONS, BTN_TOGGLE, BTN_HOLD = 6, 1, 2
NAM_WEIGHTS = 1871
MIC = ["mic1_type", "mic1_pos", "mic1_angle", "mic1_dist", "mic2_type", "mic2_pos", "mic2_angle", "mic2_dist", "mic_blend",
       "mic2_phase", "room_mix", "flags"]
# Files of the controller (firmware/main/store.c)
TONE_MAGIC = {0x31544C52: 275, 0x32544C52: 695, 0x33544C52: 767, 0x34544C52: 1151, 0x35544C52: 1151}  # "RLT1" to "RLT5": how much state each keeps
MOVES = {0x35544C52: 16 * 6}                             # and what the expression pedals move, after everything else. OpenRig has no place for it
DYN = ["freq_cc", "q_cc", "gain_cc", "range_cc", "thr_cc", "att_cc", "rel_cc", "flags"]
DYN_USUAL = bytes([31, 36, 64, 48, 97, 50, 61, 29, 65, 91, 64, 53, 70, 60, 49, 20, 98, 52, 64, 51, 78, 33, 44, 12, 46, 43, 64, 53, 80, 55, 57, 28])
CAPTURE_MAGIC = 0x31434C52                               # "RLC1"


class State(ct.Structure):
    _fields_ = [("b", U8 * STATE)]


class Asset(ct.Structure):
    _fields_ = [("present", ct.c_bool), ("len", ct.c_uint16), ("scale", U8 * 4), ("name", ct.c_char * 24)]


class ToneAsset(ct.Structure):
    _fields_ = [("a", Asset), ("hash", ct.c_uint64)]


class Master(ct.Structure):
    _fields_ = [("ext", U8 * 32), ("cut", U8 * 2), ("slopes", U8)]


class Tempo(ct.Structure):
    _fields_ = [("bpm_x10", ct.c_uint16), ("delay_div", U8), ("tapped", ct.c_bool), ("clock", ct.c_bool)]


class Tweak(ct.Structure):
    _fields_ = [("block", U8), ("model", U8), ("field", U8), ("value", U8)]


class Btn(ct.Structure):
    _fields_ = [("type", U8), ("arg", U8)]


class Unfit(Exception):
    pass


# ---- the controller's C

def load_rig(folder):
    src = [FW / "openrig_link/orl_codec.c", FW / "openrig_link/orl_preset.c", FW / "openrig_link/orl_bundle.c",
           *sorted((FW / "rig").glob("*.c"))]
    dll = Path(folder) / "rig.dll"
    subprocess.run([sys.executable, "-m", "ziglang", "cc", "-shared", "-O1", "-std=c11", "-Wno-initializer-overrides",
                    "-I", FW / "openrig_link/include", "-I", FW / "rig/include", "-I", FW / "rig", *src, "-o", dll], check=True)
    lib = ct.CDLL(str(dll))
    lib.tone_master_eq.restype = ct.c_int
    for f in ("tone_fx_fit", "tone_taps_fit"):
        getattr(lib, f).argtypes = [ct.POINTER(State), ct.c_bool]
    lib.tone_eq_fit.argtypes = [ct.POINTER(State), ct.c_int]
    lib.tone_master_eq.argtypes = [ct.POINTER(State), ct.POINTER(Master), ct.c_uint16, ct.c_int]
    lib.tone_tweak.argtypes = [ct.POINTER(State), ct.POINTER(Tweak), ct.c_int]
    lib.song_default_buttons.argtypes = [ct.c_int, ct.POINTER(Btn)]
    return lib


# ---- reading the backup

def checked(data, magics):
    """(magic, body) of one of the controller's checked files (head_t: magic, CRC-32 of the rest)."""
    if len(data) < 8:
        raise Unfit("damaged")
    magic, crc = struct.unpack_from("<II", data)
    if magic not in magics or zlib.crc32(data[8:]) != crc:
        raise Unfit("damaged")
    return magic, data[8:]


def read_tone(data, lib):
    magic, body = checked(data, TONE_MAGIC)
    keep = TONE_MAGIC[magic]
    at = (26 + keep + 2 + 7) // 8 * 8                    # the assets, 8-aligned after the tempo
    if len(body) != at + 4 * ct.sizeof(ToneAsset) + MOVES.get(magic, 0):
        raise Unfit("damaged")
    st = State()
    ct.memmove(st.b, body[26:26 + keep], keep)
    lib.tone_knobs_in(ct.byref(st))                      # as store_read_tone does
    lib.orl_lib_layout(ct.byref(st))
    bpm = struct.unpack_from("<H", body, 26 + keep)[0]
    assets = [ToneAsset.from_buffer_copy(body, at + k * ct.sizeof(ToneAsset)) for k in range(4)]
    return {"id": struct.unpack_from("<H", body)[0], "name": body[2:26].split(b"\0")[0].decode("utf-8", "replace"),
            "st": st, "bpm_x10": bpm if 200 <= bpm <= 4000 else 0, "assets": assets}


def read_backup(path, lib):
    j = json.loads(Path(path).read_text(encoding="utf-8"))
    if j.get("app") != "tonex-rig" or j.get("v") != 1 or "songs.json" not in j.get("files", {}):
        raise Unfit(f"{path} isn't a backup of the controller (More > Save a backup, on its web page)")
    files = {k: base64.b64decode(v) for k, v in j["files"].items()}
    tones = {}
    for name, data in files.items():
        if re.fullmatch(r"t\d{3}", name):
            try:
                t = read_tone(data, lib)
                tones[t["id"]] = t
            except Unfit:
                print(f"  {name}: damaged, left out", file=sys.stderr)
    return json.loads(files["songs.json"]), tones, files


def capture(files, a):
    """(the capture's bytes, its loudness or None) of one of a sound's assets."""
    key = f"{a.hash:016x}"
    data = files.get("a" + key)
    if data is None or len(data) != a.a.len:
        raise Unfit(f"the capture \"{name_of(a)}\" is missing from the backup")
    lufs = None
    note = files.get("c" + key)
    if note:
        try:
            _, body = checked(note, {CAPTURE_MAGIC})
            x = struct.unpack_from("<f", body, ct.sizeof(ToneAsset))[0]
            lufs = x if math.isfinite(x) else None
        except Unfit:
            pass
    return data, lufs


def name_of(a):
    return a.a.name.decode("utf-8", "replace").strip()


# ---- what a part plays (stage.c: part_tone, tweaked, resolve)

def part_tone(lib_json, tones, part):
    t = part.get("tone")
    if t == 65535:                                       # TONE_NONE: what played before plays on
        return None
    roles = lib_json.get("roles") or []
    role = lambda r: roles[r] if r < len(roles) else 0
    return tones.get(t) or tones.get(role(part.get("role", 0))) or tones.get(role(0))


def switched(lib, song):                                 # effect categories the song's buttons switch, as bits
    raw = song.get("buttons")
    if isinstance(raw, list) and len(raw) == SONG_BUTTONS * 2:
        b = [(raw[i * 2], raw[i * 2 + 1]) for i in range(SONG_BUTTONS)]
    else:
        out = (Btn * SONG_BUTTONS)()
        lib.song_default_buttons(min(len(song.get("parts", [])), 6), out)
        b = [(x.type, x.arg) for x in out]
    m = 0
    for kind, arg in b:
        if kind in (BTN_TOGGLE, BTN_HOLD):
            m |= 1 << (arg & 15)
    return m


def resolve(lib, tone, song=None, part=None):
    """The state the controller sends the pedal (firmware 1.4.x, beat clock), in the library's layout."""
    st = State.from_buffer_copy(tone["st"])
    bpm, div, keep = tone["bpm_x10"] or 1200, 0, 0
    if song is not None:
        tw = part.get("tweaks") or []
        tweaks = (Tweak * max(1, len(tw) // 4))(*[Tweak(*tw[i:i + 4]) for i in range(0, len(tw) - 3, 4)])
        lib.tone_tweak(ct.byref(st), tweaks, len(tw) // 4)
        b = song.get("bpm")
        bpm = int(b * 10 + 0.5) if isinstance(b, (int, float)) and 20 <= b <= 400 else 1200
        div = song.get("delay", 0) if 0 <= song.get("delay", 0) <= 6 else 0
        keep = switched(lib, song)
    lib.tone_tempo(ct.byref(st), ct.byref(Tempo(bpm, div, False, True)))
    lib.tone_fx_fit(ct.byref(st), True)
    lib.tone_taps_fit(ct.byref(st), True)
    lib.tone_eq_fit(ct.byref(st), EQ_OWN_BANDS)
    flat = Master.in_dll(lib, "MASTER_FLAT")
    eq = lib.tone_master_eq(ct.byref(st), ct.byref(flat), keep, EQ_OWN_BANDS)
    lib.tone_knobs_out(ct.byref(st))
    return bytes(st.b), bpm, eq


# ---- OpenRig's preset (tonex-one/software/app/src/tonex.rs TonexPreset), the reverse of web/import.js presetState

def eq_cfg(b32, cut=(0, 127, 0)):
    return {"bands": [{"freq_cc": b32[i * 3], "gain_cc": b32[i * 3 + 1], "q_cc": b32[i * 3 + 2]} for i in range(10)],
            "level_cc": b32[30], "flags": b32[31], "low_cut_cc": cut[0], "high_cut_cc": cut[1],
            "low_cut_slope": cut[2] & 3, "high_cut_slope": cut[2] >> 2 & 3}


def preset_of(st, name, notes):
    fx = [{"enabled": st[18 + b * 6] != 0, "model": st[19 + b * 6], "p": list(st[20 + b * 6:24 + b * 6])} for b in range(14)]
    eq_slopes = st[206] >> 2 & 15                        # block 5's cut slopes sit in fx_tone's flags
    cut5 = (st[195], st[196], eq_slopes)
    eq_ext = eq_cfg(st[151:183], cut5) if st[182] & VALID else None
    blocks = {}
    for b in EQ_SLOTS:
        own = st[275 + b * 35:275 + b * 35 + 32]
        if own[31] & VALID:
            blocks[str(b)] = eq_cfg(own, cut5 if b == 5 else (0, 127, 0))
    if blocks:
        eq_ext = {**(eq_ext or eq_cfg(st[151:183], cut5)), "blocks": blocks}
    cuts = []
    for b in EQ_SLOTS:
        c = st[275 + b * 35 + 32:275 + b * 35 + 35]
        if b != 5 and c[2] & CUT_SET:
            cuts.append({"blk": b, "lo_cc": c[0], "hi_cc": c[1], "lo_slope": c[2] & 3, "hi_slope": c[2] >> 2 & 3})
    job = lambda at: None if st[at] == NONE else {"block": st[at], "pidx": st[at + 1]}
    layers = [[job(183 + l * 6 + k * 2) for k in range(3)] + [job(198 + l * 2)] for l in range(2)]
    mtap = [{"block": st[208 + i * 22], "flags": st[209 + i * 22],
             "taps": [{"time": st[210 + i * 22 + k * 5] << 7 | st[211 + i * 22 + k * 5], "fb": st[212 + i * 22 + k * 5],
                       "pan": st[213 + i * 22 + k * 5], "lvl": st[214 + i * 22 + k * 5]} for k in range(4)]} for i in range(2)]
    p = {"name": name, "capture_path": None, "notes": notes,
         "gain": st[268], "bass": st[269], "mid": st[270], "treble": st[271], "volume": st[272], "color_idx": st[273],
         "route_mode": 0x80 | st[274] & 0x3F,           # tonex_out::norm of the library's form (flag 0x40)
         "chain_order": list(st[4:18]), "block_lane": list(st[102:116]),
         "split": dict(zip(["enabled", "split_type", "xover_cc", "level_a", "level_b", "pan_a", "pan_b", "flags", "blend_cc"],
                           [st[116] != 0, *st[117:125]])),
         "cab_mics": [dict(zip(MIC, st[127 + m * 12:139 + m * 12])) for m in range(2)],
         "knobs": {"layers": layers},
         "fx_tone": {"dly_lo_cc": st[202], "dly_hi_cc": st[203], "rev_lo_cc": st[204], "rev_hi_cc": st[205], "flags": st[206],
                     "dly_duck_cc": st[266], "frz_motion_cc": st[267], "rev_ext": st[197] & 15},
         "tempo": list(st[252:266]),
         "fx": fx}
    if any(any(l) for l in layers):
        p["knob_mode"] = "Custom"
    if eq_ext:
        p["eq_ext"] = eq_ext
    if cuts:
        p["eq_cut_ext"] = {"entries": (cuts + [{"blk": NONE, "lo_cc": 0, "hi_cc": 127, "lo_slope": 0, "hi_slope": 0}] * 3)[:3]}
    p["mtap"] = {"units": mtap}                         # also unused: OpenRig's start for one isn't the library's
    if any(st[695:767]):
        p["v16_extras"] = {"flags": st[695], "looper_pos": st[696], "fx_out_vol": list(st[697:711]),
                           "fx_ext_p": [list(st[711 + b * 4:715 + b * 4]) for b in range(14)]}
    own = {b: st[767 + b * 32:799 + b * 32] for b in EQ_SLOTS if st[19 + b * 6] == 15 << 3}
    if own:                                              # the Dynamic EQs' bands: all zeros are the usual ones
        cfg = lambda e: [dict(zip(DYN, e[i * 8:i * 8 + 8])) for i in range(4)]
        own = {b: cfg(e if any(e) else DYN_USUAL) for b, e in own.items()}
        p["dyneq"] = {"bands": cfg(DYN_USUAL), "blocks": [{"bands": own[b]} if b in own else None for b in range(14)]}
    return p


# ---- the files in it (pod-midi tonex.rs encode_a2lite_namb, encode_ir_wav_f32; tonex_bundle.rs embed_path)

DILATIONS = [1, 3, 7, 17, 41, 101, 239, 1, 3, 7, 17, 41, 101, 239, 1, 13, 1, 3, 7, 17, 41, 101, 239]
KERNELS = [15 if i in (14, 15) else 6 for i in range(23)]


def namb(weights, lufs):
    """A NAM A2 capture as OpenRig's app writes the weights it reads off a pedal: .namb format 1."""
    la = bytearray(60)
    struct.pack_into("<HxxxxHHH", la, 0, 1, 3, 3, 16)
    la[13], la[18] = 23, 1
    la += b"".join(struct.pack("<i", d) for d in DILATIONS) + b"".join(struct.pack("<H", k) for k in KERNELS)
    la += (bytes([4, 1]) + struct.pack("<f", 0.01)) * 23 + bytes(23)
    model = bytes([3, 0, 0, 0, 1, 0, 1, 0]) + la
    at = (80 + len(model) + 3) // 4 * 4
    b = bytearray(80)
    struct.pack_into("<IH", b, 0, 0x4E414D42, 1)
    struct.pack_into("<III", b, 8, at + NAM_WEIGHTS * 4, at, NAM_WEIGHTS)
    b[35] = 1 if lufs is not None else 0
    struct.pack_into("<dd", b, 36, 48000.0, lufs or 0.0)
    b += model
    b += bytes(at - len(b))
    b += weights
    struct.pack_into("<I", b, 24, zlib.crc32(bytes(b[:24]) + bytes(b[28:])))
    return bytes(b)


def wav(pcm, scale):
    sc = scale if math.isfinite(scale) else 1 / 32768
    n = len(pcm) // 2
    out = struct.pack("<4sI4s4sIHHIIHH4sI", b"RIFF", 36 + n * 4, b"WAVE", b"fmt ", 16, 3, 1, 48000, 192000, 4, 32, b"data", n * 4)
    return out + b"".join(struct.pack("<f", s * sc) for (s,) in struct.iter_unpack("<h", pcm))


def fnv1a_64(data):
    h = 0xCBF29CE484222325
    for x in data:
        h = (h ^ x) * 0x100000001B3 & (1 << 64) - 1
    return h


def embed(files, filename, data):
    safe = "".join(c if c.isalnum() and c.isascii() or c in ".-_ " else "_" for c in filename[:64]).strip() or "file.bin"
    key = f"{fnv1a_64(data):016x}_{safe}"
    files.setdefault(key, {"filename": filename, "data_b64": base64.b64encode(data).decode()})
    return "embedded://" + key


def file_name(s):
    s = re.sub(r'[\\/:*?"<>|\x00-\x1f]', "_", s).strip(" .")
    return s or "capture"


def bundle_of(tone, st, name, notes, files_in):
    p = preset_of(st, name, notes)
    files = {}
    names = []
    for k, (path, label) in enumerate([("capture_path", "nam1_name"), ("nam2_capture_path", "nam2_name"),
                                       ("cab1_ir_path", "cab1_ir_name"), ("cab2_ir_path", "cab2_ir_name")]):
        a = tone["assets"][k]
        if not a.a.present:
            continue
        data, lufs = capture(files_in, a)
        title = name_of(a)
        if k < 2:
            p[path] = embed(files, file_name(title) + ".namb", namb(data, lufs))
            if lufs is not None:
                p["nam1_loudness_db" if k == 0 else "nam2_loudness_db"] = lufs
        else:
            p[path] = embed(files, file_name(title) + ".wav", wav(data, struct.unpack("<f", bytes(a.a.scale))[0]))
            if k == 2 and len(data) == 4096:
                p["cab1_ir_long"] = True
        p[label] = title
        names.append((["Amp 1", "Amp 2", "Cab 1", "Cab 2"][k], title))
    return {"format": "tonex-one-open-bundle", "version": 1, "kind": "preset", "preset": p, "files": files}, names


# ---- checking with the web page's own importer

CHECK_JS = r"""
const vm = require('vm'), fs = require('fs'), path = require('path');
const [web, list] = process.argv.slice(2);
const stub = new Proxy(function () { return stub; }, {get: (t, k) => k === Symbol.toPrimitive ? () => '' : stub});
const ctx = {console: {log() {}, warn() {}, error() {}}, document: stub, window: stub, localStorage: stub, navigator: stub,
             location: stub, performance: {now: () => 0}, addEventListener() {}, setTimeout() {}, clearTimeout() {}, setInterval() {},
             matchMedia: () => stub, TextEncoder, TextDecoder, atob: s => Buffer.from(s, 'base64').toString('binary')};
vm.createContext(ctx);
const html = fs.readFileSync(path.join(web, 'index.html'), 'utf8');
for (const [, s] of html.matchAll(/<script>([\s\S]*?)<\/script>/g)) { try { vm.runInContext(s, ctx); } catch (e) { /* its start-up */ } }
for (const [, s] of html.matchAll(/<script src="\/?([^"]+)"/g)) vm.runInContext(fs.readFileSync(path.join(web, s), 'utf8'), ctx, {filename: s});
ctx.jobs = JSON.parse(fs.readFileSync(list, 'utf8'));
const out = vm.runInContext(`jobs.map(([file]) => {
  const j = JSON.parse(require_(file)), p = j.preset, res = {st: hex(presetState(p, j.global_knobs)), a: []};
  for (const k of ['capture_path', 'nam2_capture_path', 'cab1_ir_path', 'cab2_ir_path']) {
    const f = p[k] && j.files[p[k].slice(11)];
    if (!f) { res.a.push(null); continue; }
    const c = readCapture(un64(f.data_b64), f.filename);
    res.a.push({name: c.name, data: hex((k === 'cab1_ir_path' && p.cab1_ir_long ? c.long : c.short).data), lufs: c.lufs});
  }
  return res;
})`, Object.assign(ctx, {require_: f => fs.readFileSync(f, 'utf8')}));
process.stdout.write(JSON.stringify(out));
"""


def tidy(st):
    sys.path.insert(0, str(ROOT / "web"))
    from dev import tidy as t                           # orl_eq_tidy
    return t(st)


def sound_byte(a, b, i):
    """The same where it is the sound: not the slot number and "capture loaded" flags (0-2, 125-126), and
    of 197 only the reverb extras (rig_tone.c tone_key)."""
    return i in (0, 1, 2, 125, 126) or (a[i] & 15 == b[i] & 15 if i == 197 else a[i] == b[i])


def check(jobs, work):
    """Each written file read back by web/import.js: the same state, captures and IRs, or Unfit."""
    js, lst = Path(work) / "check.js", Path(work) / "jobs.json"
    js.write_text(CHECK_JS, encoding="utf-8")
    lst.write_text(json.dumps([[str(f)] for f, _, _ in jobs]), encoding="utf-8")
    r = subprocess.run(["node", str(js), str(ROOT / "web"), str(lst)], capture_output=True, text=True, encoding="utf-8")
    if r.returncode:
        raise Unfit("the check couldn't run: " + (r.stderr.strip().splitlines() or ["node failed"])[-1])
    for (f, st, want), got in zip(jobs, json.loads(r.stdout)):
        a, b = tidy(st), bytes.fromhex(got["st"])
        diff = [i for i in range(STATE) if not sound_byte(a, b, i)]
        if diff:
            raise Unfit(f"{f.name}: the page reads it back differently, at bytes {diff[:12]}")
        for k, (data, lufs) in enumerate(want):
            g = got["a"][k]
            # A cab comes back reshaped (web/import.js levels every IR it reads), so only that it is there
            if (data is None) != (g is None) or (g and k < 2 and bytes.fromhex(g["data"]) != data):
                raise Unfit(f"{f.name}: {['amp 1', 'amp 2', 'cab 1', 'cab 2'][k]} reads back differently")
            if g and k < 2 and (lufs is None) != (g["lufs"] is None):
                raise Unfit(f"{f.name}: amp {k + 1}'s loudness reads back differently")


# ---- choosing

def find(items, want, what):
    exact = [x for x in items if x["name"].strip().lower() == want.strip().lower()]
    some = exact or [x for x in items if want.strip().lower() in x["name"].lower()]
    if len(some) != 1:
        raise Unfit(f"{'no' if not some else 'more than one'} {what} called \"{want}\"" +
                    (": " + ", ".join(x["name"] for x in some[:8]) if some else ""))
    return some[0]


def listing(lib_json, tones):
    for s in lib_json.get("songs", []):
        print(f"{s['name']}  ({s.get('bpm', 120)} BPM)")
        for p in s.get("parts", []):
            t = part_tone(lib_json, tones, p)
            print(f"    {p.get('name', '?')}: {t['name'] if t else 'no sound'}" + (", cut tails" if p.get("cut") else ""))
    print("\nSounds: " + ", ".join(sorted(t["name"] for t in tones.values())))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("backup")
    ap.add_argument("what", nargs="*", help='"Song/Part" or "sound:Name"')
    ap.add_argument("--list", action="store_true", help="songs, their parts and sounds")
    ap.add_argument("--as", dest="names", help="names for the presets, comma separated (default: the part's or sound's)")
    ap.add_argument("--out", default=".", help="folder for the files")
    ap.add_argument("--no-check", action="store_true")
    args = ap.parse_args()
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as work:      # the DLL stays loaded
        try:
            lib = load_rig(work)
            lib_json, tones, files = read_backup(args.backup, lib)
            if args.list or not args.what:
                listing(lib_json, tones)
                return
            names = [n.strip() for n in args.names.split(",")] if args.names else []
            if names and len(names) != len(args.what):
                raise Unfit("--as needs as many names as there are parts")
            out = Path(args.out)
            out.mkdir(parents=True, exist_ok=True)
            jobs, made = [], []
            for i, w in enumerate(args.what):
                if w.lower().startswith("sound:"):
                    tone = find(list(tones.values()), w[6:], "sound")
                    st, bpm, eq = resolve(lib, tone)
                    title = tone["name"]
                else:
                    song_name, _, part_name = w.rpartition("/")
                    if not song_name:
                        raise Unfit(f'"{w}": give it as "Song/Part", or "sound:Name"')
                    song = find(lib_json.get("songs", []), song_name, "song")
                    part = find(song.get("parts", []), part_name, f"part in \"{song['name']}\"")
                    tone = part_tone(lib_json, tones, part)
                    if not tone:
                        raise Unfit(f"\"{w}\" has no sound of its own")
                    st, bpm, eq = resolve(lib, tone, song, part)
                    title = part["name"]
                name = names[i] if names else title
                notes = (f"From ToneX Rig, as the controller sends it to pedal firmware 1.4.x. Tempo {bpm / 10:g} BPM. "
                         + (f"Block {eq} is the controller's master EQ, flat here." if eq >= 0 else ""))
                b, used = bundle_of(tone, st, name[:23], notes, files)
                f = out / (file_name(name) + ".txpreset")
                f.write_text(json.dumps(b, indent=2), encoding="utf-8")
                want = [capture(files, a) if a.a.present else (None, None) for a in tone["assets"]]
                jobs.append((f, st, want))
                made.append((f, used, bpm))
            if not args.no_check:
                try:
                    check(jobs, work)
                except Unfit:
                    for f, _, _ in jobs:
                        f.unlink(missing_ok=True)
                    raise
            for f, used, bpm in made:
                print(f"{f}  ({bpm / 10:g} BPM)" + "".join(f"\n    {k}: {n}" for k, n in used))
            if not args.no_check:
                print("Each read back by the web page's importer: the same sound and captures.")
        except Unfit as e:
            sys.exit(f"Not exported: {e}.")


if __name__ == "__main__":
    main()
