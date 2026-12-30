"""The controller's web API on the PC, to work on the page without the controller.

python web/dev.py [port]      ->  http://localhost:8000, code 123456
Starts from library/starter.json (else library/example/) every time and keeps changes in memory. Same rules as
firmware/main/web.c: keep the two alike.
"""
import json
import zlib
import math
import re
import struct
import sys
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, urlparse

ROOT = Path(__file__).resolve().parent.parent
KEY = "0123456789abcdef" * 2
S = {}
NO_SOUND = 65535                                          # TONE_NONE in rig_song.h
# master_eq_t (rig_tone.h): OpenRig's 5-band start, the other bands at the 10-band places, level, flags; cuts off
MASTER_FLAT = bytes([25, 64, 24, 46, 64, 42, 68, 64, 42, 88, 64, 42, 106, 64, 24, 72, 64, 50, 85, 64, 50, 97, 64, 50,
                     110, 64, 50, 123, 64, 50, 64, 0x47, 0, 127, 0]).hex()


def fnv(*parts):                                          # store_asset_hash
    h = 0xCBF29CE484222325
    for x in b"".join(parts):
        h = (h ^ x) * 0x100000001B3 & (1 << 64) - 1
    return f"{h:016x}"


LIB = ROOT / "library" if (ROOT / "library/starter.json").exists() else ROOT / "library/example"


def reset():                                              # captures: hash, name, bytes, loudness, added here
    captures = {"1111111111111111": ["1111111111111111", "Long cab", 4096, None, 1],
                "2222222222222222": ["2222222222222222", "Short cab", 2048, None, 1]}
    tones, raw, at = [], (LIB / "starter.bin").read_bytes(), 0
    while at < len(raw):
        st = bytearray(raw[at + 25:at + 300])
        st[18 + 3 * 6 + 2], st[18 + 5 * 6 + 2:18 + 5 * 6 + 5] = st[268], st[269:272]      # tone_knobs_in
        if st[207] != 3:                                                                  # orl_lib_layout
            if st[207] != 2:
                st[266], st[267] = 0, 0
            st[207], st[197] = 3, 0
        t = {"id": raw[at], "name": raw[at + 1:at + 25].rstrip(b"\0").decode(), "st": tidy(st).hex(), "a": []}
        tones.append(t)
        at += 25 + 275
        for _ in range(4):
            n = struct.unpack("<H", raw[at + 1:at + 3])[0]
            key = fnv(raw[at + 3:at + 7], raw[at + 31:at + 31 + n]) if raw[at] else ""
            if key:
                captures.setdefault(key, [key, raw[at + 7:at + 31].split(b"\0")[0].decode(), n, None, 0])
            t["a"].append(key)
            at += 31 + n
    S.update(rev=1, temp=0, tones=tones, lib=json.loads((LIB / "starter.json").read_text(encoding="utf-8")), set=0, pos=0, jam=None,
             part=0, build="aaaaaaaa", restored={}, trial=0, away=0, home="", bad_update=False, captures=captures, edit=None, sent=0, data={},
             eq=MASTER_FLAT, eq_on=True, late=50, limiter=[0, 117], trim=64, mode=[-1, -1], eq_block=10, fits=True, levels=None, asked=0, spectrum=None, spec_block=-1, tempo=None, pedal="1.3.73", twin=False,
             volume=64, dyn=None, loud=None, loud_asked=[], loud_n=0, loud_every=None, loud_t=0,
             pfw={"file": None, "auto": False, "state": "idle", "progress": 0, "why": "", "running": "", "installed": True,
                  "loader": False}, pfw_fail=False, restart_cleared=False)


