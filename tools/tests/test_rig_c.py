"""The controller's plain-C core, compiled for the PC and compared with the proven probe code.

tools/probe/.venv/Scripts/python.exe -m pytest tools/tests
"""
import itertools
import ctypes as ct
import json
import random
import re
import subprocess
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parent.parent.parent
sys.path.insert(0, str(ROOT / "tools/probe"))
import codec as c  # noqa: E402

sys.path.insert(0, str(ROOT / "web"))
from dev import tidy  # noqa: E402

FW = ROOT / "firmware/components"
U8 = ct.c_uint8
STATE = 1151                             # ORL_STATE_FULL


class State(ct.Structure):
    _fields_ = [("b", U8 * STATE)]


class Asset(ct.Structure):
    _fields_ = [("present", ct.c_bool), ("len", ct.c_uint16), ("scale", U8 * 4), ("name", ct.c_char * 24)]


class Upload(ct.Structure):
    _fields_ = [("slot", U8), ("kind", ct.c_int), ("a", ct.POINTER(Asset)), ("data", ct.c_char_p)]


class ToneAsset(ct.Structure):
    _fields_ = [("a", Asset), ("hash", ct.c_uint64)]


class Move(ct.Structure):
    _fields_ = [(n, U8) for n in ("pedal", "block", "model", "field", "lo", "hi")]


class Tone(ct.Structure):
    _fields_ = [("id", ct.c_uint16), ("name", ct.c_char * 24), ("st", State), ("bpm_x10", ct.c_uint16), ("exp", U8 * 2), ("amp", U8), ("asset", ToneAsset * 4), ("move", Move * 16)]


class Master(ct.Structure):
    _fields_ = [("ext", U8 * 32), ("cut", U8 * 2), ("slopes", U8)]


class Tempo(ct.Structure):
    _fields_ = [("bpm_x10", ct.c_uint16), ("tapped", ct.c_bool), ("clock", ct.c_bool)]


class Win(ct.Structure):
    _fields_ = [("key", ct.c_uint64), ("base", ct.c_uint64), ("dual", ct.c_bool), ("wide", ct.c_bool),
                ("used", ct.c_uint32)]


class Btn(ct.Structure):
    _fields_ = [("type", U8), ("arg", U8)]


@pytest.fixture(scope="session")
def lib(tmp_path_factory):
    src = [FW / "openrig_link/orl_codec.c", FW / "openrig_link/orl_preset.c", FW / "openrig_link/orl_bundle.c",
           *sorted((FW / "rig").glob("*.c"))]
    dll = tmp_path_factory.mktemp("c") / "rig.dll"
    subprocess.run([sys.executable, "-m", "ziglang", "cc", "-shared", "-O1", "-std=c11", "-Wall", "-Wextra",
                    "-Werror", "-Wno-initializer-overrides", "-I", FW / "openrig_link/include",
                    "-I", FW / "rig/include", "-I", FW / "rig", *src, "-o", dll], check=True)
    lib = ct.CDLL(str(dll))
    lib.tone_key.restype = ct.c_uint64
    lib.tone_hash.restype = ct.c_uint64
    for f in ("orl_msg", "orl_state_msg", "orl_upload_begin", "orl_upload_chunk", "orl_upload_commit",
              "orl_clear_asset", "orl_asset_read_payload", "orl_reset_msg", "orl_clear_eq_cut", "orl_eq_cut_msg",
              "orl_eq_bands_msg", "orl_fxx_msg", "orl_dyneq_msg"):
        getattr(lib, f).restype = ct.c_size_t
    for f in ("orl_parse_assets", "orl_parse_asset_read", "orl_allowed", "win_next", "orl_asset_ok",
              "tweak_put", "tone_ok", "orl_parse_params", "orl_parse_tuner", "master_eq_flat",
              "orl_band_eq", "orl_is_dyneq", "orl_dyneq_gain", "orl_eq_cut", "orl_is_eq", "orl_parse_fxx", "orl_parse_ping", "tone_new_fx", "tone_follows_tempo"):
        getattr(lib, f).restype = ct.c_bool
    lib.orl_category.restype = ct.c_uint8
    lib.jam_free.restype = ct.c_uint16
    lib.jam_free.argtypes = [ct.c_void_p, ct.c_int]
    lib.jam_pick.argtypes = [ct.c_void_p, ct.c_void_p, ct.c_uint16, ct.c_void_p]
    lib.jam_put.argtypes = [ct.c_void_p, ct.c_int, ct.c_void_p, ct.c_bool]
    lib.jam_put.restype = lib.jam_empty.restype = None
    lib.fx_model_name.restype = lib.fx_category_name.restype = lib.fx_param_name.restype = ct.c_char_p
    lib.tone_base.restype = ct.c_uint64
    lib.master_band_db.restype = lib.master_band_hz.restype = ct.c_float
    lib.orl_bundle_check.restype = ct.c_char_p
    return lib


@pytest.fixture(scope="session")
def presets():
    doc = json.loads(sorted((ROOT / "tools/probe/backups").glob("pedal-*.json"))[0].read_text())
    out = []
    for v in doc["slots"].values():
        st = c.SlotState({k: bytes.fromhex(x) for k, x in v["state"].items()})
        assets = {c.KINDS.index(k): c.Asset(c.KINDS.index(k), a["name"].encode(), bytes.fromhex(a["scale"]),
                                            bytes.fromhex(a["data"])) for k, a in v["assets"].items()}
        out.append((st, assets))
    return out


def body(st):
    return b"".join(st.parts[n] for n, _ in c._LAYOUT)


def lib_body(st, duck=0, motion=0, rev=0):
    """The library's layout (orl_preset.h): 207 marks it, 266 and 267 are ducking and motion, 197 the
    reverb extras. From 275 on, what each EQ has of its own, from 767 what each Dynamic EQ has (dev.tidy)."""
    b = bytearray(body(st)).ljust(STATE, b"\0")
    b[207], b[266], b[267], b[197] = 3, duck, motion, rev
    for i in range(0, 12 if st.has_extras else 0, 4):
        blk, *cut = st["eq_cuts"][i:i + 4]
        if blk < 12:
            b[275 + blk * 35 + 32:275 + blk * 35 + 35] = bytes([cut[0], cut[1], cut[2] & 15 | 64])
    for i in range(st["eq_blocks"][0] if st.has_81 else 0):
        blk, *bands = st["eq_blocks"][1 + i * 33:34 + i * 33]
        b[275 + blk * 35:275 + blk * 35 + 32] = bytes(bands[:31] + [bands[31] | 64])
    if st.has_73:
        for i in range(st["dyneq_blocks"][0]):
            blk, *bands = st["dyneq_blocks"][1 + i * 33:34 + i * 33]
            if blk < 12:
                b[767 + blk * 32:799 + blk * 32] = bytes(bands)
    elif st.has_extras:                                          # one set for all of them
        b[767:1151] = st["dyneq"] * 12
    return tidy(b)


def lib_messages(st, slot, duck=0, motion=0, rev=0):
    """write_messages, with ducking, motion and the reverb extras always in 0x3F as the controller sends it."""
    out = st.write_messages(slot)[:9]
    out[3] = (c.msg(0x3F, bytes([slot]) + st["fx_tone"] + bytes([duck, motion, rev])), 0x7F)
    return out


def rnd_state(r, base):
    parts = {k: bytes(r.randrange(128) for _ in v) for k, v in base.parts.items()}
    parts["num_blocks"] = bytes([14])
    return c.SlotState(parts)


def out3():
    return U8(), (U8 * 400)(), U8()


def test_state_parse_and_write_messages(lib, presets):
    r = random.Random(1)
    states = [s for s, _ in presets] + [rnd_state(r, presets[0][0]) for _ in range(200)]
    for st in states:
        slot = r.randrange(16)
        reply = bytes(c.HEADER) + b"\x63" + body(st) + b"\xF7"
        s = State()
        assert lib.orl_parse_state(reply, len(reply), ct.byref(s), None) == 1
        assert bytes(s.b) == lib_body(st)
        want = lib_messages(st, slot)
        assert len(want) == 9
        for i, (m, ack) in enumerate(want):
            cmd, p, a = out3()
            n = lib.orl_state_msg(ct.byref(s), slot, i, ct.byref(cmd), p, ct.byref(a))
            assert c.msg(cmd.value, bytes(p[:n])) == m and a.value == ack, i
    empty = bytes(c.HEADER) + b"\x63\x05\xF7"
    assert lib.orl_parse_state(empty, len(empty), ct.byref(s), None) == 0
    longer = reply[:-1] + b"\x00\xF7"
    assert lib.orl_parse_state(longer, len(longer), ct.byref(s), None) == 2


def all_assets(presets):
    r = random.Random(2)
    for _, assets in presets:
        yield from assets.values()
    for kind, n in ((2, 2048), (3, 2048), (2, 4096)):
        yield c.Asset(kind, b"A very long impulse response", r.randbytes(4), r.randbytes(n))


def test_uploads(lib, presets):
    count = 0
    for a in all_assets(presets):
        ca = Asset(True, len(a.data), (U8 * 4)(*a.scale), a.name[:23])
        u = Upload(9, a.kind, ct.pointer(ca), a.data)
        want = c.upload(9, c.Asset(a.kind, a.name[:23], a.scale, a.data))
        assert lib.orl_asset_ok(a.kind, ct.byref(ca))
        cmd, p, ack = out3()
        n = lib.orl_upload_begin(ct.byref(u), ct.byref(cmd), p, ct.byref(ack))
        assert (c.msg(cmd.value, bytes(p[:n])), ack.value) == (want.begin, want.begin_ack)
        assert lib.orl_upload_chunks(ct.byref(u)) == len(want.chunks)
        for i, m in enumerate(want.chunks):
            n = lib.orl_upload_chunk(ct.byref(u), i, p)
            assert c.msg(0x11, bytes(p[:n])) == m
        at = U8()
        n = lib.orl_upload_commit(ct.byref(u), ct.byref(cmd), p, ct.byref(ack), ct.byref(at))
        assert (c.msg(cmd.value, bytes(p[:n])), ack.value, at.value) == \
            (want.commit, want.commit_ack, want.status_at)
        count += 1
    assert count >= 8
    for kind in (1, 2, 3):
        cmd, p, ack = out3()
        n = lib.orl_clear_asset(4, kind, ct.byref(cmd), p, ct.byref(ack))
        assert (c.msg(cmd.value, bytes(p[:n])), ack.value) == c.clear_asset(4, kind)
    assert lib.orl_clear_asset(4, 0, ct.byref(cmd), p, ct.byref(ack)) == 0


def test_asset_info_and_read(lib, presets):
    r = random.Random(3)
    infos = [(1, 7484, b"\x00" * 4, b"DMBL TD 1 OD 1"), (0, 0, b"\x00" * 4, b""),
             (3, 4096, r.randbytes(4), b"Long IR"), (1, 2048, r.randbytes(4), b"x" * 23)]
    p = bytes([5]) + b"".join(bytes([f]) + c.hi_lo(n) + c.pack7(s) + bytes([len(nm)]) + nm for f, n, s, nm in infos)
    m = bytes(c.HEADER) + b"\x1E" + p + b"\xF7"
    assert c.parse_asset_info(m)[0] == 5
    out = (Asset * 4)()
    assert lib.orl_parse_assets(m, len(m), out)
    for a, (f, n, s, nm) in zip(out, infos):
        assert (a.present, a.len, bytes(a.scale), a.name) == (bool(f & 1), n, s, nm)
    for cut in range(8, len(m) - 1):
        assert not lib.orl_parse_assets(m[:cut] + b"\xF7", cut + 1, out)

    import struct
    import zlib
    for n in (256, 60, 1):
        data = r.randbytes(n)
        rep = bytes(c.HEADER) + b"\x1F\x00" + bytes([5, 1]) + c.hi_lo(7168) + c.hi_lo(n) \
            + c.pack7(data + struct.pack("<I", zlib.crc32(data))) + b"\xF7"
        buf = ct.create_string_buffer(256)
        assert lib.orl_parse_asset_read(rep, len(rep), 5, 1, 7168, n, buf) and buf.raw[:n] == data
        assert not lib.orl_parse_asset_read(rep, len(rep), 5, 0, 7168, n, buf)
        bad = bytearray(rep)
        bad[14] ^= 1
        assert not lib.orl_parse_asset_read(bytes(bad), len(bad), 5, 1, 7168, n, buf)
        req = (U8 * 8)()
        k = lib.orl_asset_read_payload(5, 1, 7168, n, req)
        assert c.msg(0x56, bytes(req[:k])) == c.asset_read(5, 1, 7168, n)


def test_every_write_passes_the_gate_only_for_silent_slots(lib, presets):
    st, assets = presets[0]
    a = assets[0]
    msgs = [m for m, _ in st.write_messages(9)] + [c.upload(9, a).begin, c.upload(9, a).chunks[0], c.upload(9, a).commit]
    for m in msgs:
        assert lib.orl_allowed(m, len(m), 2, ct.c_uint32(1 << 3))
        assert not lib.orl_allowed(m, len(m), 2, ct.c_uint32(1 << 9 | 1 << 3))
        assert not lib.orl_allowed(m, len(m), 2, ct.c_uint32(0))
        assert not lib.orl_allowed(m, len(m), 1, ct.c_uint32(1 << 3))


def delay_ms(sub, p0):
    if sub == 5:
        return 35 + p0 * 115 / 127
    t = p0 / 127
    return 20 + (980 if sub == 7 else 1980) * (0.2 * t + 0.8 * t * t)


def test_tempo(lib, presets):
    st, _ = presets[0]                       # delay in block 7, model 3, no division
    t = Tone(1, b"x", State((U8 * STATE)(*body(st))))
    out = State()

    def p0(bpm, div=None, tapped=False):     # div: the delay's own note value
        if div is not None:
            t.st.b[252 + 7] = div
        ct.memmove(ct.byref(out), ct.byref(t.st), 275)
        lib.tone_tempo(ct.byref(out), ct.byref(Tempo(int(bpm * 10), tapped)))
        return out.b[18 + 7 * 6 + 2]

    own = st.block(7)[2]
    assert p0(87) == own                     # nothing asked for: the tone's own time
    for bpm in (43, 87, 120, 169, 214):
        beat = 60000 / bpm
        for div, f in ((1, 1), (2, .75), (3, .5), (4, 1 / 3), (5, 2), (6, .25)):
            got, want = delay_ms(3, p0(bpm, div)), min(beat * f, 2000)
            assert abs(got - want) < 14, (bpm, div)
        assert p0(bpm, 0, True) == p0(bpm, 1)
    # a division saved in the tone follows the song, and the pedal's own sync goes off
    t.st.b[252 + 7] = 3
    assert abs(delay_ms(3, p0(120)) - 250) < 10
    assert p0(120, None, True) == p0(120) and bytes(out.b[252:266]) == bytes(14)
    # two delays in one sound each keep their own note
    was = list(t.st.b[18 + 8 * 6:18 + 9 * 6])
    t.st.b[18 + 8 * 6 + 1], t.st.b[252 + 8] = 9 << 3 | 3, 2
    assert abs(delay_ms(3, p0(120, 1)) - 500) < 14 and abs(delay_ms(3, out.b[18 + 8 * 6 + 2]) - 375) < 14
    t.st.b[18 + 8 * 6:18 + 9 * 6], t.st.b[252 + 8] = was, 0
    p0(120, 3, True)
    # nothing but Time and the divisions changes
    diff = [i for i in range(275) if out.b[i] != t.st.b[i]]
    assert set(diff) <= {18 + 7 * 6 + 2, 252 + 7}


def test_key_follows_the_sound(lib, presets):
    keys = set()
    for st, assets in presets:
        t = Tone(1, b"x", State((U8 * STATE)(*body(st))))
        for k in assets:
            t.asset[k].a.present = True
            t.asset[k].hash = hash(assets[k].data) & (2**64 - 1)
        keys.add(lib.tone_key(ct.byref(t), ct.byref(t.st)))
        base = lib.tone_key(ct.byref(t), ct.byref(t.st))
        for i in range(275):
            s = State.from_buffer_copy(t.st)
            s.b[i] ^= 1
            name = next(n for n, a, b in spans() if a <= i < b)
            changed = lib.tone_key(ct.byref(t), ct.byref(s)) != base
            assert changed == (name in c.STATE_FIELDS), name
    assert len(keys) == len(presets)


def spans():
    i = 0
    for n, k in c._LAYOUT:
        yield n, i, i + k
        i += k


def test_fx_names(lib, presets):
    st, _ = presets[0]
    assert [lib.orl_category(b, st.block(b)[1]) for b in range(14)] == [1, 2, 3, 0, 0, 4, 6, 9, 10, 8, 5, 7, 0, 0]
    assert lib.orl_category(0, 9 << 3 | 2) == 9
    assert lib.fx_model_name(9, 3) == b"Analog BBD" and lib.fx_model_name(1, 7) == b"?" and lib.fx_param_name(9, 3, 1) == b"Fdbk"
    assert lib.fx_param_name(4, 5, 0) is None and lib.fx_param_name(32, 0, 1) == b"Output" and lib.fx_category_name(0) == b"?"
    assert lib.fx_model_name(10, 7) == b"Shimmer Plate" and lib.fx_param_name(10, 7, 3) == b"Shimmer"   # OpenRig 1.5.14
    assert lib.fx_model_name(10, 8) == b"?"


class Tweak(ct.Structure):
    _fields_ = [("block", U8), ("model", U8), ("field", U8), ("value", U8)]


def test_tweaks(lib, presets):
    st = State((U8 * STATE)(*body(presets[0][0])))
    before = bytes(st.b)
    model = before[18 + 7 * 6 + 1]
    tw, n = (Tweak * 32)(), U8()
    put = lambda *a: lib.tweak_put(tw, ct.byref(n), Tweak(*a))
    assert put(7, model, 3, 99) and put(7, model, 3, 33) and put(7, model, 0, 0) and n.value == 2
    assert not put(15, 0, 1, 1) and not put(7, model, 89, 1) and not put(7, model, 1, 128)
    assert put(8, 99, 1, 5)                  # made for another effect: no longer counts
    lib.tone_tweak(ct.byref(st), tw, n.value)
    assert {i: st.b[i] for i in range(275) if st.b[i] != before[i]} == {18 + 42: 0, 18 + 42 + 4: 33}
    lib.tweak_drop(tw, ct.byref(n), 7, 3)
    assert n.value == 2 and sorted((t.block, t.field) for t in tw[:2]) == [(7, 0), (8, 1)]
    for b in range(6):
        for f in range(6):
            put(b, 0, f, 1)
    assert n.value == 32 and not put(13, 0, 1, 1) and put(7, model, 0, 1)


def bands_of(lib, s, b):
    """What block b's EQ plays: its own bands or the sound's."""
    lib.orl_eq_bands.restype = ct.POINTER(U8)
    return bytes(lib.orl_eq_bands(ct.byref(s), b)[:32])


