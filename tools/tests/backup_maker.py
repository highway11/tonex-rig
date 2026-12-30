"""A controller backup (More > Save a backup) made on the PC, from library/example: its sounds as the controller's
sound files, for tests of tools/export_openrig.py."""
import base64
import json
import struct
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent.parent
TONE_V1, TONE_V3, TONE_V4, TONE_V5 = 0x31544C52, 0x33544C52, 0x34544C52, 0x35544C52


def fnv(*parts):                                          # store_asset_hash
    h = 0xCBF29CE484222325
    for x in b"".join(parts):
        h = (h ^ x) * 0x100000001B3 & (1 << 64) - 1
    return h


def checked(magic, body):
    return struct.pack("<II", magic, zlib.crc32(body)) + body


def example_tones(path=ROOT / "library/example/starter.bin"):
    """[(id, name, 275-byte state, [(scale, name, data) or None] x 4)] of library/example/starter.bin."""
    raw, at, out = Path(path).read_bytes(), 0, []
    while at < len(raw):
        tid, name, st = raw[at], raw[at + 1:at + 25].rstrip(b"\0").decode(), raw[at + 25:at + 300]
        at += 300
        assets = []
        for _ in range(4):
            n = struct.unpack("<H", raw[at + 1:at + 3])[0]
            assets.append((raw[at + 3:at + 7], raw[at + 7:at + 31].split(b"\0")[0].decode(), raw[at + 31:at + 31 + n]) if raw[at] else None)
            at += 31 + n
        out.append((tid, name, st, assets))
    return out


def tone_file(tid, name, st, assets, bpm=0, moves=()):
    """t<id>: RLT1 for 275 bytes of state, RLT3 for 767, RLT4 for 1151 (store.c tone_v1_t, tone_v3_t, tone_t),
    RLT5 with moves for the expression pedals (tone_move_t, 1151 only)."""
    keep = len(st)
    body = bytearray(struct.pack("<H", tid) + name.encode()[:24].ljust(24, b"\0") + bytes(st))
    body += struct.pack("<H", bpm)
    body += bytes(-len(body) % 8)
    files = {}
    for a in assets:
        if a is None:
            body += bytes(40)
            continue
        scale, aname, data = a
        h = fnv(scale, data)
        body += struct.pack("<?xH4s24sQ", True, len(data), scale, aname.encode()[:24].ljust(24, b"\0"), h)
        files[f"a{h:016x}"] = data
    if moves:
        body += b"".join(map(bytes, moves)).ljust(16 * 6, b"\0")
    files[f"t{tid:03d}"] = checked(TONE_V5 if moves else {275: TONE_V1, 767: TONE_V3, 1151: TONE_V4}[keep], bytes(body))
    return files


def backup(path, songs, tones):
    """tones: [(id, name, state, assets, bpm, moves)], the last two optional."""
    files = {"songs.json": json.dumps(songs).encode()}
    for t in tones:
        files.update(tone_file(*t))
    Path(path).write_text(json.dumps({"app": "tonex-rig", "v": 1, "date": "2026-12-22",
                                      "files": {k: base64.b64encode(v).decode() for k, v in files.items()}}), encoding="utf-8")