def tidy(st):
    """orl_eq_tidy, as orl_lib_layout ends: a sound of the library with what each EQ has of its own and
    what pedal firmware 1.4.0 added (767 bytes) and each Dynamic EQ's own bands (1151)."""
    st = bytearray(st.ljust(1151, b"\0"))
    cat = lambda b: -1 if b in (3, 4, 12, 13) else st[19 + b * 6] >> 3 & 15 or (4 if b == 5 else 0)
    bands = lambda b: cat(b) == 4 and st[19 + b * 6] & 7 >= 4
    own = lambda b: slice(275 + b * 35, 275 + b * 35 + 32)
    plays = {b: bytes(st[own(b)] if st[own(b)][31] & 64 else st[151:183]) for b in range(12) if bands(b)}
    first = next((b for b in st[4:18] if b in plays), None)
    if first is not None:
        st[151:183] = plays[first]
    for b in range(12):
        st[own(b)] = plays[b][:31] + bytes([plays[b][31] | 64]) if b in plays and plays[b] != st[151:183] else bytes(32)
        at = 275 + b * 35 + 32
        if cat(b) != 4 or b == 5 or not st[at + 2] & 64 or st[at:at + 2] == bytes([0, 127]):
            st[at:at + 3] = bytes(3)
    st[695], st[696] = st[695] & 3, st[696] & 1
    for b in range(14):
        if st[697 + b] == 64:
            st[697 + b] = 0
        used = ext_used(b, st[19 + b * 6])
        st[711 + b * 4 + used:715 + b * 4] = bytes(4 - used)
        if st[19 + b * 6] == 11 and OWN_CAT[b]:             # the Twin Echo's first is a Kill Dry of its own
            st[711 + b * 4] = 0
    for b in range(12):
        at = slice(767 + b * 32, 799 + b * 32)
        if cat(b) != 15 or st[19 + b * 6] & 7 or st[at] == DYNEQ_USUAL:
            st[at] = bytes(32)
    return bytes(st)


DYNEQ_USUAL = bytes([31, 36, 64, 48, 97, 50, 61, 29, 65, 91, 64, 53, 70, 60, 49, 20, 98, 52, 64, 51, 78, 33, 44, 12, 46, 43, 64, 53, 80, 55, 57, 28])


OWN_CAT = [1, 2, 3, 0, 0, 4, 6, 9, 10, 8, 5, 7, 0, 0]


def ext_used(b, model):
    """orl_ext_used: how many of 1.4.0's four further settings an effect has."""
    if not OWN_CAT[b]:
        return 0
    if model == 11:                                         # the Twin Echo
        return 4
    cat = model >> 3 & 15 or OWN_CAT[b]
    return {1: {2: 1}, 10: {2: 1, 5: 1, 6: 1, 7: 1}, 7: {3: 1, 4: 1, 6: 1}, 8: {6: 3}, 11: dict.fromkeys(range(8), 2), 12: {2: 1, 3: 1}, 13: {3: 1, 4: 2, 5: 2},
            15: {1: 1, 2: 1, 3: 2, 4: 1, 5: 2, 6: 1}}.get(cat, {}).get(model & 7, 0)


def files():
    return {"songs.json": json.dumps(S["lib"]).encode(), **{f"t{t['id']:03}": t["name"].encode() * 20 for t in S["tones"]},
            "a0123456789abcdef": bytes(range(256)) * 29}