def own_bands(lib, t, eq, keep):
    """tone_master_eq for 1.3.77 and later: the sound's EQs keep their bands, the master EQ has its own."""
    s = State.from_buffer_copy(t.st)
    lib.tone_eq_fit(ct.byref(s), 2)
    b = lib.tone_master_eq(ct.byref(s), ct.byref(eq), keep, 2)
    assert b >= 0 and t.st.b[18 + b * 6] == 0 and s.b[17] == b
    assert bytes(s.b[18 + b * 6:24 + b * 6]) == bytes([1, 4 << 3 | 6, 64, 64, 64, 64]) and bands_of(lib, s, b) == bytes(eq.ext)
    for o in range(12):
        if o != b and lib.orl_band_eq(ct.byref(t.st), o):
            assert bands_of(lib, s, o) == bands_of(lib, t.st, o)
    cmd, p, a = out3()
    for slot, level in ((6, 2), (0x7F, 1)):
        n = lib.orl_eq_bands_msg(ct.byref(s), slot, b, ct.byref(cmd), p, ct.byref(a))
        m = c.msg(cmd.value, bytes(p[:n]))
        assert m == c.msg(0x3B, bytes([slot]) + bytes(eq.ext) + bytes(s.b[195:197]) + bytes([b])) and a.value == 0x7B
        assert lib.orl_allowed(m, len(m), level, ct.c_uint32(1)) and not lib.orl_allowed(m, len(m), level - 1, ct.c_uint32(1))
    return b


def eq_state(presets, eqs, order=None, on=True):
    """A sound with these EQs: {block: (sub-model, bands, cut)}."""
    st = presets[0][0]
    for b in range(14):
        st = st.with_block(b, bytes([b in (3, 12), 0 if b in (3, 4, 12, 13) else [1, 2, 3, 0, 0, 1, 6, 9, 10, 8, 5, 7][b] << 3, 64, 64, 64, 64]))
    for b, (sub, _, _) in eqs.items():
        st = st.with_block(b, bytes([on if on in (True, False) else b in on, 4 << 3 | sub, 64, 64, 64, 64]))
    s = State((U8 * STATE)(*lib_body(st.replace(order=bytes(order or st["order"])))))
    for b, (_, bands, cut) in eqs.items():
        if bands:
            s.b[275 + b * 35:275 + b * 35 + 32] = bands
        if cut:
            s.b[275 + b * 35 + 32:275 + b * 35 + 35] = [cut[0], cut[1], cut[2] | 64]
    return s


BANDS = {k: [8 + i if i % 3 else 10 * k + i for i in range(31)] + [64] for k in range(1, 6)}


def test_each_eq_keeps_its_own(lib, presets):
    """One EQ for each amp and one after the mixer, each with its own bands and cuts, beside the master EQ."""
    order = [0, 1, 9, 10, 2, 4, 6, 3, 5, 12, 13, 11, 7, 8]
    eqs = {5: (6, BANDS[1], None), 6: (5, BANDS[2], (20, 100, 1)), 11: (7, BANDS[3], (30, 127, 12))}
    s = eq_state(presets, eqs, order)
    raw = bytes(s.b)
    lib.orl_eq_tidy(ct.byref(s))
    assert bytes(s.b) == tidy(raw) and bytes(s.b[151:183]) == bytes(BANDS[2])          # the first one's in the chain
    again = State.from_buffer_copy(s)
    lib.orl_eq_tidy(ct.byref(again))
    assert bytes(again.b) == bytes(s.b)
    assert [bands_of(lib, s, b) for b in (5, 6, 11)] == [bytes(BANDS[k]) for k in (1, 2, 3)]
    t = Tone(1, b"x", s)
    cut = (U8 * 3)()
    master = Master.from_buffer_copy(Master.in_dll(lib, "MASTER_FLAT"))
    master.ext[1], master.cut[0], master.cut[1], master.slopes = 80, 40, 100, 13

    r = State.from_buffer_copy(s)                                  # 1.3.77 and later: everything plays
    lib.tone_eq_fit(ct.byref(r), 2)
    b = lib.tone_master_eq(ct.byref(r), ct.byref(master), 0, 2)
    assert b >= 0 and b not in eqs and bands_of(lib, r, b) == bytes(master.ext)
    assert [bands_of(lib, r, o) for o in (5, 6, 11)] == [bytes(BANDS[k]) for k in (1, 2, 3)]
    got = {o: list(cut) for o in range(12) if lib.orl_eq_cut(ct.byref(r), o, cut)}
    assert got == {6: [20, 100, 1], 11: [30, 127, 12], b: [40, 100, 13]}

    four = State.from_buffer_copy(s)                               # the pedal keeps cuts for three besides block 5
    four.b[18 + 9 * 6 + 1], four.b[18 + 9 * 6] = 4 << 3 | 1, 1
    four.b[275 + 9 * 35 + 32:275 + 9 * 35 + 35] = [50, 127, 64]
    assert lib.tone_master_eq(ct.byref(four), ct.byref(master), 0, 2) == -1
    master.cut[0], master.cut[1] = 0, 127
    assert lib.tone_master_eq(ct.byref(four), ct.byref(master), 0, 2) >= 0

    for own, cuts in ((1, [6, 11]), (0, [])):                      # older: one set of bands; before 1.3.68 no cuts of their own
        r = State.from_buffer_copy(s)
        lib.tone_eq_fit(ct.byref(r), own)
        assert {bands_of(lib, r, o) for o in (5, 6, 11)} == {bytes(BANDS[2])}
        assert [o for o in range(12) if lib.orl_eq_cut(ct.byref(r), o, cut)] == cuts
    r = eq_state(presets, eqs, order, on=(5, 11))                  # the first one that is on
    lib.tone_eq_fit(ct.byref(r), 1)
    assert bytes(r.b[151:183]) == bytes(BANDS[1]) and bytes(s.b) == bytes(t.st.b)

    key = lambda x: (lib.tone_key(ct.byref(t), ct.byref(x)), lib.tone_base(ct.byref(t), ct.byref(x)))
    other = State.from_buffer_copy(s)
    other.b[275 + 11 * 35 + 4] ^= 1                                # another sound, but changed live
    assert key(other)[0] != key(s)[0] and key(other)[1] == key(s)[1]
    plain = State.from_buffer_copy(s)                              # without any: the key it had before 3.17
    plain.b[275:] = [0] * (STATE - 275)
    assert key(plain)[1] == key(s)[1] and key(plain)[0] != key(s)[0]


def test_tidy_changes_nothing_that_plays(lib, presets):
    r = random.Random(6)
    for i in range(500):
        raw = State((U8 * STATE)(*(r.randrange(128) for _ in range(STATE))))
        raw.b[4:18] = r.sample(range(14), 14)
        for b in range(12):
            if r.random() < .5:
                raw.b[19 + b * 6] = 4 << 3 | r.randrange(8)
            if r.random() < .3:
                raw.b[275 + b * 35:275 + b * 35 + 35] = [0] * 35
        raw.b[182] |= 64
        s = State.from_buffer_copy(raw)
        lib.orl_eq_tidy(ct.byref(s))
        assert bytes(s.b) == tidy(bytes(raw.b)), i
        x, y = (U8 * 3)(), (U8 * 3)()
        for b in range(12):
            if lib.orl_band_eq(ct.byref(raw), b):
                assert bands_of(lib, s, b) == bands_of(lib, raw, b)
            if lib.orl_is_eq(ct.byref(raw), b):
                lib.orl_eq_cut(ct.byref(raw), b, x), lib.orl_eq_cut(ct.byref(s), b, y)
                assert list(x)[:2] == list(y)[:2] and (list(x)[:2] == [0, 127] or x[2] == y[2])


def test_master_eq(lib, presets):
    flat = Master.in_dll(lib, "MASTER_FLAT")
    assert lib.master_eq_flat(ct.byref(flat)) and flat.ext[31] == 0x47           # valid, 5 bands, both shelves
    assert [round(lib.master_band_hz(flat.ext[i * 3])) for i in range(5)] == [78, 244, 808, 2398, 6382]
    assert [round(lib.master_band_db(U8(v)), 2) for v in (0, 64, 127)] == [-12, 0, 12]
    eq = Master.from_buffer_copy(flat)
    eq.ext[1] = 80
    cut = Master.from_buffer_copy(eq)
    cut.cut[0], cut.cut[1], cut.slopes = 40, 100, 1 | 3 << 2                   # 6 dB/oct low, 24 dB/oct high
    keep = 1 << 9 | 1 << 7
    rest = lambda x: bytes(x.b)
    placed = beside = 0
    for st in [s for s, _ in presets] + [presets[0][0].with_block(6, bytes([1, 4 << 3 | 5, 64, 64, 64, 64]))]:
        t = Tone(1, b"x", State((U8 * STATE)(*body(st))))
        own = bytes(t.st.b)
        eqs = [k for k in range(14) if lib.orl_category(k, own[18 + k * 6 + 1]) == 4 and own[18 + k * 6]]
        s = State.from_buffer_copy(t.st)
        b = lib.tone_master_eq(ct.byref(s), ct.byref(flat), keep, True)
        if any(own[18 + k * 6 + 1] & 7 >= 4 for k in eqs):                     # its own bands: one set per preset
            assert b == -1 and rest(s) == rest(t.st)
            assert own_bands(lib, t, eq, keep) >= 0                            # 1.3.77 keeps them for each EQ
            beside += 1
            continue
        assert own_bands(lib, t, eq, keep) == b
        placed += 1
        assert b >= 0 and own[18 + b * 6] == 0, "took a block that is in use"
        assert lib.orl_category(b, own[18 + b * 6 + 1]) not in (7, 9), "took a block a button switches"
        order = list(s.b[4:18])
        assert sorted(order) == list(range(14)) and order[-1] == b
        assert [x for x in order if x != b] == [x for x in own[4:18] if x != b]
        assert bytes(s.b[18 + b * 6:24 + b * 6]) == bytes([0, 4 << 3 | 6, 64, 64, 64, 64]) and s.b[102 + b] == 3
        assert bytes(s.b[151:183]) == bytes(flat.ext) and not any(s.b[275:])
        # moving the EQ doesn't need a reload, taking the block does
        s2 = State.from_buffer_copy(t.st)
        assert lib.tone_master_eq(ct.byref(s2), ct.byref(eq), keep, True) == b and s2.b[18 + b * 6] == 1
        assert lib.tone_base(ct.byref(t), ct.byref(s)) == lib.tone_base(ct.byref(t), ct.byref(s2))
        assert lib.tone_key(ct.byref(t), ct.byref(s)) != lib.tone_key(ct.byref(t), ct.byref(s2))
        assert lib.tone_base(ct.byref(t), ct.byref(s)) != lib.tone_base(ct.byref(t), ct.byref(t.st))
        # its cuts on 1.3.68 and later: in its own block, played live; block 5's are the preset's
        s4 = State.from_buffer_copy(t.st)
        assert lib.tone_master_eq(ct.byref(s4), ct.byref(cut), keep, True) == b and s4.b[18 + b * 6] == 1
        if b == 5:
            assert bytes(s4.b[195:197]) == bytes([40, 100]) and s4.b[206] & 0x3C == 1 << 2 | 3 << 4 and not any(s4.b[275:])
        else:
            got = (U8 * 3)()
            assert lib.orl_eq_cut(ct.byref(s4), b, got) and list(got) == [40, 100, 13] and s4.b[195:197] == list(own[195:197])
            assert sum(map(bool, s4.b[275:])) == 3
            assert lib.tone_key(ct.byref(t), ct.byref(s4)) != lib.tone_key(ct.byref(t), ct.byref(s2))
            assert lib.tone_base(ct.byref(t), ct.byref(s4)) == lib.tone_base(ct.byref(t), ct.byref(s2))     # played live
            cmd, p, a = out3()
            n = lib.orl_eq_cut_msg(ct.byref(s4), 6, b, ct.byref(cmd), p, ct.byref(a))
            m = c.msg(cmd.value, bytes(p[:n]))
            assert m == c.msg(0x5B, bytes([6, b, 40, 100, 13])) and a.value == 0x4E
            assert lib.orl_allowed(m, len(m), 2, ct.c_uint32(1)) and not lib.orl_allowed(m, len(m), 2, ct.c_uint32(1 << 6))
            n = lib.orl_eq_cut_msg(ct.byref(s4), 0x7F, b, ct.byref(cmd), p, ct.byref(a))
            m = c.msg(cmd.value, bytes(p[:n]))
            assert lib.orl_allowed(m, len(m), 1, ct.c_uint32(1)) and not lib.orl_allowed(m, len(m), 0, ct.c_uint32(1))
        cmd, p, a = out3()
        assert lib.orl_eq_cut_msg(ct.byref(s2), 6, b, ct.byref(cmd), p, ct.byref(a)) == 0
        # 1.3.60: the preset's cuts are every EQ's
        s5 = State.from_buffer_copy(t.st)
        b5 = lib.tone_master_eq(ct.byref(s5), ct.byref(cut), keep, False)
        if eqs:
            assert b5 == -1 and rest(s5) == rest(t.st), "its EQ would get ours"
        else:
            assert b5 == b and bytes(s5.b[195:197]) == bytes([40, 100]) and s5.b[206] & 0x3C == 1 << 2 | 3 << 4 and not any(s5.b[275:])
        s6 = State.from_buffer_copy(t.st)
        s6.b[195] = 30
        assert (lib.tone_master_eq(ct.byref(s6), ct.byref(eq), keep, False) == -1) == bool(eqs), "ours would get its"
        # no room: everything on
        s3 = State.from_buffer_copy(t.st)
        for k in range(14):
            s3.b[18 + k * 6] = 1
        was = rest(s3)
        assert lib.tone_master_eq(ct.byref(s3), ct.byref(eq), 0, True) == -1 and rest(s3) == was
    assert placed >= 3 and beside >= 1
    # the 3-band master EQ of 3.13 and before
    old = Master()
    lib.master_eq_from_old(bytes([64, 64, 64, 42]), ct.byref(old))
    assert bytes(old) == bytes(flat)
    lib.master_eq_from_old(bytes([90, 30, 63, 100]), ct.byref(old))
    bands = [(round(lib.master_band_hz(old.ext[i * 3])), round(lib.master_band_db(U8(old.ext[i * 3 + 1])), 1)) for i in range(5)]
    assert bands[1] == (244, 0) and bands[3][1] == 0 and 170 < bands[0][0] < 190 and 640 < bands[2][0] < 700
    assert bands[0][1] > 3 and bands[2][1] < -4 and bands[4][1] > 3
    lib.master_eq_clean(ct.byref(cut))
    assert cut.ext[31] == 0x47 and cut.slopes == 13
    cut.ext[31], cut.slopes, cut.cut[0] = 0x99, 0xFF, 0xC0
    lib.master_eq_clean(ct.byref(cut))
    assert cut.ext[31] == 0x45 and cut.slopes == 15 and cut.cut[0] == 0x40


def test_pedal_settings_and_tuner(lib):
    h = bytes(c.HEADER)
    p = (U8 * 3)()
    m = h + b"\x77\x0e\x17" + bytes(range(60, 83)) + b"\xf7"
    assert lib.orl_parse_params(m, len(m), p) and list(p) == [1, 64, 1]
    p[0] = p[1] = 0
    m = h + b"\x77\x0e\x21" + bytes(range(60, 93)) + b"\xf7"   # 1.4.7 on: two more (Knob Pickup, Input Pad)
    assert lib.orl_parse_params(m, len(m), p) and list(p) == [1, 64, 1]
    m = h + b"\x5d\x12\x21\xf7"
    assert lib.orl_parse_params(m, len(m), p) and list(p) == [1, 33, 1]
    m = h + b"\x77\x0e\x17\x01\xf7"
    assert not lib.orl_parse_params(m, len(m), p)
    t = (U8 * 4)()
    m = h + b"\x49\x01\x2d\x3c\x01\xf7"
    assert lib.orl_parse_tuner(m, len(m), t) and list(t) == [1, 1, 45, 252]


# ---- slot window

def loads(lib, slots, need, sounding):
    """Runs the planner to completion, checking every step. Returns the number of loads."""
    keys = [n.key for n in need]
    arr = (Win * len(need))(*need)
    done = 0
    while True:
        i, s = ct.c_int(), ct.c_int()
        if not lib.win_next(slots, arr, len(need), ct.c_uint32(sounding), ct.byref(i), ct.byref(s)):
            return done
        i, s = i.value, s.value
        assert not sounding >> s & 1, "wrote a sounding slot"
        if slots[s].key in keys:
            assert keys.index(slots[s].key) > i, "dropped something more important"
        used = slots[s].used
        slots[s] = need[i]
        slots[s].used = used + 1
        assert sum(x.dual for x in slots) <= 6 and sum(x.wide for x in slots) <= 4
        done += 1
        assert done <= 40, "never settles"


def test_window_simulated_gigs(lib):
    r = random.Random(4)
    for _ in range(1500):
        tones = [Win(k + 1, k + 1, r.random() < r.choice([.2, .6, 1]), r.random() < .2) for k in range(r.choice([5, 20, 60]))]
        songs = [[r.choice(tones) for _ in range(r.randint(1, 6))] for _ in range(12)]
        slots = (Win * 16)()
        for s in range(r.randint(1, 6)):          # the pedal's own presets
            slots[s].dual = r.random() < .5
        playing, pos = r.randrange(16), 0
        for _step in range(25):
            part = r.randrange(len(songs[pos]))
            cur = [songs[pos][part]] + songs[pos]
            near = lambda d: songs[pos + d] if 0 <= pos + d < len(songs) else []
            need = cur + near(1) + near(-1)
            loads(lib, slots, need, 1 << playing)
            s = lib.win_find(slots, ct.c_uint64(cur[0].key))
            if s < 0:                              # only if the limit is taken up by what is sounding
                assert cur[0].dual or cur[0].wide
            if s >= 0:
                playing = s
                # once the old slot is silent, the whole song fits unless a limit forbids it
                loads(lib, slots, need, 1 << playing)
                if sum(x.dual for x in {x.key: x for x in cur}.values()) <= 6 and not any(x.wide for x in cur):
                    assert all(lib.win_find(slots, ct.c_uint64(x.key)) >= 0 for x in cur)
            pos = min(max(pos + r.choice([1, 1, 1, -1, 3]), 0), len(songs) - 1)


def test_window_preloads_the_next_song(lib):
    a = [Win(k, k) for k in range(1, 7)]
    b = [Win(k, k) for k in range(11, 17)]
    p = [Win(k, k) for k in range(21, 27)]
    slots = (Win * 16)()
    assert loads(lib, slots, a + b + p, 1) == 15          # 16 minus the one sounding
    for x in a + b:
        assert lib.win_find(slots, ct.c_uint64(x.key)) >= 0


# ---- buttons

def test_default_buttons(lib):
    def layout(n):
        out = (Btn * 6)()
        lib.song_default_buttons(n, out)
        return [(b.type, b.arg) for b in out]
    P, no = (lambda k: (1, k)), (0, 0)       # the parts and nothing else
    assert layout(1) == [no, no, no, P(0), no, no]
    assert layout(3) == [no, no, no, P(0), P(1), P(2)]
    assert layout(4) == [no, no, P(3), P(0), P(1), P(2)]
    assert layout(5) == [no, P(3), P(4), P(0), P(1), P(2)]
    assert layout(6) == [P(3), P(4), P(5), P(0), P(1), P(2)]


def test_role_guess(lib):
    for n, role in ((b"Lead Boost", 2), (b"Crunch Rhythm", 1), (b"Ambient Stereo", 3), (b"LP Vox/Match", 0)):
        assert lib.role_guess(n) == role


