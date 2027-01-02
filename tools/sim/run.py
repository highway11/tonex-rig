"""Runs the controller's code on the PC against a fake pedal holding the backed-up presets.

tools/probe/.venv/Scripts/python.exe tools/sim/run.py     ->  pictures in tools/sim/out/shots
... run.py fw81                                           only that pedal firmware
... run.py fw81-chain                                     only one part of it: songs, sounds, chain, touch or input
"""
import json
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
FW = ROOT / "firmware"
OUT = HERE / "out"
sys.path.insert(0, str(ROOT / "tools/probe"))
import codec as c  # noqa: E402


def presets():
    doc = json.loads(sorted((ROOT / "tools/probe/backups").glob("pedal-*.json"))[0].read_text())
    out = b""
    for slot, v in doc["slots"].items():
        out += bytes([int(slot)]) + v["name"].encode().ljust(24, b"\0")
        out += b"".join(bytes.fromhex(v["state"][n]) for n, _ in c._LAYOUT)
        for k in c.KINDS:
            a = v["assets"].get(k)
            data = bytes.fromhex(a["data"]) if a else b""
            out += bytes([bool(a)]) + len(data).to_bytes(2, "little") + (bytes.fromhex(a["scale"]) if a else bytes(4))
            out += (a["name"].encode() if a else b"").ljust(24, b"\0") + data
    return out


# Folder: the runs in it, one after the other. "again" is a restart with the library the first one left.
FIRMWARE = ["fw60", "fw68", "fw73", "fw81", "fw141", "beat", "fw1419", "fw1420"]           # pedal firmware 1.3.60, ... 1.4.5, 1.4.19, 1.4.20 with both audio modes
PARTS = ["songs", "sounds", "chain", "touch", "input"]     # each from a fresh start, beside the rest: it is all in real time
RUNS = {fw: [[fw]] for fw in FIRMWARE} | {f"{fw}-{p}": [[fw, p]] for fw in FIRMWARE for p in PARTS}
RUNS["fw60"].append(["again"])           # the controller restarts with what that left


def play(exe, d):
    ok = True
    for args in RUNS[d]:
        r = subprocess.run([exe, *args], cwd=OUT / d, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        print(f"######## {d} {' '.join(args)}\n" + r.stdout.decode(errors="replace"), flush=True)
        if r.returncode not in (0, 1):
            print(f"FAIL {d}: crashed, {r.returncode & 0xFFFFFFFF:#x}", flush=True)
        ok &= r.returncode == 0
    return ok


def main():
    only = sys.argv[1:]
    only += [f"{fw}-{p}" for fw in only if fw in FIRMWARE for p in PARTS]
    if set(only) - set(RUNS):
        sys.exit(f"choose from {', '.join(RUNS)}")
    runs = [d for d in RUNS if d in only or not only]
    mc = FW / "managed_components"
    lv = mc / "lvgl__lvgl"
    cjson = next(mc.glob("espressif__cjson")) / "cJSON"
    exe = OUT / "sim.exe"
    shutil.rmtree(OUT / "shots", ignore_errors=True)
    (OUT / "shots").mkdir(parents=True)
    for d in runs:
        shutil.rmtree(OUT / d, ignore_errors=True)
        for s in ("lib", "shots"):
            (OUT / d / s).mkdir(parents=True)
        (OUT / d / "presets.bin").write_bytes(presets())
    src = [HERE / "sim.c", *(FW / "main" / f for f in ("stage.c", "store.c", "ui.c", "ui_pages.c", "ui_jam.c", "ui_jam_edit.c", "ui_jam_chain.c", "ui_ctl.c", "ui_exp.c", "fx_icons.c", "note_glyphs.c", "big_font.c", "foot.c")),
           *(FW / "components/openrig_link" / f for f in ("orl_codec.c", "orl_preset.c", "orl_slots.c")),
           *sorted((FW / "components/rig").glob("*.c"))]
    inc = [HERE / "stub", FW / "main", FW / "components/board/include", FW / "components/openrig_link/include",
           FW / "components/rig/include", FW / "components/rig/openrig", FW / "components/rig", lv, cjson]
    flags = ["-std=gnu23", "-O1", "-g", "-fno-sanitize=alignment", *(f"-I{i}" for i in inc), f"--embed-dir={ROOT / 'library'}",
             "-DLV_CONF_SKIP", "-DLV_COLOR_DEPTH=16", "-DLV_MEM_CUSTOM=1", "-DLV_USE_LOG=0", "-DLV_USE_QRCODE=1",
             f'-DSTARTER_BIN="{(ROOT / "library/starter.bin").as_posix()}"',
             *(f"-DLV_FONT_MONTSERRAT_{n}=1" for n in (20, 28, 48))]
    src += [*sorted((lv / "src").rglob("*.c")), cjson / "cJSON.c"]
    rsp = OUT / "files.rsp"
    rsp.write_text("\n".join(f'"{f.as_posix()}"' for f in src))
    subprocess.run([sys.executable, "-m", "ziglang", "cc", *flags, "-w", '-DROOT="lib"', f"@{rsp}", "-lwinmm", "-o", exe], check=True)
    with ThreadPoolExecutor(len(runs)) as pool:     # they mostly wait, in real time: side by side, each in its own folder
        ok = all(list(pool.map(lambda d: play(exe, d), runs)))
    for d in runs:
        for p in (OUT / d / "shots").glob("*.ppm"):
            p.replace(OUT / "shots" / p.name)
    try:
        from PIL import Image
        for p in (OUT / "shots").glob("*.ppm"):
            Image.open(p).save(p.with_suffix(".png"))
            p.unlink()
    except ImportError:
        print("pictures stay .ppm: Pillow isn't installed")
    print("PASSED" if ok else "FAILED")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
