"""Phase 0 tests against the real pedal. Close OpenRig first.

  probe.py info      firmware version, installed or RAM, auto-save, presets   (reads only)
  probe.py backup    read all 16 slots and their captures into backups/       (reads only)
  probe.py roundtrip copy every preset to an empty slot, read it back and compare
  probe.py stress    load 30 songs x 6 parts into slots 6-15 at full speed, count audio dropouts
"""
from __future__ import annotations

import argparse
import datetime
import json
import math
import pathlib
import struct
import sys
import time

import codec as c
from pedal import Pedal, PedalError

HERE = pathlib.Path(__file__).parent
BACKUPS = HERE / "backups"
TESTED_FW = ((1, 3, 60), (1, 3, 68), (1, 3, 73), (1, 3, 75), (1, 3, 81), (1, 3, 83), (1, 4, 1), (1, 4, 2), (1, 4, 4), (1, 4, 5), (1, 4, 7), (1, 4, 8), (1, 4, 9), (1, 4, 11), (1, 4, 12), (1, 4, 14), (1, 4, 16), (1, 4, 17), (1, 4, 18), (1, 4, 19))


def preset_names(p: Pedal) -> list[str]:
    body = p.request(c.msg(0x2A), 0x66)[5:-1]
    out, i = [], 2
    for _ in range(body[1]):
        n = body[i + 1]
        out.append(body[i + 2:i + 2 + n].decode("ascii", "replace") if body[i] & 1 else "")
        i += 2 + n
    return out


def cmd_info(_args) -> int:
    with Pedal() as p:
        g = p.ping()
        a = p.request(c.msg(0x22), 0x62)
        known = ", ".join(".".join(map(str, f)) for f in TESTED_FW)
        print(f"Firmware        {'.'.join(map(str, g.fw))}"
              f"{'' if g.fw in TESTED_FW else f'   (tools were written for {known})'}")
        print(f"Running from    {'flash (installed)' if g.from_flash else 'RAM (gone at power-off)'}")
        print(f"Installed flag  {p.hello[-2]}")
        print(f"Auto-save       {'ON' if a[5] else 'off'}")
        print(f"CPU             {g.cpu}%")
        print(f"Playing slot    {g.active + 1}")
        for s, n in enumerate(preset_names(p)):
            if s in g.filled:
                print(f"  {s + 1:2}  {n}")
            else:
                print(f"  {s + 1:2}  (empty)")
    return 0


def read_all(p: Pedal) -> dict[int, tuple[c.SlotState, dict[int, c.Asset], bytes]]:
    out = {}
    for s in range(c.SLOTS):
        st = p.read_state(s)
        if st is not None:
            out[s] = (st, p.read_assets(s), p.type_memory(s))
    return out


def cmd_backup(_args) -> int:
    with Pedal() as p:
        t = time.perf_counter()
        g, names = p.ping(), preset_names(p)
        slots = read_all(p)
        took = time.perf_counter() - t
    doc = {"firmware": list(g.fw), "from_flash": g.from_flash, "active": g.active, "slots": {
        str(s): {"name": names[s],
                 "state": {k: v.hex() for k, v in st.parts.items()},
                 "assets": {c.KINDS[k]: {"name": a.name.decode("ascii", "replace"),
                                         "scale": a.scale.hex(), "data": a.data.hex()}
                            for k, a in assets.items()},
                 "type_memory": tm.hex()}
        for s, (st, assets, tm) in slots.items()}}
    BACKUPS.mkdir(exist_ok=True)
    path = BACKUPS / f"pedal-{datetime.datetime.now():%Y%m%d-%H%M%S}.json"
    path.write_text(json.dumps(doc, indent=1), encoding="utf-8")
    for s, (st, assets, tm) in slots.items():
        what = ", ".join(f"{c.KINDS[k]} '{a.name.decode('ascii', 'replace')}'"
                         f"{' (long)' if a.long_ir else ''}" for k, a in assets.items())
        print(f"  {s + 1:2}  {names[s]}: {what or 'no captures'}; type memory {len(tm)} bytes")
    print(f"{len(slots)} presets read in {took:.1f} s, every block checksummed -> {path}")
    return 0


def fancy(st: c.SlotState) -> c.SlotState:
    """Non-default values in the settings most presets leave alone."""
    eq = bytes(v for b in range(10) for v in (10 + b * 11, 40 + b * 5, 30 + b)) + bytes([70, 0x41])  # 0x40 = valid, always set by the pedal
    tap = lambda k: bytes(v for t in range(4) for v in (t, 20 + t * 9 + k, 50, 30 + t * 20, 90 - t))
    div = bytearray(c.BLOCKS)
    div[7] = 3
    return st.replace(eq_ext=eq, eq_cut=bytes([12, 110]), fx_tone=bytes([20, 100, 25, 95, 1]),
                      mtap=bytes([7, 0]) + tap(0) + bytes([0x7F, 0]) + tap(5),
                      tempo_div=bytes(div),
                      split=bytes([1, 1, 50, 90, 80, 20, 100, 0, 70]),
                      mics=bytes([1, 30, 1, 40, 2, 50, 2, 60, 70, 1, 25, 0] * 2))