def test_knobs_kept_twice(lib, presets):
    """Amp 1's Input and block 5's first settings: the pedal plays the second copy."""
    s = State.from_buffer_copy(body(presets[0][0]).ljust(STATE, b"\0"))
    s.b[268], s.b[269], s.b[271] = 11, 22, 33
    lib.tone_knobs_in(ct.byref(s))
    assert (s.b[18 + 20], s.b[18 + 32], s.b[18 + 34]) == (11, 22, 33)
    s.b[18 + 20], s.b[18 + 33] = 99, 98
    lib.tone_knobs_out(ct.byref(s))
    assert (s.b[268], s.b[270], s.b[272]) == (99, 98, body(presets[0][0])[272])


def test_tone_ok(lib, presets):
    def ok(change=lambda b: None):
        s = State.from_buffer_copy(body(presets[0][0]).ljust(STATE, b"\0"))
        change(s.b)
        return lib.tone_ok(ct.byref(s))

    def put(**kw):                                  # m5=72: model byte of block 5
        def f(b):
            for k, v in kw.items():
                b[18 + int(k[1:]) * 6 + 1] = v
        return f
    for st, _ in presets:
        assert lib.tone_ok(ct.byref(State.from_buffer_copy(body(st).ljust(STATE, b"\0"))))
    assert ok(put(m5=9 << 3)) and not ok(put(m5=9 << 3, m6=9 << 3))                    # delays
    assert ok(put(m5=7 << 3 | 5, m6=7 << 3 | 5)) and not ok(put(m5=7 << 3 | 5, m6=7 << 3 | 5, m11=5))
    assert ok(put(m0=12 << 3)) and not ok(put(m0=12 << 3, m1=12 << 3))                  # freeze
    assert ok(put(m3=16)) and not ok(put(m3=17)) and not ok(put(m0=1 << 3 | 4))
    assert not ok(lambda b: b.__setitem__(4, b[5]))                                      # a block twice in the chain
    assert not ok(lambda b: b.__setitem__(102, 4)) and not ok(lambda b: b.__setitem__(120, 200))


def test_base_is_what_cannot_change_live(lib, presets):
    st, _ = presets[0]
    t, a = Tone(), State.from_buffer_copy(lib_body(st))
    base = lib.tone_base(ct.byref(t), ct.byref(a))
    live = [18 + 20, 268, 269, 270, 271, 118, 119, 120, 121, 122, 124,
            151, 182, 195, 196, 197, 202, 206, 208, 251, 266, 267,     # orl_live_settings
            252, 265,                                                  # orl_live_div
            275, 694, 695, 696, 697, 710, 711, 766]                    # each EQ's own, orl_live_fxx
    fixed = [4, 19, 102, 116, 117, 123, 127, 183, 198, 272]
    for i in live + fixed:
        b = State.from_buffer_copy(a)
        b.b[i] ^= 1
        assert (lib.tone_base(ct.byref(t), ct.byref(b)) == base) == (i in live), i
        assert lib.tone_key(ct.byref(t), ct.byref(b)) != lib.tone_key(ct.byref(t), ct.byref(a)), i


NO_COMP = [64] * 10 + [0] * 20                             # compressor gains, ins and outs: none running


def test_input_level(lib):
    """orl_input: the pedal measures the guitar after its trim. The web page says the same (test_page.py)."""
    lib.orl_trim_db.restype = ct.c_float
    guitar = ct.c_float()
    db = lambda v: round(lib.orl_trim_db(U8(v)), 2)
    says = lambda level, trim: (lib.orl_input(U8(level), U8(trim), ct.byref(guitar)), round(guitar.value, 1))
    assert (db(0), db(32), db(64), db(127)) == (-15, -7.5, 0, 15)
    fine, loud, over = 0, 1, 2
    assert says(107, 64) == (fine, -10.0) and says(125, 64)[0] == fine and says(126, 64)[0] == over and says(127, 64)[0] == over
    assert says(127, 90)[0] == loud and says(126, 90)[0] == loud and says(125, 90)[0] == fine
    assert says(119, 32) == (over, 3.5) and says(105, 32) == (fine, -3.5)


def test_meters(lib):
    class Meters(ct.Structure):
        _fields_ = [("n", ct.c_uint32), ("v", U8 * 47 * 64)]
    lib.orl_parse_meters.restype = ct.c_bool
    lib.orl_meters_since.argtypes = [ct.c_void_p, ct.c_uint32, ct.c_void_p]
    s, out = Meters(), (U8 * 47)()

    def add(guitar, pedal, blocks, limiter, cut=0, comp=NO_COMP):     # send_meters_sysex in OpenRig's main.c
        m = bytes([0xF0, 0x7D, 0x4E, 0x32, 0x42, guitar, pedal, *comp, 99, 99, 99, *blocks, limiter, 0xF7])
        assert len(m) == 56
        return lib.orl_parse_meters(m[:56 - cut], ct.c_size_t(56 - cut), ct.byref(s))

    def since(n):
        lib.orl_meters_since(ct.byref(s), n, out)
        return list(out)

    assert since(0) == [0] * 17 + NO_COMP and since(2**32 - 1) == [0] * 17 + NO_COMP
    assert add(10, 20, range(30, 44), 3) and since(0) == [10, 20, *range(30, 44), 3, *NO_COMP]
    assert not add(99, 99, [99] * 14, 9, cut=1) and s.n == 1
    add(5, 50, [0] * 14, 0)
    assert since(0)[:3] == [10, 50, 30] and since(1) == [5, 50, *[0] * 15, *NO_COMP] and since(2) == [0] * 17 + NO_COMP
    # the compressor in slot 1: its gain furthest from 64 either way, its in and out the highest
    s.n = 0
    add(0, 0, [0] * 14, 0, comp=[64, 58, *[64] * 8, 0, 100, *[0] * 8, 0, 90, *[0] * 8])
    add(0, 0, [0] * 14, 0, comp=[64, 75, *[64] * 8, 0, 110, *[0] * 8, 0, 80, *[0] * 8])
    add(0, 0, [0] * 14, 0, comp=[64, 61, *[64] * 8, 0, 90, *[0] * 8, 0, 95, *[0] * 8])
    v = since(0)
    assert v[17:27] == [64, 75, *[64] * 8] and v[27:37] == [0, 110, *[0] * 8] and v[37:47] == [0, 95, *[0] * 8]
    assert since(2)[17:19] == [64, 61] and since(1)[18] == 75
    s.n = 2
    for i in range(100):
        add(0, 127 if i == 60 else 1, [0] * 14, 0)
    assert s.n == 102 and since(0)[1] == 127 and since(62)[1] == 127 and since(63)[1] == 1
    assert since(2**32 - 1)[1] == 1                        # first time: only the last few


def k_weight(f):
    """|H|^2 of ITU-R BS.1770's K filter at f Hz (48 kHz), worked out with complex numbers."""
    import cmath
    z = cmath.exp(-2j * cmath.pi * f / 48000)

    def h(b, a):
        return (b[0] + b[1] * z + b[2] * z * z) / (1 + a[0] * z + a[1] * z * z)
    g = h([1.53512485958697, -2.69169618940638, 1.19839281085285], [-1.69065929318241, 0.73248077421585]) * \
        h([1, -2, 1], [-1.99004745483398, 0.99007225036621])
    return abs(g) ** 2


def test_spectrum_loudness(lib):
    import math
    lib.orl_spectrum_kdb.restype = ct.c_int16
    lib.orl_parse_spectrum.restype = ct.c_bool

    def kdb(bands):
        return lib.orl_spectrum_kdb((U8 * 64)(*bands))

    def ref(bands):
        e = sum(k_weight(20 * 1000 ** ((k + 0.5) / 64)) * 10 ** ((v * 96 / 127 - 96) / 10) for k, v in enumerate(bands) if v)
        return round(100 * math.log10(e))

    db = lambda f: 10 * math.log10(k_weight(f))                       # the K curve as published: flat-ish, +4 dB up high
    assert 0.5 < db(1000) < 0.9 and 3.5 < db(10000) < 4.3 and db(30) < -3 and abs(db(200)) < 0.5
    assert kdb([0] * 64) == -1000
    one = [0] * 64
    one[36] = 127                                                     # a full-scale sine near 1 kHz
    assert kdb(one) == ref(one) and 5 <= kdb(one) <= 9            # K is +0.7 dB there
    pink = [max(0, 100 - abs(k - 30)) for k in range(64)]
    assert abs(kdb(pink) - ref(pink)) <= 1
    quiet = [1] + [0] * 63                                            # the quietest there is
    assert kdb(quiet) > -1000

    class Spec(ct.Structure):
        _fields_ = [("n", ct.c_uint32), ("block", U8), ("v", U8 * 64 * 2 * 8), ("k", ct.c_int16 * 2 * 8)]
    s, out = Spec(), (ct.c_int16 * 2 * 8)()

    def add(block, level):                                            # spectrum_tick in OpenRig's main.c
        m = bytes([0xF0, 0x7D, 0x4E, 0x32, 0x7A, block, *[level] * 64, *[max(0, level - 10)] * 64, 0xF7])
        return lib.orl_parse_spectrum(m, ct.c_size_t(len(m)), ct.byref(s))

    def loud(since):
        n = lib.orl_spectrum_loud(ct.byref(s), ct.c_uint32(since), out)
        return [tuple(out[i]) for i in range(n)]

    for lv in range(60, 72):
        assert add(9, lv)
    assert s.n == 12 and loud(12) == [] and len(loud(0)) == 8
    assert loud(10) == [(kdb([70] * 64), kdb([60] * 64)), (kdb([71] * 64), kdb([61] * 64))]
    assert loud(99) == loud(4)                                        # numbers from before they started over: all that is kept
    assert add(11, 80) and s.n == 1 and loud(0) == [(kdb([80] * 64), kdb([70] * 64))]     # another block starts over


# ---- firmware 1.3.68 (OpenRig v1.5.11)

def extras_used(st):
    """ORL_EXTRA_* of a 1.3.68 state, worked out independently of the C code."""
    return 2 * bool(st["nam_cal"][0] & 0x3F)  # ducking and motion are kept since 3.7, each EQ's cuts since 3.17, Dynamic EQs since 3.49


def test_68_layout_reads_into_the_library_layout(lib, presets):
    r = random.Random(3)
    base = presets[0][0]
    for i in range(300):
        st = rnd_state(r, base) if i else base
        x = st.with_extras()
        if i % 3 == 1:
            x = x.replace(dyneq=bytes(r.randrange(128) for _ in range(32)), nam_cal=bytes(r.randrange(128) for _ in range(9)), dly_duck=bytes([r.randrange(2)]),
                          eq_cuts=bytes(r.choice([[0x7F, 0, 127, 0], [r.randrange(12), 5, 6, 7]])[k] for k in range(4))
                          + bytes([0x7F, 0, 127, 0] * 2), frz_motion=bytes([r.randrange(3)]))
        reply = bytes(c.HEADER) + b"\x63" + b"".join(x[n] for n, _ in c._LAYOUT_68) + b"\xF7"
        assert len(reply) == 336
        s, used = State(), ct.c_uint(99)
        assert lib.orl_parse_state(reply, len(reply), ct.byref(s), ct.byref(used)) == 1
        assert bytes(s.b) == lib_body(x, x["dly_duck"][0], x["frz_motion"][0]), i
        assert used.value == extras_used(x), i
        for k, (m, _) in enumerate(lib_messages(st, 4, x["dly_duck"][0], x["frz_motion"][0])):
            cmd, p, a = out3()
            n = lib.orl_state_msg(ct.byref(s), 4, k, ct.byref(cmd), p, ct.byref(a))
            assert c.msg(cmd.value, bytes(p[:n])) == m, (i, k)
        old = bytes(c.HEADER) + b"\x63" + body(st) + b"\xF7"
        assert lib.orl_parse_state(old, len(old), ct.byref(s), ct.byref(used)) == 1 and used.value == 0


def test_68_reset_messages_match_an_empty_slot(lib, presets):
    neutral = presets[0][0].with_extras().write_messages(6)
    want = [m for m, ack in neutral if m[4] in (0x57, 0x59)]
    for i, w in enumerate(want):
        cmd, p, a = out3()
        n = lib.orl_reset_msg(6, i, ct.byref(cmd), p, ct.byref(a))
        assert c.msg(cmd.value, bytes(p[:n])) == w and a.value == {0x57: 0x4C, 0x59: 0x4D}[w[4]]
        assert lib.orl_allowed(w, len(w), 2, ct.c_uint32(1)) and not lib.orl_allowed(w, len(w), 2, ct.c_uint32(1 << 6))
    cmd, p, a = out3()
    assert lib.orl_reset_msg(6, 2, ct.byref(cmd), p, ct.byref(a)) == 0
    for b in c.EQ_CUT_BLOCKS:
        n = lib.orl_clear_eq_cut(6, b, ct.byref(cmd), p, ct.byref(a))
        m = c.msg(cmd.value, bytes(p[:n]))
        assert m == c.clear_eq_cut(6, b) and a.value == 0x4E
        assert lib.orl_allowed(m, len(m), 2, ct.c_uint32(1)) and not lib.orl_allowed(m, len(m), 2, ct.c_uint32(1 << 6))
    q = c.msg(0x5C, bytes([6]))
    assert lib.orl_allowed(q, len(q), 0, ct.c_uint32(0))
    for bad in (c.msg(0x57, bytes(32)), c.msg(0x59, bytes(11)), c.msg(0x5B, bytes([6, 2, 0, 127])), c.msg(0x5C, bytes([6, 0]))):
        assert not lib.orl_allowed(bad, len(bad), 2, ct.c_uint32(1))


def test_68_eq_cut_reply(lib):
    blocks = (U8 * 3)()

    def parse(entries, slot=6, length=None):
        m = bytes(c.HEADER) + bytes([0x4E, 6]) + bytes(sum(entries, [])) + b"\xF7"
        return lib.orl_parse_eq_cuts(m, length or len(m), slot, blocks)

    empty = [0x7F, 0, 127, 0]
    assert parse([empty] * 3) == 0
    assert parse([[2, 30, 100, 5], empty, [10, 0, 90, 0]]) == 2 and list(blocks[:2]) == [2, 10]
    assert parse([[5, 30, 100, 5], empty, empty]) == 0             # the first EQ is not cleared this way
    assert parse([[3, 1, 2, 3], empty, empty]) == -1               # an amp: not a reply we understand
    assert parse([empty] * 3, slot=7) == -1 and parse([empty] * 3, length=18) == -1


def test_older_library_layout(lib, presets):
    st, _ = presets[0]
    old = State.from_buffer_copy(body(st).ljust(STATE, b"\0"))                    # saved before 3.7: the pedal's BPM there
    assert (old.b[207], old.b[266], old.b[267]) != (3, 0, 0)
    t = Tone()
    k = lib.tone_key(ct.byref(t), ct.byref(old))
    lib.orl_lib_layout(ct.byref(old))
    assert bytes(old.b) == lib_body(st) and lib.tone_key(ct.byref(t), ct.byref(old)) == k
    duck = State.from_buffer_copy(lib_body(st, 40, 9))
    lib.orl_lib_layout(ct.byref(duck))
    assert bytes(duck.b) == lib_body(st, 40, 9) and lib.tone_key(ct.byref(t), ct.byref(duck)) != k
    v37 = State.from_buffer_copy(lib_body(st, 40, 9))           # 3.7 and 3.8: mark 2, "Cab 1 IR long" in 197
    v37.b[207], v37.b[197] = 2, 1
    k37 = lib.tone_key(ct.byref(t), ct.byref(v37))
    lib.orl_lib_layout(ct.byref(v37))
    assert bytes(v37.b) == lib_body(st, 40, 9) and lib.tone_key(ct.byref(t), ct.byref(v37)) == k37
    rev = State.from_buffer_copy(lib_body(st, 40, 9, 2))
    assert lib.tone_key(ct.byref(t), ct.byref(rev)) != k37 and lib.tone_base(ct.byref(t), ct.byref(rev)) == lib.tone_base(ct.byref(t), ct.byref(v37))
    cmd, p, a = out3()
    old = State.from_buffer_copy(body(st).ljust(STATE, b"\0"))                    # unmarked: neither is sent
    n = lib.orl_state_msg(ct.byref(old), 2, 3, ct.byref(cmd), p, ct.byref(a))
    assert bytes(p[:n]) == bytes([2]) + st["fx_tone"] + b"\0\0\0"


def test_settings_of_the_preset_playing(lib, presets):
    st, _ = presets[0]
    s = State.from_buffer_copy(lib_body(st, 33, 44))
    want = {k: m for k, (m, _) in enumerate(lib_messages(st, 0x7F, 33, 44))}
    for k in (1, 3, 6, 7):
        cmd, p, a = out3()
        n = lib.orl_state_msg(ct.byref(s), 0x7F, k, ct.byref(cmd), p, ct.byref(a))
        m = c.msg(cmd.value, bytes(p[:n]))
        assert m == want[k]
        for sounding in (0, 1, 1 << 5 | 1 << 9):              # whatever plays, even unknown
            assert lib.orl_allowed(m, len(m), 1, ct.c_uint32(sounding))
        assert not lib.orl_allowed(m, len(m), 0, ct.c_uint32(1))
        longer = c.msg(cmd.value, bytes(p[:n]) + b"\x03")      # 0x3B's 36th byte names an EQ block: never an amp
        assert not lib.orl_allowed(longer, len(longer), 2, ct.c_uint32(1))
        assert not lib.orl_allowed(m[:-2] + b"\xF7", len(m) - 1, 2, ct.c_uint32(1))
    for k in (0, 2, 8):                                       # slot writes only (4 and 5 free a unit: harmless)
        cmd, p, a = out3()
        n = lib.orl_state_msg(ct.byref(s), 0x7F, k, ct.byref(cmd), p, ct.byref(a))
        m = c.msg(cmd.value, bytes(p[:n]))
        assert not lib.orl_allowed(m, len(m), 2, ct.c_uint32(1)), k
    tap_off = c.msg(0x4B, bytes([0x7F, 0, 0x7F]) + bytes(21))
    assert lib.orl_allowed(tap_off, len(tap_off), 1, ct.c_uint32(1))


def test_firmware_versions(lib):
    fw = lambda *v: lib.orl_fw(bytes(v))
    assert fw(1, 3, 60) == 1 and fw(1, 3, 68) == 2 and fw(1, 3, 73) == fw(1, 3, 75) == 3 and fw(1, 3, 81) == fw(1, 3, 83) == 4
    assert fw(1, 4, 1) == 5 and fw(1, 4, 2) == 6 and fw(1, 4, 4) == fw(1, 4, 5) == fw(1, 4, 7) == fw(1, 4, 8) == fw(1, 4, 9) == fw(1, 4, 11) == fw(1, 4, 12) == fw(1, 4, 14) == fw(1, 4, 16) == fw(1, 4, 17) == 7 and fw(1, 4, 18) == fw(1, 4, 19) == fw(1, 4, 20) == 8 and fw(1, 4, 0) == fw(1, 4, 3) == fw(1, 4, 6) == fw(1, 4, 10) == fw(1, 4, 13) == fw(1, 4, 15) == fw(1, 4, 21) == fw(1, 4, 81) == fw(1, 3, 1) == 0
    assert fw(1, 3, 59) == fw(1, 3, 61) == fw(1, 3, 69) == fw(1, 3, 72) == fw(1, 3, 74) == 0
    assert fw(1, 3, 76) == fw(1, 3, 77) == fw(1, 3, 80) == fw(1, 3, 82) == fw(1, 4, 60) == fw(2, 3, 60) == 0


