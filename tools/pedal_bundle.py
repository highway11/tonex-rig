"""Packs an OpenRig pedal firmware build into one file the controller can start on the pedal in RAM.

The controller loads it through the pedal's boot ROM loader (SDP), which writes RAM only: nothing
reaches the pedal's flash, and switching the pedal off brings back the firmware installed there.
Web page: More > Pedal test firmware.

    python tools/pedal_bundle.py                 # bundle the fork's last build
    python tools/pedal_bundle.py --build         # build it first (build_and_boot.py --build-only)
    python tools/pedal_bundle.py --bin X.bin --label "..."   # another build, e.g. an official one (X.cold.bin beside it)

The fork (C:\\projects\\openrig-tonex-one) decides what goes where: its build_and_boot.py lists the
addresses, and this tool writes them in the order its boot() does. The file (firmware/components/
openrig_link/include/orl_bundle.h has the same layout):

    "ORRB", u16 version 1, u16 sections, u32 jump address, char label[48], u32 file length
    sections x { u32 address, u32 length, data, zeros to a multiple of 4 }
    u32 CRC-32 of everything before it                                           (all little-endian)
"""
import argparse
import importlib.util
import re
import struct
import subprocess
import sys
import zlib
from pathlib import Path

MAGIC, VERSION, LABEL = b"ORRB", 1, 48


def load_fork(fork):
    fw = Path(fork) / "tonex-one/nam-a2/fw"
    spec = importlib.util.spec_from_file_location("build_and_boot", fw / "build_and_boot.py")
    bb = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(bb)
    return fw, bb


def sections(bb, bin_path):
    """What build_and_boot.boot() writes, in its order."""
    code = Path(bin_path).read_bytes()
    cold_path = Path(str(bin_path).replace(".bin", ".cold.bin"))
    cold = cold_path.read_bytes() if cold_path.exists() else b""
    img = bb.build_ivt(code)
    if len(img) > bb.OCRAM_IMAGE_MAX:
        raise SystemExit(f"image is {len(img)} bytes, the OCRAM slot holds {bb.OCRAM_IMAGE_MAX}")
    if len(cold) > bb.COLD_STAGING_MAX:
        raise SystemExit(f"cold blob is {len(cold)} bytes, staging holds {bb.COLD_STAGING_MAX}")
    out = []
    if cold:
        out.append((bb.COLD_STAGING_ADDR, cold))
    out += [(bb.NAMB_ADDR, Path(bb.NAMB_PATH).read_bytes()), (bb.BASE_ADDR, img)]
    if cold:
        out.append((bb.COLD_PRELOAD_FLAG_ADDR, struct.pack("<I", bb.COLD_MAGIC)))
    return out, bb.BASE_ADDR


def pack(secs, jump, label):
    lab = label.encode()[:LABEL - 1].ljust(LABEL, b"\0")
    body = b""
    for addr, data in secs:
        body += struct.pack("<II", addr, len(data)) + data + bytes(-len(data) % 4)
    total = 64 + len(body) + 4
    head = MAGIC + struct.pack("<HHI", VERSION, len(secs), jump) + lab + struct.pack("<I", total)
    assert len(head) == 64
    out = head + body
    return out + struct.pack("<I", zlib.crc32(out))


def git(fw, *args):
    r = subprocess.run(["git", "-C", str(fw), *args], capture_output=True, text=True)
    return r.stdout.strip() if r.returncode == 0 else ""


def describe(fw):
    v = (fw / "fw_version.h").read_text()
    ver = ".".join(re.search(rf"FW_VERSION_{k}\s+(\d+)", v).group(1) for k in ("MAJOR", "MINOR", "PATCH"))
    branch, sha = git(fw, "rev-parse", "--abbrev-ref", "HEAD"), git(fw, "rev-parse", "--short=7", "HEAD")
    dirty = "+" if git(fw, "status", "--porcelain", "--untracked-files=no") else ""
    return ver, " ".join(x for x in (ver, branch, sha + dirty) if x)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--fork", default=r"C:\projects\openrig-tonex-one", help="the OpenRig fork's folder")
    ap.add_argument("--build", action="store_true", help="build the firmware first")
    ap.add_argument("--bin", help="bundle this build instead (its .cold.bin beside it); give --label too")
    ap.add_argument("--label", help="what the controller shows (default: version, branch, commit)")
    ap.add_argument("-o", "--out", help="where to write it (default: the fork's fw/build folder)")
    a = ap.parse_args()

    fw, bb = load_fork(a.fork)
    bin_path = Path(a.bin) if a.bin else fw / "build/tonex_nam_a2.bin"
    if a.bin and (a.build or not a.label):
        raise SystemExit("--bin needs --label, and isn't built")
    if a.build:
        subprocess.run([sys.executable, "build_and_boot.py", "--build-only"], cwd=fw, check=True)
    if not bin_path.exists():
        raise SystemExit(f"no build at {bin_path}: run with --build")
    ver, label = describe(fw)
    label = a.label or label
    secs, jump = sections(bb, bin_path)
    data = pack(secs, jump, label)
    out = Path(a.out) if a.out else fw / "build" / ("openrig-" + re.sub(r"[^\w.+-]+", "-", label) + ".orb")
    out.write_bytes(data)
    for addr, d in secs:
        print(f"  0x{addr:08X}  {len(d):7d} bytes")
    print(f"{out}\n{len(data)} bytes, \"{label}\"")


if __name__ == "__main__":
    main()
