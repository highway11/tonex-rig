"""Reads songs, parts, tempos and setlists from a Gig Performer 5 .gig file. Never writes to it.

python tools/import_gig.py "My Gig.gig"   ->  library/songs.json (data), library/songs.md (to check),
                                              library/controller.json (what a new controller starts with)

library/corrections.json holds the band's fixes (tempos, songs and parts to leave out, setlists to keep), applied on every run.
"""
import json
import re
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

MAX_PARTS = 6          # the controller's limit per song
DEFAULT_BPM = 120.0    # what Gig Performer fills in when nobody set a tempo


def clean(s):
    return re.sub(r"\s+", " ", s or "").strip()


def is_blank(name):
    return re.fullmatch(r"-*\s*blank\s*-*", name, re.I) is not None


def tidy_breaks(songs):
    """None is a break. Keep them between songs only, one at a time."""
    out = []
    for n in songs:
        if n is not None or (out and out[-1] is not None):
            out.append(n)
    return out[:-1] if out and out[-1] is None else out


def read(path):
    root = ET.parse(path).getroot()
    lists = root.find("SETLISTS")
    racks = {r.get("uid"): r for r in root.findall("RACKSPACE")}
    songs, names = [], {}
    for s in lists.findall("SONG"):
        name = clean(s.get("songName"))
        names[s.get("uid")] = None if is_blank(name) else name
        if is_blank(name):
            continue
        bpm, on = float(s.get("bpm")), s.get("overrideTime") == "1"
        parts = []
        for p in s.findall("SONG_PART"):
            rack = racks[p.get("rackspaceID")]
            parts.append({
                "name": clean(p.get("songPartName")),
                "gp_rackspace": clean(rack.get("name")),
                "gp_variation": clean(rack.findall("PRESET")[int(p.get("variation"))].get("name")),
            })
        songs.append({
            "name": name,
            "artist": clean(s.get("songArtist")),
            "bpm": bpm if on or bpm != DEFAULT_BPM else None,
            "bpm_switched_on": on,
            "time_signature": f"{s.get('sigNum')}/{s.get('sigDen')}",
            "parts": parts,
            "gp_uid": s.get("uid"),
        })
    if len({s["name"] for s in songs}) != len(songs):
        sys.exit("Two songs share a name; setlists refer to songs by name here")
    # The "---Blank---" songs stand for breaks in the set: null in the setlist.
    setlists = [{"name": clean(l.get("name")), "songs": tidy_breaks([names[x.get("uid")] for x in l.findall("SONG")])}
                for l in lists.findall("SETLIST")]
    return songs, setlists


def correct(songs, setlists, fix):
    by_name = {s["name"]: s for s in songs}
    for name in [*fix["bpm"], *fix["leave_out_songs"], *fix["leave_out_parts"]]:
        if name not in by_name:
            sys.exit(f"corrections.json names a song that isn't in the gig: {name}")
    for name, bpm in fix["bpm"].items():
        by_name[name].update(bpm=float(bpm), bpm_switched_on=True)
    for name, out in fix["leave_out_parts"].items():
        parts = by_name[name]["parts"]
        missing = set(out) - {p["name"] for p in parts}
        if missing:
            sys.exit(f"corrections.json: {name} has no part {missing}")
        by_name[name]["parts"] = [p for p in parts if p["name"] not in out]
    keep = fix["keep_setlists"]
    missing = set(keep) - {l["name"] for l in setlists}
    if missing:
        sys.exit(f"corrections.json names a setlist that isn't in the gig: {missing}")
    setlists = [l for l in setlists if l["name"] in keep]
    gone = set(fix["leave_out_songs"])
    for l in setlists:
        l["songs"] = tidy_breaks([n for n in l["songs"] if n not in gone])
    return [s for s in songs if s["name"] not in gone], setlists


def role(part):
    """A first guess at the kind of sound, from the part's name: 0 clean, 1 drive, 2 lead, 3 ambient."""
    n = part.lower()
    if re.search(r"solo|lead|harmony", n):
        return 2
    if re.search(r"dist|overdrive|\bod\b|crunch|fuzz|drive|dirt|big", n):
        return 1
    if re.search(r"\b(no|less)\s*\w*\s*delay|nodelay", n):
        return 0
    if re.search(r"delay|feedback", n):
        return 3
    return 1 if re.search(r"^chorus$", n) else 0