def test_meters_68(lib):
    class Meters(ct.Structure):
        _fields_ = [("n", ct.c_uint32), ("v", U8 * 47 * 64), ("dyn", U8 * 40), ("has_dyn", ct.c_bool)]
    lib.orl_parse_meters.restype = ct.c_bool
    lib.orl_meters_since.argtypes = [ct.c_void_p, ct.c_uint32, ct.c_void_p]
    s, out = Meters(), (U8 * 47)()
    gains = lambda b: list(d) if lib.orl_dyneq_gain(ct.byref(s), b, d) else None
    d = (U8 * 4)()
    m = bytes([0xF0, 0x7D, 0x4E, 0x32, 0x42, 10, 20, *NO_COMP, 99, 99, 99, *range(30, 44), 3, 64, 62, 66, 64, 0xF7])
    assert len(m) == 60 and lib.orl_parse_meters(m, ct.c_size_t(60), ct.byref(s))
    lib.orl_meters_since(ct.byref(s), 0, out)
    assert list(out) == [10, 20, *range(30, 44), 3, *NO_COMP]
    assert not lib.orl_parse_meters(m[:58] + b"\xF7", ct.c_size_t(59), ct.byref(s))
    assert gains(0) is None
    m73 = m[:-1] + bytes(range(60, 100)) + b"\xF7"                  # 1.3.73: and four bands for each of 10 blocks
    assert len(m73) == 100 and lib.orl_parse_meters(m73, ct.c_size_t(100), ct.byref(s)) and s.n == 2
    lib.orl_meters_since(ct.byref(s), 1, out)
    assert list(out) == [10, 20, *range(30, 44), 3, *NO_COMP]
    assert not lib.orl_parse_meters(m73[:-2] + b"\xF7", ct.c_size_t(99), ct.byref(s))
    assert [gains(b) for b in (0, 2, 5, 11)] == [[60, 61, 62, 63], [68, 69, 70, 71], [72, 73, 74, 75], [96, 97, 98, 99]]
    assert all(gains(b) is None for b in (-1, 3, 4, 12, 13))
    m144 = m73[:-1] + b"\x05\xF7"                             # 1.4.4: and the Level Trigger
    assert len(m144) == 101 and lib.orl_parse_meters(m144, ct.c_size_t(101), ct.byref(s)) and s.n == 3
    lib.orl_meters_since(ct.byref(s), 2, out)
    assert list(out) == [10, 20, *range(30, 44), 3, *NO_COMP]


# ---- firmware 1.3.73 (OpenRig v1.5.15)

def test_73_layout_reads_into_the_library_layout(lib, presets):
    r = random.Random(4)
    base = presets[0][0]
    for i in range(300):
        st = rnd_state(r, base) if i else base
        n = i % 11                                            # Dynamic EQ blocks listed: 0 to 10
        x = st.with_extras().replace(dly_duck=bytes([r.randrange(128)]), frz_motion=bytes([r.randrange(128)]),
                                     nam_cal=bytes(r.randrange(128) if i % 2 else 0 for _ in range(9)))
        x = x.with_73().replace(rev_ext=bytes([r.randrange(16)]),
                                dyneq_blocks=bytes([n]) + b"".join(bytes([b]) + bytes(r.randrange(128) for _ in range(32)) for b in r.sample(range(14), n)))
        reply = bytes(c.HEADER) + b"\x63" + b"".join(x[k] for k, _ in c.layout(x)) + b"\xF7"
        assert len(reply) == 338 + 33 * n <= 668
        s, used = State(), ct.c_uint(99)
        assert lib.orl_parse_state(reply, len(reply), ct.byref(s), ct.byref(used)) == 1, i
        duck, motion, rev = x["dly_duck"][0], x["frz_motion"][0], x["rev_ext"][0]
        assert bytes(s.b) == lib_body(x, duck, motion, rev), i
        assert used.value == extras_used(x), i
        for k, (m, _) in enumerate(lib_messages(st, 4, duck, motion, rev)):
            cmd, p, a = out3()
            k_n = lib.orl_state_msg(ct.byref(s), 4, k, ct.byref(cmd), p, ct.byref(a))
            assert c.msg(cmd.value, bytes(p[:k_n])) == m, (i, k)
        for bad in (reply[:324 + 5] + bytes([n + 1]) + reply[325 + 5:],      # the count doesn't match the length
                    reply[:-1] + bytes(33) + b"\xF7" if n == 10 else reply[:-1] + b"\x00\xF7"):
            assert lib.orl_parse_state(bad, len(bad), ct.byref(s), None) == 2, i


def test_dynamic_eqs(lib, presets):
    """Each block's own bands: kept, sent, told apart in the key only, and made one set for an older pedal."""
    usual = tuple(presets[0][0].with_extras()["dyneq"])
    lib.orl_dyneq.restype = ct.POINTER(U8)
    bands = lambda s, b: tuple(lib.orl_dyneq(ct.byref(s), b)[:32])
    s, t = State(tuple(lib_body(presets[0][0]))), Tone()
    for b in (0, 8, 10):
        s.b[18 + b * 6:24 + b * 6] = [b != 0, 15 << 3, 127, 64, 64, 0]
    assert [b for b in range(-1, 15) if lib.orl_is_dyneq(ct.byref(s), b)] == [0, 8, 10] and bands(s, 0) == usual
    base, key = lib.tone_base(ct.byref(t), ct.byref(s)), lib.tone_key(ct.byref(t), ct.byref(s))
    mine, off = bytes(range(40, 72)), bytes(32)
    lib.orl_dyneq_set(ct.byref(s), 8, mine)
    lib.orl_dyneq_set(ct.byref(s), 10, off)                      # all zeros is not the usual, though it is kept as nothing else
    lib.orl_eq_tidy(ct.byref(s))
    assert bands(s, 8) == tuple(mine) and bands(s, 10) == (1, *off[1:]) and bands(s, 0) == usual and not any(s.b[767:799])
    assert lib.tone_ok(ct.byref(s)) and lib.tone_base(ct.byref(t), ct.byref(s)) == base and lib.tone_key(ct.byref(t), ct.byref(s)) != key
    cmd, p, a = out3()
    for slot, level in ((4, 2), (0x7F, 1)):
        for own in (True, False):
            n = lib.orl_dyneq_msg(ct.byref(s), slot, 8, own, ct.byref(cmd), p, ct.byref(a))
            assert (cmd.value, a.value, bytes(p[:n])) == (0x57, 0x4C, bytes([slot]) + mine + bytes([8] if own else []))
            m = c.msg(0x57, bytes(p[:n]))
            assert lib.orl_allowed(m, len(m), level, ct.c_uint32(1)) and not lib.orl_allowed(m, len(m), level - 1, ct.c_uint32(1))
        for bad in (bytes([slot]) + mine + b"\x03", bytes([slot]) + mine + b"\x0c", bytes([slot]) + mine + b"\x08\x00"):
            m = c.msg(0x57, bad)
            assert not lib.orl_allowed(m, len(m), 2, ct.c_uint32(1))
    m = c.msg(0x57, bytes([4]) + mine + b"\x08")
    assert not lib.orl_allowed(m, len(m), 2, ct.c_uint32(1 << 4))         # never the slot that sounds
    old = State.from_buffer_copy(s)
    lib.tone_dyneq_fit(ct.byref(old), True)
    assert bytes(old) == bytes(s)
    lib.tone_dyneq_fit(ct.byref(old), False)                     # the first in the chain that is on, not block 0
    first = next(b for b in s.b[4:18] if b in (8, 10))
    assert {bands(old, b) for b in (0, 8, 10)} == {bands(s, first)}
    lib.orl_dyneq_set(ct.byref(s), 8, bytes(usual))
    assert not any(s.b[767 + 8 * 32:799 + 8 * 32])
    s.b[19 + 10 * 6] = 4 << 3                                    # another effect now: they go
    lib.orl_eq_tidy(ct.byref(s))
    assert not any(s.b[767:])


# ---- firmware 1.3.81 (OpenRig v1.5.20-rc.1)

def test_81_layout_reads_into_the_library_layout(lib, presets):
    r = random.Random(5)
    base = presets[0][0]
    kinds = set()
    for i in range(400):
        st = rnd_state(r, base) if i else base
        st = st.replace(order=bytes(r.sample(range(14), 14)))
        x = st.with_extras().with_81()
        eqs = x.eq_blocks()
        dyn = r.randrange(11 - len(eqs))
        bands = {b: bytes(r.randrange(128) for _ in range(31)) + b"\x47" for b in eqs}         # the pedal marks them as set
        if i % 3 == 0:                                        # all the same: nothing is lost
            bands = {b: bytes(st["eq_ext"]) for b in eqs}
        x = x.replace(rev_ext=b"\x02", dyneq_blocks=bytes([dyn]) + b"".join(bytes([b]) + bytes(r.randrange(128) for _ in range(32)) for b in r.sample(range(14), dyn)),
                      eq_blocks=bytes([len(eqs)]) + b"".join(bytes([b]) + bands[b] for b in eqs))
        reply = bytes(c.HEADER) + b"\x63" + b"".join(x[k] for k, _ in c.layout(x)) + b"\xF7"
        assert len(reply) == 339 + 33 * (dyn + len(eqs)) <= 669
        s, used = State((U8 * STATE)(*body(st))), ct.c_uint(99)
        assert [b for b in range(14) if lib.orl_band_eq(ct.byref(s), b)] == eqs
        assert lib.orl_parse_state(reply, len(reply), ct.byref(s), ct.byref(used)) == 1, i
        assert bytes(s.b) == lib_body(x, 0, 0, 2) and used.value == extras_used(x), i
        assert all(bands_of(lib, s, b)[:31] == bands[b][:31] for b in eqs), i
        differ = len(set(bands.values())) > 1
        assert any(s.b[275:767]) == differ, i
        kinds.add((min(len(eqs), 2), differ))
        at = 5 + 325 + 33 * dyn
        for bad in (reply[:at] + bytes([len(eqs) + 1]) + reply[at + 1:], reply[:-1] + b"\x00\xF7"):
            assert lib.orl_parse_state(bad, len(bad), ct.byref(s), None) == 2, i
    assert kinds == {(0, False), (1, False), (2, False), (2, True)}


def test_long_replies_come_through_usb(lib):
    """1.3.81's longest reply, 669 bytes, through orl_usb_pack and orl_usb_unpack."""
    class Rx(ct.Structure):
        _fields_ = [("buf", U8 * 700), ("len", ct.c_size_t), ("open", ct.c_bool)]
    got = []
    cb = ct.CFUNCTYPE(None, ct.POINTER(U8), ct.c_size_t, ct.c_void_p)(lambda m, n, _: got.append(bytes(m[:n])))
    lib.orl_usb_pack.restype = ct.c_size_t
    for n in (336, 404, 668, 669, 701):
        m = bytes(c.HEADER) + b"\x63" + bytes(i % 128 for i in range(n - 6)) + b"\xF7"
        packets = (U8 * 1000)()
        k = lib.orl_usb_pack(m, ct.c_size_t(n), packets, ct.c_size_t(1000))
        assert k == (n + 2) // 3 * 4
        lib.orl_usb_unpack(ct.byref(Rx()), packets, ct.c_size_t(k), cb, None)
        assert got == ([m] if n <= 700 else []), n
        got.clear()


# ---- firmware 1.4.1 (OpenRig v1.6.0-rc.2)

class Ping(ct.Structure):
    _fields_ = [("fw", U8 * 3), ("active", U8), ("cpu", U8), ("temp", U8), ("filled", ct.c_uint16), ("installed", ct.c_bool)]


def test_ping_141(lib):
    def ping(lo, hi, n=45):
        m = bytearray(bytes(c.HEADER) + b"\x41" + bytes(n - 6) + b"\xF7")
        m[5], m[6], m[8], m[9], m[10], m[12], m[21], m[22], m[42] = 1, 4, lo, 70, 3, 2, 1, 1, 51
        if n > 44:
            m[43] = hi
        g = Ping()
        return g if lib.orl_parse_ping(bytes(m), ct.c_size_t(len(m)), ct.byref(g)) else None
    for active in range(150):                                 # 150 presets: any of them may be playing
        g = ping(active & 127, active >> 7)
        assert g and g.active == active and g.filled == 0x8003 and g.temp == 51 and list(g.fw) == [1, 4, 1], active
    assert ping(0, 2) is None and ping(16, 0, 44) is None


def test_gate_for_141_settings(lib):
    """0x6B: only a preset's own settings. The footswitch settings (5, 6) go to flash at once."""
    ok = lambda p, level, sounding=1: lib.orl_allowed(c.msg(0x6B, bytes(p)), len(p) + 6, level, ct.c_uint32(sounding))
    sizes = {1: 5, 2: 18, 3: 8, 4: 4}                         # 8, the Level Trigger: below
    for sub in range(128):
        for n in range(2, 24):
            for op in (0, 1, 2):
                for slot in (0, 3, 15, 16, 0x7F):
                    p = bytes([sub, op, slot, 0x7F if sub == 2 else 5] + [0] * 24)[:n]
                    good = sizes.get(sub) == n and op == 1
                    if sub == 10:                              # the audio mode: below
                        continue
                    read = n == 2 and sub == 7                 # <7> <slot>
                    assert ok(p, 0) == read and ok(p, 1) == (read or good and slot == 0x7F), p
                    assert ok(p, 2) == (read or good and slot in (3, 15, 0x7F)), p                # 0 plays
                    if good and slot == 3:
                        assert ok(p, 2, 1 << 16) and not ok(p, 2, 0) and not ok(p, 2, 1 << 16 | 1 << 3), p
    assert not ok([2, 1, 3, 4] + [0] * 14, 2) and not ok([3, 1, 3, 14, 0, 0, 0, 0], 2)           # one level alone, block 14
    for slot in range(128):
        assert ok([7, slot], 0) == (slot < 16 or slot == 0x7F)
    for n in range(2, 8):                                     # <10> <0> asks; <10> <1> <mode> <0> sets it, and only the last 0 keeps it out of the flash
        for p in itertools.product((0, 1, 2, 127), repeat=min(n - 1, 4)):
            m = [10, *p, *[0] * (n - 1 - len(p))]
            asks, sets = m == [10, 0], n == 4 and p[0] == 1 and p[1] < 2 and p[2] == 0
            assert [ok(m, level) for level in range(3)] == [asks, asks or sets, asks or sets], m
    m = c.msg(0x35, b"\x02" + bytes(30))                      # a preset past 16 plays: our slots can be written
    assert lib.orl_allowed(m, len(m), 2, ct.c_uint32(1 << 16)) and not lib.orl_allowed(m, len(m), 2, ct.c_uint32(0))


def test_141_settings_reach_the_pedal_whole(lib, presets):
    """What the slot held before never stays: after the messages it holds the sound's."""
    r, sent, trig = random.Random(7), set(), ct.c_bool()
    pedal = lambda b, slot: bytes(c.HEADER) + b"\x53\x07" + bytes([slot]) + b + b"\xF7"
    for i in range(500):
        few = lambda n, top=128: [r.randrange(top) if r.random() < (i % 5) / 4 else 0 for _ in range(n)]
        have = few(2) + few(1, 2) + few(70)                   # flags low, flags high, looper, 14 levels, 14 x 4
        want, there, slot = State(), State(), r.choice([0, 9, 15, 0x7F])
        want.b[:275] = list(lib_body(presets[0][0]))[:275]
        for b in range(14):
            want.b[19 + b * 6] = r.randrange(120 if b not in (3, 4, 12, 13) else 16)
        want.b[695:767] = few(72)
        lib.orl_eq_tidy(ct.byref(want))
        assert want.b[695] < 4 and want.b[696] < 2 and 64 not in want.b[697:711]
        reply = pedal(bytes(have), slot)
        assert len(reply) == 81 and lib.orl_parse_fxx(reply, ct.c_size_t(81), slot, ct.byref(there), ct.byref(trig))
        for k in range(17):
            cmd, p = U8(), (U8 * 320)()
            n = lib.orl_fxx_msg(ct.byref(want), ct.byref(there), slot, k, ct.byref(cmd), p)
            if not n:
                continue
            m = c.msg(cmd.value, bytes(p[:n]))
            assert lib.orl_allowed(m, len(m), 1 if slot == 0x7F else 2, ct.c_uint32(1 << 5)), (i, k)
            sub, op, to, *v = p[:n]
            sent.add(sub)
            assert op == 1 and to == slot                     # handle_v16_sysex in OpenRig's main.c
            if sub == 1:
                have[:2] = v
            elif sub == 2:
                assert v[0] == 0x7F
                have[3:17] = v[1:]
            elif sub == 3:
                have[17 + v[0] * 4:21 + v[0] * 4] = v[1:]
            else:
                have[2] = v[0]
        level = lambda x: 0 if x == 64 else x
        assert have[:3] == [want.b[695], 0, want.b[696]] and [level(x) for x in have[3:17]] == want.b[697:711] \
            and have[17:] == want.b[711:767], i
        assert lib.orl_parse_fxx(pedal(bytes(have), slot), ct.c_size_t(81), slot, ct.byref(there), ct.byref(trig))
        cmd, p = U8(), (U8 * 320)()
        assert not any(lib.orl_fxx_msg(ct.byref(want), ct.byref(there), slot, k, ct.byref(cmd), p) for k in range(17))
        assert not lib.orl_parse_fxx(reply, ct.c_size_t(81), slot ^ 1, ct.byref(there), ct.byref(trig)) and \
            not lib.orl_parse_fxx(reply[:-2] + b"\xF7", ct.c_size_t(80), slot, ct.byref(there), ct.byref(trig))
    assert sent == {1, 2, 3, 4}
    # 1.4.4 adds the Level Trigger: told apart, and only ever switched off
    for flags in range(16):
        long = pedal(bytes(73) + bytes([flags, 0, 5, 0, 40, 0, 10, 30, 0, 127, 0]), 4)
        assert len(long) == 92 and lib.orl_parse_fxx(long, ct.c_size_t(92), 4, ct.byref(there), ct.byref(trig)) and trig.value == bool(flags & 1)
    off = lambda slot, *v: c.msg(0x6B, bytes([8, 1, slot, *v]).ljust(14, b"\0"))
    assert lib.orl_allowed(off(3), 20, 2, ct.c_uint32(1)) and not lib.orl_allowed(off(0), 20, 2, ct.c_uint32(1))
    assert not any(lib.orl_allowed(off(3, *[0] * i, 1), 20, 2, ct.c_uint32(1)) for i in range(11))


def test_louder_taps_on_an_older_pedal(lib, presets):
    s = State.from_buffer_copy(lib_body(presets[0][0]))
    loud = [7, 3, *(x for v in (0, 19, 38, 100) for x in (64, 0, 127, 64, v))]
    plain = [9, 1, *(x for v in (0, 19, 38, 100) for x in (64, 0, 127, 64, v))]
    s.b[208:252] = loud + plain
    was = bytes(s.b)
    lib.tone_taps_fit(ct.byref(s), ct.c_bool(True))
    assert bytes(s.b) == was
    lib.tone_taps_fit(ct.byref(s), ct.c_bool(False))
    assert list(s.b[208:230]) == [7, 1, *(x for v in (0, 63, 127, 127) for x in (64, 0, 127, 64, v))] and list(s.b[230:252]) == plain
    assert bytes(s.b[:208]) == was[:208] and bytes(s.b[252:]) == was[252:]