def newer(st: c.SlotState, fw: tuple[int, int, int]) -> c.SlotState:
    """1.3.68: every new per-preset setting away from its default (a slot that isn't playing);
    1.3.73: also a Shimmer Plate on +1 oct & +5th, and two Dynamic EQ blocks with bands of their own;
    1.3.81: also two band EQ blocks with bands of their own."""
    x = st.with_extras().replace(
        dyneq=bytes(20 + i for i in range(32)),
        nam_cal=bytes([0x05, 2, 14, 1, 82, 1, 112, 1, 112]),        # NAM 1: Input Cal +3 dB, Output Norm -3 dB
        eq_cuts=bytes([2, 30, 100, 5, 10, 0, 90, 0, 0x7F, 0, 127, 0]),   # own cuts on Drive and Filter
        dly_duck=bytes([40]), frz_motion=bytes([90]))
    if fw < (1, 3, 73):
        return x
    rev = x.block(8)
    x = x.with_block(8, bytes([1, 10 << 3 | 7]) + rev[2:])                         # Reverb: Shimmer Plate
    for b in (6, 11):                                                              # Mod 1 and Mod 2: Dynamic EQ
        x = x.with_block(b, bytes([1, 15 << 3, 64, 64, 64, 64]))
    own = b"".join(bytes([b]) + bytes((30 + b + i) & 0x7F for i in range(32)) for b in (6, 11))
    if fw < (1, 3, 77):
        return x.with_73().replace(rev_ext=b"\x02", dyneq_blocks=b"\x02" + own)
    for b in (2, 5):                                                               # Drive and EQ: Param EQ
        x = x.with_block(b, bytes([1, 4 << 3 | 6, 64, 64, 64, 64]))
    eqs = b"".join(bytes([b]) + bytes((40 + b + i) & 0x7F for i in range(31)) + b"\x47" for b in (2, 5))
    return x.with_81().replace(rev_ext=b"\x02", dyneq_blocks=b"\x02" + own, eq_blocks=b"\x02" + eqs)


def check_controller_reset(p: Pedal, slot: int, st: c.SlotState, fw: tuple[int, int, int]) -> bool:
    """Write `st` over what the slot holds the way the controller does (orl_slot_write): the 1.3.60
    messages (3.9: with ducking, motion and the interval in 0x3F), an empty slot's Dynamic EQ and NAM
    calibration, then clear each EQ cut 0x5C reports."""
    t = time.perf_counter()
    x = st.without_extras()
    x = x.with_81() if fw >= (1, 3, 77) else x.with_73() if fw >= (1, 3, 73) else x
    for m, ack in x.write_messages(slot)[:9]:
        p.request(m, ack)
    n = c.EXTRAS_NEUTRAL
    p.request(c.msg(0x57, bytes([slot]) + n["dyneq"]), 0x4C, match=lambda m: m[5] == slot)
    p.request(c.msg(0x59, bytes([slot]) + n["nam_cal"]), 0x4D, match=lambda m: m[5] == slot)
    r = p.request(c.msg(0x5C, bytes([slot])), 0x4E, match=lambda m: m[5] == slot)
    for b in r[6:18:4]:
        if b not in (0x7F, 5):
            p.request(c.clear_eq_cut(slot, b), 0x4E, match=lambda m: m[5] == slot)
    ms = (time.perf_counter() - t) * 1000
    got = p.read_state(slot)
    bad = x.with_extras().differences(got) if got else ["everything: slot is empty"]
    print(f"  {'ok  ' if not bad else 'DIFF'} {'the controller\'s reset':34} {ms:6.0f} ms  {', '.join(bad)}")
    return not bad


def synth_ir(kind: int, n: int) -> c.Asset:
    pcm = [int(20000 * math.exp(-i / 60) * math.cos(i * (0.2 + kind / 10))) for i in range(n)]
    return c.Asset(kind, f"probe ir {kind} {n}".encode(), struct.pack("<f", 1 / 32768),
                   struct.pack(f"<{n}h", *pcm))


def check(p: Pedal, slot: int, label: str, st: c.SlotState, assets: dict[int, c.Asset]) -> bool:
    t = time.perf_counter()
    p.write_preset(slot, st, assets)
    ms = (time.perf_counter() - t) * 1000
    got, ga = p.read_state(slot), p.read_assets(slot)
    bad = st.differences(got) if got else ["everything: slot is empty"]
    bad += [c.KINDS[k] for k in range(4) if (k in assets) != (k in ga)
            or (k in assets and not assets[k].same(ga[k]))]
    print(f"  {'ok  ' if not bad else 'DIFF'} {label:34} {ms:6.0f} ms  {', '.join(bad)}")
    return not bad