def song_order():
    if S["set"] >= 0:
        return S["lib"]["sets"][S["set"]]["songs"]
    return [s["id"] for s in sorted(S["lib"]["songs"], key=lambda s: s["name"].lower())]


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *a):
        pass

    def reply(self, body, status=200, kind="application/json"):
        body = body if isinstance(body, bytes) else body.encode() if kind == "text/plain" else json.dumps(body).encode()
        self.send_response(status)
        self.send_header("Content-Type", kind)
        self.send_header("Content-Length", str(len(body)))
        if kind.startswith("text/html"):
            self.send_header("Content-Security-Policy",
                             "default-src 'self' 'unsafe-inline'; img-src 'self' data: blob:; frame-ancestors 'none'")
        self.end_headers()
        self.wfile.write(body)

    def fail(self, status, why):
        self.reply(why, status, "text/plain")

    def handle_any(self):
        u = urlparse(self.path)
        q = {k: v[0] for k, v in parse_qs(u.query).items()}
        body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
        path = u.path.removeprefix("/api/")
        if u.path == "/":
            return self.reply((ROOT / "web/index.html").read_bytes(), kind="text/html; charset=utf-8")
        if u.path in ("/editor.js", "/extras.js", "/dyneq.js", "/effects.js", "/import.js", "/desk.js", "/presets.js", "/moves.js", "/jam.js", "/songs.js"):
            return self.reply((ROOT / "web" / u.path[1:]).read_bytes(), kind="text/javascript; charset=utf-8")
        if path == "pair":
            return self.reply(KEY, kind="text/plain") if body == b"123456" else self.fail(403, "no")
        if self.headers.get("X-Key") != KEY:
            return self.fail(401, "Enter the code")
        if S["away"] > 0:                                  # restarting
            S["away"] -= 1
            return self.fail(503, "restarting")
        if path.startswith("file/"):
            return self.file(path[5:], body)
        if path == "tone" and self.command != "PUT":
            return self.tone(int(q["id"]), body.decode())
        if path == "capture" and self.command != "PUT":
            return self.capture(q["a"], body.decode())
        do = getattr(self, f"{self.command.lower()}_{path}", None)
        return do(q, body) if do else self.fail(404, "?")

    do_GET = do_POST = do_PUT = do_DELETE = handle_any

    def get_library(self, q, body):
        order = S["lib"].get("order", [])                   # lib_tone_order: those not in it come last
        tones = sorted(S["tones"], key=lambda t: order.index(t["id"]) if t["id"] in order else len(order))
        self.reply({"rev": S["rev"], "tones": [{k: t[k] for k in ("id", "name", "a", "amp") if k in t} for t in tones],
                    "captures": list(S["captures"].values()), "lib": {**S["lib"], "favs": S["lib"].get("favs", []), "boards": S["lib"].get("boards", []), "order": [t["id"] for t in tones]}})

    def post_library(self, q, body):
        if int(q["rev"]) != S["rev"]:
            return self.fail(409, "Changed on the controller meanwhile")
        d = json.loads(body)
        ids = {s["id"] for s in d["songs"]}
        good = len(ids) == len(d["songs"]) > 0 and all(1 <= len(s["parts"]) <= 6 for s in d["songs"]) \
            and all(i in ids or i == 0 for x in d["sets"] for i in x["songs"])
        if not good:
            return self.fail(400, "The page sent nonsense")
        if "favs" not in d:                                 # store_replace_songs: a page from before 3.39
            d["favs"] = S["lib"].get("favs", [])
        d["favs"] = [f for f in d["favs"] if self.fav_ok(f)][:60]
        if "boards" not in d:                               # and from before 3.40
            d["boards"] = S["lib"].get("boards", [])
        d["boards"] = [b for b in d["boards"] if self.board_ok(b)][:20]
        for m in filter(None, q.get("moved", "").split(",")):       # parts_moved in stage.c
            i, order = m.split(".")
            s = self.playing()
            if s and s["id"] == int(i) and str(S["part"]) in order:
                S["part"] = order.index(str(S["part"]))
        S.update(lib=d, rev=S["rev"] + 1)
        self.reply({"rev": S["rev"]})

    @staticmethod
    def board_ok(b):                                        # rig_jam.c
        return b["id"] > 0 and 0 < len(b["name"]) < 24 and len(b["sw"]) <= 10 and all(0 <= job <= 5 for job, _ in b["sw"]) and len(b["exp"]) <= 2 \
            and all((0 <= job <= 4 or 8 <= job <= 12) and 0 <= i <= 3 and 0 <= lo <= 127 and 0 <= hi <= 127 for job, _, i, lo, hi in b["exp"])

    def post_jam(self, q, body):                            # stage_jam: 0 = the first, -1 = back to the song
        n = int(q.get("board", 0))
        boards = S["lib"].get("boards", [])
        S["jam"] = None if n < 0 else next((b["id"] for b in boards if b["id"] == n), boards[0]["id"] if boards else 0)
        self.reply({})

    @staticmethod
    def fav_ok(f):                                          # rig_jam.c
        cat = 9 if f["m"] == 11 else f["m"] >> 3
        own = 35 if cat == 4 else 32 if f["m"] == 15 << 3 else 21 if f["m"] == 9 << 3 | 6 else 0
        vals = f.get("p", []) + f.get("ext", []) + f.get("own", [])
        return f["id"] > 0 and 0 < len(f["name"]) < 24 and 2 <= cat <= 15 and all(0 <= x < 128 for x in vals) and len(f.get("own", [])) in (0, own) \
            and f.get("vol", 0) < 128 and f.get("div", 0) < 7

    @staticmethod
    def amps_only(e):                                       # tone_amps_only
        st = bytes.fromhex(e["st"])
        return all((st[19 + b * 6] >> 3 & 15 or OWN_CAT[b]) in (1, 4) and st[19 + b * 6] != 11 for b in range(14) if OWN_CAT[b])

    @staticmethod
    def playing():                                          # the song, or None in a break
        order = song_order()
        sid = order[S["pos"]] if S["pos"] < len(order) else 0
        return next((s for s in S["lib"]["songs"] if s["id"] == sid), None)

    def get_now(self, q, body):
        s = self.playing()
        own = S["tempo"] if S["tempo"] and s and S["tempo"][0] == s["id"] else None     # stage_tempo: until the song changes
        e = S["edit"] if S["edit"] and S["edit"]["hear"] and S["edit"].get("own") and S["edit"].get("bpm") else None     # own_tempo
        jam = {}
        if S["jam"] is not None:
            b = next((b for b in S["lib"].get("boards", []) if b["id"] == S["jam"]), {"id": 0, "name": "Jam"})
            a = next((t["name"] for t in S["tones"] if t.get("amp") and b.get("amp") in (None, t["id"])), "")
            jam = {"jam": {"board": b["id"], "name": b["name"], "amp": a}}
        self.reply({**jam, "rev": S["rev"], "set": S["set"], "pos": S["pos"], "song": s["id"] if s else 0,
                    "part": S["part"], "note": "Pedal CPU 81%", "cpu": 81, "temp": S["temp"], "bpm": e["bpm"] if e else own[1] if own else s["bpm"] if s else 0,
                    "tempo": "sound" if e else "set" if own else "song",
                    "edit": S["edit"]["id"] if S["edit"] and S["edit"]["hear"] else 0, "eq": S["eq"], "eqFits": S["fits"], "eqOn": S["eq_on"], "oneLate": S["late"], "limiter": S["limiter"], "trim": S["trim"], "mode": S["mode"], "eqBlock": S["eq_block"] if S["fits"] else -1,
                    "pedal": S["pedal"], "twin": S["twin"] or tuple(map(int, (S["pedal"] or "9.9").split("."))) >= (1, 4, 16), "volume": S["volume"]})

    def get_meters(self, q, body):                          # strums, unless a test says what
        S["asked"] += 1
        t = time.time()
        strum = max(0, 1 - t % 1.5)
        levels = [int((60 + 40 * strum + 24 * (i % 4 == 1)) * (strum > 0)) for i in range(16)] + [0]
        lift = 1 - strum                                    # a compressor: down on the pick, up as the note fades
        gain = int(64 + 2 * (6 * lift - 12 * strum ** 2)) if strum > 0 else 64
        levels += [gain] * 10 + levels[:10] + [max(0, x - 8) for x in levels[:10]]
        out = {"n": int(t * 25), "v": S["levels"] or levels}
        if S["dyn"] is not None and int(q.get("dyn", -1)) in S["dyn"]:       # what that Dynamic EQ does to its bands
            out["d"] = S["dyn"][int(q["dyn"])]
        if "spec" in q:                                     # orl_loudness: two frames each time, of block `spec`
            b = int(q["spec"])
            S["loud_asked"].append(b)
            had = S["loud_n"]
            if S["loud_every"] is None:
                S["loud_n"] = had + 2 if S["spec_block"] == b else 0
            else:                                           # a busy pedal: a piece every so many seconds (0: none at all)
                if S["spec_block"] != b:
                    had, S["loud_t"] = 0, t
                S["loud_n"] = int((t - S["loud_t"]) / S["loud_every"]) if S["loud_every"] else 0
            S["spec_block"] = b
            if S["loud"] is not None:                       # {block: [in, out]} in tenths of a dB
                e = S["loud"].get(b, [-1000, -1000])
            else:                                           # a strum, louder at the end of path A
                e = [int(10 * (-24 - 20 * (1 - strum) + 3 * (b == 12) - 3 * (i == 0))) if strum > 0 else -1000 for i in (0, 1)]
            out["s"] = {"b": b, "n": S["loud_n"], "e": [e] * min(2, max(0, S["loud_n"] - had))}
        self.reply(out)

    def get_spectrum(self, q, body):                        # orl_spectrum: a strummed chord, unless a test says what
        block = int(q.get("block", -1))
        if not 0 <= block < 14:
            return self.fail(400, "No such block")
        S["spec_block"] = block
        t = time.time()
        strum = max(0.15, 1 - t % 1.5)
        if S["spectrum"]:
            i, o = S["spectrum"]
        else:                                               # falls 3 dB an octave from 200 Hz, harmonics on top
            i = [max(0, int(110 - 0.33 * max(0, k - 21) * 3 + 9 * (k % 5 == 2) - 30 * (1 - strum) - 25 * (k < 9))) for k in range(64)]
            o = [max(0, x + (6 if 40 <= k <= 48 else 0)) for k, x in enumerate(i)]
        self.reply({"n": int(t * 25), "f": 2, "in": bytes(min(127, x) for x in i).hex(), "out": bytes(min(127, x) for x in o).hex()})

    def post_tempo(self, q, body):                          # stage_tempo
        x10, s = int(q.get("x10", -1)), self.playing()
        if x10 and not 200 <= x10 <= 4000:
            return self.fail(400, "A tempo is between 20 and 400 BPM")
        if not s:
            return self.fail(409, "No song is playing")
        S["tempo"] = (s["id"], x10 / 10) if x10 else None
        self.reply({})

    def post_late(self, q, body):                           # stage_one_late
        ms = int(q.get("ms", -1))
        if not 0 <= ms <= 150:
            return self.fail(400, "Tremolos can start 0 to 150 ms after Beat 1")
        S["late"] = ms
        self.reply({})

    def post_limiter(self, q, body):                        # stage_limiter_set
        on, ceiling = int(q.get("on", -1)), int(q.get("ceil", -1))
        if on not in (0, 1) or not 0 <= ceiling <= 127:
            return self.fail(400, "The page sent nonsense")
        S["limiter"] = [on, ceiling]
        self.reply({})

    def post_mode(self, q, body):                           # stage_mode_set
        v = int(q.get("v", -1))
        if v not in (0, 1):
            return self.fail(400, "The page sent nonsense")
        S["mode"] = [v, v if S["mode"][1] >= 0 else -1]
        self.reply({})

    def post_trim(self, q, body):                           # stage_trim_set
        v = int(q.get("v", -1))
        if not 0 <= v <= 127:
            return self.fail(400, "The page sent nonsense")
        S["trim"] = v
        self.reply({})

    def post_master(self, q, body):                         # master_eq_t as hex; or on / off
        b = body.decode()
        if b in ("on", "off"):
            S["eq_on"] = b == "on"
            return self.reply({})
        if len(b) != 70 or any(x not in "0123456789abcdef" for x in b) or max(bytes.fromhex(b)) > 127:
            return self.fail(400, "The page sent nonsense")
        S["eq"] = b
        self.reply({})

    def post_play(self, q, body):
        at, pos = int(q.get("set", -1)), int(q["pos"])
        if at < 0 <= S["set"]:                              # stay in the setlist if it has this song
            song = sorted(S["lib"]["songs"], key=lambda s: s["name"].lower())[pos]["id"]
            if song in song_order():
                at, pos = S["set"], song_order().index(song)
        S.update(set=at, pos=pos, part=int(q.get("part", 0)), jam=None)
        if S["edit"]:
            S["edit"]["hear"] = False
        self.reply({})

    def get_edit(self, q, body):
        t = next((t for t in S["tones"] if t["id"] == int(q["id"])), None)
        if not t:
            return self.fail(404, "That sound is gone")
        o = {"name": t["name"], "st": t["st"], "a": t["a"], "bpm": t.get("bpm", 0), "exp": t.get("exp", [0, 0]), "mv": t.get("mv", [])}
        if S["edit"] and S["edit"]["id"] == t["id"]:
            o["draft"] = {k: S["edit"].get(k, 0) for k in ("st", "a", "bpm", "exp", "mv")}
        self.reply(o)

    @staticmethod
    def playable(e):                                        # sound_from in stage.c
        st, a = bytes.fromhex(e["st"]), e["a"]
        fx = [((m >> 3 & 15) or OWN_CAT[b], m & 7) for b, m in enumerate(st[19:19 + 84:6]) if OWN_CAT[b]]
        cats = [c for c, m in fx if not (c == 6 and m > 4)]                       # the wideners have no limit
        return len(st) in (275, 695, 767, 1151) and len(a) == 4 and a[0] and max(st) < 128 and sorted(st[4:18]) == list(range(14)) \
            and all(cats.count(c) <= 2 for c in (6, 8, 9, 10)) and all(fx.count(x) <= 2 for x in fx if x[0] == 15 and x[1] not in (0, 7)) \
            and all(not h or h in S["captures"] for h in a) \
            and all(not h or (S["captures"][h][2] == 7484) == (k < 2) for k, h in enumerate(a)) \
            and not (a[2] and S["captures"][a[2]][2] == 4096 and a[3])

    def post_edit(self, q, body):
        e = json.loads(body)
        amp = any(t["id"] == e["id"] and t.get("amp") for t in S["tones"])
        if not self.playable(e) or (amp and not self.amps_only(e)):
            return self.fail(400, "The pedal can't play that combination")
        assert len(e.get("mv", [])) <= 16 and all(len(m) == 6 and 1 <= m[0] <= 2 and m[1] <= 14 and m[3] < 89 and 0 <= min(m) and max(m[4:]) < 128 for m in e.get("mv", []))
        S.update(edit=e, sent=S["sent"] + 1)
        self.reply({})

    def delete_edit(self, q, body):
        S["edit"] = None
        self.reply({})

    def post_keep(self, q, body):
        if not S["edit"]:
            return self.fail(404, "The sound isn't open any more. Change something and save again.")
        t = next(t for t in S["tones"] if t["id"] == S["edit"]["id"])
        if body:
            if any(o["name"] == body.decode() and o.get("amp") == t.get("amp") for o in S["tones"]):
                return self.fail(400, "Another sound has that name")
            t = {"id": max(o["id"] for o in S["tones"]) + 1, "name": body.decode(), **({"amp": 1} if t.get("amp") else {})}
            S["tones"].append(t)
            S["edit"]["id"] = t["id"]
        t.update(st=tidy(bytes.fromhex(S["edit"]["st"])).hex(), a=S["edit"]["a"], bpm=S["edit"].get("bpm", t.get("bpm", 0)), exp=S["edit"].get("exp", t.get("exp", [0, 0])), mv=S["edit"].get("mv", t.get("mv", [])))
        S["rev"] += 1
        self.reply({"id": t["id"]})

    def put_tone(self, q, body):
        e = json.loads(body)
        if not (0 < len(e["name"]) < 24 and self.playable(e) and (not e.get("amp") or self.amps_only(e))):
            return self.fail(400, "The pedal can't play that combination")
        t = next((t for t in S["tones"] if t["name"] == e["name"] and t.get("amp") == e.get("amp")), None)
        if not t:
            t = {"id": max(o["id"] for o in S["tones"]) + 1, "name": e["name"], **({"amp": 1} if e.get("amp") else {})}
            S["tones"].append(t)
        t.update(st=tidy(bytes.fromhex(e["st"])).hex(), a=e["a"])
        S["rev"] += 1
        self.reply({"id": t["id"]})

    def put_capture(self, q, body):                         # stage_capture_put in stage.c
        name, data, n = body[:24].split(b"\0")[0].decode("ascii"), body[32:], len(body) - 32
        scale, lufs = struct.unpack("<2f", body[24:32])
        if not name or n not in (7484, 4096, 2048) or (scale != 0 if n == 7484 else not 0 < scale < 1) \
                or (n == 7484 and not all(map(math.isfinite, struct.unpack("<1871f", data)))):
            return self.fail(400, "The pedal can't use this file")
        key = fnv(body[24:28], data)
        S["captures"][key] = [key, name, n, lufs if math.isfinite(lufs) else None, 1]
        S["data"][key] = body[24:28] + data
        S["rev"] += 1
        self.reply({"hash": key})

    def capture(self, key, name):
        if key not in S["captures"]:
            return self.fail(404, "That capture is gone")
        if self.command == "DELETE":
            if any(key in t["a"] for t in S["tones"]):
                return self.fail(409, "A sound uses it")
            del S["captures"][key]
        else:
            S["captures"][key][1], S["captures"][key][4] = name, 1
        S["rev"] += 1
        self.reply({})

    def tone(self, tone_id, name):
        t = next((t for t in S["tones"] if t["id"] == tone_id), None)
        if not t:
            return self.fail(404, "That sound is gone")
        if self.command == "DELETE":
            ids, roles = {o["id"] for o in S["tones"]}, S["lib"]["roles"]
            for p in (p for s in S["lib"]["songs"] for p in s["parts"] if p.get("tone") != NO_SOUND):
                if next((i for i in (p.get("tone"), roles[p["role"]], roles[0]) if i in ids), 0) == tone_id:    # part_tone
                    p["tone"] = NO_SOUND
                    p.pop("tweaks", 0)
            S["tones"].remove(t)
            S["lib"]["order"] = [i for i in S["lib"].get("order", []) if i != tone_id]
            S["lib"]["roles"] = [0 if r == tone_id else r for r in S["lib"]["roles"]]
        elif any(o is not t and o["name"] == name and o.get("amp") == t.get("amp") for o in S["tones"]):
            return self.fail(400, "Another sound has that name")
        else:
            t["name"] = name
        S["rev"] += 1
        self.reply({})

    def get_files(self, q, body):
        self.reply([[k, len(v)] for k, v in files().items()])

    def file(self, name, body):
        if not re.fullmatch(r"songs\.json|t\d{3}|a[0-9a-f]{16}", name):
            return self.fail(404, "No such file")
        if self.command == "GET":
            return self.reply(files()[name], kind="application/octet-stream")
        S["restored"][name] = body
        self.reply({})

    def post_restore(self, q, body):
        S.update(lib=json.loads(S["restored"]["songs.json"]), rev=S["rev"] + 1, away=2)
        self.reply({})

    def get_info(self, q, body):
        S["trial"] = max(0, S["trial"] - 1)
        last = None if S.get("restart_cleared") else {"text": "A crash (LoadProhibited) in stage after 2 h 14 min, version 3.8",
                                                      "count": 1, "code": "0x4201a2b3 0x4201c0de", "build": "1a2b3c4d"}
        self.reply({"version": "3.0", "build": S["build"], "trial": S["trial"] > 0, "network": S["home"] or "ToneX-Rig-5460",
                    "hotspot": not S["home"], "ip": "192.168.4.1", "home": S["home"], "homeFailed": False,
                    "used": 500000, "total": 10000000, **({"lastRestart": last} if last else {})})

    def delete_restart(self, q, body):
        S["restart_cleared"] = True
        self.reply({})

    def get_scan(self, q, body):
        self.reply(["Home", "Neighbours", "It's a \"test\" <b>"])

    def post_wifi(self, q, body):
        S["home"] = json.loads(body)["name"]
        self.reply({})

    def post_update(self, q, body):
        if not S["bad_update"]:
            S.update(build=body[176:180].hex(), trial=2)
        S["away"] = 2
        self.reply({})

    # ---- pedal test firmware (firmware/main/pedalfw.c): each status read takes the start one step on
    def get_pedal(self, q, body):
        f = S["pfw"]
        if f["state"] == "restarting":
            f.update(state="loading", progress=0)
        elif f["state"] == "loading" and f["progress"] < 1:
            f["progress"] = min(1, f["progress"] + 0.5)
        elif f["state"] == "loading" and S["pfw_fail"]:
            f.update(state="failed", why="Writing to the pedal's RAM failed. The pedal waits in its loader: press Start "
                     "to try again, or unplug the pedal and plug it in again for its installed firmware.", loader=True)
        elif f["state"] == "loading":
            f.update(state="starting")
        elif f["state"] == "starting":
            f.update(state="done", installed=False, loader=False, running=f["file"]["label"])
        self.reply({**f, "pedal": S["pedal"]})

    def put_pedal(self, q, body):                          # orl_bundle_check, the first checks
        if len(body) < 68 or body[:4] != b"ORRB":
            return self.fail(400, "This isn't a pedal firmware file (.orb)")
        if zlib.crc32(body[:-4]) != struct.unpack("<I", body[-4:])[0]:
            return self.fail(400, "The file is damaged")
        S["pfw"]["file"] = {"label": body[12:60].split(b"\0")[0].decode(), "bytes": len(body)}
        self.get_pedal(q, body)

    def delete_pedal(self, q, body):
        S["pfw"]["file"] = None
        self.get_pedal(q, body)

    def post_pedal(self, q, body):
        f, j = S["pfw"], json.loads(body)
        if "auto" in j:
            f["auto"] = j["auto"]
        elif j.get("do") == "start":
            f.update(state="restarting", progress=0, why="")
        elif j.get("do") == "installed":
            if f["loader"]:
                return self.fail(409, "The pedal waits in its loader. Unplug it and plug it in again for its installed firmware.")
            f.update(state="idle", installed=True)
        self.get_pedal(q, body)

    def post_copy(self, q, body):
        self.reply({})

    post_forget = post_copy


def serve(port=8000):
    reset()
    return ThreadingHTTPServer(("127.0.0.1", port), Handler)


if __name__ == "__main__":
    s = serve(int(sys.argv[1]) if len(sys.argv) > 1 else 8000)
    print(f"http://localhost:{s.server_port}/  code 123456")
    s.serve_forever()