NEW_FX = [(7, 6), (12, 2), (12, 3), (13, 3), (13, 4), (13, 5), *((15, m) for m in range(1, 7))]


def test_new_effects(lib, presets):
    names = {(cat, m): lib.fx_model_name(cat, m).decode() for cat in (7, 12, 13, 15) for m in range(8)}
    assert [names[x] for x in NEW_FX] == ["Pattern Slicer", "Auto Swell", "Sample Grab", "Bitcrusher", "Tape Cassette", "Voltage Sag",
                                          "Galactic", "kCyberCity", "Lo-Fi Delay", "Lo-Fi Reverb", "Resonator", "FB Looper"]
    assert names[7, 7] == names[12, 4] == names[13, 6] == "?" and names[15, 7] == "Doubler"
    s = State.from_buffer_copy(lib_body(presets[0][0]))

    def put(**kw):
        x = State.from_buffer_copy(s)
        for b, (cat, m) in kw.items():
            x.b[18 + int(b[1:]) * 6:20 + int(b[1:]) * 6] = [1, cat << 3 | m]
        return x
    for fx in NEW_FX:
        assert lib.tone_ok(ct.byref(put(b0=fx, b1=fx))), fx
        pooled = fx == (12, 3) or fx[0] == 15                 # two of each (fx_v16.h); the small ones as many as there are blocks
        assert lib.tone_ok(ct.byref(put(b0=fx, b1=fx, b2=fx))) == (not pooled), fx
    assert lib.tone_ok(ct.byref(put(b0=(12, 2), b1=(12, 0)))) and not lib.tone_ok(ct.byref(put(b0=(12, 1), b1=(12, 0))))
    assert lib.tone_ok(ct.byref(put(b0=(15, 7), b1=(15, 7), b2=(15, 7)))) and not lib.tone_ok(ct.byref(put(b0=(12, 5))))
    for cat in range(1, 16):
        for m in range(8):
            assert lib.tone_new_fx(0, cat << 3 | m) == (cat > 11 and cat != 14 and (cat, m) in NEW_FX or cat == 7 and m >= 6 or (cat, m) == (15, 7)
                                                        or names.get((cat, m)) == "?" and cat != 14), (cat, m)
    assert not lib.tone_new_fx(3, 9) and not lib.tone_new_fx(12, 16)                             # amp and cab models

    x = put(b0=(13, 4), b5=(15, 1), b11=(7, 4))
    x.b[695:767] = [3, 1] + [80] * 14 + [5] * 56
    new, old = State.from_buffer_copy(x), State.from_buffer_copy(x)
    lib.tone_fx_fit(ct.byref(new), True), lib.tone_fx_fit(ct.byref(old), False)
    assert bytes(new) == bytes(x)
    flat = [0, 4 << 3, 64, 64, 64, 42]                        # an older pedal: off, and nothing a button could bring up
    assert old.b[18:24] == flat and old.b[48:54] == flat and old.b[84:90] == x.b[84:90] and not any(old.b[695:])


WIDE = [(6, 5), (6, 6), (6, 7), (15, 7)]


def test_wideners(lib, presets):
    assert [lib.fx_model_name(*x).decode() for x in WIDE] == ["Modern Widener", "Haas Widener", "Stereo Expand", "Doubler"]
    lib.tone_widens.restype = ct.c_bool
    assert [(c, m) for c in range(1, 16) for m in range(8) if lib.tone_widens(0, c << 3 | m)] == WIDE
    assert not lib.tone_widens(3, 6) and not lib.tone_widens(12, 7)                             # an amp's and a cab's numbers
    s = State.from_buffer_copy(lib_body(presets[0][0]))
    for b in HOLDS:
        s.b[18 + b * 6:24 + b * 6] = [0, 4 << 3, 64, 64, 64, 42]

    def put(*what):
        x = State.from_buffer_copy(s)
        for b, (cat, m) in zip(HOLDS, what):
            x.b[18 + b * 6:24 + b * 6] = [1, cat << 3 | m, 85, 64, 64, 64]
        return x
    for fx in WIDE:
        assert lib.tone_ok(ct.byref(put(*[fx] * 10)))                                           # one for every block
    assert lib.tone_ok(ct.byref(put((6, 0), (6, 2), *WIDE))) and not lib.tone_ok(ct.byref(put((6, 0), (6, 2), (6, 4), *WIDE)))

    x = put((6, 1), *WIDE)
    x.b[252:266] = [3] * 14                                                                     # only the chorus has a speed
    x.b[697:711] = [80] * 14
    was = bytes(x)
    lib.tone_tempo(ct.byref(x), ct.byref(Tempo(1200, False, True)))
    assert list(x.b[252:266]) == [3] + [0] * 13 and x.b[20] != 85 and all(x.b[20 + b * 6] == 85 for b in HOLDS[1:5])
    here, gone = State.from_buffer_copy(x), State.from_buffer_copy(x)
    lib.tone_wide_fit(ct.byref(here), True), lib.tone_wide_fit(ct.byref(gone), False)
    assert bytes(here) == bytes(x) != was
    for b in HOLDS[1:5]:
        assert list(gone.b[18 + b * 6:24 + b * 6]) == [0, 4 << 3, 64, 64, 64, 42] and gone.b[697 + b] == 0
    assert gone.b[18:24] == x.b[18:24] and gone.b[697] == 80


def test_wideners_in_a_jam(lib):
    """The two that make stereo go before the delays, the Expander behind everything; a third chorus takes a chorus's block."""
    lib.fav_start.restype = ct.c_bool
    used = (ct.c_uint32 * 14)()

    def started(cat, sub):
        f = Fav()
        assert lib.fav_start(ct.byref(f), cat, sub), (cat, sub)
        assert not f.before
        return f
    s, places = State(), {}
    for b in range(14):
        s.b[4 + b] = b
        if b in HOLDS:
            lib.jam_empty(ct.byref(s), b)
    for b, what in zip(HOLDS, [(6, 7), (10, 0), (9, 1), (6, 6), (15, 7), (6, 0), (6, 2)]):
        lib.jam_put(ct.byref(s), b, ct.byref(started(*what)), True)
        places[what] = b
    at = {what: list(s.b[4:18]).index(b) for what, b in places.items()}
    amps = max(list(s.b[4:18]).index(b) for b in (3, 4, 12, 13))
    assert amps < min(at.values()) and max(at, key=at.get) == (6, 7), at
    assert max(at[6, 0], at[6, 2]) < min(at[6, 6], at[15, 7]) and max(at[6, 6], at[15, 7]) < at[9, 1] < at[10, 0], at
    pool = sum(1 << b for b in HOLDS)
    assert lib.jam_pick(ct.byref(s), ct.byref(started(6, 4)), pool, used) in (places[6, 0], places[6, 2])      # two at most
    assert lib.jam_pick(ct.byref(s), ct.byref(started(6, 5)), pool, used) == HOLDS[7]                          # any free block


def test_new_effects_follow_the_tempo(lib, presets):
    s = State.from_buffer_copy(lib_body(presets[0][0]))
    s.b[18 + 6:18 + 12], s.b[18 + 66:18 + 72] = [1, 15 << 3 | 3, 9, 0, 0, 0], [1, 7 << 3 | 6, 9, 0, 0, 0]
    s.b[252 + 1], s.b[252 + 11] = 1, 3
    t = Tempo(1200, False)
    x = State.from_buffer_copy(s)
    lib.tone_tempo(ct.byref(x), ct.byref(t))
    assert abs(20 + 1480 * (x.b[18 + 8] / 127) ** 2 - 500) < 12                # a quarter at 120 BPM
    assert abs(.5 + x.b[18 + 68] * 11.5 / 127 - 4) < .05 and not any(x.b[252:266])        # eighths: 4 Hz
    x = State.from_buffer_copy(s)
    x.b[252 + 1] = 0
    y = State.from_buffer_copy(x)
    lib.tone_tempo(ct.byref(y), ct.byref(t))
    assert y.b[18 + 8] == 9                                   # set by hand
    lib.tone_tempo(ct.byref(x), ct.byref(Tempo(1200, True)))
    assert abs(20 + 1480 * (x.b[18 + 8] / 127) ** 2 - 500) < 12                # but a tapped tempo moves it, as the delays


def test_the_beat_clock_gets_the_division(lib, presets):
    """A pedal with the beat clock keeps the tremolo on its division: Rate alone is up to 1 % off."""
    s = State.from_buffer_copy(lib_body(presets[0][0]))
    s.b[18 + 6:18 + 12], s.b[18 + 66:18 + 72] = [1, 9 << 3 | 1, 9, 0, 0, 0], [1, 7 << 3 | 3, 9, 0, 0, 0]
    s.b[252 + 1], s.b[252 + 11] = 1, 3                        # a delay in quarters, a tremolo in eighths
    old, new = State.from_buffer_copy(s), State.from_buffer_copy(s)
    lib.tone_tempo(ct.byref(old), ct.byref(Tempo(1130, False, False)))
    lib.tone_tempo(ct.byref(new), ct.byref(Tempo(1130, False, True)))
    assert old.b[18 + 68] == new.b[18 + 68] == 44 and not any(old.b[252:266])
    assert list(new.b[252:266]) == [0] * 11 + [3, 0, 0]       # delays stay the controller's
    t = Tone(1, b"x", s)
    lib.tone_base.restype = lib.tone_key.restype = ct.c_uint64
    assert lib.tone_base(ct.byref(t), ct.byref(old)) == lib.tone_base(ct.byref(t), ct.byref(new))      # can change while it plays
    assert lib.tone_key(ct.byref(t), ct.byref(old)) != lib.tone_key(ct.byref(t), ct.byref(new))


class BeatTaps(ct.Structure):
    _fields_ = [("at", ct.c_int64), ("last", ct.c_int64), ("bpm_x10", ct.c_uint16), ("n", ct.c_uint16)]


def test_beat_one_taps(lib):
    lib.beat_tap.argtypes = [ct.c_void_p, ct.c_int64, ct.c_uint16]
    lib.beat_tap.restype = ct.c_bool
    lib.beat_next_one.argtypes = [ct.c_void_p, ct.c_int64]
    lib.beat_next_one.restype = ct.c_int64
    q = 60e6 / 113
    tap = lambda t, at: lib.beat_tap(ct.byref(t), round(at), 1130)
    t = BeatTaps()
    assert tap(t, 5e6) and t.n == 1 and t.at == 5e6                          # the first: now
    for late in (10e3, 50e3, 150e3):                                         # or later: this beat one, not the next bar's
        assert lib.beat_next_one(ct.byref(t), round(5e6 - late)) == 5e6
    assert not tap(t, 5e6 + q + 60e3) and abs(t.at - 5.03e6) < 2             # the average of 0 and 60 ms late
    assert abs(lib.beat_next_one(ct.byref(t), round(5e6 + q)) - (5.03e6 + 4 * q)) < 2
    assert not tap(t, 5e6 + 3 * q) and abs(t.at - 5.02e6) < 2                # one left out is fine
    assert tap(t, 5e6 + 3.5 * q) and t.n == 1                                # between the beats: a new one
    assert tap(t, 5e6 + 7.5 * q) and t.n == 1                                # the next downbeat: likewise, as 3.22
    assert lib.beat_tap(ct.byref(t), round(5e6 + 8.5 * q), 1200) and t.n == 1        # another tempo
    r, one, four = random.Random(1), [], []                                  # is it any better? 20 ms of scatter
    for _ in range(4000):
        t, off = BeatTaps(), [r.gauss(0, 20e3) for _ in range(4)]
        for i, o in enumerate(off):
            tap(t, 1e9 + i * q + o)
        assert t.n == 4
        one.append(off[0] ** 2), four.append((t.at - 1e9) ** 2)
    assert .45 < (sum(four) / sum(one)) ** .5 < .55                          # four taps: half
    t = BeatTaps()
    for i in range(400):                                                     # keeps up over minutes
        tap(t, i * q + r.gauss(0, 15e3))
    assert t.n == 400 and abs((t.at + q * 2) % (4 * q) - 2 * q) < 25e3


def test_the_master_eq_takes_nothing_from_the_block_it_uses(lib, presets):
    flat = Master.in_dll(lib, "MASTER_FLAT")
    s = State.from_buffer_copy(lib_body(presets[0][0]))
    for b in (0, 1, 2, 5, 6, 7, 8, 9, 10, 11):
        s.b[18 + b * 6] = 0
        s.b[697 + b] = 20 + b
    s.b[19 + 10 * 6], s.b[711 + 40] = 13 << 3 | 4, 99
    b = lib.tone_master_eq(ct.byref(s), ct.byref(flat), 0, 2)
    assert b >= 0 and s.b[697 + b] == 0 and not any(s.b[711 + b * 4:715 + b * 4])


def test_harmonizer_keeps_its_second_voice(lib, presets):
    x = State.from_buffer_copy(lib_body(presets[0][0]))
    at = 711 + 8 * 4
    for model, kept in ((8 << 3 | 6, [3, 90, 40, 0]), (8 << 3 | 5, [0] * 4)):      # Drop Tune has none
        x.b[19 + 8 * 6] = model
        x.b[at:at + 4] = (ct.c_uint8 * 4)(3, 90, 40, 9)
        lib.orl_eq_tidy(ct.byref(x))
        assert list(x.b[at:at + 4]) == kept, model


def test_twin_echo(lib, presets):
    twin = 11                                                 # the Delay's ninth type, by a number of the Gate
    s = State.from_buffer_copy(lib_body(presets[0][0]))
    assert lib.fx_model_name(9, 8) == b"Twin Echo" and lib.fx_model_name(9, 9) == b"?"
    for b in range(14):                                       # in any effect block; in an amp or cab 11 is one of its models
        assert lib.orl_category(b, twin) == (0 if b in (3, 4, 12, 13) else 9), b
        assert lib.orl_ext_used(b, twin) == (0 if b in (3, 4, 12, 13) else 4), b
    assert lib.orl_category(0, 10) == lib.orl_category(0, 12) == 1

    def put(*blocks):
        x = State.from_buffer_copy(s)
        for b in range(12):
            if b not in (3, 4):
                x.b[18 + b * 6:24 + b * 6] = [0, 4 << 3, 64, 64, 64, 42]
        for b in blocks:
            x.b[18 + b * 6:24 + b * 6] = [1, twin, 52, 58, 52, 40]
        return x
    assert lib.tone_ok(ct.byref(put(0, 7))) and not lib.tone_ok(ct.byref(put(0, 1, 7)))      # two delays
    assert not lib.tone_new_fx(7, twin)

    x = put(7)
    at = 711 + 7 * 4
    x.b[at:at + 4] = (ct.c_uint8 * 4)(2, 90, 40, 3)           # the first is the pedal's Kill Dry for this block
    lib.orl_eq_tidy(ct.byref(x))
    assert list(x.b[at:at + 4]) == [0, 90, 40, 3]
    x.b[252 + 7] = 2                                          # dotted eighths at 120: 375 ms
    lib.tone_tempo(ct.byref(x), ct.byref(Tempo(1200, False)))
    n = x.b[18 + 44] / 127
    assert abs(20 + 1980 * (.2 * n + .8 * n * n) - 375) < 10

    here, gone = State.from_buffer_copy(x), State.from_buffer_copy(x)
    lib.tone_twin_fit(ct.byref(here), True), lib.tone_twin_fit(ct.byref(gone), False)
    assert bytes(here) == bytes(x)
    assert list(gone.b[60:66]) == [1, 9 << 3 | 4, x.b[62], 58, 52, 40] and not any(gone.b[at:at + 4])      # the Modulated Delay
    assert sum(a != b for a, b in zip(bytes(gone), bytes(x))) == 4                                          # nothing else
    amp = State.from_buffer_copy(s)
    amp.b[19 + 3 * 6] = amp.b[19 + 12 * 6] = twin
    was = bytes(amp)
    lib.tone_twin_fit(ct.byref(amp), False)
    assert bytes(amp) == was


def test_sounds_without_141_settings_keep_their_key(lib, presets):
    t = Tone()
    s = State.from_buffer_copy(lib_body(presets[0][0]))
    key = lambda x: (lib.tone_key(ct.byref(t), ct.byref(x)), lib.tone_base(ct.byref(t), ct.byref(x)))
    x = State.from_buffer_copy(s)
    x.b[700] = 64                                             # 0 dB either way
    lib.orl_eq_tidy(ct.byref(x))
    assert key(x) == key(s)
    for i in (695, 696, 700):
        x = State.from_buffer_copy(s)
        x.b[i] = 1
        lib.orl_eq_tidy(ct.byref(x))
        assert key(x)[0] != key(s)[0] and key(x)[1] == key(s)[1], i


class Section(ct.Structure):
    _fields_ = [("addr", ct.c_uint32), ("len", ct.c_uint32), ("data", ct.c_void_p)]


class Bundle(ct.Structure):
    _fields_ = [("label", ct.c_char * 48), ("jump", ct.c_uint32), ("count", ct.c_int), ("sec", Section * 8)]


def test_restarts_pass_the_gate_only_as_restarts(lib):
    sdp, run = c.msg(0x7F, b"SDP"), c.msg(0x7F, b"RUN")
    for m in (sdp, run):
        assert lib.orl_allowed(m, len(m), 3, ct.c_uint32(1))
        for level in (0, 1, 2):
            assert not lib.orl_allowed(m, len(m), level, ct.c_uint32(1))
    for bad in (c.msg(0x7F, b"SD"), c.msg(0x7F, b"SDPX"), c.msg(0x7F, b"FLS"), c.msg(0x7F, b"")):
        assert not lib.orl_allowed(bad, len(bad), 3, ct.c_uint32(1))
    for other in (c.msg(0x01, b""), c.msg(0x27, b"\x01"), c.msg(0x2A, b"")):
        assert not lib.orl_allowed(other, len(other), 3, ct.c_uint32(1))      # the restart level is for restarts only


def test_bundle(lib):
    sys.path.insert(0, str(ROOT / "tools"))
    import pedal_bundle as pb
    r = random.Random(7)
    secs = [(0x20260000, r.randbytes(5001)), (0x2027D000, r.randbytes(7980)), (0x20220000, r.randbytes(4096)),
            (0x2027C020, b"COLD")]
    good = pb.pack(secs, 0x20220000, "1.3.73 mtap-level 8566344")
    b = Bundle()

    def check(d):
        return lib.orl_bundle_check(d, len(d), ct.byref(b))

    assert check(good) is None
    assert b.label == b"1.3.73 mtap-level 8566344" and b.jump == 0x20220000 and b.count == 4
    for i, (addr, data) in enumerate(secs):
        assert b.sec[i].addr == addr and b.sec[i].len == len(data)
        assert ct.string_at(b.sec[i].data, len(data)) == data

    bad = bytearray(good)
    bad[200] ^= 1
    assert b"damaged" in check(bytes(bad))
    assert check(good[:-1]) and check(good + b"\0") and check(b"") and check(b"ORRB" + bytes(100))
    assert b"newer" in check(good[:4] + b"\x02" + good[5:])
    assert b"outside" in check(pb.pack([(0x60000000, b"flash!!!")], 0x60000000, "x"))       # flash is not RAM
    assert b"outside" in check(pb.pack([(0x2027FFF0, bytes(32))], 0x2027FFF0, "x"))         # runs past its end
    assert b"overlap" in check(pb.pack([(0x20220000, bytes(64)), (0x20220020, bytes(64))], 0x20220000, "x"))
    assert b"starts" in check(pb.pack([(0x20220000, bytes(64))], 0x20230000, "x"))
    assert check(pb.pack([], 0x20220000, "x"))
    assert check(pb.pack([(0x20220000 + 64 * i, bytes(64)) for i in range(9)], 0x20220000, "x"))
    long = pb.pack([(0x20220000, bytes(64))], 0x20220000, "y" * 100)
    assert check(long) is None and b.label == b"y" * 47