def cmd_roundtrip(_args) -> int:
    with Pedal(c.SLOT) as p:
        g = p.ping()
        if g.from_flash:
            raise PedalError("firmware is installed: export an OpenRig full backup first, "
                             "then remove this check")
        empty = [s for s in range(c.SLOTS) if s not in g.filled]
        before, live = read_all(p), p.live_state()
        # Once written, a slot can't be emptied again without a flash command, so reuse ours.
        spare = args_slot(_args, empty)
        src = {s: v for s, v in before.items() if s != spare}
        ok = True
        print(f"Writing to spare slot {spare + 1}; slot {g.active + 1} keeps playing")
        for s, (st, assets, _) in src.items():
            if 0 in assets:
                ok &= check(p, spare, f"copy of slot {s + 1}", st, assets)
        st, assets, _ = src[g.active]
        amp = {0: assets[0]}
        ok &= check(p, spare, "unusual settings", fancy(st), amp)
        if g.fw >= (1, 3, 61):
            ok &= check(p, spare, "1.3.68+ settings", newer(fancy(st), g.fw), amp)
            ok &= check_controller_reset(p, spare, st, g.fw)
        ok &= check(p, spare, "two IRs", st, {**amp, 2: synth_ir(2, 1024), 3: synth_ir(3, 1024)})
        ok &= check(p, spare, "long IR (replaces the two)", st, {**amp, 2: synth_ir(2, 2048)})
        ok &= check(p, spare, "back to a plain preset", st, amp)
        after = read_all(p)
        for s in src:
            a, b = before[s], after.get(s)
            if b is None or a[0].parts != b[0].parts or a[1] != b[1] or a[2] != b[2]:
                ok = False
                print(f"  DIFF slot {s + 1} changed, and should not have")
        if p.live_state() != live:
            ok = False
            print("  DIFF the playing sound changed")
        print("PASS: all copies identical, other slots and the playing sound untouched"
              if ok else "FAIL")
    return 0 if ok else 1


def cmd_stress(args) -> int:
    slots = [s - 1 for s in args.slots]
    with Pedal(c.SLOT) as p:
        g = p.ping()
        if g.from_flash:
            raise PedalError("firmware is installed: export an OpenRig full backup first")
        names = preset_names(p)
        src = [(st, a) for s, (st, a, _) in read_all(p).items() if 0 in a and s not in slots]
        print(f"Playing slot {g.active + 1}; loading into slots "
              f"{', '.join(str(s + 1) for s in slots)} from {len(src)} presets")

        a = p.audio_stats()
        time.sleep(args.idle)
        idle = p.audio_stats().since(a)
        p.pings.clear()

        a, part_ms, song_ms, n = p.audio_stats(), [], [], 0
        for _ in range(args.songs):
            t0 = time.perf_counter()
            for _ in range(6):
                st, assets = src[n % len(src)]
                # At most 6 slots can hold a second amp capture; a 7th would steal one.
                if n % 2:
                    assets = {k: v for k, v in assets.items() if k != 1}
                t = time.perf_counter()
                p.write_preset(slots[n % len(slots)], st, assets)
                part_ms.append((time.perf_counter() - t) * 1000)
                n += 1
            song_ms.append((time.perf_counter() - t0) * 1000)
        busy = p.audio_stats().since(a)
        p.ping()
        cpu = max(x.cpu for x in p.pings)

        part_ms.sort()
        song_ms.sort()
        print(f"  {n} presets loaded. Per preset: median {part_ms[n // 2]:.0f} ms, worst "
              f"{part_ms[-1]:.0f} ms. Per 6-part song: median {song_ms[len(song_ms) // 2]:.0f} ms, "
              f"worst {song_ms[-1]:.0f} ms")
        for label, x in (("idle", idle), ("loading", busy)):
            print(f"  {label:8} {x.frames / 48000:5.1f} s of audio: {x.underruns} output samples "
                  f"missing")
        print(f"  => caused by loading: about {busy.underruns - idle.underruns} samples "
              "(the meter itself costs ~584, give or take 80)")
        print(f"  highest CPU seen while loading: {cpu}%  (idle {g.cpu}%)")
        if p.playing != g.active or preset_names(p)[g.active] != names[g.active]:
            raise PedalError("the playing preset changed")
    return 0


def args_slot(args, empty: list[int]) -> int:
    if args.slot:
        return args.slot - 1
    if not empty:
        raise PedalError("no empty slot; pick one to overwrite with --slot")
    return empty[0]


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("info").set_defaults(fn=cmd_info)
    sub.add_parser("backup").set_defaults(fn=cmd_backup)
    r = sub.add_parser("roundtrip")
    r.add_argument("--slot", type=int, choices=range(1, 17), help="slot to overwrite")
    r.set_defaults(fn=cmd_roundtrip)
    t = sub.add_parser("stress")
    t.add_argument("--slots", type=int, nargs="+", choices=range(1, 17),
                   default=list(range(6, 16)), metavar="N", help="slots to overwrite")
    t.add_argument("--songs", type=int, default=30)
    t.add_argument("--idle", type=float, default=15)
    t.set_defaults(fn=cmd_stress)
    args = ap.parse_args()
    try:
        return args.fn(args)
    except (PedalError, c.ProtocolError) as e:
        print(f"FAILED: {e}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
