"""What a new controller starts with: the songs, plus sounds to try them with.

The sounds are the pedal presets from the latest backup and a few test sounds made from them.
tools/probe/.venv/Scripts/python.exe tools/make_starter.py  ->  library/starter.json, library/starter.bin
"""
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools/probe"))
import codec as c  # noqa: E402

DRIVE, DELAY, REVERB, PITCH, FILTER, MOD2 = 2, 7, 8, 9, 10, 11
QUARTER, DOTTED8, EIGHTH = 1, 2, 3


def load():
    """{slot: (name, state, {kind: asset})} for presets with an amp capture, named as the controller does."""
    doc = json.loads(sorted((ROOT / "tools/probe/backups").glob("pedal-*.json"))[-1].read_text())
    out, names = {}, []
    for slot, v in doc["slots"].items():
        name = v["name"] + (f" ({int(slot) + 1})" if v["name"] in names else "")
        names.append(v["name"])
        st = c.SlotState({k: bytes.fromhex(x) for k, x in v["state"].items()})
        if "NAM1" in v["assets"]:
            out[int(slot)] = (name, st, v["assets"])
    return out


def record(tone_id, name, st, assets):
    """The layout store.c and tools/sim/sim.c read."""
    out = bytes([tone_id]) + name.encode()[:23].ljust(24, b"\0")
    out += b"".join(st[n] for n, _ in c._LAYOUT)
    for k in c.KINDS:
        a = assets.get(k)
        data = bytes.fromhex(a["data"]) if a else b""
        out += bytes([bool(a)]) + len(data).to_bytes(2, "little") + (bytes.fromhex(a["scale"]) if a else bytes(4))
        out += (a["name"].encode()[:23] if a else b"").ljust(24, b"\0") + data
    return out


def change(st, divisions=(), **blocks):
    for name, (on, cat, model, params) in blocks.items():
        st = st.with_block(globals()[name], bytes([on, cat << 3 | model, *params]))
    div = bytearray(st["tempo_div"])
    for block, d in divisions:
        div[block] = d
    return st.replace(tempo_div=bytes(div))


def main():
    p = load()
    off = lambda st, b: (0, st.block(b)[1] >> 3, st.block(b)[1] & 7, st.block(b)[2:])
    trem = (1, 7, 3, [44, 95, 110, 12])
    _, st0, a0 = p[0]
    _, st1, a1 = p[1]
    _, st2, a2 = p[2]
    clean = change(st0, [(MOD2, EIGHTH)], DRIVE=off(st0, DRIVE), DELAY=off(st0, DELAY), MOD2=trem)
    tones = [(n, st, a) for n, st, a in p.values()] + [
        ("Test Tremolo", clean, a0),
        ("Test Trem Wah", change(clean, FILTER=(1, 5, 0, [68, 78, 64, 108])), a0),
        ("Test Lead Glide", change(st1, [(DELAY, DOTTED8)], DELAY=(1, 9, 3, [76, 52, 40, 34]),
                                   PITCH=(0, 8, 7, [95, 34, 49, 127])), a1),
        ("Test Ambient Delay", change(st2, [(DELAY, DOTTED8)], DELAY=(1, 9, 0, [96, 60, 60, 60]),
                                      REVERB=(1, 10, 6, [80, 60, 45, 127])), a2),
    ]
    ids = {n: i for i, (n, _, _) in enumerate(tones, 1)}
    (ROOT / "library/starter.bin").write_bytes(b"".join(record(ids[n], n, st, a) for n, st, a in tones))

    doc = json.loads((ROOT / "library/controller.json").read_text(encoding="utf-8"))
    doc["roles"] = [ids["LP Vox/Match"], ids["Crunch Rhythm"], ids["Lead Boost"], ids["Ambient Stereo"]]
    songs = {s["name"]: s for s in doc["songs"]}
    for song, part, tone in (("Can't Stop This Feeling", "Trem", "Test Tremolo"),
                             ("Can't Stop This Feeling", "Trem Wah", "Test Trem Wah"),
                             ("Jolene", "Trem", "Test Tremolo"),
                             ("One Of These Nights", "Solo", "Test Lead Glide"),
                             ("One Of These Nights", "Harmony", "Test Lead Glide"),
                             ("Are You Gonna Be My Girl", "Main Sound", "Crunch Rhythm"),
                             ("Are You Gonna Be My Girl", "Solo", "Test Lead Glide"),
                             ("The Boys of Summer", "Delay", "Test Ambient Delay")):
        next(x for x in songs[song]["parts"] if x["name"] == part)["tone"] = ids[tone]
    # tap, delay on/off, pitch glide while held (type 4, category 8); the two parts; nothing
    songs["Are You Gonna Be My Girl"]["buttons"] = [2, 0, 3, 9, 4, 8, 1, 0, 1, 1, 0, 0]
    (ROOT / "library/starter.json").write_text(json.dumps(doc, ensure_ascii=False, separators=(",", ":")) + "\n",
                                               encoding="utf-8")
    print(ids)


if __name__ == "__main__":
    main()