def test_expression_pedals(lib):
    assert [lib.exp_position(mv, -1) for mv in (0, 149, 200, 270, 300, 1600, 2900, 2990, 3300)] == [-1, -1, 0, 0, 0, 64, 127, 127, 127]
    assert lib.exp_position(100, 50) == -1
    step = 2600 / 127
    for was in range(128):                                   # noise leaves it, a real move doesn't, and both ends are reached
        at = 300 + was * step
        assert all(lib.exp_position(int(at + d), was) == was for d in (-10, 0, 10))
        assert was == 127 or lib.exp_position(int(at + step) + 1, was) == was + 1
    r = random.Random(3)
    for mv in range(270, 2991):                              # a foot that rests anywhere, read with noise: one position
        at = lib.exp_position(mv, -1)
        seen = {at := lib.exp_position(mv + r.randrange(-9, 10), at) for _ in range(60)}
        assert len(seen) <= 2 and len({at := lib.exp_position(mv + r.randrange(-9, 10), at) for _ in range(60)}) == 1, mv
    assert lib.exp_position(300, 1) == 0 and lib.exp_position(2900, 126) == 127
    st, v = State(), U8()
    fx = lambda b, *x: st.b.__setitem__(slice(18 + b * 6, 18 + b * 6 + len(x)), x)
    fx(3, 1, 0, 64, 90, 127), fx(4, 1, 0, 64, 50, 127), fx(5, 0, 5 << 3 | 2, 40), fx(6, 1, 5 << 3 | 1, 41)

    def move(b, exp, at):
        return lib.tone_exp(ct.byref(st), (U8 * 2)(*exp), (ct.c_int * 2)(*at), b, ct.byref(v)), v.value

    assert move(5, (2, 0), (100, 9)) == (0, 100) and move(5, (0, 2), (100, 9)) == (0, 9)
    assert move(5, (2, 0), (-1, 9)) == (0, 40) and move(5, (1, 0), (100, 9)) == (0, 40)      # not there; moves something else
    assert [move(3, (1, 0), (p, -1))[1] for p in (0, 64, 127)] == [0, 23, 90] and move(4, (1, 0), (127, 0)) == (1, 50)
    assert [move(3, (job, 0), (64, -1))[1] for job in (1, 3, 4, 2, 0)] == [23, 45, 12, 90, 90]     # -12, -6, -18 dB; not the volume
    assert move(3, (1, 1), (127, 0)) == (1, 0)
    assert all(move(b, (1, 2), (5, 5))[0] == -1 for b in range(14) if b not in (3, 4, 5))   # 6: another filter

    def levels(exp, at):
        out = (U8 * 2)()
        lib.tone_exp_levels(ct.byref(st), (U8 * 2)(*exp), (ct.c_int * 2)(*at), out)
        return list(out)

    # two paths: the mixer's levels instead, unless a delay, reverb or freeze is in one of them
    lib.tone_exp_mixer.restype = ct.c_bool
    st.b[119], st.b[120] = 96, 48
    assert not lib.tone_exp_mixer(ct.byref(st)) and levels((1, 0), (0, 0)) == [96, 48]
    st.b[116], st.b[102 + 3], st.b[102 + 4], st.b[102 + 5] = 1, 1, 2, 2
    assert lib.tone_exp_mixer(ct.byref(st)) and move(3, (1, 0), (0, 0)) == (1, 90)
    assert [levels((1, 0), (p, 0)) for p in (0, 64, 127, -1)] == [[0, 0], [24, 12], [96, 48], [96, 48]]
    assert levels((2, 0), (0, 0)) == [96, 48] and levels((3, 4), (64, 127)) == [48, 24] and move(5, (2, 0), (100, 9)) == (0, 100)
    for job in (1, 3, 4):                                    # never back, and the paths stay in balance
        seen = [levels((job, 0), (p, 0)) for p in range(128)]
        assert seen == sorted(seen) and all(abs(a - 2 * b) <= 1 for a, b in seen)
    for cat in (9, 10, 12):
        fx(7, 0, cat << 3)
        for lane, mixer in enumerate((True, False, False, True)):
            st.b[102 + 7] = lane
            assert lib.tone_exp_mixer(ct.byref(st)) == mixer
            assert (levels((1, 0), (0, 0)), move(3, (1, 0), (0, 0))[1]) == (([0, 0], 90) if mixer else ([96, 48], 0))


def test_pedal_moves(lib):
    """Any slider of any block, several on one pedal (since 3.56): what can be swept, how far, and what is left alone."""
    ctl_lib(lib)
    lib.ctl_sweeps.restype = lib.tone_move_ok.restype = ct.c_bool
    lib.exp_between.restype = lib.ctl_low.restype = U8
    for lo, hi in ((0, 127), (100, 10), (40, 40), (0, 1)):
        seen = [lib.exp_between(U8(lo), U8(hi), i) for i in range(128)]
        assert seen[0] == lo and seen[127] == hi and seen == sorted(seen, reverse=hi < lo)
    st = State()
    fx = lambda b, *x: st.b.__setitem__(slice(18 + b * 6, 18 + b * 6 + len(x)), x)
    for b in range(14):
        fx(b, 1, 0 if b in (3, 4, 12, 13) else 4 << 3, 50, 50, 50, 50)
    fx(0, 1, 9 << 3), fx(1, 1, 9 << 3 | 6), fx(2, 1, 4 << 3 | 6), fx(5, 1, 4 << 3 | 5), fx(6, 1, 15 << 3), fx(7, 1, 8 << 3 | 6), fx(8, 1, 10 << 3 | 7)
    sweeps = lambda b: [f for f in range(-1, 90) if lib.ctl_sweeps(ct.byref(st), b, f)]
    assert sweeps(0) == [1, 2, 3, 4, 9, 11, 12, 13]
    st.b[252] = 2
    assert sweeps(0) == [2, 3, 4, 9, 11, 12, 13]                 # its time follows the tempo
    assert sweeps(1) == [2, 3, 4, 9, 11, 12, 13] + [32 + 2 + i * 5 + k for i in range(4) for k in (2, 3, 4)]
    assert [f for f in sweeps(2) if f >= 32] == list(range(32, 63)) and sweeps(2)[-1] == 62 and {20, 21} <= set(sweeps(2)) and not {22, 23, 24, 25, 26} & set(sweeps(2))
    assert [f for f in sweeps(5) if f >= 32] == [33 + i * 3 for i in range(10)] + [62]      # a graphic: gains and level
    assert [f for f in sweeps(6) if f >= 32] == [f for f in range(32, 64) if f % 8 != 7]    # a Dynamic EQ: not on and knee
    assert not {5, 6, 7} & set(sweeps(7)) and 14 not in sweeps(8)                           # choices; a second voice's while there is none
    st.b[711 + 7 * 4] = 3
    assert 5 not in sweeps(7) and {6, 7} <= set(sweeps(7))
    assert set(sweeps(3)) <= {1, 2, 3, 4} and {1, 2} <= set(sweeps(3)) and sweeps(14) == []
    st.b[116] = 1
    assert sweeps(14) == [83, 84, 85, 86, 88]
    st.b[117] = 1
    assert sweeps(14) == [82, 83, 84, 85, 86, 88]
    for b in range(15):                                          # every one of them can be set, and is then what it was set to
        for f in sweeps(b):
            for v in (lib.ctl_low(ct.byref(st), b, f), 33, 127):
                s = State.from_buffer_copy(st)
                assert lib.ctl_set(ct.byref(s), b, f, v) and lib.ctl_get(ct.byref(s), b, f) == v, (b, f, v)

    def play(moves, at, exp=(0, 0)):
        s, mv = State.from_buffer_copy(st), (Move * 16)(*[Move(*m) for m in moves])
        lib.tone_pedals(ct.byref(s), (U8 * 2)(*exp), mv, (ct.c_int * 2)(*at))
        return lambda b, f: lib.ctl_get(ct.byref(s), b, f)
    delay, verb = 9 << 3, 10 << 3 | 7
    two = [(1, 0, delay, 3, 0, 100), (0,) * 6, (1, 8, verb, 3, 90, 10), (2, 14, 0, 88, 0, 127)]
    got = play(two, (0, 127))
    assert (got(0, 3), got(8, 3), got(14, 88)) == (0, 90, 127)
    got = play(two, (127, 0))
    assert (got(0, 3), got(8, 3), got(14, 88)) == (100, 10, 0)
    assert play(two, (64, -1))(14, 88) == st.b[116 + 8] and play(two, (-1, 64))(0, 3) == 50                 # one that isn't there
    assert play([(1, 0, delay | 1, 3, 0, 100)], (127, 127))(0, 3) == 50                                     # another effect now
    assert play([(1, 0, delay, 1, 0, 100)], (127, 127))(0, 1) == 50                                         # follows the tempo
    assert play([(1, 0, delay, 9, 0, 64)], (0, 0))(0, 9) == 1                                               # its lowest
    st.b[116] = 0
    assert play([(1, 3, 0, 2, 20, 100)], (127, 64), (0, 3))(3, 2) == 50                                     # half the volume of what it is moved to
    ok = lambda *m: lib.tone_move_ok(ct.byref(Move(*m)))
    assert ok(1, 14, 0, 88, 0, 127) and ok(2, 0, 72, 1, 127, 0)
    assert not any((ok(0, 0, 0, 1, 0, 9), ok(3, 0, 0, 1, 0, 9), ok(1, 15, 0, 1, 0, 9), ok(1, 0, 0, 89, 0, 9), ok(1, 0, 0, 1, 128, 0), ok(1, 0, 0, 1, 0, 128)))


class Fav(ct.Structure):
    _fields_ = [("name", ct.c_char * 24), ("model", U8), ("p", U8 * 4), ("ext", U8 * 4), ("before", ct.c_bool),
                ("vol", U8), ("div", U8), ("own", U8 * 35), ("wide", U8 * 3), ("id", ct.c_uint16)]


def fav(cat, sub, before=False, ext=(0, 0, 0, 0)):
    return Fav(b"x", cat << 3 | sub, (U8 * 4)(1, 2, 3, 4), (U8 * 4)(*ext), before)


HOLDS = [b for b in range(14) if b not in (3, 4, 12, 13)]


def chain_state(r, base, two):
    s = State(tuple(lib_body(base)))
    order = list(range(14))
    r.shuffle(order)
    s.b[4:18] = order
    s.b[116] = two
    amps = [3, 4, 12, 13]
    for b in range(14):
        s.b[102 + b] = (1 if b in (3, 12) else 2) if b in amps else r.randrange(4)
        if b not in amps:
            s.b[18 + b * 6 + 1] = r.choice([1, 2, 3, 4, 5, 6, 7, 13]) << 3
            s.b[18 + b * 6] = r.randrange(2)
    return s


def heard(s, two):
    """The blocks in the order the sound passes them; with two paths each lane by itself."""
    order = list(s.b[4:18])
    return [[b for b in order if s.b[102 + b] == lane] for lane in range(4)] if two else [order]


def test_jam_put_places_an_effect(lib, presets):
    r = random.Random(38)
    rank = {1: 0, 5: 1, 2: 2, 8: 3, 11: 4, 13: 5, 3: 6, 14: 7, 6: 8, 7: 9, 15: 10, 9: 11, 12: 12, 10: 13}
    cats = lambda s, b: lib.orl_category(b, s.b[18 + b * 6 + 1])
    for n in range(600):
        two = n % 2
        s = chain_state(r, presets[0][0], two)
        was, block, before = State(tuple(s.b)), r.choice(HOLDS), bool(r.randrange(2))
        f = fav(r.choice([3, 6, 7, 8, 9, 10]), 0, before, (9, 8, 7, 6))
        lib.jam_put(ct.byref(s), block, ct.byref(f), n % 3 > 0)
        assert sorted(s.b[4:18]) == list(range(14))
        assert list(s.b[18 + block * 6:24 + block * 6]) == [n % 3 > 0, f.model, 1, 2, 3, 4]
        assert list(s.b[711 + block * 4:715 + block * 4]) == [9, 8, 7, 6]
        others = lambda x: [b for b in x.b[4:18] if b != block]
        assert others(s) == others(was)                          # nothing else moved or changed
        for b in range(14):
            if b != block:
                assert s.b[18 + b * 6:24 + b * 6] == was.b[18 + b * 6:24 + b * 6] and s.b[102 + b] == was.b[102 + b]
        if two:
            lane = heard(s, True)[0 if before else 3]
            assert block in lane
        else:
            lane = heard(s, False)[0]
            amps = [lane.index(b) for b in (3, 4, 12, 13)]
            at = lane.index(block)
            assert at < min(amps) if before else at > max(amps)
            lane = lane[:min(amps)] if before else lane[max(amps) + 1:]
        mine = rank[cats(s, block)]
        after = [rank.get(cats(s, b), 99) for b in lane[lane.index(block) + 1:]]
        assert all(x > mine for x in after)                      # behind everything that belongs in front of it


def test_favorite_with_what_it_has_of_its_own(lib, presets):
    r = random.Random(39)
    lib.fav_ok.restype = lib.tone_amps_only.restype = lib.tone_ok.restype = ct.c_bool
    cut_of = lambda s, b: [s.b[195], s.b[196], s.b[206] >> 2 & 15] if b == 5 else [s.b[275 + b * 35 + 32], s.b[275 + b * 35 + 33], s.b[275 + b * 35 + 34] & 15]
    units = lambda s: {s.b[208 + u * 22]: list(s.b[209 + u * 22:230 + u * 22]) for u in (0, 1)}
    for b in HOLDS:
        s = State(tuple(tidy(lib_body(presets[0][0]))))
        s.b[206] |= 3
        flags, before = s.b[206] & 3, list(s.b[102:116])
        f = fav(4, 6)                                            # an EQ: bands and cuts
        bands = [r.randrange(128) for _ in range(31)] + [0x44]
        f.id, f.vol, f.div, f.own = 7, 90, 0, (U8 * 35)(*bands, 30, 100, 0x40 | 9)
        assert lib.fav_ok(ct.byref(f)) and lib.fav_own(ct.byref(f)) == 35
        lib.jam_put(ct.byref(s), b, ct.byref(f), True)
        assert list(s.b[275 + b * 35:307 + b * 35]) == bands and cut_of(s, b) == [30, 100, 9] and s.b[697 + b] == 90
        assert s.b[206] & 3 == flags                             # Kill Dry and the gate's key are in the same byte as block 5's slopes
        lib.jam_empty(ct.byref(s), b)
        assert cut_of(s, b)[2] == 0 and cut_of(s, b)[:2] == ([0, 127] if b == 5 else [0, 0]) and not any(s.b[275 + b * 35:307 + b * 35])
        assert s.b[206] & 3 == flags and s.b[697 + b] == 0 and lib.tone_ok(ct.byref(s)) and before

    s = State(tuple(lib_body(presets[0][0])))
    for b in HOLDS:
        lib.jam_empty(ct.byref(s), b)
    assert lib.tone_amps_only(ct.byref(s))
    s.b[208], s.b[230] = 0x7F, 0x7F
    taps = lambda n: (U8 * 35)(0, *[n] * 20)
    a, b2, plain = fav(9, 6), fav(9, 6), fav(9, 6)               # 4-taps: two with taps of their own, one without
    a.own, b2.own = taps(11), taps(22)
    a.div = 1
    assert lib.fav_own(ct.byref(a)) == 21
    lib.jam_put(ct.byref(s), 7, ct.byref(a), True)
    lib.jam_put(ct.byref(s), 8, ct.byref(b2), True)
    assert units(s) == {7: [0] + [11] * 20, 8: [0] + [22] * 20} and s.b[252 + 7] == 1
    assert not lib.tone_amps_only(ct.byref(s))
    lib.jam_put(ct.byref(s), 7, ct.byref(b2), True)              # another one in the same block
    assert units(s) == {7: [0] + [22] * 20, 8: [0] + [22] * 20}
    lib.jam_put(ct.byref(s), 8, ct.byref(plain), True)
    assert units(s) == {7: [0] + [22] * 20, 0x7F: [0] + [0, 0, 0, 64, 0] * 4}
    lib.jam_put(ct.byref(s), 7, ct.byref(fav(3, 1)), True)       # no 4-tap any more: its taps go too
    assert 7 not in units(s) and lib.tone_ok(ct.byref(s))

    good = fav(3, 2)
    good.id = 1
    assert lib.fav_ok(ct.byref(good))
    for name, v in (("id", 0), ("name", b""), ("model", 1 << 3), ("model", 2), ("model", 3 << 3 | 7), ("model", 200), ("div", 7), ("vol", 128)):
        bad = Fav.from_buffer_copy(good)
        setattr(bad, name, v)
        if (name, v) == ("model", 3 << 3 | 7) and lib.fav_ok(ct.byref(bad)):
            continue                                             # the pedal has an eighth drive
        assert not lib.fav_ok(ct.byref(bad)), (name, v)
    good.p[2] = 128
    assert not lib.fav_ok(ct.byref(good))
    good.p[2], good.model = 0, 11                                # the Twin Echo
    assert lib.fav_ok(ct.byref(good))


def test_jam_pick(lib, presets):
    s = State(tuple(lib_body(presets[0][0])))
    used = (ct.c_uint32 * 14)(*range(100, 114))
    empty = lambda *blocks: [lib.jam_empty(ct.byref(s), b) for b in blocks]
    put = lambda b, f, on: lib.jam_put(ct.byref(s), b, ct.byref(f), on)
    pick = lambda f, pool: lib.jam_pick(ct.byref(s), ct.byref(f), sum(1 << b for b in pool), used)
    empty(*HOLDS)
    assert pick(fav(3, 2), HOLDS) == 0 and pick(fav(3, 2), []) == -1 and pick(fav(3, 2), [3, 4, 12]) == -1
    used[7] = 1
    assert pick(fav(3, 2), HOLDS) == 7                           # off for longest
    put(7, fav(9, 0), True)
    assert pick(fav(3, 2), HOLDS) == 0                           # rather than one that is on
    assert pick(fav(3, 2), [7]) == 7                             # but if there is no other
    put(8, fav(9, 1), False)
    assert pick(fav(9, 3), HOLDS) == 8                           # a third delay: one of the two, the one that is off
    put(8, fav(9, 1), True)
    assert pick(fav(9, 3), HOLDS) == 7                           # both on: the older
    assert pick(fav(9, 3), [0, 1, 2]) == -1                      # both are somewhere else
    s.b[18 + 8 * 6 + 1] = 11                                     # the Twin Echo is a delay
    assert pick(fav(9, 3), HOLDS) == 7 and pick(Fav(b"t", 11), HOLDS) == 7
    assert pick(fav(10, 6), HOLDS) == 0                          # reverbs have their own two
    put(0, fav(15, 1), True), put(1, fav(15, 1), True)
    assert pick(fav(15, 1), HOLDS) == 0 and pick(fav(15, 2), HOLDS) == 2      # two of each type there
    put(2, fav(11, 6), True)
    assert pick(fav(11, 6), HOLDS) == 5 and pick(fav(11, 0), HOLDS) == 5      # a Pickup is no acoustic body: any free block for either
    assert lib.tone_ok(ct.byref(s))


