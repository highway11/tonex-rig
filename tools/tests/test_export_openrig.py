"""tools/export_openrig.py on a backup made here, of made-up sounds: every file reads back through the web page's
importer as the sound the controller plays, and a wrong one is caught.

tools/probe/.venv/Scripts/python.exe -m pytest tools/tests/test_export_openrig.py
"""
import json
import random
import struct
import subprocess
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parent.parent.parent
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "tools/tests"))
import backup_maker as bm  # noqa: E402
import export_openrig as ex  # noqa: E402

CHAIN = [0, 1, 9, 10, 2, 4, 3, 12, 13, 5, 6, 11, 7, 8]
G10 = [*[x for f in [8, 21, 34, 46, 59, 72, 85, 97, 110, 123] for x in (f, 64, 50)], 64, 0x40]   # eqStart('g10')


def weights(seed):
    r = random.Random(seed)
    return b"".join(struct.pack("<f", r.uniform(-1, 1)) for _ in range(1871))


def base_state(n=1151):
    st = bytearray(1151)
    st[3], st[4:18] = 14, bytes(CHAIN)
    for b in range(14):
        st[18 + b * 6:24 + b * 6] = bytes([1 if b in (3, 5, 12) else 0, 0, 64, 64, 64, 64])
    st[102:116] = bytes([0, 0, 0, 1, 2, 1, 3, 3, 3, 0, 0, 3, 1, 2])
    st[116:125] = bytes([0, 0, 44, 96, 96, 64, 64, 0, 64])
    st[127:151] = bytes([0, 32, 0, 8, 2, 72, 1, 24, 44, 0, 18, 0, 2, 44, 0, 12, 0, 64, 1, 32, 48, 0, 18, 0])
    st[151:183] = bytes(G10)
    st[183:195], st[195:197], st[198:202] = bytes([127, 0] * 6), bytes([0, 127]), bytes([127, 0] * 2)
    st[202:207], st[207] = bytes([0, 127, 0, 127, 0]), 3
    for i in range(2):
        st[208 + i * 22:230 + i * 22] = bytes([127, 0] + [0, 0, 0, 64, 0] * 4)
    st[268:275] = bytes([64, 64, 64, 64, 64, 0, 64])
    return st[:n]


def rich_state():
    """Two amps on a split, two band EQs with their own bands (block 10 first in the chain: its are the sound's) and cuts, a 4-tap on the beat, knob jobs, 1.4 extras."""
    st = base_state()
    st[18 + 4 * 6] = 1                                    # amp 2
    st[116:125] = bytes([1, 1, 30, 90, 100, 20, 108, 1, 70])
    st[18 + 5 * 6 + 1] = 4 << 3 | 6                       # block 5: a 10-band parametric, its bands the sound's
    st[151:183] = bytes([*G10[:4], 80, *G10[5:31], 0x44])
    st[195:197] = bytes([20, 110])
    st[206] = 1 | 2 << 2                                  # Kill Dry, block 5's low cut slope
    st[18 + 10 * 6:24 + 10 * 6] = bytes([1, 4 << 3 | 5, 64, 64, 64, 64])   # block 10: a graphic EQ of its own
    own = 275 + 10 * 35
    st[own:own + 32] = bytes([*G10[:7], 90, *G10[8:]])
    st[own + 32:own + 35] = bytes([15, 100, 0x40 | 1 | 3 << 2])
    st[18 + 7 * 6:24 + 7 * 6] = bytes([1, 9 << 3 | 6, 40, 50, 60, 70])     # a 4-tap delay
    st[208:230] = bytes([7, 2] + [16, 0, 100, 30, 90] + [32, 0, 80, 98, 70] + [0, 0, 0, 64, 0] * 2)
    st[252 + 7] = 3                                       # on eighths
    st[18 + 6 * 6:24 + 6 * 6] = bytes([1, 7 << 3 | 3, 30, 60, 90, 120])    # a tremolo
    st[183:185], st[198:200] = bytes([6, 1]), bytes([9, 0])
    st[197], st[266], st[267] = 1, 40, 20
    st[695:697] = bytes([3, 1])
    st[697 + 10], st[711 + 6 * 4] = 90, 70
    for b in (1, 11):                                     # two Dynamic EQs, the second with bands of its own
        st[18 + b * 6:24 + b * 6] = bytes([1, 15 << 3, 127, 64, 64, 0])
    st[767 + 11 * 32:799 + 11 * 32] = bytes(range(32))
    return st


@pytest.fixture(scope="module")
def made(tmp_path_factory):
    d = tmp_path_factory.mktemp("export")
    lib = ex.load_rig(d)
    amp1, amp2 = (bytes(4), "Plexi Crunch", weights(1)), (bytes(4), "Second Amp", weights(2))
    tones = [(1, "Two Amps", bytes(lib_tidy(rich_state())), [amp1, amp2, None, None], 1100, [(1, 7, 78, 3, 0, 100), (2, 14, 0, 88, 0, 127)]),
             (2, "Plain", bytes(base_state(275)), [amp1, None, None, None], 0)]
    songs = {"v": 1, "roles": [2, 2, 1, 2], "songs": [
        {"id": 1, "name": "First Song", "bpm": 96, "delay": 0, "parts": [
            {"name": "Intro", "tone": 1, "tweaks": [6, 7 << 3 | 3, 0, 0, 7, 9 << 3 | 6, 2, 99]},   # tremolo off, the delay's second setting
            {"name": "Verse", "role": 0, "cut": True}]},
        {"id": 2, "name": "Second Song", "bpm": 140, "delay": 3, "buttons": [1, 6, 2, 9, 0, 0, 0, 0, 0, 0, 0, 0],
         "parts": [{"name": "Solo", "tone": 1}]}]}
    bm.backup(d / "test.backup", songs, tones)
    lib_json, tone_map, files = ex.read_backup(d / "test.backup", lib)
    return d, lib, lib_json, tone_map, files