def controller(songs, setlists):
    ids = {s["name"]: i for i, s in enumerate(songs, 1)}
    for s in songs:                      # sizes in firmware/components/rig/include/rig_song.h
        if len(s["name"].encode()) > 47 or any(len(p["name"].encode()) > 23 for p in s["parts"]):
            sys.exit(f"{s['name']}: name too long for the controller")
        if not 0 < len(s["parts"]) <= MAX_PARTS or s["bpm"] is None:
            sys.exit(f"{s['name']}: needs a tempo and 1 to {MAX_PARTS} parts")
    return {
        "v": 1, "roles": [0, 0, 0, 0],
        "songs": [{"id": ids[s["name"]], "name": s["name"], "bpm": s["bpm"], "parts": [
            {"name": p["name"], "role": role(p["name"])} for p in s["parts"]]} for s in songs],
        "sets": [{"name": l["name"], "songs": [ids[n] if n else 0 for n in l["songs"]]} for l in setlists],
    }


def tempo(s):
    if s["bpm"] is None:
        return "**not set**"
    return f"{s['bpm']:g}" + ("" if s["bpm_switched_on"] else " *")


def cell(s):
    return s.replace("|", "\\|")


def markdown(songs, setlists, source):
    o = [f"# Songs from {source}", "",
         f"{len(songs)} songs, {sum(len(s['parts']) for s in songs)} parts, {len(setlists)} setlists.", "",
         "\\* = a tempo is saved, but the song's own tempo isn't switched on in Gig Performer.", "",
         "## Songs", "", "| Song | Artist | BPM | Time | Parts |", "|---|---|---|---|---|"]
    for s in sorted(songs, key=lambda s: s["name"].lower()):
        parts = ", ".join(p["name"] for p in s["parts"])
        if len(s["parts"]) > MAX_PARTS:
            parts += f" **({len(s['parts'])} parts, limit is {MAX_PARTS})**"
        o.append(f"| {cell(s['name'])} | {cell(s['artist'])} | {tempo(s)} | {s['time_signature']} | {cell(parts)} |")
    o += ["", "## Setlists"]
    for l in setlists:
        o += ["", f"### {l['name']} ({sum(n is not None for n in l['songs'])} songs)", ""]
        i = 0
        for n in l["songs"]:
            i += n is not None
            o.append(f"{i}. {n}" if n else "\n*Break*\n")
        if not l["songs"]:
            o.append("(empty)")
    return "\n".join(o) + "\n"


def main():
    src = Path(sys.argv[1])
    out = Path(__file__).resolve().parent.parent / "library"
    out.mkdir(exist_ok=True)
    songs, setlists = read(src)
    fixes = out / "corrections.json"
    if fixes.exists():
        songs, setlists = correct(songs, setlists, json.loads(fixes.read_text(encoding="utf-8")))
    data = {"source": src.name, "songs": songs, "setlists": setlists}
    (out / "songs.json").write_text(json.dumps(data, indent=1, ensure_ascii=False) + "\n", encoding="utf-8")
    (out / "controller.json").write_text(
        json.dumps(controller(songs, setlists), ensure_ascii=False, separators=(",", ":")) + "\n", encoding="utf-8")
    (out / "songs.md").write_text(markdown(songs, setlists, src.name), encoding="utf-8")
    sounds = {(p["gp_rackspace"], p["gp_variation"]) for s in songs for p in s["parts"]}
    print(f"{len(songs)} songs, {sum(len(s['parts']) for s in songs)} parts, {len(setlists)} setlists, "
          f"{len(sounds)} different rackspace variations")
    print("no tempo:", [s["name"] for s in songs if s["bpm"] is None])
    print("tempo not switched on:", [(s["name"], s["bpm"]) for s in songs if s["bpm"] and not s["bpm_switched_on"]])
    print("exactly 120:", [s["name"] for s in songs if s["bpm"] == 120])
    print("too many parts:", [s["name"] for s in songs if len(s["parts"]) > MAX_PARTS])
    used = {n for l in setlists for n in l["songs"]}
    print("in no setlist:", [s["name"] for s in songs if s["name"] not in used])
    print("longest setlist:", max((sum(n is not None for n in l["songs"]), l["name"]) for l in setlists))


if __name__ == "__main__":
    main()