def test_jam_free(lib, presets):
    s = State(tuple(lib_body(presets[0][0])))
    for b in HOLDS:
        lib.jam_empty(ct.byref(s), b)
    bits = lambda *blocks: sum(1 << b for b in blocks)
    assert lib.jam_free(ct.byref(s), -1) == bits(*HOLDS)
    s.b[18 + 5 * 6] = 1                                          # an EQ that is on, a gate that is on, one that is off
    s.b[18 + 0 * 6], s.b[18 + 0 * 6 + 1], s.b[18 + 1 * 6 + 1] = 1, 1 << 3, 1 << 3
    assert lib.jam_free(ct.byref(s), 10) == bits(1, 2, 6, 7, 8, 9, 11)


class JamIn(ct.Structure):
    _fields_ = [("fav", ct.c_uint16), ("on", ct.c_bool), ("used", ct.c_uint32)]


class JamExp(ct.Structure):
    _fields_ = [("job", ct.c_uint8), ("fav", ct.c_uint16), ("i", ct.c_uint8), ("lo", ct.c_uint8), ("hi", ct.c_uint8)]


class JamSwitch(ct.Structure):
    _fields_ = [("job", ct.c_uint8), ("fav", ct.c_uint16)]


class Board(ct.Structure):
    _fields_ = [("id", ct.c_uint16), ("name", ct.c_char * 24), ("amp", ct.c_uint16), ("sw", JamSwitch * 10), ("exp", JamExp * 2)]


FAV_KINDS = [(3, 2), (13, 1), (2, 0), (5, 2), (6, 0), (6, 2), (7, 3), (7, 5), (8, 5), (8, 3), (9, 1), (9, 6), (9, 3), (10, 6), (10, 4), (10, 0), (4, 6), (15, 1), (15, 0), (12, 0)]


def test_jam_fill(lib, presets):
    r = random.Random(340)
    lib.jam_fill.restype, lib.tone_ok.restype, lib.jam_amps.restype = ct.c_uint16, ct.c_bool, None
    limit = {9: 2, 10: 2, 8: 2, 6: 2, 12: 1, 15: 2}
    for n in range(500):
        amps = State(tuple(tidy(lib_body(r.choice(presets)[0]))))
        lib.jam_amps(ct.byref(amps))
        free = lib.jam_free(ct.byref(amps), r.choice([-1, 10]))
        kinds = r.sample(FAV_KINDS, r.randrange(1, 9))
        favs = []
        for i, k in enumerate(kinds):
            f = fav(*k, bool(r.randrange(2)))
            f.id = 10 + i
            favs.append(f)
        ptrs = (ct.c_void_p * len(favs))(*[ct.addressof(f) for f in favs])
        state = (JamIn * 14)()
        clock, last = 0, None
        for press in range(12):
            was = {x.fav: (b, x.on, x.used) for b, x in enumerate(state) if x.fav}
            s = State(tuple(amps.b))
            lost = lib.jam_fill(ct.byref(s), free, state, ptrs, len(favs))
            now = {x.fav: (b, x.on, x.used) for b, x in enumerate(state) if x.fav}
            assert lib.tone_ok(ct.byref(s)) and len(now) == sum(1 for x in state if x.fav)
            assert not lost and all(now[i] == v for i, v in was.items())         # nothing moves by itself
            for i, (b, on, _) in now.items():
                assert free >> b & 1 and s.b[18 + b * 6] == on and s.b[18 + b * 6 + 1] == favs[i - 10].model
            by_kind = lambda c: sum(1 for i in now if favs[i - 10].model >> 3 == c)
            for f in favs:                                       # what isn't loaded has no block, or no memory
                assert f.id in now or len(now) == bin(free).count("1") or by_kind(f.model >> 3) >= limit.get(f.model >> 3, 99)
            if last:
                assert list(s.b[4:18]) == last or set(now) != set(was)
            last = list(s.b[4:18])
            f = r.choice(favs)                                   # a press, as in stage.c
            clock += 1
            b = lib.jam_where(state, f.id)
            if b >= 0:
                state[b].on = not state[b].on
            else:
                used = (ct.c_uint32 * 14)(*[x.used for x in state])
                b = lib.jam_pick(ct.byref(s), ct.byref(f), free, used)
                assert b >= 0
                state[b] = JamIn(f.id, True, 0)
                last = None
            state[b].used = clock

        # Another amp preset, with other blocks free: what is on stays on as long as there is room
        other = State(tuple(tidy(lib_body(r.choice(presets)[0]))))
        lib.jam_amps(ct.byref(other))
        few = lib.jam_free(ct.byref(other), 11) & r.choice([0xFFFF, 0b111, 0b10])
        on = {x.fav for x in state if x.on}
        lost = lib.jam_fill(ct.byref(other), few, state, ptrs, len(favs))
        now = {x.fav for x in state if x.on}
        assert now <= on and (lost in on - now if on - now else lost == 0) and len(now) == min(len(on), bin(few).count("1"))
        assert lib.tone_ok(ct.byref(other))


class Chain(ct.Structure):
    _fields_ = [("block", U8), ("lane", U8), ("fav", ct.c_uint16)]


def test_jam_chain(lib, presets):                    # the order the signal goes, for the screen
    r = random.Random(343)
    lib.jam_fill.restype, lib.jam_amps.restype = ct.c_uint16, None
    paths = set()
    for n in range(400):
        s = State(tuple(tidy(lib_body(r.choice(presets)[0]))))
        lib.jam_amps(ct.byref(s))
        free = lib.jam_free(ct.byref(s), -1)
        favs = [fav(*k, bool(r.randrange(2))) for k in r.sample(FAV_KINDS, r.randrange(0, 11))]
        for i, f in enumerate(favs):
            f.id = 10 + i
        ptrs = (ct.c_void_p * 10)(*[ct.addressof(f) for f in favs])
        state, out = (JamIn * 14)(), (Chain * 24)()
        lib.jam_fill(ct.byref(s), free, state, ptrs, len(favs))
        two, order, lanes = s.b[116], list(s.b[4:18]), s.b[102:116]
        chain = lambda hide=0: [(x.block, x.lane, x.fav) for x in out[:lib.jam_chain(ct.byref(s), state, hide, ptrs, len(favs), out)]]
        got = chain()
        paths.add(bool(two))
        assert sorted(f for _, _, f in got if f) == [f.id for f in favs]           # each once, loaded or not
        shown = [b for b, _, _ in got if b != 0xFF]
        assert shown == [b for b in order if b in shown] and {3, 4, 12, 13} <= set(shown)
        assert all(s.b[18 + b * 6] or b in (3, 4, 12, 13) or state[b].fav for b in shown)
        assert all(b in shown for b in range(12) if s.b[18 + b * 6])
        for b, lane, f in got:
            if f:
                assert lane == (0 if favs[f - 10].before else 3) and (b == 0xFF or state[b].fav == f)
            elif two:
                assert lane == lanes[b]
        if not two:
            assert [lane for _, lane, _ in got] == sorted(lane for _, lane, _ in got) and all(lane == 1 for b, lane, _ in got if b in (3, 4, 12, 13))
        assert chain(1 << 4 | 1 << 13) == [x for x in got if x[0] not in (4, 13)]
        # Out of its block it stays where it was
        cats = [f.model >> 3 for f in favs]
        once = [f for f in favs if cats.count(f.model >> 3) == 1 and f.model >> 3 != 4 and lib.jam_where(state, f.id) >= 0]
        if once:
            f = r.choice(once)
            b = lib.jam_where(state, f.id)
            state[b].fav = 0
            lib.jam_empty(ct.byref(s), b)
            side = 0 if f.before else 3
            line = lambda c: [x[2] or x[0] for x in c if x[1] == side]
            assert line(chain()) == line(got)
    assert paths == {True, False}


def test_jam_amps(lib, presets):
    lib.tone_amps_only.restype = lib.tone_ok.restype = ct.c_bool
    for body_, *_ in presets:
        s = State(tuple(tidy(lib_body(body_))))
        s.b[206] |= 1
        s.b[695] |= 1
        was = State(tuple(s.b))
        lib.jam_amps(ct.byref(s))
        assert lib.tone_amps_only(ct.byref(s)) and lib.tone_ok(ct.byref(s))
        assert list(s.b[202:206]) == [0, 127, 0, 127] and s.b[206] & 1 == 0 and s.b[206] & 2 == was.b[206] & 2 and s.b[695] == 0
        assert s.b[116:125] == was.b[116:125] and s.b[4:18] == was.b[4:18]
        for b in range(14):
            keeps = b not in HOLDS or (was.b[18 + b * 6] and lib.orl_category(b, was.b[19 + b * 6]) in (1, 4))
            assert (s.b[18 + b * 6:24 + b * 6] == was.b[18 + b * 6:24 + b * 6]) if keeps else s.b[18 + b * 6] == 0
        again = State(tuple(s.b))
        lib.jam_amps(ct.byref(again))
        assert bytes(again.b) == bytes(s.b)


def test_jam_pedals(lib):
    lib.jam_exp.restype = lib.jam_exp_blend.restype = lib.board_ok.restype = ct.c_bool
    state = (JamIn * 14)()
    state[7].fav = 5
    v = ct.c_uint8(200)
    ask = lambda e, at, b, i: (lib.jam_exp((JamExp * 2)(*e), (ct.c_int * 2)(*at), state, b, i, ct.byref(v)), v.value)
    none = JamExp()
    mix = JamExp(8, 5, 2, 10, 110)
    assert ask([mix, none], (0, 0), 7, 2) == (True, 10) and ask([mix, none], (127, 0), 7, 2) == (True, 110) and ask([mix, none], (64, 0), 7, 2)[1] == 60
    assert not ask([mix, none], (-1, 0), 7, 2)[0] and not ask([mix, none], (5, 5), 7, 1)[0] and not ask([mix, none], (5, 5), 8, 2)[0]
    back = JamExp(8, 5, 2, 127, 0)                                # the other way round
    assert [ask([none, back], (0, at), 7, 2)[1] for at in (0, 127)] == [127, 0]
    for job, blocks in ((9, [3]), (10, [4]), (11, [3, 4])):
        assert [b for b in range(14) if ask([JamExp(job, 0, 0, 0, 127), none], (9, 9), b, 0)[0]] == blocks
    assert not ask([JamExp(8, 0, 0, 0, 127), none], (9, 9), 8, 0)[0]      # no favourite is not one in an empty block
    assert lib.jam_exp_blend((JamExp * 2)(none, JamExp(12, 0, 0, 0, 127)), (ct.c_int * 2)(3, 99), ct.byref(v)) and v.value == 99
    assert not lib.jam_exp_blend((JamExp * 2)(mix, none), (ct.c_int * 2)(3, 99), ct.byref(v))

    b = Board()
    lib.board_default.restype = None
    favs = (Fav * 3)(*[fav(3, 2) for _ in range(3)])
    for i, f in enumerate(favs):
        f.id = 7 + i
    lib.board_default(ct.byref(b), favs, 3)
    assert [(x.job, x.fav) for x in b.sw] == [(0, 0)] * 3 + [(1, 7), (1, 8), (1, 9)] + [(0, 0)] * 2 + [(2, 0), (3, 0)] and not lib.board_ok(ct.byref(b))
    b.id = 1
    assert lib.board_ok(ct.byref(b))
    for bad in (JamExp(5), JamExp(7), JamExp(13), JamExp(8, 1, 9), JamExp(8, 1, 0, 128), JamExp(8, 1, 0, 0, 255)):
        b.exp[1] = bad
        assert not lib.board_ok(ct.byref(b))
    b.exp[1], b.sw[4].job = JamExp(4), 6
    assert not lib.board_ok(ct.byref(b))


def test_jam_cost(lib, presets):
    t = Tone()
    s = State(tuple(tidy(lib_body(presets[0][0]))))
    for b in range(14):
        s.b[18 + b * 6] = 0
    cost = lambda: lib.jam_cost(ct.byref(s), ct.byref(t))
    assert cost() == 30
    s.b[18 + 3 * 6], s.b[19 + 3 * 6] = 1, 0
    assert cost() == 30                                          # no capture in it
    t.asset[0].a.present = True
    assert cost() == 339
    s.b[18 + 4 * 6], s.b[19 + 4 * 6] = 1, 3
    s.b[18 + 12 * 6], s.b[19 + 12 * 6] = 1, 0
    s.b[18 + 13 * 6], s.b[19 + 13 * 6] = 1, 2
    assert cost() == 339 + 44 + 60 + 60
    t.asset[2].a.present, t.asset[2].a.len = True, 4096          # a long IR has Cab 2's memory
    assert cost() == 339 + 44 + 105
    s.b[18 + 12 * 6] = s.b[18 + 13 * 6] = 0
    was = cost()
    for (cat, sub), want in {(10, 4): 101, (9, 1): 30, (15, 1): 200, (4, 6): 30, (3, 2): 10}.items():
        lib.jam_put(ct.byref(s), 7, ct.byref(fav(cat, sub)), True)
        assert cost() == was + want
    lib.jam_put(ct.byref(s), 7, ct.byref(Fav(b"t", 11)), True)
    assert cost() == was + 50
    lib.jam_put(ct.byref(s), 7, ct.byref(fav(10, 4)), False)
    assert cost() == was


def test_favorite_from_a_sound(lib, presets):                    # what jam_put puts in comes out the same
    lib.fav_take.restype = lib.fav_start.restype = lib.fav_ok.restype = ct.c_bool
    r = random.Random(5)
    for n in range(600):
        s = chain_state(r, presets[n % len(presets)][0], n % 2)
        for b in HOLDS:
            lib.jam_empty(ct.byref(s), b)
        s.b[18 + 3 * 6] = 1
        if n % 2:                                                # one amp in each path
            s.b[102 + 3], s.b[102 + 4] = 1, 2
        cat, sub = r.choice(FAV_KINDS)
        f = fav(cat, sub, r.random() < 0.5)
        f.name = b""
        f.vol, f.div = r.choice((0, 80)), r.randrange(7)
        own = lib.fav_own(ct.byref(f))
        if own == 35:
            f.own[:] = [r.randrange(128) for _ in range(31)] + [r.randrange(64) | 64] + [r.randrange(1, 60), 100, 64 | r.randrange(16)]
        elif own:
            f.own[:own] = [r.randrange(128) for _ in range(own)]
        block = r.choice(HOLDS)
        lib.jam_put(ct.byref(s), block, ct.byref(f), True)
        got = Fav()
        assert lib.fav_take(ct.byref(got), ct.byref(s), block)
        wet = 202 + 2 * (cat == 10)                                  # and what the sound has for all of its kind
        assert list(got.wide) == ([s.b[wet], 127 - s.b[wet + 1], s.b[266] if cat == 9 else s.b[197] & 3 if sub == 7 else 0] if cat in (9, 10)
                                  else [s.b[267] if cat == 12 and sub < 2 else 0, 0, 0])
        got.wide = f.wide
        assert bytes(got) == bytes(f), (cat, sub, block, n % 2)
    assert not any(lib.fav_take(ct.byref(Fav()), ct.byref(s), b) for b in (-1, 3, 4, 12, 13, 14))
    s.b[18], s.b[19] = 1, 1 << 3                                 # a gate goes with the amps
    assert not lib.fav_take(ct.byref(Fav()), ct.byref(s), 0)


def test_new_favorite(lib):
    lib.fav_take.restype = lib.fav_start.restype = lib.fav_ok.restype = ct.c_bool
    js = json.loads((ROOT / "web/effects.js").read_text(encoding="utf-8").split("EFFECTS = ")[1].rstrip().rstrip(";"))
    made = 0
    for cat in range(34):
        for sub in range(12):
            f = Fav()
            if not lib.fav_start(ct.byref(f), cat, sub):
                continue
            made += 1
            f.id = 1
            _, short, params = js[str(cat)][1][sub]
            assert lib.fav_ok(ct.byref(f)) and f.name.decode() == short[:23] and list(f.p) == [d for _, d in params]
            assert f.model == (11 if (cat, sub) == (9, 8) else cat << 3 | sub)
            assert f.before == (cat in (2, 3, 5, 8, 11, 13, 14))
    assert made > 70
    assert not any(lib.fav_start(ct.byref(Fav()), c, m) for c, m in ((0, 0), (1, 0), (32, 0), (9, 9)))


class Ctl(ct.Structure):
    _fields_ = [("field", U8), ("page", U8), ("lo", U8), ("n", U8), ("mid", ct.c_bool), ("shared", ct.c_bool), ("name", ct.c_char * 12)]


def controls(lib, st, block, more=True):
    out = (Ctl * 40)()
    n = lib.ctl_list(ct.byref(st), block, more, out)
    assert n < 40
    return list(out[:n])


def ctl_lib(lib):
    for f in ("ctl_set", "fav_start", "fav_ok", "fav_take", "tone_ok"):
        getattr(lib, f).restype = ct.c_bool
    lib.ctl_get.restype = U8
    lib.ctl_page_name.restype = lib.ctl_exp_name.restype = ct.c_char_p
    lib.ctl_list.argtypes = [ct.c_void_p, ct.c_int, ct.c_bool, ct.c_void_p]
    lib.ctl_set.argtypes = [ct.c_void_p, ct.c_int, ct.c_int, U8]
    lib.ctl_get.argtypes = [ct.c_void_p, ct.c_int, ct.c_int]
    lib.ctl_text.argtypes = [ct.c_void_p, ct.c_int, ct.c_int, U8, ct.c_char_p, ct.c_size_t]
    return lib