def lib_tidy(st):
    return ex.tidy(bytes(st))


def export(made, what, name):
    d, lib, lib_json, tones, files = made
    if what.startswith("sound:"):
        tone = ex.find(list(tones.values()), what[6:], "sound")
        st, bpm, eq = ex.resolve(lib, tone)
    else:
        song_name, _, part_name = what.rpartition("/")
        song = ex.find(lib_json["songs"], song_name, "song")
        part = ex.find(song["parts"], part_name, "part")
        tone = ex.part_tone(lib_json, tones, part)
        st, bpm, eq = ex.resolve(lib, tone, song, part)
    b, _ = ex.bundle_of(tone, st, name, f"Tempo {bpm / 10:g} BPM", files)
    f = d / f"{name}.txpreset"
    f.write_text(json.dumps(b), encoding="utf-8")
    return f, st, [ex.capture(files, a) if a.a.present else (None, None) for a in tone["assets"]], b


def test_reads_back_as_it_plays(made):
    jobs = [export(made, w, n) for w, n in [("First Song/Intro", "A"), ("First Song/Verse", "B"), ("Second Song/Solo", "C"),
                                            ("sound:Two Amps", "D"), ("sound:Plain", "E")]]
    ex.check([j[:3] for j in jobs], made[0])
    a, b, c = (j[3]["preset"] for j in jobs[:3])
    assert not a["fx"][6]["enabled"] and a["fx"][7]["p"][1] == 99         # the part's own changes
    assert b["name"] == "B" and "nam2_capture_path" not in b and jobs[1][2][0][0] == weights(1)  # Verse: Clean's sound
    assert a["nam1_name"] == "Plexi Crunch" and a["nam2_name"] == "Second Amp" and len(jobs[0][3]["files"]) == 2
    assert a["split"]["enabled"] and a["eq_ext"]["bands"][2]["gain_cc"] == 90 and a["eq_ext"]["blocks"]["5"]["bands"][1]["gain_cc"] == 80
    assert a["eq_cut_ext"]["entries"][0] == {"blk": 10, "lo_cc": 15, "hi_cc": 100, "lo_slope": 1, "hi_slope": 3}
    assert a["knob_mode"] == "Custom" and a["knobs"]["layers"][0][0] == {"block": 6, "pidx": 1}
    assert a["v16_extras"]["fx_out_vol"][10] == 90 and a["mtap"]["units"][0]["block"] == 7
    assert a["route_mode"] == 0x80 and a["fx_tone"]["dly_duck_cc"] == 40
    assert a["fx"][7]["p"][1] != c["fx"][7]["p"][1] or a["tempo"] != c["tempo"]  # 96 BPM and 140 BPM on eighths


def test_capture_file(made):
    f, _, _, b = export(made, "sound:Two Amps", "F")
    data = ex.base64.b64decode(b["files"][b["preset"]["capture_path"][11:]]["data_b64"])
    assert data[:4] == b"BMAN" and data[-1871 * 4:] == weights(1) and data[35] == 0     # no loudness known here
    assert b["preset"]["capture_path"].endswith("_Plexi Crunch.namb")


def test_wrong_file_is_caught(made):
    f, st, want, b = export(made, "First Song/Intro", "G")
    b["preset"]["fx"][7]["p"][2] ^= 1
    f.write_text(json.dumps(b), encoding="utf-8")
    with pytest.raises(ex.Unfit, match=r"at bytes \[64\]"):
        ex.check([(f, st, want)], made[0])
    b["preset"]["fx"][7]["p"][2] ^= 1
    b["files"][b["preset"]["capture_path"][11:]]["data_b64"] = ex.base64.b64encode(ex.namb(weights(3), None)).decode()
    f.write_text(json.dumps(b), encoding="utf-8")
    with pytest.raises(ex.Unfit, match="amp 1 reads back differently"):
        ex.check([(f, st, want)], made[0])


def test_command_line(made, tmp_path):
    d = made[0]
    run = lambda *a: subprocess.run([sys.executable, str(ROOT / "tools/export_openrig.py"), str(d / "test.backup"), *a],
                                    capture_output=True, text=True, encoding="utf-8")
    r = run("--list")
    assert r.returncode == 0 and "First Song  (96 BPM)" in r.stdout and "Verse: Plain, cut tails" in r.stdout
    r = run("First Song/Intro", "sound:Plain", "--as", "A,B", "--out", str(tmp_path))
    assert r.returncode == 0, r.stderr
    assert "Each read back" in r.stdout and (tmp_path / "A.txpreset").exists() and (tmp_path / "B.txpreset").exists()
    notes = json.loads((tmp_path / "A.txpreset").read_text(encoding="utf-8"))["preset"]["notes"]
    assert "Tempo 96 BPM" in notes and "master EQ" in notes
    r = run("Nothing/Here")
    assert r.returncode != 0 and "no song called" in r.stderr