def test_every_control(lib):
    """All an effect can be set to, in every type: listed, set, read back, said, and kept in a favourite."""
    ctl_lib(lib)
    seen = {}
    for cat in range(1, 16):
        for sub in range(9):
            f = Fav()
            if not lib.fav_start(ct.byref(f), cat, sub):
                continue
            f.id = 1
            s = State()
            lib.fav_state(ct.byref(s), ct.byref(f))
            assert lib.tone_ok(ct.byref(s)), (cat, sub)
            assert lib.tone_ok(ct.byref(s))
            if cat == 4:                                         # a slope without a cut isn't kept
                assert lib.ctl_set(ct.byref(s), 0, 20, 30) and lib.ctl_set(ct.byref(s), 0, 21, 90)
            ctls = controls(lib, s, 0)
            seen[cat, sub] = names = [c_.name.decode() for c_ in ctls]
            assert len({c_.field for c_ in ctls}) == len(ctls) and len({(c_.page, c_.name) for c_ in ctls if c_.name != b"Slope"}) + 2 * (cat == 4) == len(ctls), names
            assert all(sum(x.page == p for x in ctls) <= 11 for p in range(4)) and all(lib.ctl_page_name(ct.byref(s), 0, x.page) for x in ctls)
            for c_ in ctls:
                was = lib.ctl_get(ct.byref(s), 0, c_.field)
                texts = set()
                for v in range(c_.lo, c_.n or 128):
                    x = State.from_buffer_copy(s)
                    if 72 <= c_.field < 76 and v > 95:           # up to 2 x Time
                        continue
                    assert lib.ctl_set(ct.byref(x), 0, c_.field, v) and lib.ctl_get(ct.byref(x), 0, c_.field) == v, (cat, sub, c_.name, v)
                    t = ct.create_string_buffer(24)
                    lib.ctl_text(ct.byref(x), 0, c_.field, v, t, 24)
                    assert t.value and b"?" not in t.value, (cat, sub, c_.name, v)
                    texts.add(t.value)
                    assert lib.tone_ok(ct.byref(x))
                    if not c_.shared and v % 9 == 0:
                        g, back = Fav.from_buffer_copy(f), State()
                        lib.fav_update(ct.byref(g), ct.byref(x))
                        assert lib.fav_ok(ct.byref(g)) and (g.name, g.id, g.before) == (f.name, 1, f.before)
                        lib.fav_state(ct.byref(back), ct.byref(g))
                        assert lib.ctl_get(ct.byref(back), 0, c_.field) == v, (cat, sub, c_.name, v)
                    lib.orl_eq_tidy(ct.byref(x))
                    assert lib.ctl_get(ct.byref(x), 0, c_.field) == v, ("tidy", cat, sub, c_.name, v)
                assert len(texts) == c_.n or (not c_.n and len(texts) > 2) or (cat, sub, c_.field) == (15, 7, 3), (cat, sub, c_.name, texts)
                assert c_.lo <= was < (c_.n or 128)
                assert not c_.n or not lib.ctl_set(ct.byref(s), 0, c_.field, c_.n)
    assert "Shape" in seen[7, 3] and "Shape" in seen[7, 4] and "Attack" in seen[7, 6] and "Interval" in seen[10, 7] and "Motion" in seen[12, 0]
    assert seen[9, 8][:9] == ["Time", "Fdbk", "Mix", "Mod", "Speed", "Satur.", "Spacing", "Sync", "Output"]
    assert len(seen[4, 5]) == 10 + 1 + 5 and len(seen[4, 6]) == 30 + 1 + 3 + 5 and {"Level 1", "Time 4", "Pan 2", "Fdbk 3"} <= set(seen[9, 6])
    s = State()                                                  # the mixer, only with two paths; no names for what isn't there
    assert controls(lib, s, 14) == [] and not lib.ctl_set(ct.byref(s), 14, 88, 5) and not lib.ctl_set(ct.byref(s), 3, 9, 5)
    s.b[116] = 1
    assert [x.name for x in controls(lib, s, 14)] == [b"Blend", b"Level A", b"Level B", b"Pan A", b"Pan B", b"Phase B"]
    assert lib.ctl_set(ct.byref(s), 14, 88, 5) and s.b[116 + 8] == 5
    assert [lib.ctl_exp_name(7 << 3 | 3, i) for i in range(9)] == [b"Rate", b"Depth", b"Mix", b"Spread", b"Shape", None, None, None, b"Output"]
    assert lib.ctl_exp_name(11, 7) is None and lib.ctl_exp_name(11, 5) == b"Speed"


def test_controls_on_the_web_page(lib, tmp_path):
    """web/presets.js has the same fields as rig_ctl.c, and the touchscreen all the further settings that the page has."""
    ctl_lib(lib)
    r, cases = random.Random(5), []
    for n in range(600):
        s, block = State(), r.choice([0, 1, 2, 5, 6, 7, 8, 9, 10, 11])
        f, other = Fav(), Fav()
        while not lib.fav_start(ct.byref(f), r.choice([2, 3, 4, 4, 4, 6, 7, 8, 9, 9, 10, 12, 13, 15]), r.randrange(9)):
            pass
        lib.fav_start(ct.byref(other), *r.choice([(9, 6), (9, 0), (10, 2), (4, 5), (4, 6)]))
        lib.fav_state(ct.byref(s), ct.byref(other))              # in block 0
        if block == 0:
            block = 1
        lib.jam_put(ct.byref(s), block, ct.byref(f), True)
        s.b[207] = 3
        s.b[116] = r.randrange(2)
        mix = bool(s.b[116]) and r.random() < 0.1
        lib.orl_eq_tidy(ct.byref(s))
        before = bytes(s.b)
        b = 14 if mix else block
        todo = []
        for c_ in r.sample(controls(lib, s, b), min(4, len(controls(lib, s, b)))):
            v = r.randrange(c_.lo, c_.n or (96 if 72 <= c_.field < 76 else 128))
            assert lib.ctl_set(ct.byref(s), b, c_.field, v)
            todo.append([c_.field, v])
        lib.orl_eq_tidy(ct.byref(s))
        cases.append([before.hex(), b, todo, bytes(s.b).hex()])
    lib.ctl_sweeps.restype = ct.c_bool
    sweeps = []                                                  # what an expression pedal can move, in every type: web/moves.js offers just that
    for cat in range(1, 16):
        for sub in range(9 if cat == 9 else 3 if cat == 1 else 8):
            for div, ext in ((0, 0), (1, 6)):
                s = State()
                for b in range(14):
                    s.b[4 + b] = b
                    s.b[18 + b * 6:18 + b * 6 + 6] = (U8 * 6)(1, 0 if b in (3, 4, 12, 13) else 4 << 3, 50, 50, 50, 50)
                s.b[18 + 7 * 6 + 1] = 11 if (cat, sub) == (9, 8) else cat << 3 | sub
                if lib.fx_model_name(cat, sub) in (None, b"?") and sub != 8:
                    continue
                s.b[252 + 7], s.b[711 + 7 * 4] = div, ext
                s.b[116], s.b[117] = 1, div
                if cat == 4 and sub == 6 and div:
                    assert lib.ctl_set(ct.byref(s), 7, 26, 1)    # five bands
                sweeps += [[bytes(s.b).hex(), b, [f for f in range(90) if lib.ctl_sweeps(ct.byref(s), b, f)]] for b in (3, 7, 12, 14)]
    assert len(sweeps) > 700
    further = {f"{cat}/{sub}": sum(lib.ctl_exp_name(cat << 3 | sub if (cat, sub) != (9, 8) else 11, i) is not None for i in range(4, 8))
               for cat in range(1, 16) for sub in range(9) if sub < 8 or cat == 9}
    texts = {}                                                   # what every value of the main settings says
    for cat in [*range(1, 16), 32, 33]:
        for sub in range({1: 3, 9: 9, 32: 17, 33: 3}.get(cat, 8)):       # 1/3 is the Twin Echo
            s, b = State(), {32: 3, 33: 12}.get(cat, 0)
            s.b[18 + b * 6:18 + b * 6 + 6] = (U8 * 6)(1, sub if cat > 15 else 11 if (cat, sub) == (9, 8) else cat << 3 | sub, 64, 64, 64, 64)
            for c_ in controls(lib, s, b):
                if 1 <= c_.field <= 4:
                    t = ct.create_string_buffer(24)
                    texts[f"{cat}/{sub}/{c_.field - 1}"] = [(lib.ctl_text(ct.byref(s), b, c_.field, v, t, 24), t.value.decode())[1] for v in range(128)]
    assert len(texts) > 280
    (tmp_path / "cases.json").write_text(json.dumps([cases, further, list(texts), sweeps]))
    (tmp_path / "run.js").write_text("""
const fs = require('fs'), vm = require('vm'), web = process.argv[2] + '/';
const any = () => new Proxy(function () {}, {get: (t, k) => k === Symbol.toPrimitive ? () => '' : any(), apply: any, set: () => true});
const ctx = vm.createContext({document: any(), window: any(), localStorage: {getItem: () => null}, setTimeout: () => 0, setInterval: () => 0, addEventListener() {}, console,
  now: {pedal: '1.4.14'}, song: () => undefined, h: any(), $: any(), lib: {}, structuredClone});
vm.runInContext("'use strict';" + ['effects', 'editor', 'extras', 'dyneq', 'presets', 'moves'].map(f => fs.readFileSync(web + f + '.js', 'utf8')).join(String.fromCharCode(10)) + `
globalThis.run = ([cases, exp, texts, sweeps]) => {
  for (const [before, b, fields] of sweeps) {
    ed = {st: spreadEqs(unhex(before)), a: ['x', 'x', 'x', 'x'], exp: [0, 0], mv: []};
    const got = controlsIn(b).map(c => c.field).sort((x, y) => x - y).join();
    if (got !== fields.join()) return 'block ' + b + ', model ' + fx(b)[1] + ': ' + got + ' on the page, ' + fields;
  }
  for (const [before, b, todo, after] of cases) {
    const st = spreadEqs(unhex(before));
    for (const [field, v] of todo) ctlSet(st, b, field, v);
    const got = hex(tidyEqs(st));
    if (got !== after) return 'block ' + b + ' ' + JSON.stringify(todo) + ' at ' + [...unhex(got)].map((x, i) => x === unhex(after)[i] ? '' : i + ':' + x + '/' + unhex(after)[i]).filter(Boolean).join(' ');
  }
  for (const k in exp) {
    const [cat, sub] = k.split('/').map(Number), has = further(0, typeOf(cat, sub)).filter(x => x && !Array.isArray(x[2])).length;
    if (EFFECTS[cat]?.[1][sub] && has !== exp[k]) return k + ': ' + has + ' on the page, ' + exp[k] + ' on the touchscreen';
  }
  const says = {};
  for (const k of texts) {
    const [cat, sub, i] = k.split('/').map(Number);
    says[k] = [...Array(128).keys()].map(v => cat > 15 ? ampSays(cat === 33, sub, i, v) : meaningOf(cat, sub, i, v));
  }
  return JSON.stringify(says);
}`, ctx);
console.log(ctx.run(JSON.parse(fs.readFileSync(process.argv[3], 'utf8'))));
""", encoding="utf-8")
    out = subprocess.run(["node", tmp_path / "run.js", ROOT / "web", tmp_path / "cases.json"], capture_output=True, text=True, encoding="utf-8")
    assert out.stdout.startswith("{"), out.stdout + out.stderr[-1500:]
    short = {"Std (0)": "Std", "-12 (-1 oct)": "-1 oct", "Nat Minor": "Minor", "Harm Minor": "Harm min", "Mixolydian": "Mixolyd", "Pent Minor": "Penta", "50% (dual)": "50%"}

    def number(t):                                               # in ms, Hz and so on, and how fine it is
        m = re.fullmatch(r"[±+]?(-?\d+)(\.\d+)? ?(.*)", t)
        if not m:
            return None
        unit = {"s": ("ms", 1000), "kHz": ("Hz", 1000), "cents": ("cent", 1)}.get(m[3], (m[3], 1))
        return unit[0], float(m[1] + (m[2] or "")) * unit[1], 10.0 ** -max(len(m[2] or ".") - 1, 0) * unit[1]
    for k, page in json.loads(out.stdout).items():
        for v, (a, b) in enumerate(zip(texts[k], page)):
            b = short.get(b, b)
            x, y = number(a), number(b)
            assert a == b or (x and y and x[0] == y[0] and abs(x[1] - y[1]) <= max(x[2], y[2]) * 1.01), (k, v, a, b)
    # Those that have a unit of their own say it
    at = lambda k, v: texts[k][v]
    assert [at("8/5/0", v) for v in (0, 11, 21, 127)] == ["Std", "-1 (Eb)", "-2 (D)", "-1 oct"] and at("8/4/0", 127) == "+12.0 st"
    assert (at("2/1/0", 127), at("2/1/1", 0), at("2/1/1", 127), at("2/1/2", 0), at("2/6/1", 0), at("2/2/2", 0), at("2/0/0", 127)) == ("-50 dB", "1.5:1", "Limiter", "0.3 ms", "4:1", "Stock", "+30 dB")
    assert (at("1/0/0", 0), at("1/0/0", 127), at("1/2/1", 127), at("1/0/3", 0)) == ("-80 dB", "-20 dB", "Limiter", "Mute")
    assert (at("4/0/0", 0), at("4/0/0", 64), at("4/0/0", 127), at("4/0/3", 127)) == ("-12.0 dB", "0.0 dB", "+8.0 dB", "+6.0 dB")
    assert (at("32/0/0", 64), at("32/0/0", 127), at("32/0/1", 0), at("32/0/3", 80), at("33/1/0", 0), at("33/1/1", 126)) == ("0.0 dB", "+12.0 dB", "Mute", "5.00 ms", "Off", "Off")


def test_pedal_words(lib):
    """What a pedal moves, as the stage view's square says it: a name and a range for all that can be swept."""
    ctl_lib(lib)
    lib.ctl_sweeps.restype = ct.c_bool
    lib.ctl_name.argtypes = [ct.c_void_p, ct.c_int, ct.c_int, ct.c_char_p, ct.c_size_t]
    lib.ctl_range.argtypes = [ct.c_void_p, ct.c_int, ct.c_int, U8, U8, ct.c_char_p, ct.c_size_t]
    st, out = State(), ct.create_string_buffer(40)
    name = lambda b, f: (lib.ctl_name(ct.byref(st), b, f, out, 20), out.value.decode())[1]
    span = lambda b, f, lo, hi: (lib.ctl_range(ct.byref(st), b, f, lo, hi, out, 28), out.value.decode())[1]
    st.b[116] = st.b[117] = 1
    most = 0
    for cat in range(1, 16):
        for sub in range(9 if cat == 9 else 8):
            if sub < 8 and lib.fx_model_name(cat, sub) in (None, b"?"):
                continue
            st.b[18:24] = (U8 * 6)(1, 11 if (cat, sub) == (9, 8) else cat << 3 | sub, 50, 50, 50, 50)
            fields = [f for f in range(90) if lib.ctl_sweeps(ct.byref(st), 0, f)]
            names = [name(0, f) for f in fields]
            assert "?" not in names and len(set(names)) == len(names), (cat, sub, names)
            for f in fields:
                for lo, hi in ((0, 127), (127, 0), (40, 90), (64, 64)):
                    s = span(0, f, lo, hi)
                    most = max(most, len(s))
                    assert s and "?" not in s and (lo != hi or (" to " not in s)), (cat, sub, f, s)
    assert most < 27
    assert [name(14, f) for f in (82, 83, 86, 88)] == ["Split at", "Level A", "Pan B", "Blend"] and name(3, 1) == "Input"
    st.b[18:24] = (U8 * 6)(1, 11, 50, 50, 50, 50)                # the Twin Echo
    assert (name(0, 2), span(0, 2, 25, 108), span(0, 3, 48, 38), span(0, 3, 38, 38)) == ("Fdbk", "20-85%", "38-30%", "30%")
    assert span(0, 1, 0, 40) == "20-302 ms" and span(0, 1, 0, 127) == "20 ms-2.00 s" and span(0, 9, 40, 80) == "-6.9 to +3.0 dB" and span(0, 11, 0, 60) == "Off to 127 Hz"
    st.b[18:24] = (U8 * 6)(1, 4 << 3 | 5, 64, 64, 64, 64)        # a graphic EQ
    assert (name(0, 33), name(0, 33 + 15), name(0, 62)) == ("31 Hz", "1.0kHz", "Level") and span(0, 33, 64, 127) == "0.0 to +12.0 dB"
    st.b[18:24] = (U8 * 6)(1, 15 << 3, 64, 64, 64, 64)           # a Dynamic EQ
    assert (name(0, 32 + 8 + 4), span(0, 32 + 8 + 4, 0, 127), span(0, 32 + 3, 0, 64), span(0, 32 + 5, 0, 127)) == ("Band 2 thresh", "-60.0 to 0.0 dB", "-24.0 to 0.0 dB", "0.5-100 ms")


def test_sitar(lib):
    """The String Resonator with its chord at Sitar: other knobs, set to the sound that was picked, and a key."""
    ctl_lib(lib)
    f = Fav()
    assert lib.fav_start(ct.byref(f), 15, 5)
    s = State()
    lib.fav_state(ct.byref(s), ct.byref(f))
    names = lambda: [c_.name.decode() for c_ in controls(lib, s, 0)][:6]
    knobs = lambda: [lib.ctl_get(ct.byref(s), 0, i) for i in range(1, 5)]
    usual = knobs()
    assert names()[:5] == ["Decay", "Root", "Damp", "Mix", "Chord"] and "Key" not in names()
    assert not lib.ctl_set(ct.byref(s), 0, 6, 2) and not lib.ctl_set(ct.byref(s), 0, 5, 7)
    assert lib.ctl_set(ct.byref(s), 0, 5, 6)
    assert names() == ["Buzz", "Strings", "Tone", "Mix", "Chord", "Key"] and knobs() == [64, 0, 64, 127]
    assert lib.ctl_set(ct.byref(s), 0, 6, 2) and lib.ctl_set(ct.byref(s), 0, 1, 40)
    assert lib.ctl_set(ct.byref(s), 0, 5, 6) and knobs()[0] == 40           # chosen again: the knobs stay
    out = ct.create_string_buffer(24)
    lib.ctl_text(ct.byref(s), 0, 2, 64, out, 24)
    assert out.value == b"50%"
    assert lib.tone_ok(ct.byref(s)) and lib.ctl_get(ct.byref(s), 0, 6) == 2
    assert lib.ctl_set(ct.byref(s), 0, 5, 0) and knobs() == usual


def test_pickup(lib):
    """The Pickup, Acoustic Sim type 6: the pickup that is played, the one it becomes, and room for more than one."""
    ctl_lib(lib)
    f = Fav()
    assert lib.fav_start(ct.byref(f), 11, 6)
    s = State()
    lib.fav_state(ct.byref(s), ct.byref(f))
    assert [c_.name.decode() for c_ in controls(lib, s, 0)][:6] == ["Amount", "Peak", "Body", "Level", "Yours", "Becomes"]
    assert [lib.ctl_get(ct.byref(s), 0, i) for i in range(1, 7)] == [127, 64, 64, 64, 0, 0]
    out = ct.create_string_buffer(24)

    def text(field, v):
        lib.ctl_text(ct.byref(s), 0, field, v, out, 24)
        return out.value.decode()
    yours, becomes = ([text(field, v) for v in range(16)] for field in (5, 6))
    assert yours[0] == "S-Type" and becomes[0] == "Soapbar" and len(set(yours)) == 16
    assert becomes == yours[5:] + yours[:5]              # as the pedal counts them: (ext[1] + 5) & 15
    assert (text(2, 0), text(2, 64), text(3, 80), text(4, 127)) == ("-6.0 dB", "0.0 dB", "+3.0 dB", "+12.0 dB")
    assert lib.ctl_set(ct.byref(s), 0, 6, 15) and not lib.ctl_set(ct.byref(s), 0, 6, 16)
    assert lib.tone_ok(ct.byref(s))
    s.b[18 + 6 + 1], s.b[18 + 12 + 1] = 11 << 3 | 6, 11 << 3                # another Pickup, and an acoustic body
    assert lib.tone_ok(ct.byref(s))
    s.b[18 + 30 + 1] = 11 << 3 | 1                       # but one body is all the pedal has memory for
    assert not lib.tone_ok(ct.byref(s))
