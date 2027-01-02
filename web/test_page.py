"""Uses the page in a real browser (Edge) against web/dev.py.

tools/probe/.venv/Scripts/python.exe -m pytest -q web      pictures: web/out
"""
import base64
import json
import random
import re
import struct
import sys
import threading
from pathlib import Path

import pytest
from playwright.sync_api import expect, sync_playwright

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import dev  # noqa: E402

OUT = HERE / "out"
OUT.mkdir(exist_ok=True)
expect.set_options(timeout=5000)


@pytest.fixture(scope="session")
def browser():
    with sync_playwright() as p:
        b = p.chromium.launch(channel="msedge")
        yield b
        b.close()


@pytest.fixture
def page(browser):
    server = dev.serve(0)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    ctx = browser.new_context(viewport={"width": 390, "height": 844}, has_touch=True, accept_downloads=True)
    pg = ctx.new_page()
    pg.set_default_timeout(8000)
    pg.url0 = f"http://localhost:{server.server_port}/"
    errors = []
    pg.on("pageerror", lambda e: errors.append(str(e)))
    pg.on("console", lambda m: errors.append(m.text) if m.type == "error" and "Failed to load resource" not in m.text else None)
    pg.accept = lambda d: d.accept()
    pg.on("dialog", pg.accept)
    pg.goto(pg.url0 + "#123456")
    expect(pg.get_by_role("button", name="Songs")).to_be_visible()
    yield pg
    assert errors == []
    ctx.close()
    server.shutdown()


def saved(page):
    expect(page.locator("#now span").nth(1)).to_have_text("Saved")


def song(name):
    return next(s for s in dev.S["lib"]["songs"] if s["name"] == name)


def open_song(page, name):
    page.locator("nav").get_by_role("button", name="Songs", exact=True).click()
    page.get_by_role("searchbox").fill(name)
    page.get_by_role("button", name=name, exact=True).click()


def test_late(page):
    open_song(page, "Are You Gonna Be My Girl")
    late = page.get_by_label("Tremolos start after Beat 1")
    expect(page.get_by_label("Top right")).to_be_visible()
    expect(late).to_have_count(0)                      # only where a switch is Beat 1
    page.get_by_label("Top right").select_option("Beat 1 (tremolos start here)")
    expect(late).to_have_value("50")
    for _ in range(4):                                 # faster than the answers
        page.get_by_role("button", name="10 ms later").click()
    expect(late).to_have_value("90")
    page.get_by_role("button", name="10 ms earlier").click()
    page.wait_for_timeout(2000)                        # the page asked the controller again
    expect(late).to_have_value("80")
    assert dev.S["late"] == 80
    page.screenshot(path=OUT / "late.png", full_page=True)
    late.fill("400")
    late.press("Enter")
    expect(late).to_have_value("150")
    late.fill("")
    late.blur()
    expect(late).to_have_value("150")
    dev.S["late"] = 30                                 # changed on the touchscreen
    expect(late).to_have_value("30")


def test_code(page):
    assert page.url == page.url0                       # the code doesn't stay in the address
    page.evaluate("localStorage.clear()")
    page.goto(page.url0)
    page.get_by_label("Code").fill("111111")
    page.get_by_role("button", name="Connect").click()
    expect(page.get_by_text("That isn't the code")).to_be_visible()
    page.screenshot(path=OUT / "code.png")
    page.get_by_label("Code").fill("123456")
    page.get_by_role("button", name="Connect").click()
    expect(page.get_by_role("searchbox")).to_be_visible()


def test_edit_song(page):
    page.screenshot(path=OUT / "songs.png")
    open_song(page, "Are You Gonna Be My Girl")
    page.screenshot(path=OUT / "song.png", full_page=True)
    page.get_by_label("Tempo").fill("209.5")
    expect(page.get_by_label("Delay time")).to_have_count(0)       # each delay has its own, in the sound
    page.get_by_label("Name of the part").nth(1).fill("Solo – café")
    page.get_by_role("button", name="Add a part").click()          # right from the field: the click must count
    saved(page)
    s = song("Are You Gonna Be My Girl")
    assert s["bpm"] == 209.5 and [p["name"] for p in s["parts"]] == ["Main Sound", "Solo - cafe", "Part 3"]
    # its buttons: tap, delay, glide, part 1, part 2, and now part 3. They go by the place of a part.
    assert s["buttons"] == [2, 0, 3, 9, 4, 8, 1, 0, 1, 1, 1, 2]
    page.get_by_role("button", name="Move Part 3 up").click()
    saved(page)
    s = song("Are You Gonna Be My Girl")
    assert s["buttons"][6:] == [1, 0, 1, 1, 1, 2] and s["parts"][1]["name"] == "Part 3"
    page.get_by_role("button", name="Remove Main Sound").click()
    saved(page)
    assert song("Are You Gonna Be My Girl")["buttons"][6:] == [1, 0, 1, 1, 0, 0]
    page.get_by_label("Top right").select_option("Beat 1 (tremolos start here)")
    saved(page)
    assert song("Are You Gonna Be My Girl")["buttons"][4:6] == [5, 0]
    page.get_by_role("button", name="Standard layout").click()
    saved(page)
    assert "buttons" not in song("Are You Gonna Be My Girl")
    for place in ("Top left", "Top middle", "Top right"):          # the parts and nothing else
        expect(page.get_by_label(place)).to_have_value("0,0")
    page.get_by_label("Sound of Part 3", exact=True).select_option("Lead Boost")
    saved(page)
    s = song("Are You Gonna Be My Girl")
    assert next(t["name"] for t in dev.S["tones"] if t["id"] == s["parts"][0]["tone"]) == "Lead Boost"
    page.get_by_label("Cut tails when switching to Solo - cafe").check()        # 3.29
    saved(page)
    assert [p.get("cut") for p in song("Are You Gonna Be My Girl")["parts"]] == [None, True]
    page.get_by_label("Cut tails when switching to Solo - cafe").uncheck()
    saved(page)
    assert all("cut" not in p for p in song("Are You Gonna Be My Girl")["parts"])


def test_new_duplicate_delete(page):
    page.get_by_role("button", name="New song").click()
    page.get_by_label("Name of the song").fill("Aaa")
    page.get_by_label("Tempo").click()
    page.get_by_role("button", name="Duplicate").click()
    saved(page)
    assert song("Aaa (copy)")["id"] != song("Aaa")["id"]
    page.get_by_role("button", name="Play", exact=True).click()
    expect(page.locator("#now span").first).to_contain_text("Playing: Aaa (copy), Main")
    before = song("Can't Stop This Feeling")["id"]
    assert before in dev.S["lib"]["sets"][0]["songs"]
    open_song(page, "Can't Stop This Feeling")
    page.get_by_role("button", name="Delete", exact=True).click()
    saved(page)
    assert before not in dev.S["lib"]["sets"][0]["songs"] and all(s["id"] != before for s in dev.S["lib"]["songs"])


def test_setlist(page):
    page.get_by_role("button", name="Setlists").click()
    page.get_by_role("button", name=dev.S["lib"]["sets"][0]["name"]).click()
    page.screenshot(path=OUT / "setlist.png")
    was = list(dev.S["lib"]["sets"][0]["songs"])
    grip = page.locator(".grip")
    a, b = grip.nth(0).bounding_box(), grip.nth(3).bounding_box()
    page.mouse.move(a["x"] + 5, a["y"] + 15)
    page.mouse.down()
    for i in range(1, 11):
        page.mouse.move(a["x"] + 5, a["y"] + 15 + (b["y"] + 10 - a["y"]) * i / 10)
    page.mouse.up()
    saved(page)
    assert dev.S["lib"]["sets"][0]["songs"] == was[1:4] + was[:1] + was[4:]
    page.get_by_label("Add a song").select_option(index=1)
    page.get_by_role("button", name="Add a break").click()
    page.get_by_role("button", name="Duplicate").click()
    saved(page)
    sets = dev.S["lib"]["sets"]
    assert len(sets) == 2 and len(sets[0]["songs"]) == len(was) + 2 and sets[1]["songs"] == sets[0]["songs"]
    page.get_by_role("button", name="Delete", exact=True).click()
    saved(page)
    assert len(dev.S["lib"]["sets"]) == 1


def test_changed_on_the_controller(page):
    open_song(page, "Jolene")
    page.evaluate("document.activeElement.blur()")
    song("Jolene")["bpm"] = 99
    dev.S["rev"] += 1
    expect(page.get_by_label("Tempo")).to_have_value("99")         # followed
    page.evaluate("paused = true")
    song("Jolene")["bpm"] = 98
    dev.S["rev"] += 1
    page.get_by_label("Tempo").fill("150")
    page.get_by_label("Name of the song").focus()
    expect(page.get_by_text("also changed on the controller")).to_be_visible()
    assert song("Jolene")["bpm"] == 98                             # not overwritten
    expect(page.get_by_label("Tempo")).to_have_value("98")


def test_sounds(page):
    page.get_by_role("button", name="Sounds").click()
    page.screenshot(path=OUT / "sounds.png", full_page=True)
    f = page.get_by_label("Name of the sound").nth(1)
    f.fill("Solo sound")
    f.press("Enter")
    expect(page.get_by_role("button", name="Delete Solo sound")).to_be_visible()
    f = page.get_by_label("Name of the sound").nth(0)
    f.fill("Solo sound")
    f.press("Enter")
    expect(page.get_by_text("Another sound has that name")).to_be_visible()
    page.get_by_role("button", name="Delete Solo sound").click()
    expect(page.get_by_role("button", name="Delete Solo sound")).to_have_count(0)
    page.get_by_label("Sound for Lead").select_option("Test Lead Glide")
    saved(page)
    assert dev.S["lib"]["roles"][2] == next(t["id"] for t in dev.S["tones"] if t["name"] == "Test Lead Glide")


def test_backup_restore(page, tmp_path):
    page.get_by_role("button", name="More").click()
    expect(page.get_by_text("Version 3.0")).to_be_visible()
    page.screenshot(path=OUT / "more.png", full_page=True)
    with page.expect_download(timeout=15000) as d:
        page.get_by_role("button", name="Save a backup").click()
    path = tmp_path / d.value.suggested_filename
    d.value.save_as(path)
    assert set(json.loads(path.read_text())["files"]) == set(dev.files())
    page.get_by_role("button", name="OK").click()
    good = json.dumps(dev.S["lib"])
    song("Jolene")["name"] = "Changed since"
    dev.S["rev"] += 1
    page.get_by_role("button", name="More").click()
    with page.expect_file_chooser() as c:
        page.get_by_role("button", name="Restore one").click()
    c.value.set_files(path)
    expect(page.get_by_text("Restored.")).to_be_visible(timeout=30000)
    assert json.dumps(dev.S["lib"]) == good and dev.S["restored"]["a0123456789abcdef"] == dev.files()["a0123456789abcdef"]


@pytest.mark.parametrize("bad", [False, True])
def test_update(page, tmp_path, bad):
    dev.S["bad_update"] = bad
    img = bytearray(200000)
    img[0] = 0xE9
    img[48:51], img[80:89], img[176:180] = b"9.9", b"tonex_rig", bytes.fromhex("12ab34cd")
    good, other = tmp_path / "tonex_rig.bin", tmp_path / "other.bin"
    good.write_bytes(img)
    other.write_bytes(bytes(200000))

    def choose(f):
        with page.expect_file_chooser() as c:
            page.get_by_role("button", name="Choose an update").click()
        c.value.set_files(f)
    page.get_by_role("button", name="More").click()
    page.get_by_role("button", name="About 1 unexpected restart").click()
    expect(page.get_by_text("The last one: A crash (LoadProhibited) in stage after 2 h 14 min, version 3.8, "
                            "build 1a2b3c4d. Code: 0x4201a2b3 0x4201c0de")).to_be_visible()
    choose(other)
    expect(page.get_by_text("isn't an update for this controller")).to_be_visible()
    choose(good)
    expect(page.get_by_text("went back to the old one" if bad else "build 12ab34cd is installed")).to_be_visible(timeout=30000)


def test_clear_last_restart(page):
    page.get_by_role("button", name="More").click()
    expect(page.get_by_text("1 unexpected restart")).to_be_visible()
    page.get_by_role("button", name="Clear the unexpected restarts").click()
    expect(page.get_by_text("1 unexpected restart")).to_have_count(0)
    page.get_by_role("button", name="Songs").click()
    page.get_by_role("button", name="More").click()
    expect(page.get_by_text("Version 3.0")).to_be_visible()
    expect(page.get_by_text("1 unexpected restart")).to_have_count(0)


@pytest.mark.parametrize("kind", ["page", "wide"])
def test_more_explains_on_demand(request, kind):
    page = request.getfixturevalue(kind)
    page.get_by_role("button", name="More", exact=True).click()
    page.screenshot(path=OUT / f"more_{kind}.png", full_page=True)
    width = page.viewport_size["width"]
    for name, text in {"Backup": "One file with all songs", "Controller": "Build aaaaaaaa", "Latency": "Low Latency answers your playing quickest",
                       "Pedal test firmware": "installs nothing", "Other devices": "has to enter a new code"}.items():
        ask, tip = page.get_by_role("button", name="About " + name, exact=True), page.get_by_role("tooltip").filter(has_text=text)
        expect(page.get_by_text(text)).to_be_hidden()
        ask.hover() if kind == "wide" else ask.tap()
        expect(tip).to_be_visible()
        box = tip.bounding_box()
        assert box["x"] >= 0 and box["x"] + box["width"] <= width
        if name == "Latency":
            page.screenshot(path=OUT / f"more_help_{kind}.png", full_page=True)
        if kind == "page":
            tip.tap()                                                # anywhere else closes it, on itself too
            expect(page.get_by_role("tooltip")).to_have_count(0)
    page.get_by_role("heading", name="Backup").click()
    expect(page.get_by_role("tooltip")).to_have_count(0)             # hidden ones don't count
    if kind == "wide":
        page.get_by_role("button", name="About Latency").focus()     # with the keyboard
        expect(page.get_by_role("tooltip")).to_contain_text("3 ms later")


def test_wifi(page):
    page.get_by_role("button", name="More").click()
    page.get_by_role("button", name="Look for networks").click()
    page.get_by_role("button", name='It\'s a "test" <b>').click()
    page.get_by_label("Password").fill("secret123")
    page.get_by_role("button", name="Save and join").click()
    expect(page.get_by_text("Joining")).to_be_visible()
    assert dev.S["home"] == 'It\'s a "test" <b>'


@pytest.mark.parametrize("fails", [False, True])
def test_pedal_test_firmware(page, tmp_path, fails):
    sys.path.insert(0, str(HERE.parent / "tools"))
    import pedal_bundle
    dev.S["pfw_fail"] = fails
    good, other = tmp_path / "test.orb", tmp_path / "other.orb"
    good.write_bytes(pedal_bundle.pack([(0x20220000, bytes(4096))], 0x20220000, "1.3.73 tremolo abc1234"))
    other.write_bytes(bytes(5000))

    def choose(f):
        with page.expect_file_chooser() as c:
            page.get_by_role("button", name="Choose a file (.orb)").click()
        c.value.set_files(f)
    page.get_by_role("button", name="More").click()
    expect(page.get_by_text("The pedal runs its installed firmware, 1.3.73.")).to_be_visible()
    expect(page.get_by_text("No test firmware on the controller yet")).to_be_visible()
    expect(page.get_by_role("button", name="Start it on the pedal")).to_have_count(0)
    choose(other)
    expect(page.get_by_text("This isn't a pedal firmware file (.orb)")).to_be_visible()
    choose(good)
    expect(page.get_by_text('On the controller: "1.3.73 tremolo abc1234", 4 KB.')).to_be_visible()

    page.get_by_role("button", name="Start it on the pedal").click()
    if fails:
        expect(page.locator(".warn")).to_contain_text("Writing to the pedal's RAM failed")
        expect(page.get_by_text("The pedal waits in its loader (blue light).")).to_be_visible()
        page.get_by_role("button", name="Back to installed firmware").click()
        expect(page.get_by_text("Unplug it and plug it in again")).to_be_visible()
        return
    expect(page.get_by_text('The pedal runs test firmware "1.3.73 tremolo abc1234" (1.3.73).')).to_be_visible()
    page.get_by_role("button", name="Back to installed firmware").click()
    expect(page.get_by_text("The pedal runs its installed firmware, 1.3.73.")).to_be_visible()

    page.get_by_role("checkbox").check()
    expect(page.get_by_role("checkbox")).to_be_checked()
    assert dev.S["pfw"]["auto"] is True
    page.get_by_role("button", name="Delete the test firmware").click()
    expect(page.get_by_text("No test firmware on the controller yet")).to_be_visible()
    assert dev.S["pfw"]["file"] is None


@pytest.mark.parametrize("kind, accept", [("page", ""), ("wide", ".orb")])
def test_pedal_file_window(request, kind, accept):      # only .orb files on a computer; phones would grey them out
    page = request.getfixturevalue(kind)
    page.get_by_role("button", name="More", exact=True).click()
    with page.expect_file_chooser() as c:
        page.get_by_role("button", name="Choose a file (.orb)").click()
    assert c.value.element.evaluate("f => f.accept") == accept


# ---- the sound editor

def tone(name):
    return next(t for t in dev.S["tones"] if t["name"] == name)


def st_of(name):
    return bytes.fromhex(tone(name)["st"])


def heard(page):                                   # what the controller was last told to play
    while page.evaluate("sending || again"):
        page.wait_for_timeout(20)
    return bytes.fromhex(dev.S["edit"]["st"])


def block(page, b):
    return page.locator(f'li[data-block="{b}"]')


def drag(page, b, to):
    a, z = block(page, b).locator(".grip").bounding_box(), to.bounding_box()
    page.mouse.move(a["x"] + 8, a["y"] + 12)
    page.mouse.down()
    for i in range(1, 11):
        page.mouse.move(a["x"] + 8, a["y"] + 12 + (z["y"] + z["height"] - 4 - a["y"] - 12) * i / 10)
    page.mouse.up()


def open_sound(page, name):
    page.get_by_role("button", name="Sounds", exact=True).click()
    page.get_by_role("button", name="Edit " + name, exact=True).click()
    expect(page.get_by_role("heading", name=name)).to_be_visible()


def test_sound_settings(page):
    open_sound(page, "Lead Boost")
    old = bytes.fromhex(tone("Lead Boost")["st"])
    assert heard(page) == old and dev.S["edit"]["hear"]
    page.screenshot(path=OUT / "editor.png", full_page=True)
    block(page, 7).locator(".name").click()                        # the delay
    page.screenshot(path=OUT / "editor_block.png")
    s = page.get_by_role("slider", name="Feedback")
    s.fill(str(old[18 + 42 + 3] + 3))
    st = heard(page)
    assert st[18 + 42 + 3] == old[18 + 42 + 3] + 3 and st[:60] == old[:60] and tone("Lead Boost")["st"] == old.hex()
    page.get_by_label("Kind of effect").select_option("Reverb")    # two are the limit, and one is there
    st = heard(page)
    assert (st[60 + 1], st[60 + 2]) == (10 << 3, 62)
    block(page, 11).locator(".name").click()
    page.get_by_label("Kind of effect").select_option("Reverb")
    expect(page.get_by_text("can't run more than 2")).to_be_visible()
    assert heard(page) == st
    page.get_by_role("button", name="Undo").click()
    page.get_by_role("button", name="Turn off Reverb", exact=False).click()
    assert heard(page)[18 + 48] == 0
    page.get_by_role("button", name="Undo").click()
    page.get_by_role("button", name="Undo").click()                # the slider
    assert heard(page) == old
    expect(page.get_by_role("button", name="Save", exact=True)).to_be_disabled()


def test_pitch_units(page):                        # as the OpenRig app shows them (fx.c's curves)
    open_sound(page, "Lead Boost")
    block(page, 7).locator(".name").click()
    page.get_by_label("Kind of effect").select_option("Pitch")

    def shows(model, name, value, text):
        page.get_by_label("Type").select_option(str(8 << 3 | model))
        page.get_by_role("slider", name=name).fill(str(value))
        expect(page.locator(".slide", has=page.get_by_role("slider", name=name)).locator(".small")).to_have_text(text)

    for value, text in [(95, "+1 oct"), (58, "-2 st"), (64, "0 st"), (0, "-2 oct"), (127, "+2 oct"), (69, "+2 st")]:
        shows(7, "Interval", value, text)
    shows(7, "Rise", 34, "148 ms")
    shows(7, "Fall", 127, "2.00 s")
    shows(7, "Mix", 127, "100%")
    shows(4, "Pitch", 101, "+7.0 st")
    shows(4, "Pitch", 0, "-12.0 st")
    shows(5, "Drop", 11, "-1 (Eb)")
    shows(5, "Drop", 127, "-12 (-1 oct)")
    shows(5, "Tracking", 32, "25%")
    shows(3, "Detune", 34, "±13 cents")
    shows(6, "Key", 127, "B")
    shows(6, "Scale", 0, "Major")
    shows(6, "Interval", 73, "+3rd")
    shows(6, "Mix", 64, "50% (dual)")
    shows(0, "Octave", 72, "57%")
    assert heard(page)[18 + 7 * 6 + 1] == 8 << 3


def tap_unit(st, u=0):                             # block, flags, 4 x [time, feedback, pan, level]
    a = st[208 + u * 22:230 + u * 22]
    return a[0], a[1], [[a[2 + i * 5] << 7 | a[3 + i * 5], *a[4 + i * 5:7 + i * 5]] for i in range(4)]


def drag_tap(page, frm, to):                       # (share of the timeline, level) to (share, level)
    page.locator(".taps svg").scroll_into_view_if_needed()
    box = page.locator(".taps svg").bounding_box()
    at = lambda x, lvl: (box["x"] + 1 + 14 + x * (box["width"] - 2 - 28), box["y"] + 1 + 118 - lvl / 127 * 90)
    page.mouse.move(*at(*frm))
    page.mouse.down()
    for i in range(1, 9):
        page.mouse.move(*at(frm[0] + (to[0] - frm[0]) * i / 8, frm[1] + (to[1] - frm[1]) * i / 8))
    page.mouse.up()


def test_four_tap_delay(page):                     # the song playing is at 113 BPM
    open_sound(page, "Lead Boost")
    expect(page.get_by_label("Tempo (BPM)")).to_have_attribute("placeholder", "113")
    block(page, 7).locator(".name").click()
    page.get_by_label("Type").select_option(str(9 << 3 | 6))
    expect(page.get_by_label("Delay time")).to_have_count(0)         # the taps are the delay times
    expect(page.get_by_role("slider", name="Time", exact=True)).to_have_count(0)
    expect(page.get_by_text("The pedal's own pattern · drag a tap to make it yours")).to_be_visible()
    follow, fixed = (page.get_by_role("button", name=n, exact=True) for n in ("Follow the song's tempo", "Fixed milliseconds"))
    expect(follow).to_have_attribute("aria-pressed", "true")
    st = heard(page)
    assert st[18 + 42 + 1] == 9 << 3 | 6 and st[208] == 127 == st[230] and st[252 + 7] == 1
    page.get_by_label("Tap 1 time as a note").select_option(label="Dotted 1/8")
    original = [[2048, 127, 35, 123], [4096, 127, 92, 127], [6144, 127, 30, 123], [8192, 127, 97, 127]]
    picked = heard(page)
    assert tap_unit(picked) == (7, 0, [[6144, 127, 35, 123]] + original[1:])
    expect(page.locator("button", has_text="Reset taps")).to_be_visible()
    note = page.get_by_label("Tap 1 time as a note")
    assert note.evaluate("s => [...s.options].map(o => o.textContent)") == [
        "1/32", "1/16 triplet", "1/16", "1/8 triplet", "Dotted 1/16", "1/8", "1/4 triplet", "Dotted 1/8", "1/4", "1/2 triplet",
        "Dotted 1/4", "1/2", "Dotted 1/2"]                          # in order; a whole note is over the pedal's 2 s at 113 BPM
    note.select_option(label="Dotted 1/2")                          # needs a longer Time: the others stay on their notes
    st = heard(page)
    assert st[252 + 7] == 5 and [t[0] for t in tap_unit(st)[2]] == [12288, 2048, 3072, 4096]
    expect(page.get_by_text("Dotted 1/2 · 1593 ms")).to_be_visible()
    note.select_option(label="Dotted 1/8")
    assert heard(page) == picked
    page.get_by_role("button", name="Edit tap 2").click()
    drag_tap(page, (0.25, 127), (0.75, 64))                         # a dotted 1/4, at about half the level
    block_, flags, taps = tap_unit(heard(page))
    assert taps[1][:3] == [12288, 127, 92] and abs(taps[1][3] - 64) <= 1 and taps[0] == [6144, 127, 35, 123]
    expect(page.get_by_text("Dotted 1/4 · 796 ms")).to_be_visible()
    page.screenshot(path=OUT / "editor_taps.png", full_page=True)
    page.get_by_role("button", name="Undo").click()                 # the whole drag is one step
    assert heard(page) == picked
    page.get_by_role("button", name="Edit tap 1").click()
    page.get_by_role("slider", name="Tap 1 feedback").fill("0")
    assert tap_unit(heard(page))[2][0] == [6144, 0, 35, 123]
    before = heard(page)
    fixed.click()                                                    # the taps stay where they are, in ms
    _, flags, taps = tap_unit(heard(page))
    assert flags == 1 and taps[0][0] == round(0.75 * 60000 / 113 / 2000 * 16383) and taps[3][0] == round(60000 / 113 / 2000 * 16383)
    expect(page.get_by_text("These times stay the same at any tempo. The notes shown are at 113 BPM.")).to_be_visible()
    follow.click()                                                   # and back on their notes
    assert heard(page) == before
    # A sound from before, its taps shares of a 1/8: shown as the notes they play, the same after a change of something else
    page.evaluate("change(() => { ed.st[AT.div + 7] = 3; })")
    expect(page.get_by_text("Dotted 1/16 · 199 ms")).to_be_visible()
    page.get_by_role("slider", name="Tap 1 pan").fill("64")
    st = heard(page)
    assert st[252 + 7] == 1 and [t[0] for t in tap_unit(st)[2]] == [3072, 2048, 3072, 4096]
    # ... and of a Time set by hand: fixed times
    page.evaluate("change(() => { ed.st[AT.div + 7] = 0; fx(7)[2] = 64; })")
    expect(fixed).to_have_attribute("aria-pressed", "true")
    page.get_by_role("slider", name="Tap 1 pan").fill("35")
    _, flags, taps = tap_unit(heard(page))
    assert flags == 1 and abs(taps[0][0] - 0.375 * 622 / 2000 * 16383) < 5
    page.locator("button", has_text="Reset taps").click()
    st = heard(page)
    assert tap_unit(st) == (127, 0, [[0, 0, 64, 0]] * 4) and st[252 + 7] == 1
    expect(follow).to_have_attribute("aria-pressed", "true")
    page.locator("button", has_text="Dual delay (2 taps)").click()
    assert tap_unit(heard(page)) == (7, 0, [[6144, 127, 12, 120], [8192, 127, 115, 120], [0, 0, 64, 0], [0, 0, 64, 0]])
    page.get_by_label("Snap to").select_option("off")
    expect(page.get_by_label("Tap 1 time as a note")).to_have_count(0)
    page.get_by_label("Snap to").select_option("all")
    page.get_by_label("Type").select_option(str(9 << 3 | 0))       # not a 4-tap any more: its taps go
    assert heard(page)[208] == 127


def test_sound_extras(page):
    open_sound(page, "Lead Boost")
    block(page, 7).locator(".name").click()                        # the delay
    page.get_by_role("slider", name="Wet low cut").fill("40")
    page.get_by_role("slider", name="Ducking").fill("30")
    page.get_by_label("Kill Dry (100% wet)").check()
    st = heard(page)
    assert (st[202], st[266], st[206] & 1) == (40, 30, 1)
    block(page, 0).locator(".name").click()                        # the gate
    page.get_by_role("button", name="Guitar in").click()
    assert heard(page)[206] & 2
    block(page, 5).locator(".name").click()                        # the EQ, a tone stack
    page.get_by_role("slider", name="Low cut", exact=True).fill("50")
    page.get_by_label("Low cut slope").select_option(label="24 dB/oct")
    st = heard(page)
    assert st[195] == 50 and st[206] >> 2 & 3 == 3
    page.get_by_label("Type").select_option(str(4 << 3 | 4))       # the 3-band parametric: its own bands
    st = heard(page)
    assert list(st[151:160]) == [33, 64, 24, 68, 64, 38, 97, 64, 24] and st[182] == 0x43
    page.get_by_role("button", name="Edit band 2").click()
    page.get_by_role("slider", name="Band 2 gain").fill("80")
    page.get_by_role("button", name="Edit band 3").click()
    page.get_by_label("Band 3 shape").select_option(label="Bell")
    st = heard(page)
    page.screenshot(path=OUT / "editor_eq.png", full_page=True)
    assert st[155] == 80 and st[182] == 0x41
    page.get_by_label("Type").select_option(str(4 << 3 | 6))       # touched: the bands stay
    assert heard(page)[151:183] == st[151:183]
    page.get_by_role("button", name="5-Band", exact=True).click()
    assert heard(page)[182] == 0x45
    page.get_by_role("button", name="Undo").click()
    page.get_by_role("button", name="Undo").click()
    page.get_by_role("button", name="Undo").click()
    page.get_by_role("button", name="Undo").click()                 # back to the bands as they started
    page.get_by_label("Type").select_option(str(4 << 3 | 5))       # untouched: the graphic's bands
    st = heard(page)
    assert list(st[151:154]) == [8, 64, 50] and st[182] == 0x40
    page.get_by_role("slider", name="1 kHz gain").fill("20")
    assert heard(page)[151 + 5 * 3 + 1] == 20
    block(page, 11).locator(".name").click()
    page.get_by_label("Kind of effect").select_option("12")         # Audio Freeze
    expect(page.get_by_role("slider", name="Motion")).to_have_value("33")
    page.get_by_role("slider", name="Motion").fill("127")
    assert heard(page)[267] == 127


def test_shimmer_plate(page):                                      # OpenRig 1.5.14, pedal firmware 1.3.71
    t = tone("Lead Boost")
    st = bytearray.fromhex(t["st"])
    st[207], st[197] = 2, 1                                        # kept by 3.7 or 3.8: 197 isn't the interval yet
    t["st"] = st.hex()
    open_sound(page, "Lead Boost")
    st = heard(page)
    assert (st[207], st[197], st[266]) == (3, 0, bytes.fromhex(t["st"])[266])
    block(page, 8).locator(".name").click()                        # the reverb
    expect(page.get_by_role("group", name="Interval")).to_have_count(0)
    page.get_by_label("Type").select_option(str(10 << 3 | 7))
    st = heard(page)
    assert st[18 + 8 * 6 + 1] & 7 == 7 and list(st[18 + 8 * 6 + 2:18 + 8 * 6 + 6]) == [100, 36, 52, 84]
    expect(page.get_by_role("slider", name="Shimmer")).to_have_value("84")
    expect(page.get_by_role("button", name="+1 oct", exact=True)).to_have_attribute("aria-pressed", "true")
    expect(page.locator(".warn")).to_have_count(0)                 # the pedal has 1.3.73
    page.get_by_role("button", name="+1 oct & +5th").click()
    assert heard(page)[197] == 2
    page.get_by_role("button", name="-1 oct").click()
    assert heard(page)[197] == 3
    expect(page.get_by_role("button", name="-1 oct")).to_have_attribute("aria-pressed", "true")
    page.screenshot(path=OUT / "editor_shimmer.png", full_page=True)
    page.get_by_role("button", name="Undo").click()
    assert heard(page)[197] == 2
    dev.S["pedal"] = "1.3.68"
    page.wait_for_timeout(2500)                                    # the page asks /api/now every second or so
    block(page, 7).locator(".name").click()
    block(page, 8).locator(".name").click()
    expect(page.get_by_text("plays the Shimmer Plate as a Hall")).to_be_visible()
    block(page, 7).locator(".name").click()                        # the delay: 1/16 of the song's tempo
    page.get_by_label("Delay time").select_option(label="1/16 of the song's tempo")
    assert heard(page)[252 + 7] == 6


def test_sound_tempo(page):                                        # the song playing: Can't Stop This Feeling, 113 BPM
    page.evaluate("id => openEditor(id, {song: 5, part: 0})", tone("Lead Boost")["id"])         # from a song part: the song's tempo
    field = page.get_by_label("Tempo (BPM)")
    expect(field).to_have_value("113")
    expect(page.locator(".tempo .small")).to_have_text("the song's")
    field.fill("90.5")
    field.press("Tab")
    expect(page.get_by_role("button", name="Back to the song's tempo")).to_be_visible()
    assert dev.S["tempo"] == (5, 90.5)
    expect(page.locator(".tempo .small")).to_have_text("for now")
    page.screenshot(path=OUT / "editor_tempo.png")
    page.get_by_role("button", name="Back to the song's tempo").click()
    expect(field).to_have_value("113")
    assert dev.S["tempo"] is None
    field.fill("500")
    field.press("Tab")
    expect(page.get_by_text("between 20 and 400")).to_be_visible()
    expect(field).to_have_value("113")
    assert dev.S["tempo"] is None
    for _ in range(5):                                             # 0.3 s apart: about 190, well away from the song's 113
        page.get_by_role("button", name="Tap the tempo").click()
        page.wait_for_timeout(300)
    assert 150 <= dev.S["tempo"][1] <= 210
    assert song("Can't Stop This Feeling")["bpm"] == 113               # only the song page changes it
    assert not dev.S["edit"]["own"] and not dev.S["edit"]["bpm"] and not page.evaluate("unkept()")        # nothing of the sound changed
    expect(page.get_by_role("button", name="Make it the tempo", exact=False)).to_have_count(0)


def test_sound_bpm_phone(page):
    open_sound(page, "Lead Boost")
    field = page.get_by_label("Tempo (BPM)")
    field.fill("96")
    page.get_by_role("button", name="Save", exact=True).click()    # there without leaving the field first
    expect(page.get_by_text("Saved", exact=True).first).to_be_visible()
    page.wait_for_timeout(200)
    assert tone("Lead Boost")["bpm"] == 96
    page.screenshot(path=OUT / "editor_sound_bpm.png")


def test_expression_pedals_phone(page):
    open_sound(page, "Lead Boost")
    a = page.get_by_label("Expression pedal A")
    expect(a).to_have_value("0")
    a.select_option("Volume")
    expect(page.get_by_text("Volume, at the mixer: heel down is silent")).to_be_visible()   # whatever is in the paths
    page.evaluate("change(() => { const b = order().find(b => catOf(b, fx(b)[1]) === 9); ed.st[AT.lane + b] = 1; })")   # but a delay
    expect(page.get_by_text("can't silence Path B:")).to_be_visible()                   # it has a cab only
    page.screenshot(path=OUT / "editor_pedals.png")
    assert page.evaluate("document.documentElement.scrollWidth <= innerWidth")
    assert page.locator(".pedals").evaluate("e => e.scrollWidth <= e.clientWidth")
    page.get_by_label("Add a control to Pedal B").select_option(label="Blend")
    heard(page)
    assert dev.S["edit"]["mv"] == [[2, 14, 0, 88, 0, dev.S["edit"]["mv"][0][5]]]
    page.locator(".pedals").screenshot(path=OUT / "editor_pedal_cards.png")
    assert page.evaluate("document.documentElement.scrollWidth <= innerWidth")
    page.evaluate("undo()")
    page.evaluate("change(() => { split()[0] = 0; })")
    expect(page.get_by_text("Volume, at the amps' Output: heel down is silent")).to_be_visible()
    page.evaluate("change(() => { fx(3)[0] = 0; })")
    expect(page.get_by_text("can't silence this sound:")).to_be_visible()
    page.evaluate("undo(); undo()")
    expect(page.get_by_text("can't silence Path B:")).to_be_visible()
    page.evaluate("undo()")
    expect(page.get_by_text("at the mixer")).to_be_visible()
    for name, job in (("Volume, slower start", 4), ("Volume, linear", 3), ("Volume", 1)):
        a.select_option(label=name)
        expect(page.get_by_text("at the mixer")).to_be_visible()
        heard(page)
        assert dev.S["edit"]["exp"] == [job, 0]
    heard(page)
    assert dev.S["edit"]["exp"] == [1, 0]
    page.get_by_role("button", name="Save", exact=True).click()
    expect(page.get_by_text("Saved", exact=True).first).to_be_visible()
    page.wait_for_timeout(200)
    assert tone("Lead Boost")["exp"] == [1, 0]


def test_sound_order_and_paths(page):
    open_sound(page, "Ambient Stereo")
    old = heard(page)
    assert old[116] == 0 and list(old[4:18])[:3] == [0, 1, 9]
    drag(page, 0, block(page, 9))
    assert list(heard(page)[4:18])[:3] == [1, 9, 0] and heard(page)[102:116] == old[102:116]
    page.get_by_label("Paths").select_option("Two paths, each with the full sound")
    expect(page.get_by_text("Path B", exact=True)).to_be_visible()
    page.screenshot(path=OUT / "editor_paths.png", full_page=True)
    drag(page, 0, page.locator('li[data-lane="2"]'))
    st = heard(page)
    assert st[116] == 1 and st[102] == 2
    page.get_by_role("button", name="Pan A left and B right").click()
    assert list(heard(page)[121:123]) == [12, 115]
    expect(page.get_by_role("slider", name="B pan")).to_have_value("115")
    page.get_by_role("button", name="Centre both").click()
    assert list(heard(page)[121:123]) == [64, 64]
    page.get_by_role("button", name="Undo").click()
    assert list(heard(page)[121:123]) == [12, 115]
    page.locator(".card", has=page.get_by_label("Paths")).screenshot(path=OUT / "editor_mixer.png")
    page.get_by_role("slider", name="B pan").fill("127")
    page.get_by_label("Paths").select_option("Two paths: lows to A, highs to B")
    st = heard(page)
    assert (st[116], st[117], st[122]) == (1, 1, 127)


def test_sound_amps_and_cabs(page):
    open_sound(page, "Lead Boost")
    vox = tone("LP Vox/Match")["a"]
    block(page, 4).locator(".name").click()
    page.get_by_label("Type").select_option(dev.S["captures"][vox[1]][1])
    st = heard(page)
    assert dev.S["edit"]["a"][1] == vox[1] and st[42] == 1 and st[43] == 0
    page.get_by_label("Type").select_option("Roland JC-120 Jazz Chorus (Pristine Solid-State)")
    st = heard(page)
    assert dev.S["edit"]["a"][1] == "" and list(st[42:48]) == [1, 3, 40, 48, 72, 64]
    page.get_by_label("Type").select_option("None")
    assert heard(page)[42] == 0
    block(page, 13).locator(".name").click()
    assert "Long cab" not in page.get_by_label("Type").inner_text()
    page.get_by_label("Type").select_option("Short cab")
    heard(page)
    block(page, 12).locator(".name").click()
    page.get_by_label("Type").select_option("Long cab")
    heard(page)
    assert dev.S["edit"]["a"][2:] == ["1111111111111111", ""]


def test_sound_for_one_part(page):
    open_song(page, "Jolene")
    p = song("Jolene")["parts"][0]
    trem = tone("Test Tremolo")
    p["tweaks"] = [11, bytes.fromhex(trem["st"])[18 + 67], 2, 99]
    dev.S["rev"] += 1
    expect(page.get_by_text("Has settings of its own")).to_be_visible()
    page.evaluate("document.activeElement.blur()")
    page.get_by_role("button", name="Edit the sound of Trem").click()
    expect(page.get_by_text("Includes the settings")).to_be_visible()
    assert heard(page)[18 + 66 + 3] == 99
    page.remove_listener("dialog", page.accept)
    page.once("dialog", lambda d: d.accept("Jolene Trem"))
    page.get_by_role("button", name="Save for this part only").click()
    expect(page.get_by_role("heading", name="Jolene Trem")).to_be_visible()
    saved(page)
    p = song("Jolene")["parts"][0]
    assert p["tone"] == tone("Jolene Trem")["id"] and "tweaks" not in p and tone("Test Tremolo") == trem
    assert bytes.fromhex(tone("Jolene Trem")["st"])[18 + 66 + 3] == 99
    page.get_by_role("button", name="Back").click()                # nothing unsaved: no question asked
    expect(page.get_by_label("Name of the song")).to_have_value("Jolene")
    page.wait_for_timeout(200)
    assert dev.S["edit"] is None


def test_sound_save_compare_and_leave(page):
    open_sound(page, "Lead Boost")
    old = tone("Lead Boost")["st"]
    block(page, 2).locator(".top button").last.click()             # drive off
    page.get_by_role("button", name="Compare").click()
    assert heard(page).hex() == old
    page.get_by_role("button", name="Compare").click()
    assert heard(page)[18 + 12] == 0
    dev.S["edit"]["hear"] = False                                  # a footswitch was pressed
    page.get_by_role("button", name="Hear it").click()
    assert heard(page)[18 + 12] == 0 and dev.S["edit"]["hear"]
    page.remove_listener("dialog", page.accept)
    page.once("dialog", lambda d: d.dismiss())
    page.locator("nav").get_by_role("button", name="Songs", exact=True).click()
    expect(page.get_by_role("heading", name="Lead Boost")).to_be_visible()
    page.get_by_role("button", name="Save", exact=True).click()
    expect(page.get_by_text("Saved", exact=True).last).to_be_visible()
    page.locator("nav").get_by_role("button", name="Songs", exact=True).click()
    expect(page.get_by_role("searchbox")).to_be_visible()
    assert bytes.fromhex(tone("Lead Boost")["st"])[18 + 12] == 0


# ---- adding files

def starter_weights(name):                         # (hash, bytes) of the amp 1 capture of a starter sound
    raw, at = (dev.LIB / "starter.bin").read_bytes(), 0
    while raw[at + 1:at + 25].rstrip(b"\0").decode() != name:
        at += 300
        for _ in range(4):
            at += 31 + struct.unpack("<H", raw[at + 1:at + 3])[0]
    data = raw[at + 331:at + 331 + 7484]
    return dev.fnv(bytes(4), data), data


DILATIONS = [1, 3, 7, 17, 41, 101, 239] * 2 + [1, 13] + [1, 3, 7, 17, 41, 101, 239]


def nam(data, **layer):                            # as TONE3000 writes it: in a container, after the big model
    small = {"architecture": "WaveNet", "sample_rate": 48000, "weights": list(struct.unpack("<1871f", data)),
             "config": {"layers": [{"input_size": 1, "channels": 3, "bottleneck": 3, "dilations": DILATIONS,
                                    "kernel_sizes": [6] * 14 + [15] * 2 + [6] * 7, "head": {"kernel_size": 16},
                                    "head1x1": {"active": False}, "layer1x1": {"active": True},
                                    "activation": [{"type": "LeakyReLU", "negative_slope": 0.01}] * 23, "gating_mode": ["none"] * 23,
                                    **layer}]}}
    big = {"architecture": "WaveNet", "weights": [0.0] * 100, "config": {"layers": [{"channels": 8}]}}
    return json.dumps({"architecture": "SlimmableContainer", "metadata": {"name": "Nice Amp", "loudness": -21.5},
                       "config": {"submodels": [{"model": big}, {"model": small}]}}).encode()


def changed(data, n):                              # another capture: the hash differs
    return struct.pack("<f", n) + data[4:]


def wav(samples, rate=48000, channels=1):
    d = b"".join(struct.pack("<h", s) * channels for s in samples)
    return b"RIFF" + struct.pack("<I", 36 + len(d)) + b"WAVEfmt " + struct.pack("<IHHIIHH", 16, 1, channels, rate, rate * 2 * channels, 2 * channels, 16) \
        + b"data" + struct.pack("<I", len(d)) + d


def add(page, button, *files):
    with page.expect_file_chooser() as c:
        page.get_by_role("button", name=button).click()
    c.value.set_files([{"name": n, "mimeType": "application/octet-stream", "buffer": b} for n, b in files])


def row(page, name):
    return page.locator("li.block").filter(has=page.get_by_label("Add " + name, exact=True))


def test_add_files(page):
    h, data = starter_weights("LP Vox/Match")
    page.get_by_role("button", name="Sounds", exact=True).click()
    short, long = [0] * 20 + [30000, -9000] + [0] * 500, [0] * 20 + [30000] + ([4000] * 8 + [-4000] * 8) * 300
    add(page, "Add files", ("model-123-Nice-Amp.nam", nam(changed(data, 0.5))), ("Known.nam", nam(data)), ("old.nam", nam(data, channels=8)),
        ("A very long name of a cab 01.wav", wav(short)), ("A very long name of a cab 02.wav", wav(long, 96000, 2)),
        ("song.wav", wav([0, 9] * 300000)), ("pack.zip", b"PK"), ("broken.nam", b"{"))
    expect(page.get_by_role("heading", name="Add to the controller")).to_be_visible()
    page.screenshot(path=OUT / "import.png", full_page=True)
    expect(page.get_by_text('You have this one already: "DMBL TD 1 OD 1"')).to_be_visible()
    for why in ("of a kind the pedal can't run", "that is a recording", "Unpack the zip", "damaged"):
        expect(page.get_by_text(why)).to_be_visible()
    row(page, "A very long..f a cab 02").get_by_role("combobox").select_option("1")
    row(page, "A very long..f a cab 01").get_by_label("Name", exact=True).fill("My cab – é")
    page.get_by_role("button", name="Add", exact=True).click()
    expect(page.get_by_text("Added: 3 captures.")).to_be_visible()
    page.get_by_role("button", name="OK").click()
    new = {c[1]: c for c in dev.S["captures"].values() if c[0] in dev.S["data"]}
    assert set(new) == {"Nice Amp", "My cab - e", "A very long..f a cab 02"}
    amp, cab, full = new["Nice Amp"], new["My cab - e"], new["A very long..f a cab 02"]
    assert amp[2:] == [7484, -21.5, 1] and dev.S["data"][amp[0]][4:] == changed(data, 0.5)
    assert (cab[2], full[2]) == (2048, 4096)
    pcm, scale = struct.unpack("<1024h", dev.S["data"][cab[0]][4:]), struct.unpack("<f", dev.S["data"][cab[0]][:4])[0]
    assert pcm[4:6] == (32767, -9830) and not any(pcm[:4] + pcm[6:])          # the silence before it is cut to 4 samples
    assert abs(sum((p * scale) ** 2 for p in pcm) ** 0.5 - 0.85) < 1e-4
    expect(page.get_by_label("Name of the capture").first).to_be_visible()
    page.screenshot(path=OUT / "captures.png", full_page=True)


def test_rename_and_delete_a_capture(page):
    page.get_by_role("button", name="Sounds", exact=True).click()
    expect(page.get_by_role("button", name="Delete capture DMBL TD 1 OD 1")).to_be_disabled()           # sounds use it
    f = page.locator("li").filter(has=page.get_by_label("Delete capture Short cab")).get_by_label("Name of the capture")
    f.fill("Tweed")
    f.press("Enter")
    page.get_by_role("button", name="Delete capture Tweed").click()
    expect(page.get_by_role("button", name="Delete capture Tweed")).to_have_count(0)
    assert "2222222222222222" not in dev.S["captures"]


def test_load_into_the_sound_being_edited(page):
    h, data = starter_weights("LP Vox/Match")
    open_sound(page, "Lead Boost")
    block(page, 4).locator(".name").click()
    add(page, "Load a capture", ("amp.nam", nam(changed(data, 0.25))))
    expect(page.get_by_text('Loaded "amp"')).to_be_visible()
    st, key = heard(page), dev.S["edit"]["a"][1]
    assert dev.S["captures"][key][1] == "amp" and st[42:44] == bytes([1, 0]) and st[45] == 96           # -21.5 to -18 dB
    block(page, 12).locator(".name").click()
    add(page, "Load a cab", ("amp.nam", nam(data)))
    expect(page.get_by_text("This is an amp capture")).to_be_visible()
    add(page, "Load a cab", ("V30.wav", wav([9000] + [4000, -4000] * 900)))
    expect(page.get_by_text('Loaded "V30"')).to_be_visible()
    heard(page)
    assert dev.S["captures"][dev.S["edit"]["a"][2]][1:3] == ["V30", 2048]
    page.get_by_label("Type").select_option("Long cab")
    heard(page)
    block(page, 13).locator(".name").click()
    page.get_by_label("Type").select_option("Short cab")
    expect(page.get_by_text("also takes the room of Cab 2")).to_be_visible()
    assert dev.S["edit"]["a"][2:] == ["1111111111111111", ""]


def preset(name, **more):
    return {"name": name, "capture_path": None, "gain": 70, "bass": 60, "mid": 61, "treble": 62, "volume": 63, "color_idx": 2, "route_mode": 0,
            "fx": [{"enabled": i in (3, 12), "model": 1 if i == 12 else 0, "p": [i, 2, 3, 4]} for i in range(14)], **more}


def bundle(files=None, **what):
    return json.dumps({"format": "tonex-one-open-bundle", "version": 1, "files": files or {}, **what}).encode()


def test_openrig_files(page):
    h, data = starter_weights("LP Vox/Match")
    files = {"0011_x": {"filename": "Plexi.nam", "data_b64": base64.b64encode(nam(changed(data, 0.125))).decode()}}
    newer = preset("From 1.5", nam_cal={"units": [{"in_cal_on": False, "out_mode": "Normalized", "in_db10": 0, "out_db10": -35},
                                                   {"in_cal_on": False, "out_mode": "Raw", "in_db10": 0, "out_db10": 0}]},
                   eq_cut_ext={"entries": [{"blk": 10, "lo_cc": 20, "hi_cc": 100, "lo_slope": 1, "hi_slope": 0}] +
                               [{"blk": 127, "lo_cc": 0, "hi_cc": 127, "lo_slope": 0, "hi_slope": 0}] * 2},
                   fx_tone={"dly_lo_cc": 0, "dly_hi_cc": 127, "rev_lo_cc": 0, "rev_hi_cc": 127, "flags": 0, "dly_duck_cc": 40, "frz_motion_cc": 0,
                            "rev_ext": 1})
    newer["fx"][9] = {"enabled": True, "model": 15 << 3, "p": [127, 64, 64, 0]}        # Dynamic EQs in the Reverb and Comp blocks
    newer["fx"][1] = {"enabled": True, "model": 15 << 3, "p": [90, 64, 64, 0]}
    band = lambda *v: dict(zip(("freq_cc", "q_cc", "gain_cc", "range_cc", "thr_cc", "att_cc", "rel_cc", "flags"), v))
    dyn = lambda first: {"bands": [band(first, 2, 3, 4, 5, 6, 7, 9)] + [band(1, 2, 3, 4, 5, 6, 7, 8)] * 3}
    newer["dyneq"] = {**dyn(50), "blocks": [None] * 9 + [dyn(60)] + [None] * 4}
    eq = lambda gain, low: {"bands": [{"freq_cc": 8 + i * 12, "gain_cc": gain, "q_cc": 50} for i in range(10)],
                            "level_cc": 64, "flags": 64, "low_cut_cc": low, "high_cut_cc": 127}
    newer["fx"][10] = {"enabled": True, "model": 4 << 3 | 5, "p": [64] * 4}            # OpenRig 1.5.20: two EQs, each with its bands
    newer["fx"][5] = {"enabled": True, "model": 5, "p": [64] * 4}
    newer["eq_ext"] = {**eq(70, 0), "blocks": {"5": eq(90, 30), "10": eq(80, 0)}}
    lists = [{"name": "Old", "slots": [preset("Other")]},
             {"name": "Gig", "slots": [preset("Lead Boost", capture_path="embedded://0011_x", split={"enabled": True, "split_type": 1, "xover_cc": 5, "level_a": 6,
                                       "level_b": 7, "pan_a": 8, "pan_b": 9, "flags": 1, "blend_cc": 10}), preset("Plain"), preset("Plain", volume=1),
                                       preset("Gone", capture_path="C:\\x.nam"), {**preset(""), "fx": []}, newer]}]
    page.get_by_role("button", name="Sounds", exact=True).click()
    add(page, "Add files", ("my.txbackup", bundle(files, kind="full_backup", setlists=lists, active_setlist=1)))
    expect(page.get_by_text("Replaces your sound with this name")).to_be_visible()
    expect(page.get_by_text("Its amp 1 recording is missing from the file.")).to_be_visible()
    expect(page.get_by_text("Copied without NAM calibration: newer")).to_be_visible()
    expect(page.get_by_text("Copied without")).to_have_count(1)
    page.screenshot(path=OUT / "import_openrig.png", full_page=True)
    was, n = tone("Lead Boost")["id"], len(dev.S["tones"])
    page.get_by_role("button", name="Add", exact=True).click()
    expect(page.get_by_text("Added: 1 capture and 4 sounds.")).to_be_visible()
    t, plain = tone("Lead Boost"), tone("Plain")
    st = bytes.fromhex(t["st"])
    newest = bytes.fromhex(tone("From 1.5")["st"])
    assert newest[18 + 9 * 6:20 + 9 * 6] == bytes([1, 120]) and (newest[207], newest[266], newest[267]) == (3, 40, 0)   # ducking kept
    own = lambda b: newest[275 + b * 35:275 + b * 35 + 35]  # each EQ's own: block 10 comes first in the chain, so its are the sound's
    assert newest[152] == 80 and own(5)[1] == 90 and newest[195] == 30 and own(10) == bytes(32) + bytes([20, 100, 65])
    assert [newest[767 + b * 32:767 + b * 32 + 9] for b in (9, 1)] == [bytes([f, 2, 3, 4, 5, 6, 7, 9, 1]) for f in (60, 50)]     # its own, and the preset's
    assert newest[197] == 1 and st_of("Plain")[197] == 0                                                         # and the interval
    assert t["id"] == was and len(dev.S["tones"]) == n + 3 and dev.S["captures"][t["a"][0]][1] == "Plexi"
    assert st[268:275] == bytes([70, 60, 61, 62, 63, 2, 64]) and st[38] == 70 and st[50:53] == bytes([60, 61, 62])
    assert st[116:125] == bytes([1, 1, 5, 6, 7, 8, 9, 1, 10]) and st[18 + 12 * 6:24 + 12 * 6] == bytes([1, 1, 12, 2, 3, 4])
    assert plain["a"] == [starter_weights("Lead Boost")[0], "", "", ""]          # OpenRig's built-in capture
    assert bytes.fromhex(tone("Plain (2)")["st"])[272] == 1
    page.get_by_role("button", name="OK").click()
    v16 = preset("From 1.6", v16_extras={"flags": 7, "looper_pos": 1, "fx_out_vol": [64] * 13 + [90], "fx_ext_p": [[b, 1, 1, 1] for b in range(14)]},
                 mtap={"units": [{"block": 7, "flags": 2, "taps": [{"time": 4096, "fb": 127, "pan": 64, "lvl": v} for v in (38, 30, 127, 0)]},
                                 {"block": 9, "flags": 1, "taps": [{"time": 4096, "fb": 127, "pan": 64, "lvl": 38}] * 4}]})
    v16["fx"][2]["model"], v16["fx"][10]["model"], v16["fx"][7]["model"] = 13 << 3 | 4, 15 << 3 | 1, 9 << 3 | 6
    add(page, "Add files", ("new.txpreset", bundle(kind="preset", preset=v16)))
    page.get_by_role("button", name="Add", exact=True).click()
    expect(page.get_by_text("Added: 0 captures and 1 sound.").or_(page.get_by_text("Added: 1 sound."))).to_be_visible()
    st = st_of("From 1.6")
    assert st[695:697] == bytes([3, 1]) and st[697:711] == bytes(13) + bytes([90])
    assert st[711 + 8:711 + 12] == bytes([2, 1, 0, 0]) and st[711 + 40:711 + 44] == bytes([10, 0, 0, 0])
    assert st[711 + 44:711 + 48] == bytes(4)
    assert st[208:210] == bytes([7, 2]) and [st[214 + i * 5] for i in range(4)] == [38, 30, 127, 0]         # the louder scale
    assert st[230:232] == bytes([9, 1]) and st[236] == 38
    page.get_by_role("button", name="OK").click()
    open_sound(page, "From 1.5")
    expect(page.get_by_text("Dynamic EQ").first).to_be_visible()


# ---- the wide layout

@pytest.fixture
def wide(browser):
    server = dev.serve(0)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    ctx = browser.new_context(viewport={"width": 2048, "height": 1100})
    pg = ctx.new_page()
    pg.set_default_timeout(8000)
    pg.url0 = f"http://localhost:{server.server_port}/"
    errors = []
    pg.on("pageerror", lambda e: errors.append(str(e)))
    pg.on("console", lambda m: errors.append(m.text) if m.type == "error" and "Failed to load resource" not in m.text else None)
    pg.asked = []
    pg.on("dialog", lambda d: (pg.asked.append(d.message), d.accept()))
    pg.goto(pg.url0 + "#123456")
    pg.get_by_role("button", name="Sounds", exact=True).click()
    expect(pg.locator(".names li")).to_have_count(len(dev.S["tones"]))
    yield pg
    assert errors == []
    ctx.close()
    server.shutdown()


def pick(page, name):
    page.locator(".names button", has_text=name).first.click()
    expect(page.get_by_role("heading", name=name, level=1)).to_be_visible()


def tile(page, b):
    return page.locator(f'.tile[data-block="{b}"]')


def box(loc):
    for _ in range(50):                                            # none while the page is drawing it again
        if r := loc.bounding_box():
            return r
        loc.page.wait_for_timeout(20)
    raise AssertionError(f"{loc} is not on the page")


def drag_tile(page, b, x, y):
    r = box(tile(page, b))
    page.mouse.move(r["x"] + 60, r["y"] + 50)
    page.mouse.down()
    for i in range(1, 13):
        page.mouse.move(r["x"] + 60 + (x - r["x"] - 60) * i / 12, r["y"] + 50 + (y - r["y"] - 50) * i / 12)
    page.mouse.up()


def slide(page, name, v):
    page.get_by_role("slider", name=name, exact=True).fill(str(v))


def dots(page):
    return [x.strip() for x in page.locator(".names li.changed span").all_inner_texts()]


def test_wide_drafts(wide):
    page = wide
    page.screenshot(path=OUT / "desk_files.png")
    pick(page, "Lead Boost")
    old, other = tone("Lead Boost")["st"], tone("Ambient Stereo")["st"]
    assert heard(page).hex() == old and dots(page) == []
    tile(page, 7).locator(".face").click()
    slide(page, "Feedback", 99)
    assert heard(page)[18 + 45] == 99 and dots(page) == ["Lead Boost"]
    pick(page, "Ambient Stereo")                                   # no question, and the other one plays
    assert heard(page).hex() == other and dev.S["edit"]["id"] == tone("Ambient Stereo")["id"]
    assert dots(page) == ["Lead Boost"] and tone("Lead Boost")["st"] == old
    expect(page.get_by_role("slider", name="Feedback")).to_be_visible()                    # still the delay
    page.reload()
    page.get_by_role("button", name="Sounds", exact=True).click()
    assert dots(page) == ["Lead Boost"]
    dev.S["edit"] = None                                           # as after a restart of the controller
    pick(page, "Lead Boost")
    assert heard(page)[18 + 45] == 99
    page.get_by_role("button", name="Undo").click()
    assert heard(page).hex() == old and dots(page) == []
    tile(page, 2).locator(".led").click()
    page.get_by_role("button", name="Discard changes").click()
    assert heard(page).hex() == old and dots(page) == []
    tile(page, 2).locator(".led").click()
    page.locator("nav").get_by_role("button", name="Songs", exact=True).click()
    expect(page.get_by_role("searchbox")).to_be_visible()
    page.wait_for_timeout(200)
    assert dev.S["edit"] is None
    page.get_by_role("button", name="Sounds", exact=True).click()
    pick(page, "Lead Boost")
    page.get_by_role("button", name="Save", exact=True).click()
    expect(page.get_by_role("button", name="Save", exact=True)).to_be_disabled()
    assert dots(page) == [] and bytes.fromhex(tone("Lead Boost")["st"])[18 + 12] == 0
    assert page.evaluate("localStorage.getItem('drafts')") == "{}" and page.asked == []


def test_wide_draft_from_before_3_9(wide):
    """A draft kept by the 3.7/3.8 page: its saved sound has mark 2 (197 is the pedal's "Cab 1 IR is long"),
    while 3.9 sends the same sound with mark 3. That is not a change made elsewhere (3.9.1)."""
    page, t = wide, tone("Lead Boost")
    old = bytearray.fromhex(t["st"])
    old[207], old[197] = 2, 1
    mine = bytearray(old)
    mine[18 + 45] = 99
    a = t["a"]
    draft = {str(t["id"]): {"s": {"st": mine.hex(), "a": a}, "base": {"st": old.hex(), "a": a}, "name": "Lead Boost", "undo": []}}
    page.evaluate("d => localStorage.setItem('drafts', JSON.stringify(d))", draft)
    page.reload()
    page.get_by_role("button", name="Sounds", exact=True).click()
    assert dots(page) == ["Lead Boost"]
    pick(page, "Lead Boost")
    st = heard(page)
    assert st[18 + 45] == 99 and (st[207], st[197]) == (3, 0)
    page.wait_for_timeout(300)
    expect(page.get_by_text("also changed somewhere else")).to_have_count(0)
    page.get_by_role("button", name="Discard changes").click()
    assert heard(page).hex() == t["st"] and dots(page) == []


def test_wide_stale_drafts(wide):
    page = wide
    for name in ("Lead Boost", "Ambient Stereo", "Test Tremolo"):
        pick(page, name)
        tile(page, 2).locator(".led").click()
        heard(page)
    pick(page, "LP Vox/Match")
    a, b, c = (tone(n) for n in ("Lead Boost", "Ambient Stereo", "Test Tremolo"))
    a.update(st=c["st"])                                           # changed on the controller: the draft stays
    b.update(st=c["st"], name="Another one")                       # another sound with this number: it doesn't
    dev.S["tones"].remove(c)
    dev.S["rev"] += 1
    expect(page.locator(".names li")).to_have_count(len(dev.S["tones"]))
    page.evaluate("document.activeElement.blur()")
    pick(page, "Lead Boost")
    expect(page.get_by_text("also changed somewhere else")).to_be_visible()
    assert dots(page) == ["Another one", "Lead Boost"] or dots(page) == ["Lead Boost", "Another one"]
    pick(page, "Another one")
    assert heard(page).hex() == b["st"] and dots(page) == ["Lead Boost"]


def test_wide_keys_and_search(wide):
    page = wide
    names = [t["name"] for t in dev.S["tones"]]
    pick(page, names[0])
    page.keyboard.press("ArrowDown")
    page.keyboard.press("ArrowDown")
    expect(page.get_by_role("heading", name=names[2], level=1)).to_be_visible()
    heard(page)
    assert dev.S["edit"]["id"] == dev.S["tones"][2]["id"]
    page.keyboard.press("ArrowUp")
    expect(page.get_by_role("heading", name=names[1], level=1)).to_be_visible()
    page.get_by_label("Search sounds").fill("ambient")
    page.keyboard.press("ArrowDown")
    expect(page.get_by_role("heading", name="Ambient Stereo", level=1)).to_be_visible()
    slider = page.get_by_role("slider").first                      # on a slider they change its value
    v = int(slider.input_value())
    slider.focus()
    page.keyboard.press("ArrowUp")
    expect(page.get_by_role("slider").first).to_have_value(str(v + 1))
    expect(page.get_by_role("heading", name="Ambient Stereo", level=1)).to_be_visible()


def test_wide_order_and_paths(wide):
    page = wide
    pick(page, "Ambient Stereo")
    old = heard(page)
    page.screenshot(path=OUT / "desk_one_path.png")
    assert page.locator(".lane").inner_text().startswith("Input")
    assert list(old[4:18])[:3] == [0, 1, 9]
    r = box(tile(page, 9))
    drag_tile(page, 0, r["x"] + r["width"] - 10, r["y"] + 30)
    assert list(heard(page)[4:18])[:3] == [1, 9, 0] and heard(page)[102:116] == old[102:116]
    page.get_by_label("Paths").select_option("Two paths, each with the full sound")
    page.get_by_role("button", name="Pan A left and B right").click()
    assert list(heard(page)[121:123]) == [12, 115]
    page.screenshot(path=OUT / "desk_paths.png")
    page.set_viewport_size({"width": 1280, "height": 720})
    page.screenshot(path=OUT / "desk_small.png", full_page=True)
    assert page.evaluate("document.documentElement.scrollWidth <= innerWidth")
    page.set_viewport_size({"width": 2048, "height": 1100})
    r = box(page.locator('.lane[data-lane="2"]'))
    drag_tile(page, 0, r["x"] + r["width"] - 30, r["y"] + 40)
    st = heard(page)
    assert st[102] == 2 and sorted(st[4:18]) == list(range(14))
    expect(page.locator('.lane[data-lane="2"] .tile').last).to_have_attribute("data-block", "0")
    for b in [int(x) for x in page.locator('.lane[data-lane="1"] .tile').evaluate_all("l => l.map(x => x.dataset.block)")]:
        r = box(page.locator('.lane[data-lane="3"]'))
        drag_tile(page, b, r["x"] + r["width"] - 30, r["y"] + 40)  # until path A is empty
        assert heard(page)[102 + b] == 3
    r = box(page.locator('.lane[data-lane="1"]'))
    drag_tile(page, 3, r["x"] + 300, r["y"] + 40)
    assert heard(page)[102 + 3] == 1
    assert page.locator(".lane .nodes").last.locator(".node").last.inner_text().startswith("Output")


def test_wide_master_eq(wide):
    page = wide
    pick(page, "Lead Boost")
    before = heard(page)
    master = page.locator("button.node", has_text="Master EQ")
    expect(master).to_contain_text("Flat")
    master.click()
    graph = page.locator(".eqbox")
    expect(graph.locator("svg circle")).to_have_count(5)            # OpenRig's 5-band parametric, its handles
    expect(graph.locator(".spec-out")).to_have_count(1)             # the spectrum of the block it plays in
    assert dev.S["spec_block"] == 10
    page.get_by_role("button", name="Edit band 1").click()
    slide(page, "Band 1 gain", 90)
    expect(master).to_contain_text("On")
    page.wait_for_timeout(300)
    eq = bytes.fromhex(dev.S["eq"])
    assert eq[1] == 90 and eq[3:] == bytes.fromhex(dev.MASTER_FLAT)[3:] and heard(page) == before and dots(page) == []
    page.get_by_role("button", name="Edit band 3").click()          # dragged: higher and louder
    x, y = centre(page.locator(".eqbox svg circle").last)
    page.mouse.move(x, y)
    page.mouse.down()
    for i in range(1, 9):
        page.mouse.move(x + 60 * i / 8, y - 40 * i / 8)
    page.mouse.up()
    page.wait_for_timeout(300)
    eq = bytes.fromhex(dev.S["eq"])
    assert eq[6] > 68 and eq[7] > 70
    expect(page.get_by_role("slider", name="Band 3 gain")).to_have_value(str(eq[7]))
    slide(page, "Low cut", 40)                                       # its own cuts, with their slopes
    page.get_by_role("combobox", name="Low cut slope").select_option("3")
    slide(page, "High cut", 100)
    page.wait_for_timeout(300)
    eq = bytes.fromhex(dev.S["eq"])
    assert eq[32:35] == bytes([40, 100, 3])
    assert page.evaluate("response(masterSrc)(30)") < -6             # the curve shows the low cut
    page.screenshot(path=OUT / "desk_master.png")
    kept = dev.S["eq"]                                               # off to compare, the settings kept
    page.get_by_role("button", name="Turn the master EQ off").click()
    expect(master).to_contain_text("Off")
    expect(page.get_by_text("Off: every sound plays without the master EQ")).to_have_count(0)
    page.wait_for_timeout(300)
    assert dev.S["eq_on"] is False and dev.S["eq"] == kept and heard(page) == before
    expect(master).to_have_class(re.compile(r"\boff\b"))
    page.screenshot(path=OUT / "desk_master_off.png")
    page.get_by_role("button", name="Turn the master EQ back on").click()
    expect(master).to_contain_text("On")
    page.wait_for_timeout(300)
    assert dev.S["eq_on"] is True and dev.S["eq"] == kept
    dev.S["eq_on"] = False                                          # switched on the touchscreen
    expect(master).to_contain_text("Off")
    dev.S["eq_on"] = True
    expect(master).to_contain_text("On")
    page.get_by_role("button", name="Edit band 2").click()
    dev.S["eq"] = (eq[:4] + bytes([100]) + eq[5:]).hex()            # band 2 on the touchscreen
    expect(page.get_by_role("slider", name="Band 2 gain")).to_have_value("100")
    dev.S["fits"] = False
    expect(page.get_by_text("doesn't reach this sound")).to_be_visible()
    expect(master).to_contain_text("No room")
    expect(page.get_by_text("graphic EQ of its own (pedal firmware before 1.3.77")).to_be_visible()
    dev.S["pedal"] = "1.3.81"                                        # keeps bands for each EQ
    dev.S["eq"] = (eq[:4] + bytes([99]) + eq[5:]).hex()
    expect(page.get_by_text("doesn't reach this sound: it has no free effect block, or the master EQ has a low")).to_be_visible()
    dev.S["pedal"] = "1.3.73"
    page.get_by_role("button", name="Make the master EQ flat").click()
    expect(master).to_contain_text("Flat")
    page.wait_for_timeout(300)
    eq = bytes.fromhex(dev.S["eq"])
    assert all(eq[i * 3 + 1] == 64 for i in range(5)) and eq[30] == 64 and eq[32:34] == bytes([0, 127])
    assert eq[6] > 68 and eq[34] == 3                                # the bands stay where they are


def test_wide_input_level(wide):
    page = wide
    pick(page, "Lead Boost")
    before, errors = heard(page), []
    page.on("pageerror", lambda e: errors.append(str(e)))
    dev.S["levels"] = [0] * 17
    tile = page.locator("button.node", has_text="Input")
    expect(tile).to_contain_text("Guitar")
    tile.click()
    level, says = page.get_by_role("slider", name="Input level"), page.locator("#insays")
    expect(level).to_have_value("64")
    expect(page.locator(".panel .slide")).to_contain_text("0.0 dB")
    slide(page, "Input level", 80)
    expect(page.locator(".panel .slide")).to_contain_text("+3.8 dB")
    expect(tile).to_contain_text("+3.8 dB")
    expect(says).to_contain_text("Play as hard")
    page.wait_for_timeout(400)
    assert dev.S["trim"] == 80 and heard(page) == before and dots(page) == []             # not part of the sound
    dev.S["levels"] = [107] + [0] * 16                               # -10 dB after 3.8 more
    expect(says).to_contain_text("Peak -10.0 dB: good, below 0 dB. Before this setting the guitar reaches -13.8 dB")
    page.screenshot(path=OUT / "desk_input.png")
    dev.S["levels"] = [127] + [0] * 16
    expect(says).to_contain_text("Too loud with this setting")
    dev.S["levels"] = [90] + [0] * 16
    page.wait_for_timeout(500)
    expect(says).to_contain_text("Too loud with this setting")       # until it is cleared
    page.get_by_role("button", name="Clear the peak").click()
    expect(says).to_contain_text("Peak -18.5 dB")
    slide(page, "Input level", 32)                                   # 7.5 dB less, and still at -4: the guitar is over the top
    dev.S["levels"] = [119] + [0] * 16
    expect(says).to_contain_text("overloads the pedal's input")
    expect(says).to_have_class("warn")
    page.wait_for_timeout(1700)                                      # still ours after a look at the controller
    expect(level).to_have_value("32")
    dev.S["trim"] = 90                                               # changed on the controller's screen
    expect(level).to_have_value("90")
    page.get_by_role("button", name="Back to 0 dB").click()
    expect(tile).to_contain_text("Guitar")
    page.wait_for_timeout(300)
    assert dev.S["trim"] == 64
    dev.S["trim"] = None                                             # never set, and no pedal
    expect(page.get_by_text("Connect the pedal to set the input level")).to_be_visible()
    expect(page.get_by_role("button", name="Back to 0 dB")).to_be_disabled()
    assert not errors


def test_wide_limiter(wide):
    page = wide
    pick(page, "Lead Boost")
    before, errors = heard(page), []
    page.on("pageerror", lambda e: errors.append(str(e)))
    out = page.locator("button.node", has_text="Output")
    expect(out).to_contain_text("Pedal")
    out.click()
    ceiling = page.get_by_role("slider", name="Ceiling")
    expect(ceiling).to_have_value("117")
    expect(page.locator(".panel .slide")).to_contain_text("-1.0 dB")
    page.get_by_role("button", name="Turn the limiter on").click()
    expect(out).to_contain_text("Limiter on")
    page.wait_for_timeout(300)
    assert dev.S["limiter"] == [1, 117]
    slide(page, "Ceiling", 97)
    expect(page.locator(".panel .slide")).to_contain_text("-3.0 dB")
    page.wait_for_timeout(300)
    assert dev.S["limiter"] == [1, 97] and heard(page) == before and dots(page) == []     # not part of the sound
    dev.S["levels"] = [0, 100] + [0] * 14 + [6]
    expect(page.locator(".panel .level")).to_contain_text("-13.5 dB, limited")
    page.screenshot(path=OUT / "desk_limiter.png")
    page.wait_for_timeout(1700)                                       # still ours after a look at the controller
    expect(ceiling).to_have_value("97")
    dev.S["limiter"] = [0, 107]                                      # changed in another browser
    expect(out).to_contain_text("Pedal")
    expect(ceiling).to_have_value("107")
    dev.S["limiter"] = None                                          # never set, and no pedal
    expect(page.get_by_text("Connect the pedal to set the limiter")).to_be_visible()
    expect(page.get_by_role("button", name="Turn the limiter on")).to_be_disabled()
    dev.S["limiter"] = [0, 117]
    page.get_by_role("button", name="Turn the limiter on").click()
    expect(out).to_contain_text("Limiter on")
    assert not errors


def test_wide_for_one_part(wide):
    page = wide
    p = song("Jolene")["parts"][0]
    p["tweaks"] = [11, bytes.fromhex(tone("Test Tremolo")["st"])[18 + 67], 2, 99]
    dev.S["rev"] += 1
    page.wait_for_timeout(2000)
    open_song(page, "Jolene")
    page.get_by_role("button", name="Edit the sound of Trem").click()
    expect(page.get_by_text("Includes the settings")).to_be_visible()
    assert heard(page)[18 + 66 + 3] == 99
    pick(page, "Lead Boost")
    assert dots(page) == []                                        # only looked at
    page.locator("nav").get_by_role("button", name="Songs", exact=True).click()
    open_song(page, "Jolene")
    page.get_by_role("button", name="Edit the sound of Trem").click()
    tile(page, 2).locator(".led").click()
    heard(page)
    pick(page, "Lead Boost")
    assert dots(page) == ["Test Tremolo"]
    pick(page, "Test Tremolo")                                     # still for that part
    expect(page.get_by_role("button", name="Save for this part only")).to_be_visible()
    assert heard(page)[18 + 66 + 3] == 99
    page.get_by_role("button", name="Back").click()
    expect(page.get_by_label("Name of the song")).to_have_value("Jolene")


def test_wide_four_tap_delay(wide):
    page = wide
    pick(page, "Lead Boost")
    tile(page, 7).locator(".face").click()
    expect(page.get_by_label("Tempo (BPM)")).to_have_attribute("placeholder", "113")
    page.get_by_label("Type").select_option(str(9 << 3 | 6))      # the timeline: up to a 1/2 note
    drag_tap(page, (0.375, 123), (0.64, 100))                      # tap 3, a dotted 1/8, to the nearest note: a 1/2 triplet
    _, flags, taps = tap_unit(heard(page))
    assert flags == 0 and taps[2][0] == round(4 / 3 * 8192) and abs(taps[2][3] - 100) <= 1 and taps[0] == [2048, 127, 35, 123]
    expect(page.get_by_text("1/2 triplet · 708 ms")).to_be_visible()
    page.screenshot(path=OUT / "wide_taps.png")
    page.get_by_role("slider", name="Tap 3 time").fill("8300")     # between notes
    expect(page.get_by_text("538 ms", exact=True)).to_be_visible()
    assert tap_unit(heard(page))[2][2][0] == 8300
    page.get_by_role("button", name="Fixed milliseconds").click()
    drag_tap(page, (538 / (538 * 1.25), 100), (398 / (538 * 1.25), 100))      # notes at the song's tempo here too
    _, flags, taps = tap_unit(heard(page))
    assert flags == 1 and abs(taps[2][0] - 45000 / 113 / 2000 * 16383) <= 1
    expect(page.get_by_text("Dotted 1/8 · 398 ms")).to_be_visible()
    page.screenshot(path=OUT / "wide_taps_fixed.png")


def centre(loc):
    r = loc.bounding_box()
    return r["x"] + r["width"] / 2, r["y"] + r["height"] / 2


def test_wide_eq(wide):
    page = wide
    pick(page, "Lead Boost")
    tile(page, 5).locator(".face").click()                         # the EQ, a tone stack: its curve over the knobs
    expect(page.locator(".eqbox svg path")).to_have_count(2)
    while not page.evaluate("seenEq"):                             # the first look at the controller redraws the page once
        page.wait_for_timeout(50)
    flat = page.evaluate("[100, 1000, 5000].map(response(soundEq(5)))")
    page.get_by_role("slider", name="Treble").fill("127")
    assert page.evaluate("response(soundEq(5))(5000)") > flat[2] + 3        # the curve follows the knob
    graph = page.locator(".eqbox")                                  # the live spectrum of what goes in and out
    expect(graph.locator(".spec-in")).to_have_count(1)
    expect(graph.locator(".spec-out")).to_have_count(1)
    assert dev.S["spec_block"] == 5
    graph.get_by_role("button", name="Output", exact=True).click()
    expect(graph.locator(".spec-in")).to_have_count(0)
    graph.get_by_role("button", name="Off", exact=True).click()
    expect(graph.locator(".spec-out")).to_have_count(0)
    assert page.evaluate("localStorage.getItem('spectrum')") == "off"
    graph.get_by_role("button", name="Both", exact=True).click()
    expect(graph.locator(".spec-in")).to_have_count(1)
    page.get_by_role("button", name="3-Band Parametric", exact=True).click()
    st = heard(page)
    assert st[18 + 5 * 6 + 1] == 4 << 3 | 4
    handle = page.locator(".eqbox svg circle").nth(1)              # drawn first: band 2 isn't the one picked
    page.get_by_role("button", name="Edit band 2").click()
    handle = page.locator(".eqbox svg circle").last
    x, y = centre(handle)
    page.mouse.move(x, y)
    page.mouse.down()
    for i in range(1, 9):
        page.mouse.move(x + 60 * i / 8, y - 40 * i / 8)
    page.mouse.up()
    st = heard(page)
    assert st[151 + 3] > 68 and st[151 + 4] > 70                   # higher and louder
    expect(page.get_by_role("slider", name="Band 2 gain")).to_have_value(str(st[151 + 4]))
    assert abs(page.evaluate(f"response(soundEq(5))(bandHz({st[154]}))") - page.evaluate(f"ccDb({st[155]})")) < 0.6
    q = st[151 + 5]
    x, y = centre(page.locator(".eqbox svg circle").last)
    page.mouse.move(x, y)
    page.mouse.wheel(0, -100)                                      # the wheel: its Q
    page.mouse.wheel(0, -100)
    assert heard(page)[151 + 5] == q + 6
    expect(page.get_by_role("slider", name="Band 2 Q")).to_have_value(str(q + 6))
    page.mouse.move(x, y + 300)                                    # away from the graph the page scrolls again
    page.screenshot(path=OUT / "wide_eq_param.png")
    page.get_by_role("button", name="Undo").click()                # the two notches were one step
    assert heard(page)[151 + 5] == q
    page.locator(".eqbox svg").scroll_into_view_if_needed()
    page.mouse.dblclick(*centre(page.locator(".eqbox svg circle").last))
    assert heard(page)[151 + 4] == 64
    page.get_by_role("button", name="10-Band Graphic", exact=True).click()
    s = page.get_by_role("slider", name="1 kHz gain")
    expect(s).to_be_visible()
    box = s.bounding_box()
    assert box["height"] > box["width"] * 3                        # upright
    s.fill("100")
    st = heard(page)
    assert st[151 + 5 * 3 + 1] == 100
    expect(page.locator(".geq .num.lit")).to_have_text(["+6.9"])
    page.get_by_role("slider", name="EQ level").fill("64")
    page.get_by_role("slider", name="Low cut", exact=True).fill("0")
    page.get_by_role("slider", name="High cut", exact=True).fill("127")
    assert abs(page.evaluate("response(soundEq(5))(1000)") - 100 * 0 - (100 - 64) * 12 / 63) < 0.05
    page.screenshot(path=OUT / "wide_eq_graphic.png")
    page.get_by_role("button", name="Every band and the EQ level to 0 dB").click()
    assert all(heard(page)[151 + i * 3 + 1] == 64 for i in range(10))


def test_wide_temperature(wide):
    page = wide
    pick(page, "Lead Boost")
    heard_line = page.locator("#heard")
    expect(heard_line).to_have_text("You hear this sound. CPU 81%")         # firmware before 1.3.81 doesn't tell
    for c, look in ((48, ""), (74, ""), (75, "warn"), (84, "warn"), (85, "hot")):
        dev.S["temp"] = c
        expect(heard_line).to_have_text(f"You hear this sound. CPU 81%, {c} °C")
        expect(page.locator("#temp")).to_have_class(look)
    page.screenshot(path=OUT / "wide_temperature.png")
    dev.S["temp"] = 0
    expect(heard_line).to_have_text("You hear this sound. CPU 81%")


def test_tidy_as_the_controller(page):
    r = random.Random(8)
    states = []
    for _ in range(300):
        st = bytearray(r.randrange(128) for _ in range(1151))
        st[4:18] = r.sample(range(14), 14)
        for b in range(12):
            if r.random() < .5:
                st[19 + b * 6] = 4 << 3 | r.randrange(8)
            if r.random() < .3:
                st[275 + b * 35:310 + b * 35] = bytes(35)
            if r.random() < .3:
                st[19 + b * 6] = 15 << 3
                st[767 + b * 32:799 + b * 32] = r.choice([bytes(32), dev.DYNEQ_USUAL, st[767 + b * 32:799 + b * 32]])
        st[182] |= 64
        st[207] = 3
        states.append(bytes(st))
    got = page.evaluate("list => list.map(s => hex(tidyEqs(libLayout(unhex(s)))))", [s.hex() for s in states])
    assert got == [dev.tidy(s).hex() for s in states]


def test_dynamic_eq(wide):
    page = wide
    pick(page, "Lead Boost")
    kind = page.get_by_label("Kind of effect")
    bands = lambda b=8: list(heard(page)[767 + b * 32:799 + b * 32])
    usual = list(dev.DYNEQ_USUAL)
    tile(page, 8).locator(".face").click()
    kind.select_option("15")
    st = heard(page)
    assert st[18 + 48:18 + 54] == bytes([1, 120, 127, 64, 64, 0]) and not any(st[767:])           # the usual bands are kept as nothing
    graph = page.locator(".eqbox")
    expect(graph.locator(".dyn-quiet")).to_have_count(1)
    expect(graph.locator(".dyn-live")).to_have_count(0)                                           # not known yet
    assert page.evaluate("[20, 108, 5000].map(dynResponse(dynOf(8), dynOf(8).map(x => x.gain))).every(d => Math.abs(d) < 0.01)")
    loud = page.evaluate("[20, 108, 5000].map(dynResponse(dynOf(8), dynOf(8).map(x => x.gain + x.range)))")
    assert abs(loud[1] + 6) < .05 and abs(loud[0]) < 1 and abs(loud[2]) < .1                       # -6 dB at its middle, nothing far from it
    col = page.get_by_role("complementary", name="Levels")
    expect(col).not_to_contain_text("Paused")                                                     # its spectrum is off until asked for
    assert dev.S["spec_block"] != 8 or 8 in dev.S["loud_asked"]
    page.get_by_role("slider", name="Band 1 threshold").fill("80")
    expect(page.get_by_text("-22.2 dB")).to_be_visible()
    slide(page, "Band 1 range", 20)
    slide(page, "Band 1 knee", 0)
    want = usual[:]
    want[3], want[4], want[7] = 20, 80, 1
    assert bands() == want
    dev.S["dyn"] = {8: [64 - 14, 64, 64, 64]}                                                     # the pedal turns the first down by 7 dB
    expect(graph.locator(".dyn-live")).to_have_count(1)
    expect(graph.get_by_text("-7.0 dB now")).to_be_visible()
    page.wait_for_timeout(200)
    page.screenshot(path=OUT / "wide_dyneq.png")
    page.get_by_role("button", name="Edit band 3").click()
    expect(page.get_by_label("Band 3 on")).not_to_be_checked()
    svg, dot = graph.locator("svg"), graph.locator("svg circle").last                             # the chosen one is on top
    box, at = svg.bounding_box(), dot.bounding_box()
    x, y = at["x"] + at["width"] / 2, at["y"] + at["height"] / 2
    page.mouse.move(x, y)
    page.mouse.down()
    page.mouse.move(x - 100, y - 20, steps=5)
    page.mouse.up()
    got = bands()
    assert got[16] < 90 and got[18] > 70 and got[23] == usual[23] | 1 and got[:16] == want[:16] and got[24:] == want[24:]      # and it is on
    expect(page.get_by_label("Band 3 on")).to_be_checked()
    arrow = graph.locator("svg .dyn-arrow").last.bounding_box()
    x, y = arrow["x"] + arrow["width"] / 2, arrow["y"] + arrow["height"] / 2
    page.mouse.move(x, y)
    page.mouse.down()
    page.mouse.move(x, y + 30, steps=5)
    page.mouse.up()
    assert bands()[19] < got[19] and bands()[16] == got[16] and bands()[18] == got[18]
    page.mouse.move(x, box["y"] + 40)
    q = bands()[17]
    page.mouse.wheel(0, -100)
    page.wait_for_timeout(200)
    assert bands()[17] == q + 3
    page.get_by_role("button", name="Undo", exact=True).click()
    assert bands()[17] == q
    page.get_by_label("Band 3 on").uncheck()
    assert bands()[23] == usual[23]
    graph.get_by_role("group", name="Live spectrum").get_by_role("button", name="Both").click()   # the analyser is the graph's now
    expect(graph.locator(".spec-out")).to_have_count(1)
    expect(col).to_contain_text("Paused")
    assert dev.S["spec_block"] == 8 and page.evaluate("localStorage.getItem('spectrum')") is None
    graph.get_by_role("group", name="Live spectrum").get_by_role("button", name="Off").click()
    page.get_by_role("group", name="Start from").get_by_role("button", name="Cab Fizz Tame").click()
    assert bands()[:8] == [106, 36, 64, 48, 74, 26, 38, 13]
    expect(page.get_by_role("group", name="Start from").get_by_role("button", name="Cab Fizz Tame")).to_have_attribute("aria-pressed", "true")
    fizz = bands()
    answer(page, "Fizz")                                                                          # kept in a favorite, and out of it again
    page.get_by_role("button", name="Save as a favorite").click()
    saved(page)
    tile(page, 10).locator(".face").click()
    page.get_by_label("Load a favorite").select_option("Fizz")
    assert bands(10) == fizz and bands() == fizz
    slide(page, "Band 1 frequency", 30)
    assert bands(10)[0] == 30 and bands() == fizz                                                 # each block its own
    kind.select_option("4")
    assert not any(bands(10)) and bands() == fizz
    page.get_by_role("button", name="Save", exact=True).click()
    expect(page.get_by_text("Saved", exact=True).first).to_be_visible()
    page.wait_for_timeout(300)
    assert list(st_of("Lead Boost")[767 + 8 * 32:799 + 8 * 32]) == fizz
    fav = next(f for f in dev.S["lib"]["favs"] if f["name"] == "Fizz")
    assert fav["m"] == 120 and fav["own"] == fizz and dots(page) == []


def test_dynamic_eq_on_a_phone(page):
    dev.S["dyn"] = {8: [64, 64, 64, 64]}
    open_sound(page, "Lead Boost")
    page.evaluate("change(() => { fx(8).set([1, 120, 127, 64, 64, 0]); dynBands(ed.st, 8).set(DYN_USUAL); ed.open = 8; })")
    expect(page.locator(".dyn-live")).to_have_count(1)                # asked for although there are no meters here
    page.locator(".eqbox").scroll_into_view_if_needed()
    page.screenshot(path=OUT / "dyneq_phone.png")
    assert page.evaluate("document.documentElement.scrollWidth <= innerWidth") and dev.S["loud_asked"] == []


def test_openrig_16_effects(wide):                                   # pedal firmware 1.4.1
    page = wide
    dev.S["pedal"] = "1.4.1"
    pick(page, "Lead Boost")
    before = st_of("Lead Boost")
    kind, model = page.get_by_label("Kind of effect"), page.get_by_label("Type", exact=True)
    tile(page, 8).locator(".face").click()
    kind.select_option("15")                                         # Extended FX
    expect(model).to_have_value(str(15 << 3))
    expect(model.locator("option")).to_have_count(8)
    model.select_option(str(15 << 3 | 1))
    expect(page.get_by_role("slider", name="Bigness")).to_have_value("64")
    expect(page.get_by_text("OpenRig 1.6")).to_have_count(0)
    slide(page, "Bigness", 100)
    slide(page, "Output level", 40)
    page.get_by_label("Fine Mix").check()
    st = heard(page)
    assert st[18 + 48:18 + 54] == bytes([1, 121, 76, 82, 48, 56]) and st[711 + 32:715 + 32] == bytes([100, 0, 0, 0])
    assert st[697 + 8] == 40 and st[695:697] == bytes([1, 0])
    page.screenshot(path=OUT / "wide_galactic.png")
    expect(page.get_by_text("-6.9 dB")).to_be_visible()
    slide(page, "Output level", 64)
    assert heard(page)[697 + 8] == 0
    model.select_option(str(15 << 3 | 3))                            # Lo-Fi Delay: another effect's settings don't stay
    expect(page.get_by_role("slider", name="Pitch interval")).to_have_value("64")
    expect(page.get_by_text("288 ms")).to_be_visible()               # 20 + 1480 x (54 / 127)^2
    slide(page, "Degradation", 30)
    page.get_by_label("Delay time").select_option("3")
    expect(page.get_by_role("slider", name="Time")).to_have_count(0)
    page.screenshot(path=OUT / "wide_lofi_delay.png")
    st = heard(page)
    assert st[711 + 32:715 + 32] == bytes([0, 30, 0, 0]) and st[252 + 8] == 3
    tile(page, 11).locator(".face").click()
    kind.select_option("7")
    model.select_option(str(7 << 3 | 6))                             # Pattern Slicer
    slide(page, "Pattern", 64)
    expect(page.get_by_text("P9", exact=True)).to_be_visible()
    for m, name, choice_, n, v in ((13 << 3 | 4, "Tape", "Worn VHS", 1, 2), (15 << 3 | 5, "Chord", "Octaves", 0, 4), (12 << 3 | 2, "Curve", "S-curve", 0, 2)):
        kind.select_option(str(m >> 3))
        model.select_option(str(m))
        page.get_by_role("group", name=name, exact=True).get_by_role("button", name=choice_).click()
        st = heard(page)
        assert st[19 + 66] == m and list(st[711 + 44:715 + 44]) == [v if k == n else 0 for k in range(4)], name
        page.screenshot(path=OUT / f"wide_{name.lower()}.png")
    for b in (0, 1, 2):                                              # two of each of the big ones
        tile(page, b).locator(".face").click()
        kind.select_option("15")
        model.select_option(str(15 << 3 | 1))
    expect(page.get_by_text("can't run more than 2 of those")).to_be_visible()
    assert [heard(page)[19 + b * 6] >> 3 for b in (0, 1)] == [15, 15] and heard(page)[19 + 12] == 15 << 3
    tile(page, 2).locator(".face").click()
    kind.select_option("3")
    page.get_by_label("Unity level").check()
    assert heard(page)[695] == 3
    page.get_by_role("button", name="Save", exact=True).click()
    expect(page.get_by_text("Saved", exact=True).first).to_be_visible()
    page.wait_for_timeout(300)
    kept = st_of("Lead Boost")
    assert kept == heard(page) and kept != before and dots(page) == []
    names = page.evaluate("[6,7].flatMap(k => EFFECTS[7][1].slice(k).map(m => m[1])).concat(EFFECTS[15][1].map(m => m[1]))")
    assert names == ["Pattern Slicer", "Dynamic EQ", "Galactic", "kCyberCity", "Lo-Fi Delay", "Lo-Fi Reverb", "Resonator", "FB Looper", "Doubler"]


def test_settings_of_pedal_firmware_144(wide):
    page = wide
    dev.S["pedal"] = "1.4.5"
    pick(page, "Lead Boost")
    tile(page, 8).locator(".face").click()
    kind, model = page.get_by_label("Kind of effect"), page.get_by_label("Type", exact=True)
    for m, name, usual, value, shown, at in ((1 << 3 | 2, "Max reduction", "0", 127, "-6 dB", 0), (10 << 3 | 5, "Modulation", "0", 127, "100%", 0),
                                             (11 << 3, "Pick attack", "64", 127, "200%", 1), (13 << 3 | 5, "Volume collapse", "77", 1, "0%", 1)):
        kind.select_option(str(m >> 3))
        model.select_option(str(m))
        expect(page.get_by_role("slider", name=name)).to_have_value(usual)
        slide(page, name, value)
        expect(page.get_by_text(shown, exact=True).first).to_be_visible()
        st = heard(page)
        assert st[19 + 48] == m and st[711 + 32 + at] == value, name
    page.screenshot(path=OUT / "wide_144.png")
    dev.S["pedal"] = "1.4.1"                                         # set, and an older pedal comes back
    page.wait_for_timeout(2000)
    tile(page, 7).locator(".face").click()
    tile(page, 8).locator(".face").click()
    expect(page.get_by_text("until it gets 1.4.4 or later it plays this without Volume collapse.")).to_be_visible()
    page.evaluate("""() => change(() => { fx(7)[1] = 9 << 3 | 6; unitAt(0).set([7, 2, 64, 0, 127, 64, 64, ...Array(15).fill(0)]); })""")
    tile(page, 7).locator(".face").click()                           # a 4-tap on the louder scale: +0.1 dB at 64
    page.get_by_role("button", name="Edit tap 1").click()
    expect(page.get_by_text("0.1 dB", exact=True)).to_be_visible()
    slide(page, "Tap 1 level", 127)
    expect(page.get_by_text("6.0 dB", exact=True)).to_be_visible()
    assert heard(page)[208:210] == bytes([7, 3])                   # fixed times, the louder scale kept


def test_twin_echo(wide):
    page = wide
    dev.S["pedal"] = "1.4.14"
    pick(page, "Lead Boost")
    tile(page, 8).locator(".face").click()
    page.get_by_label("Kind of effect").select_option("9")
    expect(page.get_by_label("Type", exact=True).locator("option", has_text="Twin Echo")).to_have_text("Twin Echo (needs OpenRig 1.6.2)")
    page.get_by_label("Type", exact=True).select_option("11")
    expect(page.get_by_text("which has no Twin Echo: it plays this as a Modulated Delay")).to_be_visible()
    expect(page.get_by_label("Kind of effect")).to_have_value("9")
    expect(page.get_by_label("Type", exact=True)).to_have_value("11")
    st = heard(page)
    assert list(st[66:72]) == [1, 11, 52, 58, 52, 40] and not any(st[743:747])
    dev.S["twin"] = True                                             # our test build: 1.4.14 too
    for _ in range(80):
        if page.evaluate("now.twin"):
            break
        page.wait_for_timeout(100)
    page.get_by_label("Type", exact=True).select_option(str(9 << 3 | 2))
    page.get_by_label("Type", exact=True).select_option("11")
    expect(page.get_by_text("which has no Twin Echo")).to_have_count(0)
    expect(page.get_by_label("Type", exact=True).locator("option", has_text="Twin Echo")).to_have_text("Twin Echo")
    for name, value in ("Time", 52), ("Feedback", 58), ("Mix", 52), ("Mod Depth", 40), ("Mod rate", 45), ("Saturation", 39):
        expect(page.get_by_role("slider", name=name, exact=True)).to_have_value(str(value))
    expect(page.get_by_text("0.50 Hz", exact=True)).to_be_visible()
    expect(page.get_by_text("30%", exact=True)).to_be_visible()
    slide(page, "Mod rate", 127)
    expect(page.get_by_text("10.0 Hz", exact=True)).to_be_visible()
    slide(page, "Saturation", 1)
    page.get_by_role("group", name="Spacing", exact=True).get_by_role("button", name="Golden").click()
    page.get_by_label("Delay time").select_option("2")
    st = heard(page)
    assert list(st[743:747]) == [0, 127, 1, 3] and st[67] == 11 and st[252 + 8] == 2
    page.screenshot(path=OUT / "wide_twin.png")
    page.get_by_label("Type", exact=True).select_option(str(9 << 3 | 7))        # another delay lets go of them
    st = heard(page)
    assert not any(st[743:747]) and st[67] == 9 << 3 | 7
    page.get_by_label("Kind of effect").select_option("1")                      # and the Gate has its own three
    expect(page.get_by_label("Type", exact=True).locator("option")).to_have_count(3)


def test_sitar(wide):
    page = wide
    dev.S["pedal"] = "1.4.20"
    pick(page, "Lead Boost")
    tile(page, 8).locator(".face").click()
    page.get_by_label("Kind of effect").select_option("15")
    page.get_by_label("Type", exact=True).select_option(str(15 << 3 | 5))
    chord = page.get_by_role("group", name="Chord", exact=True)
    expect(page.get_by_role("group", name="Key", exact=True)).to_have_count(0)
    chord.get_by_role("button", name="Sitar").click()
    expect(page.get_by_role("slider", name="Buzz")).to_have_value("64")
    expect(page.get_by_role("slider", name="Strings")).to_have_value("0")
    expect(page.locator(".slide", has=page.get_by_role("slider", name="Strings")).locator(".small")).to_have_text("0%")
    expect(page.get_by_text("Sitar needs pedal firmware that has it")).to_be_visible()
    page.get_by_role("group", name="Key", exact=True).get_by_role("button", name="D", exact=True).click()
    slide(page, "Buzz", 80)
    st = heard(page)
    assert list(st[18 + 48:24 + 48]) == [1, 15 << 3 | 5, 80, 0, 64, 127] and list(st[711 + 32:715 + 32]) == [6, 2, 0, 0]
    page.screenshot(path=OUT / "wide_sitar.png")
    chord.get_by_role("button", name="Fifths").click()
    expect(page.get_by_role("slider", name="Decay")).to_have_value("80")
    expect(page.get_by_role("slider", name="Buzz")).to_have_count(0)


def test_pickup(wide):
    page = wide
    dev.S["pedal"] = "1.4.20"
    pick(page, "Lead Boost")
    tile(page, 8).locator(".face").click()
    page.get_by_label("Kind of effect").select_option("11")
    page.get_by_label("Type", exact=True).select_option(str(11 << 3 | 6))
    yours, becomes = (page.get_by_role("group", name=n, exact=True) for n in ("Your pickup", "Becomes"))
    expect(yours.get_by_role("button")).to_have_count(16)
    expect(becomes.get_by_role("button").first).to_have_text("Soapbar")
    expect(page.get_by_text("Body chamber")).to_have_count(0)
    expect(page.get_by_text("It needs pedal firmware that has it")).to_be_visible()
    yours.get_by_role("button", name="T-Type SC").click()
    becomes.get_by_role("button", name="Vintage HB").click()
    slide(page, "Body", 80)
    st = heard(page)
    assert list(st[18 + 48:24 + 48]) == [1, 11 << 3 | 6, 127, 64, 80, 64] and list(st[711 + 32:715 + 32]) == [2, 2, 0, 0]
    expect(page.locator(".slide", has=page.get_by_role("slider", name="Body")).locator(".small")).to_have_text("+3.0 dB")
    page.screenshot(path=OUT / "wide_pickup.png")


def test_harmonizer_second_voice(wide):
    page = wide
    dev.S["pedal"] = "1.4.12"
    pick(page, "Lead Boost")
    tile(page, 8).locator(".face").click()
    page.get_by_label("Kind of effect").select_option("8")
    page.get_by_label("Type", exact=True).select_option(str(8 << 3 | 6))
    voice2 = page.get_by_role("group", name="Voice 2", exact=True)
    expect(voice2.get_by_role("button", name="Off")).to_have_attribute("aria-pressed", "true")
    expect(page.get_by_role("slider", name="Balance")).to_have_count(0)
    voice2.get_by_role("button", name="-4th").click()
    expect(page.get_by_role("slider", name="Balance")).to_have_value("64")
    expect(page.get_by_text("equal", exact=True)).to_be_visible()
    expect(page.get_by_text("Voice 2 needs pedal firmware that has it")).to_be_visible()
    assert list(heard(page)[711 + 32:715 + 32]) == [3, 0, 0, 0]
    slide(page, "Balance", 1)
    expect(page.get_by_text("voice 2 at 0%", exact=True)).to_be_visible()
    slide(page, "Spread", 127)
    st = heard(page)
    assert st[19 + 48] == 8 << 3 | 6 and list(st[711 + 32:715 + 32]) == [3, 1, 127, 0]
    page.screenshot(path=OUT / "wide_harmony2.png")
    page.get_by_role("button", name="Save", exact=True).click()
    expect(page.get_by_text("Saved", exact=True).first).to_be_visible()
    page.wait_for_timeout(300)
    assert list(st_of("Lead Boost")[711 + 32:715 + 32]) == [3, 1, 127, 0]
    page.get_by_label("Type", exact=True).select_option(str(8 << 3 | 5))      # another effect: gone
    assert list(heard(page)[711 + 32:715 + 32]) == [0, 0, 0, 0]


def test_wideners(wide):                                             # pedal firmware 1.4.18
    page = wide
    dev.S["pedal"] = "1.4.14"
    pick(page, "Lead Boost")
    kind, model = page.get_by_label("Kind of effect"), page.get_by_label("Type", exact=True)
    tile(page, 11).locator(".face").click()
    kind.select_option("6")
    expect(model.locator("option").nth(7)).to_have_text("Stereo Expander (needs OpenRig 1.6.3)")
    model.select_option(str(6 << 3 | 7))
    expect(page.get_by_text("it leaves this effect out until it gets 1.4.18 or later")).to_be_visible()
    dev.S["pedal"] = "1.4.20"
    for _ in range(80):
        if page.evaluate("now.pedal") == "1.4.20":
            break
        page.wait_for_timeout(100)
    kind.select_option("15")
    expect(model.locator("option").nth(7)).to_have_text("Attack Doubler")
    model.select_option(str(15 << 3 | 7))
    expect(page.get_by_text("until it gets")).to_have_count(0)
    for text in "5.9 ms", "+1.3 dB", "Guitar":
        expect(page.locator(".panel").get_by_text(text, exact=True)).to_be_visible()
    page.screenshot(path=OUT / "wide_doubler.png")
    kind.select_option("6")
    page.get_by_label("Speed").select_option("3")                    # a chorus on the tempo: the Expander has no speed
    model.select_option(str(6 << 3 | 7))
    expect(page.get_by_label("Speed")).to_have_count(0)
    expect(page.get_by_role("slider", name="Width")).to_have_value("85")
    expect(page.locator(".panel").get_by_text("200%", exact=True)).to_be_visible()
    expect(page.get_by_text("put it after a stereo delay, reverb or chorus")).to_be_visible()
    slide(page, "Width", 127)
    expect(page.locator(".panel").get_by_text("300%", exact=True)).to_be_visible()
    page.screenshot(path=OUT / "wide_expander.png")
    st = heard(page)
    assert list(st[18 + 66:18 + 72]) == [1, 6 << 3 | 7, 127, 0, 0, 0] and st[252 + 11] == 0
    for b, m in (0, 5), (1, 6), (2, 7):                              # as many as there are blocks, and two choruses beside them
        tile(page, b).locator(".face").click()
        kind.select_option("6")
        model.select_option(str(6 << 3 | m))
    for text in "10.0 ms", "Left":
        expect(page.locator(".panel").get_by_text(text, exact=True)).to_have_count(0)
    tile(page, 1).locator(".face").click()
    for text in "10.0 ms", "Left":
        expect(page.locator(".panel").get_by_text(text, exact=True)).to_be_visible()
    page.screenshot(path=OUT / "wide_haas.png")
    st = heard(page)
    assert [st[19 + b * 6] for b in (0, 1, 2, 11)] == [53, 54, 55, 55]
    expect(page.get_by_text("can't run more than")).to_have_count(0)


@pytest.mark.parametrize("kind", ["page", "wide"])
def test_latency(request, kind):
    page, errors = request.getfixturevalue(kind), []
    page.on("pageerror", lambda e: errors.append(str(e)))
    dev.S["pedal"] = "1.4.19"
    page.get_by_role("button", name="More", exact=True).click()
    box = page.locator("#mode")
    expect(box).to_contain_text("The pedal's firmware, 1.4.19, works one way only")
    expect(box.get_by_role("button")).to_have_count(0)
    dev.S["pedal"], dev.S["mode"] = "1.4.20", [-1, 0]                # one that can, and nothing chosen here yet
    low, high = box.get_by_role("button", name="Low Latency"), box.get_by_role("button", name="High Headroom")
    expect(low).to_have_attribute("aria-pressed", "true")
    expect(box).to_contain_text("81% CPU")
    high.click()
    expect(high).to_have_attribute("aria-pressed", "true")
    page.wait_for_timeout(300)
    assert dev.S["mode"] == [1, 1]
    box.scroll_into_view_if_needed()
    page.screenshot(path=OUT / f"latency_{kind}.png")
    dev.S["mode"] = [0, 0]                                           # changed on the controller's screen
    expect(low).to_have_attribute("aria-pressed", "true")
    dev.S["mode"], dev.S["pedal"] = [0, -1], ""
    expect(box).to_contain_text("Connect the pedal to choose")
    assert not errors


def test_openrig_16_effects_on_an_older_pedal(wide):
    page = wide                                                      # 1.3.73
    pick(page, "Lead Boost")
    tile(page, 7).locator(".face").click()
    expect(page.get_by_role("slider", name="Output level")).to_have_count(0)
    expect(page.get_by_label("Fine Mix")).to_have_count(0)
    page.evaluate("change(() => { ed.st[AT.fxx] = 1; ed.st[AT.vol + 7] = 80; })")        # a sound made for a newer one
    expect(page.get_by_text("it plays this without Fine Mix (log taper), Output level.")).to_be_visible()
    page.get_by_label("Kind of effect").select_option("15")
    kind = page.get_by_label("Type", exact=True)
    expect(kind.locator("option").nth(1)).to_have_text("Airwindows Galactic (needs OpenRig 1.6)")
    kind.select_option(str(15 << 3 | 1))
    expect(page.get_by_text("it leaves this effect out until it gets 1.4.1 or later")).to_be_visible()
    page.screenshot(path=OUT / "wide_needs_16.png")
    heard(page)


def test_wide_an_eq_for_each_amp(wide):
    page = wide
    dev.S["pedal"] = "1.3.81"
    pick(page, "Lead Boost")
    before = st_of("Lead Boost")
    gain = lambda st, b: (st[275 + b * 35:] if st[275 + b * 35 + 31] & 64 else st[151:])[2 * 3 + 1]
    cut = lambda st, b: list(st[275 + b * 35 + 32:275 + b * 35 + 35])
    for b, v in ((5, 80), (6, 90), (11, 100)):                      # one for each amp, one after the mixer
        tile(page, b).locator(".face").click()
        page.get_by_label("Kind of effect").select_option("4")
        page.get_by_role("button", name="3-Band Parametric", exact=True).click()
        page.get_by_role("button", name="Edit band 3").click()
        expect(page.get_by_role("slider", name="Band 3 gain")).to_have_value("64")          # a new EQ starts flat
        slide(page, "Band 3 gain", v)
    st = heard(page)
    assert [gain(st, b) for b in (5, 6, 11)] == [80, 90, 100]
    slide(page, "Low cut", 40)                                       # the last one's
    page.get_by_role("combobox", name="Low cut slope").select_option("3")
    tile(page, 6).locator(".face").click()
    expect(page.get_by_role("slider", name="Band 3 gain")).to_have_value("90")
    expect(page.get_by_role("slider", name="Low cut", exact=True)).to_have_value("0")
    slide(page, "High cut", 90)
    st = heard(page)
    assert cut(st, 11) == [40, 127, 67] and cut(st, 6) == [0, 90, 64] and st[195:197] == before[195:197]
    assert page.evaluate("response(soundEq(11))(25)") < -10 < page.evaluate("response(soundEq(6))(25)")
    page.screenshot(path=OUT / "wide_three_eqs.png")
    for b in (0, 1):                                                 # the pedal has room for three
        tile(page, b).locator(".face").click()
        page.get_by_label("Kind of effect").select_option("4")
        slide(page, "Low cut", 30)
    expect(page.get_by_text("keeps low and high cuts for 3 EQs")).to_be_visible()
    st = heard(page)
    assert cut(st, 0) == [30, 127, 64] and cut(st, 1) == [0, 0, 0]
    page.get_by_role("button", name="Save", exact=True).click()
    expect(page.get_by_text("Saved", exact=True).first).to_be_visible()
    page.wait_for_timeout(300)
    kept = st_of("Lead Boost")
    assert kept == st and dots(page) == []
    pick(page, "Ambient Stereo")
    pick(page, "Lead Boost")                                         # opened again: nothing has changed
    assert heard(page) == kept and dots(page) == []
    tile(page, 11).locator(".face").click()
    page.get_by_role("button", name="Edit band 3").click()
    expect(page.get_by_role("slider", name="Band 3 gain")).to_have_value("100")
    expect(page.get_by_role("slider", name="Low cut", exact=True)).to_have_value("40")
    slide(page, "Band 3 gain", 20)
    assert [gain(heard(page), b) for b in (5, 6, 11)] == [80, 90, 20]
    page.get_by_role("button", name="Undo").click()
    assert heard(page) == kept
    expect(page.get_by_text("plays the bands of one EQ")).to_have_count(0)
    dev.S["pedal"] = "1.3.73"                                        # one set of bands: the page says so
    page.wait_for_timeout(1500)
    tile(page, 6).locator(".face").click()
    expect(page.get_by_text("plays the bands of one EQ in all of this sound's EQs")).to_be_visible()
    page.get_by_label("Kind of effect").select_option("3")           # no EQ any more: nothing stays behind
    assert cut(heard(page), 6) == [0, 0, 0] and gain(heard(page), 11) == 100


def test_wide_sound_bpm(wide):
    page = wide
    pick(page, "Lead Boost")
    st = st_of("Lead Boost")
    field, note = page.get_by_label("Tempo (BPM)"), page.locator(".tempo > .small")
    clear = page.get_by_role("button", name="Clear this sound's BPM")
    expect(field).to_have_value("")                                # none yet: at the song's tempo
    expect(field).to_have_attribute("placeholder", "113")
    expect(note).to_have_text("the song's: this sound has none")
    expect(clear).to_have_count(0)
    field.fill("140")
    field.press("Enter")
    expect(note).to_have_text("this sound's")
    heard(page)
    assert (dev.S["edit"]["bpm"], dev.S["edit"]["own"], dev.S["tempo"]) == (140, True, None) and dots(page) == ["Lead Boost"]
    page.screenshot(path=OUT / "wide_tempo.png")
    page.get_by_role("button", name="Undo").click()
    expect(field).to_have_value("")
    assert dots(page) == []
    field.fill("500")
    field.press("Tab")
    expect(page.get_by_text("between 20 and 400")).to_be_visible()
    expect(field).to_have_value("")
    field.fill("128.5")
    field.press("Tab")
    tile(page, 7).locator(".face").click()                         # the delay's notes are worked out at it
    assert page.evaluate("delayTime(7).bpm") == 128.5
    pick(page, "Ambient Stereo")                                   # left unsaved: a draft, with its tempo
    expect(field).to_have_value("")
    expect(field).to_have_attribute("placeholder", "113")
    pick(page, "Lead Boost")
    expect(field).to_have_value("128.5")
    page.get_by_role("button", name="Save", exact=True).click()
    expect(page.get_by_text("Saved", exact=True).first).to_be_visible()
    page.wait_for_timeout(200)
    assert (tone("Lead Boost")["bpm"], st_of("Lead Boost"), dots(page)) == (128.5, st, [])
    page.reload()
    page.get_by_role("button", name="Sounds", exact=True).click()
    pick(page, "Lead Boost")
    expect(field).to_have_value("128.5")
    expect(note).to_have_text("this sound's")
    page.evaluate("openEditor(ed.id, {song: 5, part: 0})")         # from a song part the song's counts
    expect(field).to_have_value("113")
    expect(note).to_have_text("the song's. This sound's own: 128.5")
    heard(page)
    assert dev.S["edit"]["own"] is False and dev.S["edit"]["bpm"] == 128.5 and song("Can't Stop This Feeling")["bpm"] == 113
    page.evaluate("openEditor(ed.id)")
    expect(field).to_have_value("128.5")
    for _ in range(5):
        page.get_by_role("button", name="Tap the tempo").click()
        page.wait_for_timeout(300)
    heard(page)
    assert 150 <= dev.S["edit"]["bpm"] <= 210
    page.get_by_role("button", name="Undo").click()                # the taps were one step
    expect(field).to_have_value("128.5")
    clear.click()
    expect(field).to_have_value("")
    expect(field).to_have_attribute("placeholder", "113")
    page.get_by_role("button", name="Discard changes").click()
    expect(field).to_have_value("128.5")
    assert dots(page) == []


def test_wide_expression_pedals(wide):
    page = wide
    pick(page, "Lead Boost")
    st = st_of("Lead Boost")
    page.get_by_role("button", name="Pedal A: nothing yet").click()
    a, b = page.get_by_label("Expression pedal A"), page.get_by_label("Expression pedal B")
    expect(a).to_have_value("0")
    a.select_option("Wah")
    note = page.get_by_text("no CryBaby Wah for the pedal")
    expect(note).to_be_visible()
    page.screenshot(path=OUT / "wide_pedals.png")
    heard(page)
    assert dev.S["edit"]["exp"] == [2, 0] and dots(page) == ["Lead Boost"]
    page.evaluate("change(() => { fx(10)[1] = 5 << 3 | 2; })")      # a CryBaby in block 10
    expect(note).to_have_count(0)
    page.get_by_role("button", name="Undo").click()
    expect(note).to_be_visible()
    page.get_by_role("button", name="Undo").click()
    expect(a).to_have_value("0")
    assert dots(page) == []
    b.select_option("Volume")
    pick(page, "Ambient Stereo")                                    # left unsaved: a draft, with its pedals
    expect(b).to_have_value("0")
    pick(page, "Lead Boost")
    expect(b).to_have_value("1")
    page.get_by_role("button", name="Discard changes").click()
    expect(b).to_have_value("0")
    a.select_option("Volume")
    page.get_by_role("button", name="Save", exact=True).click()
    expect(page.get_by_text("Saved", exact=True).first).to_be_visible()
    page.wait_for_timeout(200)
    assert (tone("Lead Boost")["exp"], st_of("Lead Boost"), dots(page)) == ([1, 0], st, [])
    page.reload()
    page.get_by_role("button", name="Sounds", exact=True).click()
    pick(page, "Lead Boost")
    page.get_by_role("button", name="Pedal A: Volume").click()
    expect(a).to_have_value("1")


def moves():
    return sorted(dev.S["edit"].get("mv", []))


def test_wide_pedal_moves(wide):
    """Any slider on a pedal: by a right-click on it or from the pedals' cards, several on one, each with its own heel and toe."""
    page = wide
    pick(page, "Lead Boost")
    # Two effects to work with: a delay and a reverb, in blocks 7 and 8
    page.evaluate("change(() => { fx(7).set([1, 9 << 3, 60, 50, 40, 0]); fx(8).set([1, 10 << 3, 60, 50, 30, 0]); ed.st[AT.div + 7] = 0; ed.st[AT.vol + 7] = 0; })")
    page.evaluate("pick(7)")
    names = page.evaluate("[7, 8].map(b => modelOf(b)[2].map(p => p[0]))")
    mix = names[0].index("Mix"), names[1].index("Mix")
    slide = page.locator(".knobs .slide", has=page.get_by_label("Mix", exact=True))
    slide.click(button="right", position={"x": 20, "y": 8})
    pop = page.locator("#pop")
    expect(pop).to_be_visible()
    expect(pop.get_by_role("button", name="No pedal")).to_have_attribute("aria-pressed", "true")
    pop.get_by_role("button", name="Pedal A", exact=True).click()
    page.screenshot(path=OUT / "wide_pedal_menu.png")
    heard(page)
    own = 40 if mix[0] == 2 else [60, 50, 40, 0][mix[0]] or 127
    assert moves() == [[1, 7, 72, 1 + mix[0], 0, own]]
    pop.get_by_label("toe down").evaluate("e => { e.value = 100; e.dispatchEvent(new Event('input')); e.dispatchEvent(new Event('change')); }")
    pop.get_by_label("heel down").evaluate("e => { e.value = 9; e.dispatchEvent(new Event('input')); e.dispatchEvent(new Event('change')); }")
    heard(page)
    assert moves() == [[1, 7, 72, 1 + mix[0], 9, 100]]
    page.keyboard.press("Escape")
    expect(pop).to_have_count(0)
    badge = slide.locator(".badge")
    expect(badge).to_have_text("A")
    badge.click()
    expect(pop).to_be_visible()
    pop.get_by_role("button", name="Both pedals...").click()
    expect(pop).to_have_count(0)

    # A second one on the same pedal, from its card
    add = page.get_by_label("Add a control to Pedal A")
    expect(add).to_be_visible()
    add.select_option(f"8/{1 + mix[1]}")
    heard(page)
    assert [m[:4] for m in moves()] == [[1, 7, 72, 1 + mix[0]], [1, 8, 80, 1 + mix[1]]]
    expect(page.get_by_role("button", name="Pedal A: 2 controls")).to_be_visible()
    page.locator(".pedal").first.get_by_label("Expression pedal A").select_option("Volume")
    expect(page.get_by_role("button", name="Pedal A: 3 controls")).to_be_visible()
    page.screenshot(path=OUT / "wide_pedal_cards.png")
    assert add.locator(f"option[value='7/{1 + mix[0]}']").count() == 0 and add.locator("option").count() > 40
    # On the other pedal: it leaves this one
    page.get_by_label("Add a control to Pedal B").select_option(f"7/{1 + mix[0]}")
    heard(page)
    assert [m for m in moves() if m[1] == 7] == [[2, 7, 72, 1 + mix[0], 9, 100]] and len(moves()) == 2

    # Another type of delay takes it along; another kind of effect doesn't, and Undo brings it back
    page.evaluate("setType(7, 9 << 3 | 1)")
    heard(page)
    assert [m for m in moves() if m[1] == 7] == [[2, 7, 73, 1 + mix[0], 9, 100]]
    page.evaluate("setType(7, 3 << 3)")
    expect(page.get_by_text("Pedal B no longer moves one control")).to_be_visible()
    heard(page)
    assert len(moves()) == 1
    page.get_by_role("button", name="Undo").click()
    heard(page)
    assert len(moves()) == 2

    # Kept as a draft, saved, and there after a reload. Discard goes back to that
    pick(page, "Ambient Stereo")
    expect(page.get_by_role("button", name="Pedal A: nothing yet")).to_be_visible()
    pick(page, "Lead Boost")
    page.get_by_role("button", name="Save", exact=True).click()
    expect(page.get_by_text("Saved", exact=True).first).to_be_visible()
    page.wait_for_timeout(200)
    assert len(tone("Lead Boost")["mv"]) == 2 and dots(page) == []
    page.reload()
    page.get_by_role("button", name="Sounds", exact=True).click()
    pick(page, "Lead Boost")
    page.get_by_role("button", name="Pedal A: 2 controls").click()
    page.get_by_role("button", name="off Pedal A").click()
    page.get_by_role("button", name="off Pedal B").click()
    heard(page)
    assert moves() == [] and dots(page) == ["Lead Boost"]
    page.get_by_role("button", name="Discard changes").click()
    heard(page)
    assert len(moves()) == 2 and dots(page) == []

    # A time that follows the tempo now: said so, and still there
    page.evaluate("putMove(7, 1, 2)")
    heard(page)
    assert len(moves()) == 3
    page.evaluate("change(() => { ed.st[AT.div + 7] = 3; })")
    expect(page.get_by_text("It follows the tempo now")).to_be_visible()

    # Sixteen at the most, and an amp preset has none
    page.evaluate("for (const b of [8, 7, 14]) for (const c of controlsIn(b)) putMove(b, c.field, 1)")
    heard(page)
    assert len(moves()) == 16 and len({(m[1], m[3]) for m in moves()}) == 16


def test_wide_every_slider_can_move(wide):
    """Every slider of a block the pedals can have opens the menu on a right-click, and nothing the page offers is missing one."""
    page = wide
    pick(page, "Lead Boost")
    fails = page.evaluate("""() => {
      const bad = [];
      for (const [cat, e] of Object.entries(EFFECTS)) for (let sub = 0; +cat < 16 && sub < e[1].length; sub++) {
        const b = 8, model = typeOf(+cat, sub);
        fx(b).set([1, model, ...e[1][sub][2].map(p => p[1])]);
        retyped(b, model);
        ed.st[AT.div + b] = fourTap(b) ? 1 : 0;
        const box = document.createElement('div');
        box.append(...settings(b));
        const seen = [...box.querySelectorAll('.movable')].length, all = [...box.querySelectorAll('input[type=range]')].length;
        const kept = fourTap(b) ? 1 : model === DYNEQ ? 1 : 0;          // a tap's time, a band's knee
        if (seen !== all - kept) bad.push([e[0], e[1][sub][0], seen, all]);
      }
      return bad;
    }""")
    assert fails == []


def test_wide_rename_and_parts(wide):
    page = wide
    pick(page, "Lead Boost")
    row = page.locator(".names li", has_text="Lead Boost")
    n = page.evaluate("usedBy(%d)" % tone("Lead Boost")["id"])
    assert n == 21 and row.locator("small").inner_text() == "21"
    assert page.locator(".names li", has_text="LP Vox/Match (5)").locator("small").inner_text() == "0"
    tile(page, 2).locator(".led").click()                          # it has a draft meanwhile
    heard(page)
    pencil = page.get_by_role("button", name="Rename this sound")
    box = page.locator(".title input")
    pencil.click()
    box.fill("Not this")
    page.keyboard.press("Escape")
    expect(page.get_by_role("heading", name="Lead Boost", level=1)).to_be_visible()
    pencil.click()
    box.fill("Ambient Stereo")
    page.keyboard.press("Enter")
    expect(page.get_by_text("Another sound has that name")).to_be_visible()
    expect(page.get_by_role("heading", name="Lead Boost", level=1)).to_be_visible()
    pencil.click()
    box.fill("Solo caf\u00e9")
    page.keyboard.press("Enter")
    expect(page.get_by_role("heading", name="Solo cafe", level=1)).to_be_visible()
    assert tone("Solo cafe") and dots(page) == ["Solo cafe"] and heard(page)[18 + 12] == 0
    pencil.click()
    box.fill("Solo")
    page.locator(".names button", has_text="Ambient Stereo").click()     # clicking away keeps it
    expect(page.get_by_role("heading", name="Ambient Stereo", level=1)).to_be_visible()
    expect(page.locator(".names li.changed span")).to_have_text("Solo")
    assert tone("Solo")


def test_wide_meters(wide):
    page = wide
    v = [0] * 17
    v[0], v[1], v[2 + 3], v[2 + 2] = 90, 101, 120, 127                   # in, out, amp 1, drive
    dev.S["levels"] = v
    pick(page, "Lead Boost")
    out = page.locator(".node", has_text="Output")
    expect(out).to_contain_text("-13.0 dB")
    expect(page.locator(".level")).to_contain_text("-3.5 dB")            # the amp is the open tile
    expect(tile(page, 2).locator(".meter")).to_have_class("meter hot")
    expect(tile(page, 3).locator(".meter")).to_have_class("meter")
    assert tile(page, 11).locator(".meter").count() == 0                 # off
    assert "\n0" not in page.locator(".flow").inner_text()
    page.wait_for_timeout(200)
    page.screenshot(path=OUT / "desk_meters.png")
    dev.S["levels"] = [0, 126] + [0] * 15
    expect(out).to_contain_text("CLIPPING")
    dev.S["levels"] = [0, 100] + [0] * 14 + [6]
    expect(out).to_contain_text("CLIPPING")                              # stays for a moment
    expect(out).to_contain_text("-13.5 dB, limited")
    page.screenshot(path=OUT / "desk_limited.png")
    # a compressor: what it does to the level, and its levels in and out (the compressor block is slot 1)
    tile(page, 1).locator(".face").click()
    tile(page, 1).locator(".led").click()                                 # it is off in this sound
    comp = page.locator(".compmeters")
    expect(comp).to_be_visible()
    assert page.locator(".panel .level", has_text="Level after this block").count() == 0
    dev.S["levels"] = [0] * 17 + [64, 52, *[64] * 8] + [0, 110, *[0] * 8] + [0, 98, *[0] * 8]
    expect(comp.locator("[data-gn]")).to_have_text("-6.0 dB")
    expect(comp.locator("[data-gn]")).to_have_class("num down")
    expect(comp).to_contain_text("-8.5 dB")                              # in
    expect(comp).to_contain_text("-14.5 dB")                             # out
    page.wait_for_timeout(300)                                           # its slide
    w = comp.locator(".gmeter i").evaluate("e => e.getBoundingClientRect().width / e.parentNode.getBoundingClientRect().width")
    assert abs(w - 0.125) < 0.02, w                                      # 6 of 24 dB, on one half
    page.screenshot(path=OUT / "desk_comp.png")
    dev.S["levels"] = [0] * 17 + [64, 70, *[64] * 8] + [0] * 20
    expect(comp.locator("[data-gn]")).to_have_text("+3.0 dB")            # a lift shows at once
    expect(comp.locator(".gmeter")).to_have_class("gmeter up")
    dev.S["levels"] = [0] * 17 + [64] * 10 + [0] * 20
    expect(comp.locator("[data-gn]")).to_have_text("0 dB")               # and goes back
    tile(page, 3).locator(".face").click()
    dev.S["edit"]["hear"] = False                                        # a footswitch: another sound plays
    expect(page.get_by_role("button", name="Hear it")).to_be_visible()
    page.wait_for_timeout(400)
    n = dev.S["asked"]
    page.wait_for_timeout(600)
    assert dev.S["asked"] == n
    page.get_by_role("button", name="Hear it").click()
    page.wait_for_timeout(1500)
    assert 5 <= dev.S["asked"] - n <= 16
    page.get_by_role("button", name="Level meters").click()
    page.wait_for_timeout(400)
    n = dev.S["asked"]
    page.wait_for_timeout(600)
    assert dev.S["asked"] == n and page.locator(".meter, .num").count() == 0
    page.get_by_role("button", name="Level meters").click()
    page.locator("nav").get_by_role("button", name="Songs", exact=True).click()
    page.wait_for_timeout(400)
    n = dev.S["asked"]
    page.wait_for_timeout(600)
    assert dev.S["asked"] == n


# ---- the level column: hear one amp alone, left against right, loudness

def where(page):
    return page.evaluate("(() => { const P = points(); return {a: P.a.b, b: P.b.b, ap: P.aPeak, bp: P.bPeak, mix: P.mix.b, end: P.end.b}; })()")


def test_wide_levels(wide):
    page = wide
    expect.set_options(timeout=10000)
    pick(page, "LP Vox/Match")
    col = page.locator(".levels")
    expect(col.get_by_role("button", name="Amp 1", exact=True)).to_be_visible()
    w = where(page)
    assert len({w["a"], w["b"], w["mix"], w["end"]}) == 4
    # Left against right: path A 3 dB louder than path B, both at 0 dB in the mixer
    dev.S["loud"] = {w["a"]: [-300, -200], w["b"]: [-300, -230], w["mix"]: [-250, -260], w["end"]: [-300, -240]}
    v = [0] * 47
    v[2 + w["ap"]], v[2 + w["bp"]] = 127 - 2 * 8, 127 - 2 * 11                       # -8 and -11 dB
    dev.S["levels"] = v
    rows = col.locator(".lvrow")
    expect(rows.first).to_contain_text("-20.7 LUFS")
    expect(rows.last).to_contain_text("-23.7 LUFS")
    expect(rows.first).to_contain_text("peak -8.0 dB")
    expect(rows.last).to_contain_text("peak -11.0 dB")
    expect(rows.first.locator(".side")).to_have_text("L")
    expect(col).to_contain_text("Amp 1 is 3.0 dB louder (loudness)")
    fix = col.get_by_role("button", name="Lower Amp 1's Output: 64 → 45 (−3.1 dB)")
    page.wait_for_timeout(300)
    page.screenshot(path=OUT / "desk_levels.png")
    tall = lambda: page.evaluate("[document.querySelector('.levels').scrollHeight, document.querySelector('.levels .big').offsetTop]")
    uneven = tall()
    fix.click()
    assert page.evaluate("polls.length + frames.length") < 8                         # measured again from here
    assert heard(page)[18 + 3 * 6 + 3] == 45                                         # Amp 1's Output
    dev.S["loud"][w["a"]] = [-300, -230]
    expect(col).to_contain_text("Even, within 0.5 dB (loudness).")
    expect(col.locator(".fix").first).to_be_empty()
    assert tall() == uneven                                                          # nothing below moves when the button goes
    # Loudness of the whole sound: centred, it is what the end of the chain measures (+ the volume the pedal
    # puts in before its delay there, -5.95 dB at volume 64)
    tile(page, 3).locator(".face").click()
    page.locator(".fixed", has_text="Mixer").click()
    page.get_by_role("button", name="Centre both").click()
    expect(col.locator(".big")).to_have_text("-18.7 LUFS")                            # -24.0 + 5.95 - 0.691
    # Panned hard apart, with nothing in common (the mixer measures A + B as if they don't add up): 3 dB more
    slide(page, "A pan", 0)
    slide(page, "B pan", 127)
    dev.S["loud"][w["mix"]] = [-260, -260]                                           # (A + B) / 2 with A = B = -23 dB: -26 dB
    col.get_by_role("button", name="Forget what was measured and start again").click()
    expect(col.locator(".big")).to_have_text("-15.7 LUFS")
    # A target, and both amps to it
    col.get_by_label("Target loudness (LUFS)").fill("-17")
    col.get_by_label("Target loudness (LUFS)").press("Enter")
    expect(col).to_contain_text("1.3 dB above the target.")
    page.evaluate("document.querySelector('.levels .diff').textContent = 'A much longer amp name than any real one is 3.0 dB louder (loudness).'")
    assert page.evaluate("document.querySelector('.levels .diff').offsetHeight") == page.evaluate("document.querySelectorAll('.levels .diff')[1].offsetHeight")
    by = col.get_by_label("How much to raise or lower")
    expect(by).to_have_value("-1.5")                                                 # half a dB at a time
    col.get_by_role("button", name="Lower both amps", exact=True).click()
    st = heard(page)
    assert (st[18 + 3 * 6 + 3], st[18 + 4 * 6 + 3]) == (38, 66)                       # 45 and 79, 1.5 dB down
    assert page.evaluate("localStorage.getItem('target')") == "-17"


def test_wide_levels_button_stays(wide):
    page = wide
    expect.set_options(timeout=10000)
    page.evaluate("localStorage.setItem('memory', 3); holdS = 3")
    pick(page, "LP Vox/Match")
    col = page.locator(".levels")
    by, vs = col.get_by_label("How much to raise or lower"), col.locator(".diff").nth(1)
    go = col.locator(".turn button")
    shown = lambda: by.evaluate("e => e.selectedOptions[0].text")
    outs = lambda: (lambda st: (st[18 + 3 * 6 + 3], st[18 + 4 * 6 + 3]))(heard(page))
    w = where(page)
    def play(end, peak=100):
        dev.S["loud"] = {w["a"]: [-300, -230], w["b"]: [-300, -230], w["mix"]: [-250, -260], w["end"]: [-300, end]}
        v = [0] * 47
        v[2 + w["ap"]] = v[2 + w["bp"]] = peak
        dev.S["levels"] = v
    def quiet():
        dev.S["loud"] = {b: [-1000, -1000] for b in w.values()}
        dev.S["levels"] = [0] * 47
    # Nothing measured: the row is there, the amount is free to pick
    quiet()
    col.get_by_role("button", name="Forget what was measured and start again").click()
    expect(go).to_be_disabled()
    assert shown() == "Auto" and go.inner_text() == "Raise both amps"
    assert outs() == (64, 79)
    by.select_option("-3")
    expect(go).to_have_text("Lower both amps")
    go.click()
    assert outs() == (45, 56)
    expect(go).to_be_disabled()                                                      # back to Auto
    assert shown() == "Auto"
    # It follows what is measured
    play(-240)
    expect(col.locator(".big")).to_contain_text(re.compile(r"^-\d"))
    page.wait_for_timeout(2500)
    whole = float(col.locator(".big").inner_text().split()[0])
    col.get_by_label("Target loudness (LUFS)").fill(str(round(whole + 3)))
    col.get_by_label("Target loudness (LUFS)").press("Enter")
    expect(go).to_be_enabled()
    first = by.input_value()
    assert 2.5 <= float(first) <= 3.5 and shown() == f"Auto: +{float(first):.1f} dB"
    page.screenshot(path=OUT / "desk_levels_turn.png")
    # Playing stops: the number goes, the advice stays
    quiet()
    expect(vs).to_have_text("Play to measure.", timeout=20000)
    assert by.input_value() == first and go.is_enabled()
    # The mouse on it: another measurement doesn't change it, and it follows again when the mouse has gone
    page.mouse.move(5, 5)                                                            # it was still there from the last press
    go.hover()
    play(-280)
    expect(vs).to_contain_text(re.compile(r"^[67]\.\d dB below"))
    assert by.input_value() == first
    page.mouse.move(5, 5)
    expect(by).not_to_have_value(first)
    # Another amount is kept while measuring goes on, until it is used; the measured one or Auto follows again
    by.select_option("1")
    page.wait_for_timeout(600)
    assert by.input_value() == "1" and shown() == "+1.0 dB"
    by.select_option("0")
    expect(by).not_to_have_value("0")
    # Both amps stop where the first reaches its end, so they stay as even as they were
    by.select_option("20")
    expect(vs).to_have_text("Only 7.1 dB of room left: the button does that much.")
    assert vs.evaluate("e => e.scrollHeight <= e.clientHeight")
    go.click()
    assert outs() == (102, 127)
    by.select_option("2")
    expect(vs).to_have_text("No room left: an amp is as high as it goes.")
    expect(go).to_be_disabled()
    pick(page, "Crunch Rhythm")                                                      # another sound: its own advice
    assert by.input_value() != "2"


def test_wide_levels_busy_pedal(wide):
    page = wide
    expect.set_options(timeout=20000)
    dev.S["loud_every"] = 0                                                          # it never gets to measuring
    pick(page, "LP Vox/Match")
    col = page.locator(".levels")
    vs = col.locator(".diff").nth(1)
    expect(vs).to_have_text("Set a target to match your sounds to.")
    expect(vs).to_have_text("The pedal sends no measurements. It may be too busy.")
    assert page.evaluate("document.querySelectorAll('.levels .diff')[1].scrollHeight <= document.querySelectorAll('.levels .diff')[1].clientHeight")
    # two or three pieces a second, for four places to listen at: slower, but the loudness is there
    w = where(page)
    dev.S["loud"] = {w["a"]: [-300, -200], w["b"]: [-300, -230], w["mix"]: [-250, -260], w["end"]: [-300, -240]}
    dev.S["loud_every"] = 0.42
    col.get_by_label("Target loudness (LUFS)").fill("-14")
    col.get_by_label("Target loudness (LUFS)").press("Enter")
    expect(vs).to_have_text("Play to measure.")
    expect(col.locator(".lvrow").first).to_contain_text("-20.7 LUFS")
    expect(col.locator(".big")).to_contain_text("-")
    expect(col.locator(".big")).not_to_have_text("– LUFS")
    expect(vs).to_contain_text("the target")


def test_wide_levels_wait_for_the_spectrum(wide):
    page = wide
    expect.set_options(timeout=20000)
    page.evaluate("specShow = 'off'")
    pick(page, "LP Vox/Match")
    col = page.locator(".levels")
    big, vs = col.locator(".big"), col.locator(".diff").nth(1)
    tile(page, 5).locator(".face").click()                                           # the EQ, its spectrum off: the loudness goes on
    expect(big).to_have_text(re.compile(r"^-\d.* LUFS$"))
    page.locator(".eqbox").get_by_role("button", name="Both", exact=True).click()
    expect(big).to_have_text("Paused")                                               # at once, and no old number while playing goes on
    expect(vs).to_contain_text("live spectrum is on")
    expect(col.locator(".lvrow").first).to_contain_text("– LUFS")
    assert page.evaluate("document.querySelectorAll('.levels .diff')[1].scrollHeight <= document.querySelectorAll('.levels .diff')[1].clientHeight")
    page.wait_for_timeout(300)
    dev.S["loud_asked"].clear()
    page.wait_for_timeout(1500)
    assert dev.S["loud_asked"] == [] and big.inner_text() == "Paused"
    page.screenshot(path=OUT / "desk_loudness_paused.png")
    col.get_by_role("button", name="Measure the loudness").or_(col.get_by_role("button", name="Turn the live spectrum off and measure the loudness")).first.click()
    assert page.evaluate("localStorage.getItem('spectrum')") == "off"
    expect(page.locator(".eqbox")).to_have_count(1)
    expect(big).to_have_text(re.compile(r"^-\d.* LUFS$"))
    page.locator(".eqbox").get_by_role("button", name="Input", exact=True).click()   # one side alone needs the analyser too
    expect(big).to_have_text("Paused")
    tile(page, 3).locator(".face").click()                                           # another block: it goes on by itself
    expect(big).to_have_text(re.compile(r"^-\d.* LUFS$"))


def test_wide_audition(wide):
    page = wide
    expect.set_options(timeout=10000)
    pick(page, "LP Vox/Match")
    old = heard(page)
    col = page.locator(".levels")
    col.get_by_role("button", name="Amp 2", exact=True).click()
    expect(col).to_contain_text("You hear Amp 2 alone, in the centre.")
    expect(page.locator(".fixed", has_text="Mixer")).to_contain_text("B only")
    assert dev.S["edit"]["solo"] == 2 and heard(page) == old                          # the sound itself stays as it is
    expect(col.locator(".big")).to_have_text("Shows with Both")
    w = where(page)
    dev.S["loud_asked"].clear()
    page.wait_for_timeout(1500)
    assert set(dev.S["loud_asked"]) == {w["a"], w["b"]}                               # only the amps are measured
    page.screenshot(path=OUT / "desk_audition.png")
    # a change meanwhile is a change, and Save keeps the mixer as it is
    page.locator(".fixed", has_text="Mixer").click()
    slide(page, "B level", 80)
    assert heard(page)[120] == 80 and dev.S["edit"]["solo"] == 2
    page.get_by_role("button", name="Save", exact=True).click()
    expect(page.get_by_role("button", name="Save", exact=True)).to_be_disabled()
    t = next(t for t in dev.S["tones"] if t["name"] == "LP Vox/Match")
    assert bytes.fromhex(t["st"])[116:125] == bytes([1, 0, 44, 96, 80, 15, 112, 0, 64])
    assert dev.S["edit"]["solo"] == 2
    col.get_by_role("button", name="Both", exact=True).click()
    expect(page.locator(".fixed", has_text="Mixer")).to_contain_text("A + B")
    assert dev.S["edit"]["solo"] == 0
    col.get_by_role("button", name="Amp 1", exact=True).click()
    assert dev.S["edit"]["solo"] == 1
    pick(page, "Crunch Rhythm")                                                       # one path: nothing to audition
    assert dev.S["edit"]["solo"] == 0
    expect(col.get_by_role("button", name="Both")).to_have_count(0)
    assert col.locator(".lvrow").count() == 0
    expect(col.get_by_role("heading", name="Loudness")).to_be_visible()


def test_wide_levels_wait_for_the_eq(wide):
    page = wide
    pick(page, "LP Vox/Match")
    page.wait_for_timeout(500)
    assert dev.S["loud_asked"]
    tile(page, 5).locator(".face").click()                                            # an EQ: its graph has the analyser
    expect(page.locator(".panel")).to_contain_text("Live spectrum")
    page.wait_for_timeout(300)
    dev.S["loud_asked"].clear()
    page.wait_for_timeout(800)
    assert dev.S["loud_asked"] == []
    page.locator(".panel").get_by_role("button", name="Off", exact=True).click()
    page.wait_for_timeout(800)
    assert dev.S["loud_asked"]
    page.set_viewport_size({"width": 1280, "height": 720})                           # under the chain on a smaller window
    page.screenshot(path=OUT / "desk_levels_small.png", full_page=True)
    assert page.evaluate("document.documentElement.scrollWidth <= innerWidth")
    f, lv = page.locator(".flow").bounding_box(), page.locator(".levels").bounding_box()
    assert lv["y"] > f["y"] + f["height"] - 1


# ---- deleting and sorting sounds, parts without a sound

NONE = dev.NO_SOUND


def parts():
    return [p for s in dev.S["lib"]["songs"] for p in s["parts"]]


def test_parts_without_a_sound(page):
    own = [dict(p) for p in parts() if p.get("tone")]
    total = len(parts())
    assert 0 < len(own) < total
    page.get_by_role("button", name="Sounds").click()
    go = page.get_by_role("button", name="Take the sound off")
    expect(go).to_have_text(f"Take the sound off {total - len(own)} parts")        # those with their own choice stay
    page.get_by_label("Chosen for the part:").first.check()
    expect(go).not_to_have_text(f"Take the sound off {total - len(own)} parts")
    page.get_by_label("Chosen for the part:").first.uncheck()
    go.scroll_into_view_if_needed()
    page.screenshot(path=OUT / "take_off.png")
    go.click()
    saved(page)
    assert [p for p in parts() if p.get("tone") != NONE] == own and len(parts()) == total
    page.locator("nav").get_by_role("button", name="Songs", exact=True).click()
    only = page.get_by_label("Only songs with parts without a sound")
    rows = page.locator("li[data-song]")
    only.check()
    todo = [s for s in dev.S["lib"]["songs"] if any(p.get("tone") == NONE for p in s["parts"])]
    expect(rows).to_have_count(len(todo))
    page.screenshot(path=OUT / "songs_todo.png")
    s = todo[0]
    open_song(page, s["name"])
    i = next(i for i, p in enumerate(s["parts"]) if p.get("tone") == NONE)
    box, edit = page.get_by_label("Sound of ").nth(i), page.get_by_role("button", name="Edit the sound of").nth(i)
    expect(box).to_have_value("none")
    expect(edit).to_be_disabled()
    page.screenshot(path=OUT / "song_todo.png")
    box.select_option("Lead Boost")
    expect(edit).to_be_enabled()
    saved(page)
    assert song(s["name"])["parts"][i]["tone"] == tone("Lead Boost")["id"]
    box.select_option("none")
    saved(page)
    assert song(s["name"])["parts"][i]["tone"] == NONE


def test_wide_delete_sound(wide):
    page = wide
    t = tone("Lead Boost")
    uses = page.evaluate("usedBy(%d)" % t["id"])
    others = page.evaluate("lib.songs.flatMap(s => s.parts.map(p => partSound(p)))")
    pick(page, "Lead Boost")
    tile(page, 2).locator(".led").click()                          # unsaved changes: they go too
    heard(page)
    page.screenshot(path=OUT / "desk_delete.png")
    page.get_by_role("button", name="Delete this sound").click()
    expect(page.get_by_text('"Lead Boost" is deleted')).to_be_visible()
    assert f"{uses} parts use it" in page.asked[-1] and "every Lead part" in page.asked[-1]
    expect(page.locator(".names li", has_text="Lead Boost")).to_have_count(0)
    expect(page.get_by_role("heading", name="Sounds", level=1)).to_be_visible()
    assert tone_gone("Lead Boost") and dots(page) == [] and page.evaluate("localStorage.getItem('drafts') || '{}'") == "{}"
    now = page.evaluate("lib.songs.flatMap(s => s.parts.map(p => partSound(p) ?? null))")
    assert now == [None if x == t["id"] else x for x in others] and sum(p.get("tone") == NONE for p in parts()) == uses
    pick(page, "Ambient Stereo")                                   # the page goes on working


def tone_gone(name):
    return all(t["name"] != name for t in dev.S["tones"])


def test_wide_delete_sound_refused(wide):
    page = wide
    pick(page, "Lead Boost")
    page.evaluate("window.confirm = () => false")
    page.get_by_role("button", name="Delete this sound").click()
    page.wait_for_timeout(200)
    expect(page.get_by_role("heading", name="Lead Boost", level=1)).to_be_visible()
    assert tone("Lead Boost") and not any(p.get("tone") == NONE for p in parts())


def drag_sound(page, name, to, below):
    rows = page.locator(".names li")
    a, b = rows.filter(has_text=name).first.bounding_box(), rows.filter(has_text=to).first.bounding_box()
    y, end = a["y"] + a["height"] / 2, b["y"] + b["height"] * (0.9 if below else 0.1)
    page.mouse.move(a["x"] + 60, y)
    page.mouse.down()
    for i in range(1, 11):
        page.mouse.move(a["x"] + 60, y + (end - y) * i / 10)
    page.mouse.up()


def test_wide_sort_sounds(wide):
    page = wide
    names = lambda: [x.strip() for x in page.locator(".names li span").all_inner_texts()]
    order = lambda: [next(t["name"] for t in dev.S["tones"] if t["id"] == i) for i in dev.S["lib"]["order"]]
    was = names()
    pick(page, was[1])
    tile(page, 2).locator(".led").click()                          # sorting keeps the changes of the open sound
    heard(page)
    drag_sound(page, was[3], was[0], False)
    want = [was[3], *was[:3], *was[4:]]
    assert names() == want
    saved(page)
    assert order() == want
    expect(page.get_by_role("heading", name=was[1], level=1)).to_be_visible()       # the drag's end isn't a click
    assert dots(page) == [was[1]]
    page.locator(".names button", has_text=was[-1]).first.click()  # a click still opens
    expect(page.get_by_role("heading", name=was[-1], level=1)).to_be_visible()
    drag_sound(page, want[0], want[-1], True)
    want = [*want[1:], want[0]]
    saved(page)
    assert names() == want == order()
    page.reload()
    page.get_by_role("button", name="Sounds", exact=True).click()
    expect(page.locator(".names li")).to_have_count(len(was))
    assert names() == want
    page.get_by_label("Search sounds").fill("test")                # among the found ones: next to its new neighbour
    some = names()
    assert len(some) > 2
    drag_sound(page, some[-1], some[0], False)
    saved(page)
    rest = [x for x in want if x != some[-1]]
    rest.insert(rest.index(some[0]), some[-1])
    assert order() == rest


def test_wide_parts_tooltip(wide):
    page = wide
    tip = page.locator("#tip")
    count = lambda name: page.locator(".names li", has_text=name).first.locator("small")
    count("LP Vox/Match").hover()                                  # the most used: all of it is on the screen
    uses = page.evaluate("id => sorted().map(s => [s.name, s.parts.filter(p => partSound(p) === id).map(p => p.name)]).filter(x => x[1].length)",
                         tone("LP Vox/Match")["id"])
    expect(tip.locator("li")).to_have_count(len(uses))
    assert tip.locator("li").all_text_contents() == [s + ", ".join(ps) for s, ps in uses]
    box = tip.bounding_box()
    assert box["y"] >= 0 and box["y"] + box["height"] <= 1100 and box["x"] + box["width"] <= 2048
    page.screenshot(path=OUT / "desk_tip.png")
    count("LP Vox/Match (5)").hover()
    expect(tip).to_have_text("Not used by any part")
    page.get_by_label("Search sounds").hover()
    expect(tip).to_have_count(0)
    count("Lead Boost").hover()
    count("Lead Boost").click()                                    # opening it redraws the list
    expect(page.get_by_role("heading", name="Lead Boost", level=1)).to_be_visible()
    page.get_by_label("Search sounds").hover()
    expect(tip).to_have_count(0)


# ---- favourite effects and amp presets

def answer(page, *texts):                                            # to the questions that want a text; the rest is OK'd
    page.evaluate("t => { const l = [...t]; window.prompt = () => l.shift() ?? null; }", list(texts))


def fav(name):
    return next((f for f in dev.S["lib"].get("favs", []) if f["name"] == name), None)


def amp(name):
    return next((t for t in dev.S["tones"] if t["name"] == name and t.get("amp")), None)


def test_wide_favorites(wide):
    page = wide
    dev.S["pedal"] = "1.4.14"
    pick(page, "Lead Boost")
    tile(page, 6).locator(".face").click()
    page.get_by_label("Kind of effect").select_option("4")
    page.get_by_role("button", name="3-Band Parametric", exact=True).click()
    page.get_by_role("button", name="Edit band 3").click()
    slide(page, "Band 3 gain", 90)
    slide(page, "High cut", 95)
    expect(page.get_by_label("Load a favorite")).to_have_count(0)     # there are none yet
    answer(page, "Mid push é")
    page.get_by_role("button", name="Save as a favorite").click()
    saved(page)
    f = fav("Mid push e")                                             # the controller's screen has no accents
    assert f["m"] == 4 << 3 | 4 and f["own"][2 * 3 + 1] == 90 and f["own"][32:] == [0, 95, 64]
    st = heard(page)
    pick(page, "Ambient Stereo")
    was = heard(page)
    for b in (5, 11):                                                 # block 5 keeps its cuts somewhere else
        tile(page, b).locator(".face").click()
        page.get_by_label("Load a favorite").select_option("Mid push e")
        expect(page.get_by_role("slider", name="High cut", exact=True)).to_have_value("95")
        page.get_by_role("button", name="Edit band 3").click()
        expect(page.get_by_role("slider", name="Band 3 gain")).to_have_value("90")
    now = heard(page)
    assert now[195:197] == bytes([0, 95]) and now[18 + 11 * 6] == 1 and now[4:18] == was[4:18]          # where the block was
    page.screenshot(path=OUT / "wide_favorite.png")
    slide(page, "Band 3 gain", 100)                                   # changed here only, until it is saved again
    assert fav("Mid push e") == f
    page.evaluate("window.prompt = (t, given) => given")              # proposes the name it was loaded by
    page.get_by_role("button", name="Save as a favorite").click()
    saved(page)
    assert "Replace the favorite" in page.asked[-1] and fav("Mid push e")["own"][7] == 100 and len(dev.S["lib"]["favs"]) == 1
    page.get_by_role("button", name="Undo").click()
    page.get_by_role("button", name="Undo").click()
    page.get_by_role("button", name="Undo").click()
    assert heard(page) == was
    assert st_of("Lead Boost") != st                                  # a favourite saves no sound

    delays = [b for b in range(12) if b not in (3, 4) and page.evaluate("b => catOf(b, fx(b)[1])", b) == 9]
    while len(delays) < 2:
        b = next(b for b in (0, 1, 2) if b not in delays)
        tile(page, b).locator(".face").click()
        page.get_by_label("Kind of effect").select_option("9")
        delays.append(b)
    tile(page, delays[0]).locator(".face").click()
    page.locator(".detail, .panel").get_by_label("Type", exact=True).select_option(str(9 << 3 | 6))
    page.evaluate("b => editUnit(b, u => { u.taps[0].pan = 5; u.taps[1].fb = 77; })", delays[0])
    slide(page, "Output level", 80)
    answer(page, "Four taps")
    page.get_by_role("button", name="Save as a favorite").click()
    saved(page)
    f = fav("Four taps")
    st = heard(page)
    unit = next(st[208 + u * 22:230 + u * 22] for u in (0, 1) if st[208 + u * 22] == delays[0])
    assert bytes(f["own"]) == unit[1:] and f["vol"] == 80 and f["div"] in (1, 5)
    other = next(b for b in (1, 2, 11) if b not in delays)
    tile(page, other).locator(".face").click()
    page.get_by_label("Load a favorite").select_option("Four taps")   # a third delay
    expect(page.get_by_text("The pedal can't run more than 2 of those")).to_be_visible()
    assert heard(page) == st
    tile(page, delays[1]).locator(".face").click()
    page.get_by_label("Load a favorite").select_option("Four taps")
    st = heard(page)
    assert sorted(st[208 + u * 22] for u in (0, 1)) == sorted(delays[:2]) and st[209:230] == st[231:252] == bytes(f["own"])

    page.get_by_role("button", name="Files and all sounds").click()
    page.get_by_label("Where Jam mode puts Four taps").select_option("Before the amps")
    page.get_by_label("Name of the favorite").nth(1).fill("Mid push e")
    page.get_by_label("Name of the favorite").nth(1).press("Enter")
    expect(page.get_by_text("Another favorite has that name")).to_be_visible()
    saved(page)
    assert fav("Four taps")["before"] is True
    page.screenshot(path=OUT / "wide_favorites_list.png", full_page=True)
    assert all(x.bounding_box()["width"] > 180 for x in page.get_by_label("Name of the favorite").all())
    page.get_by_role("button", name="Delete the favorite Four taps").click()
    saved(page)
    assert [f["name"] for f in dev.S["lib"]["favs"]] == ["Mid push e"]


def test_wide_amp_presets(wide):
    page = wide
    dev.S["pedal"] = "1.4.14"
    pick(page, "Lead Boost")
    lead = heard(page)
    tile(page, 3).locator(".face").click()
    expect(page.get_by_label("Load an amp preset")).to_have_count(0)
    answer(page, "Lead Boost")                                        # a sound may have the same name
    page.get_by_role("button", name="Save these amps as a preset").click()
    expect(page.get_by_text('"Lead Boost" is an amp preset')).to_be_visible()
    a = amp("Lead Boost")
    st = bytes.fromhex(a["st"])
    assert a["a"] == tone("Lead Boost")["a"] and tone("Lead Boost") is not a and st_of("Lead Boost") == lead
    for b in (3, 4, 12, 13):
        assert st[18 + b * 6:24 + b * 6] == lead[18 + b * 6:24 + b * 6]
    assert st[116:125] == lead[116:125] and dev.Handler.amps_only({"st": a["st"]})

    expect(page.locator(".names li")).to_have_count(sum(not t.get("amp") for t in dev.S["tones"]))
    page.get_by_role("button", name="Amp presets", exact=True).click()
    expect(page.locator(".names li")).to_have_count(1)
    page.locator(".names button").click()                             # in the same editor
    expect(page.get_by_text("Sounds made with it don't change when you change it")).to_be_visible()
    expect(page.get_by_label("Tempo (BPM)")).to_have_count(0)
    n = page.locator(".tile").count()
    path = page.get_by_role("button", name=re.compile("^Add an EQ")).first
    path.click()
    expect(page.locator(".tile")).to_have_count(n + 1)
    page.get_by_role("button", name="Edit band 3").click()
    slide(page, "Band 3 gain", 88)
    assert page.get_by_label("Kind of effect").locator("option").all_inner_texts() == ["Nothing", "Gate", "EQ"]
    page.screenshot(path=OUT / "wide_amp_preset.png")
    eq = page.evaluate("shown")
    now = heard(page)
    assert sorted(now[4:18]) == list(range(14)) and list(now[4:18]).index(eq) > list(now[4:18]).index(3)
    page.get_by_role("button", name="Save", exact=True).click()
    expect(page.locator("#toast")).to_have_text("Saved")              # the header says it too
    assert bytes.fromhex(amp("Lead Boost")["st"]) == now and st_of("Lead Boost") == lead

    page.get_by_role("button", name="Sounds", exact=True).last.click()
    pick(page, "Ambient Stereo")
    was = heard(page)
    tile(page, 3).locator(".face").click()
    page.get_by_label("Load an amp preset").select_option("Lead Boost")
    expect(page.get_by_text('Amps of "Lead Boost"')).to_be_visible()
    st = heard(page)
    assert dev.S["edit"]["a"] == a["a"]
    kind = lambda s, b: s[19 + b * 6] >> 3 & 15 or dev.OWN_CAT[b]
    for b in (3, 4, 12, 13):
        assert st[18 + b * 6:24 + b * 6] == now[18 + b * 6:24 + b * 6]
    fx = lambda s: sorted(bytes(s[18 + b * 6:24 + b * 6]) for b in range(14) if dev.OWN_CAT[b] and s[18 + b * 6] and kind(s, b) not in (1, 4))
    assert fx(st) == fx(was)                                          # its effects stay
    page.screenshot(path=OUT / "wide_amps_loaded.png")
    page.get_by_role("button", name="Undo").click()
    assert heard(page) == was

    open_song(page, "Are You Gonna Be My Girl")                       # never a part's sound
    names = page.get_by_label("Sound of", exact=False).first.locator("optgroup").nth(1).locator("option").all_inner_texts()
    assert len(names) == sum(not t.get("amp") for t in dev.S["tones"])
    page.get_by_role("button", name="Sounds", exact=True).first.click()
    page.screenshot(path=OUT / "wide_amp_list.png", full_page=True)
    page.get_by_role("button", name="Delete amp preset Lead Boost").click()
    expect(page.get_by_role("button", name="Delete amp preset Lead Boost")).to_have_count(0)
    assert "stay as they are" in page.asked[-1] and not amp("Lead Boost") and tone("Lead Boost")


def test_amp_preset_on_a_phone(page):
    open_sound(page, "Lead Boost")
    block(page, 3).locator(".name").click()
    answer(page, "Pair")
    page.get_by_role("button", name="Save these amps as a preset").click()
    expect(page.get_by_text('"Pair" is an amp preset')).to_be_visible()
    page.get_by_role("button", name="Sounds", exact=True).click()
    page.get_by_role("button", name="Edit amp preset Pair").click()
    expect(page.get_by_role("heading", name="Pair")).to_be_visible()
    n = page.locator("li.block").count()
    page.get_by_role("button", name=re.compile("^Add an EQ")).last.click()
    expect(page.locator("li.block")).to_have_count(n + 1)
    page.screenshot(path=OUT / "amp_preset_phone.png", full_page=True)
    fits = lambda: page.evaluate("document.documentElement.scrollWidth <= innerWidth")
    assert fits()
    answer(page, "My EQ with a longer name")
    page.get_by_role("button", name="Save as a favorite").click()
    saved(page)
    page.get_by_label("Kind of effect").select_option("Nothing")
    expect(page.locator("li.block")).to_have_count(n)
    assert dev.Handler.amps_only(dev.S["edit"])
    page.get_by_role("button", name="Sounds", exact=True).click()
    name = page.get_by_label("Name of the favorite")
    name.scroll_into_view_if_needed()
    page.screenshot(path=OUT / "favorites_phone.png")
    assert fits() and name.bounding_box()["width"] > 180


def test_with_amps_keeps_the_effects(page):                           # any amps into any sound
    r = random.Random(39)
    def state(only):
        st = bytearray(767)
        st[4:18] = r.sample(range(14), 14)
        for b in range(14):
            at = 18 + b * 6
            if dev.OWN_CAT[b]:
                cat = r.choice([1, 4, 4] if only else [1, 3, 4, 5, 6, 7, 9, 10, 13])
                st[at:at + 2] = bytes([r.random() < .6, cat << 3 | r.randrange(3)])
            else:
                st[at:at + 2] = bytes([b in (3, 12) or r.random() < .7, 0])
            st[at + 2:at + 6] = bytes(r.randrange(1, 128) for _ in range(4))
            st[102 + b] = {3: 1, 12: 1, 4: 2, 13: 2}.get(b, r.randrange(4))
        st[116] = r.random() < .5
        st[117:125] = bytes(r.randrange(128) for _ in range(8))
        st[202:207], st[207], st[208], st[230] = bytes([0, 127, 0, 127, 0]), 3, 127, 127
        return bytes(st)
    pairs = [(state(False), state(True)) for _ in range(300)]
    got = page.evaluate("""l => l.map(([a, b]) => { const p = ampsOf(libLayout(unhex(b))), r = withAmps(libLayout(unhex(a)), p);
        return [hex(tidyEqs(r.st)), r.lost, hex(p)]; })""", [[a.hex(), b.hex()] for a, b in pairs])
    kind = lambda s, b: s[19 + b * 6] >> 3 & 15 or dev.OWN_CAT[b]
    block = lambda s, b: bytes(s[18 + b * 6:24 + b * 6])
    for (cur, _), (st, lost, p) in zip(pairs, got):
        st, p = bytes.fromhex(st), bytes.fromhex(p)
        assert sorted(st[4:18]) == list(range(14)) and st[116:125] == p[116:125]
        for b in (3, 4, 12, 13):
            assert block(st, b) == block(p, b) and st[102 + b] == p[102 + b]
        effects = [b for b in range(12) if dev.OWN_CAT[b] and cur[18 + b * 6] and kind(cur, b) not in (1, 4)]
        assert all(block(st, b) == block(cur, b) for b in effects)     # every effect that is on, in its block
        tones = lambda s: sorted(block(s, b) for b in range(12) if dev.OWN_CAT[b] and s[18 + b * 6] and kind(s, b) in (1, 4))
        if not any("no free block" in x for x in lost) and any(kind(p, b) == 1 and p[18 + b * 6] for b in range(12) if dev.OWN_CAT[b]):
            assert tones(st) == tones(p)
        if not cur[116] and not st[116]:                               # one path: still in front of the amps, or behind them
            for s in (cur, st):
                assert s[18 + 3 * 6]
            side = lambda s, b: list(s[4:18]).index(b) < min(list(s[4:18]).index(x) for x in (3, 4) if s[18 + x * 6])
            assert all(side(st, b) <= side(cur, b) for b in effects)


# ---- jam boards

def give_favorites():                                                 # and two amp presets: made in the tests above
    lib = dev.S["lib"]
    kinds = [("RAT", 3 << 3 | 2, True), ("Chorus", 6 << 3, False), ("Tape", 9 << 3, False), ("Four taps", 9 << 3 | 6, False), ("Cloud", 10 << 3 | 6, False),
             ("Mid push", 4 << 3 | 4, False), ("A favorite, long name", 7 << 3 | 3, False), ("Hall", 10 << 3, False), ("Plate", 10 << 3 | 1, False)]
    lib["favs"] = [{"id": i + 1, "name": n, "m": m, "p": [40, 50, 60, 70], **({"before": True} if b else {})} for i, (n, m, b) in enumerate(kinds)]
    lib["favs"][2]["div"] = 2
    lib["boards"] = []
    src = dev.S["tones"][0]
    for i, n in enumerate(("Pair one", "Pair two")):
        dev.S["tones"].append({"id": 200 + i, "name": n, "st": src["st"], "a": src["a"], "amp": 1})
    dev.S["rev"] += 1


def boards():
    return dev.S["lib"].get("boards", [])


def switch(page, place):
    return page.get_by_label("Switch " + place, exact=True)


def test_jam_boards_phone(page):
    page.get_by_role("button", name="Jam", exact=True).click()
    expect(page.get_by_text("None yet")).to_be_visible()
    expect(page.get_by_text("Save as a favorite")).to_be_visible()    # what to do first
    page.screenshot(path=OUT / "jam_none.png", full_page=True)
    give_favorites()
    expect(page.get_by_text("Save as a favorite")).to_have_count(0)   # noticed by itself
    page.get_by_role("button", name="New board").click()
    saved(page)
    b, = boards()
    assert b["sw"] == [[1, i] for i in (5, 6, 7, 1, 2, 3, 8, 4)] + [[2, 0], [3, 0]] and b["exp"] == [[0, 0, 0, 0, 127]] * 2 and dev.Handler.board_ok(b)
    name = page.get_by_label("Name of the board")
    name.fill("Ambient")
    name.press("Enter")

    at = lambda place: switch(page, place).bounding_box()             # as on the floor
    assert at("9")["x"] == at("7")["x"] and at("10")["x"] == at("8")["x"] == at("4")["x"] and at("1")["x"] == at("5")["x"] < at("2")["x"]
    assert at("9")["y"] < at("5")["y"] == at("8")["y"] < at("1")["y"] == at("4")["y"]
    assert page.evaluate("document.documentElement.scrollWidth <= innerWidth")
    page.screenshot(path=OUT / "jam_board_phone.png", full_page=True)

    switch(page, "6").select_option("Cloud")                          # it was on 5: they trade places
    expect(switch(page, "5")).to_have_value("1,6")
    switch(page, "8").select_option("Tuner")
    switch(page, "4").select_option("Tap tempo")
    switch(page, "3").select_option("Nothing")
    page.get_by_label("Starts with the amps").select_option("Pair two")
    saved(page)
    b, = boards()
    assert b["name"] == "Ambient" and b["amp"] == 201
    assert b["sw"] == [[1, 6], [1, 5], [1, 7], [1, 1], [1, 2], [0, 0], [5, 0], [4, 0], [2, 0], [3, 0]]

    page.get_by_role("button", name="Play", exact=True).click()
    expect(page.locator("#now span").first).to_have_text("Jam: Ambient, Pair two")
    assert dev.S["jam"] == b["id"]
    page.get_by_role("button", name="Duplicate").click()
    expect(name).to_have_value("Ambient (copy)")
    page.get_by_role("button", name="All jam boards").click()
    expect(page.locator("[data-board]")).to_have_count(2)
    expect(page.locator("[data-board].on")).to_have_count(1)
    page.screenshot(path=OUT / "jam_boards.png", full_page=True)
    page.get_by_role("button", name="Ambient (copy)", exact=True).click()
    page.get_by_role("button", name="Delete", exact=True).click()
    expect(page.locator("[data-board]")).to_have_count(1)
    saved(page)
    assert [x["name"] for x in boards()] == ["Ambient"]
    open_song(page, "Are You Gonna Be My Girl")                       # playing a song ends it
    page.get_by_role("button", name="Play", exact=True).click()
    expect(page.locator("#now span").first).to_have_text(re.compile("^Playing: Are You"))


def test_wide_jam_pedals(wide):
    page = wide
    give_favorites()
    page.get_by_role("button", name="Jam", exact=True).click()
    expect(page.get_by_text("Save as a favorite")).to_have_count(0)
    page.get_by_role("button", name="New board").click()
    a, which = page.get_by_label("Pedal A moves"), page.get_by_label("Pedal A control")
    names = a.locator("optgroup").nth(1).locator("option").all_inner_texts()
    assert "Cloud" in names and "Mid push" in names and "Plate" not in names          # an EQ has its output level; Plate is on no switch
    a.select_option("Tape")
    assert "Time" not in which.locator("option").all_inner_texts()    # it follows the tempo
    a.select_option("Cloud")
    which.select_option("Mix")
    slide(page, "Pedal A, heel down", 10)
    expect(page.get_by_role("slider", name="Pedal A, toe down")).to_have_value("60")       # as the favorite has it
    slide(page, "Pedal A, toe down", 110)
    page.get_by_label("Pedal B moves").select_option("Blend of the amps")
    expect(page.get_by_text("100% amp 1")).to_be_visible()
    expect(page.get_by_text("100% amp 2")).to_be_visible()
    saved(page)
    assert boards()[0]["exp"] == [[8, 5, 2, 10, 110], [12, 0, 0, 0, 127]]
    page.screenshot(path=OUT / "jam_board_wide.png", full_page=True)
    page.get_by_label("Pedal B moves").select_option("Both amps")
    page.get_by_label("Pedal B control").select_option("1")
    switch(page, "5").select_option("Nothing")
    expect(page.get_by_text("isn't on a switch of this board")).to_be_visible()
    switch(page, "5").select_option("Cloud")
    expect(page.get_by_text("isn't on a switch of this board")).to_have_count(0)
    page.get_by_label("Pedal B moves").select_option("Volume")
    expect(page.get_by_label("Pedal B control")).to_have_count(0)

    page.get_by_role("button", name="Sounds", exact=True).first.click()
    page.get_by_role("button", name="Files and all sounds").click()
    page.get_by_role("button", name="Delete the favorite Cloud").click()
    saved(page)
    assert "also goes from your jam boards" in page.asked[-1]
    b, = boards()
    assert b["sw"][0] == [0, 0] and b["exp"] == [[0, 0, 0, 0, 127], [1, 0, 0, 0, 127]] and dev.Handler.board_ok(b)


def test_boards_of_an_older_page(page):                               # one from before 3.40 sends none
    give_favorites()
    dev.S["lib"]["boards"] = [{"id": 1, "name": "Kept", "sw": [[1, 1]], "exp": []}]
    dev.S["rev"] += 1
    page.reload()
    page.get_by_role("button", name="Jam", exact=True).click()
    page.get_by_role("button", name="Kept", exact=True).click()       # a short one is filled up
    switch(page, "4").select_option("Tuner")
    saved(page)
    assert len(boards()[0]["sw"]) == 10 and len(boards()[0]["exp"]) == 2
    page.evaluate("delete lib.boards; edited(false)")
    saved(page)
    assert boards()[0]["name"] == "Kept"


# ---- the songs beside the sounds

def songs_side(page):
    page.get_by_role("group", name="What the list shows").get_by_role("button", name="Songs", exact=True).click()
    expect(page.get_by_label("Search songs")).to_be_visible()


def song_row(page, name):
    return page.locator(".names li[data-song] button").filter(has=page.get_by_text(name, exact=True))


def part_row(page, name):
    return page.locator(".names li.part button").filter(has=page.locator("span", has_text=re.compile(f"^{re.escape(name)}$")))



def plays(page, name, part):                                         # on the controller, with that part's sound open and heard
    s = song(name)
    page.wait_for_function("([s, p]) => !going && now.song === s && now.part === p", arg=[s["id"], part])
    want = page.evaluate("([s, p]) => partSound(song(s).parts[p])", [s["id"], part])
    page.wait_for_function("id => ed && ed.id === id && ed.hear && !sending", arg=want)
    saved(page)
    order = dev.song_order()
    assert (order[dev.S["pos"]], dev.S["part"]) == (s["id"], part)
    assert dev.S["edit"]["id"] == want and dev.S["edit"]["hear"]


def two_parts():                                                     # songs with several parts that all have a sound
    ids = {t["id"] for t in dev.S["tones"]}
    return sorted((s["name"] for s in dev.S["lib"]["songs"] if len(s["parts"]) > 1 and all(p.get("tone", 1) != 65535 for p in s["parts"])), key=str.lower)


def test_wide_songs_beside_sounds(wide):
    page = wide
    songs_side(page)
    names = page.locator(".names li[data-song] span").all_text_contents()
    assert names == sorted((s["name"] for s in dev.S["lib"]["songs"]), key=str.lower)
    first, other = two_parts()[:2]
    song_row(page, first).click()
    if page.locator(".names li.part").count() == 0:                  # it was the one playing, and open already
        song_row(page, first).click()
    expect(page.locator(".names li.part")).to_have_count(len(song(first)["parts"]))
    page.wait_for_function("id => now.song === id && !going", arg=song(first)["id"])
    plays(page, first, dev.S["part"])
    second = song(first)["parts"][1]["name"]
    page.locator(".names li.part button").nth(1).click()
    plays(page, first, 1)
    expect(page.locator(".names li.part.here.on span")).to_have_text(second)
    expect(page.locator("nav [aria-current=page]")).to_have_text("Sounds")
    expect(page.locator("#now")).to_contain_text(f"Playing: {first}, {second}")
    look = lambda row: row.evaluate("e => { const c = getComputedStyle(e); return [c.backgroundColor, parseFloat(c.fontSize), c.boxShadow]; }")
    s, p, idle = (look(page.locator(".names " + x + " button").first) for x in ("li.open", "li.part.on", "li.part:not(.on)"))
    assert len({s[0], p[0], idle[0]}) == 3 and s[1] > p[1] and p[2] == "none"        # the song and its part are told apart
    page.screenshot(path=OUT / "desk_songs.png")
    page.keyboard.press("ArrowUp")
    plays(page, first, 0)
    song_row(page, other).click()                                    # only one song is open
    plays(page, other, 0)
    expect(page.locator(".names li.part")).to_have_count(len(song(other)["parts"]))
    low, high = page.locator(".names li[data-song] span").nth(12).text_content(), page.locator(".names li[data-song] span").nth(4).text_content()
    song_row(page, high).click()
    page.wait_for_function("() => !going")
    y = box(song_row(page, low))["y"]
    song_row(page, low).click()                                      # it stays under the mouse as the one above it folds up
    page.wait_for_function("() => !going")
    rows = page.evaluate("[sideList.scrollTop, sideList.scrollHeight - sideList.clientHeight]")
    assert abs(box(song_row(page, low))["y"] - y) < 2 or 0 in rows or rows[0] >= rows[1] - 1
    song_row(page, other).click()
    plays(page, other, 0)
    n = page.evaluate("playEdits")
    song_row(page, other).click()                                    # folds up, and goes on playing
    expect(page.locator(".names li.part")).to_have_count(0)
    page.wait_for_timeout(300)
    assert page.evaluate("playEdits") == n
    page.get_by_label("Search songs").fill(first)
    song_row(page, first).click()
    plays(page, first, 0)
    page.reload()                                                    # the list stays the songs
    page.get_by_role("button", name="Sounds", exact=True).first.click()
    expect(page.get_by_label("Search songs")).to_be_visible()
    expect(page.locator(".names li.open span").first).to_have_text(first)


def test_wide_songs_quick_clicks(wide):                              # only the last one counts, also while the first is on its way
    page = wide
    songs_side(page)
    a, b = two_parts()[:2]
    page.evaluate("([a, b]) => { openPart(a, 0); openPart(a, 1); openPart(b, 0); openPart(b, 1); }", [song(a)["id"], song(b)["id"]])
    plays(page, b, 1)
    page.evaluate("a => { openPart(a, 1); setTimeout(() => openPart(a, 0), 15); }", song(a)["id"])
    page.wait_for_timeout(200)
    plays(page, a, 0)


def test_wide_songs_same_sound_twice(wide):                          # a part's own settings don't get into the next part
    page = wide
    name = two_parts()[0]
    s, t = song(name), tone("Test Tremolo")
    s["parts"][0].update(tone=t["id"], tweaks=[11, bytes.fromhex(t["st"])[18 + 67], 2, 99])
    s["parts"][1].update(tone=t["id"])
    s["parts"][1].pop("tweaks", None)
    dev.S["rev"] += 1
    page.wait_for_timeout(2000)
    songs_side(page)
    page.evaluate("id => openPart(id, 0)", s["id"])
    plays(page, name, 0)
    assert heard(page)[18 + 66 + 3] == 99
    page.evaluate("id => openPart(id, 1)", s["id"])
    plays(page, name, 1)
    assert heard(page)[18 + 66 + 3] != 99 and dots(page) == []
    tile(page, 2).locator(".led").click()                            # an unsaved change is heard in the song too
    changed = heard(page)
    other = two_parts()[1]
    page.evaluate("id => openPart(id, 0)", song(other)["id"])
    plays(page, other, 0)
    page.evaluate("id => openPart(id, 1)", s["id"])
    plays(page, name, 1)
    assert heard(page) == changed
    assert len(dots(page)) >= 1


def test_wide_song_menu(wide):
    page = wide
    songs_side(page)
    name = two_parts()[0]
    n = len(song(name)["parts"])
    page.evaluate("id => openPart(id, 1)", song(name)["id"])
    plays(page, name, 1)
    menu = page.locator("#menu")
    song_row(page, name).click(button="right")
    expect(menu.get_by_label("Name of the song")).to_have_value(name)                # the song in one panel, its parts are in the list
    expect(menu.get_by_label(re.compile("^(Name|Sound) of"))).to_have_count(1)
    expect(menu.get_by_label("Tempo (BPM)")).to_have_value(f"{song(name)['bpm']:g}")
    expect(menu.get_by_label("Delay time")).to_have_count(0)
    side, panel = box(page.locator(".names")), box(menu)
    assert panel["x"] >= side["x"] + side["width"] and panel["y"] + panel["height"] <= 1100          # beside the list
    page.screenshot(path=OUT / "desk_song_menu.png")
    foot = [box(menu.get_by_role("button", name=b, exact=True)) for b in ("Add a part", "Duplicate", "Open the song's page", "Delete", "Done")]
    assert len({(b["y"], b["height"]) for b in foot}) == 1 and foot[-1]["x"] + foot[-1]["width"] <= panel["x"] + panel["width"] - 18
    tempo, tap = box(menu.get_by_label("Tempo (BPM)")), box(menu.get_by_role("button", name="Tap", exact=True))
    assert abs(tempo["y"] + tempo["height"] - tap["y"] - tap["height"]) < 2
    menu.get_by_label("Top left").select_option("5,0")               # Beat 1, with its setting
    expect(menu.get_by_label("Tremolos start after Beat 1 (ms)")).to_be_visible()
    menu.get_by_label("Top right").select_option("0,0")
    saved(page)
    assert song(name)["buttons"][:2] == [5, 0] and song(name)["buttons"][4:6] == [0, 0]
    plays(page, name, 1)                                             # the open sound is heard again after saving
    menu.get_by_role("button", name="Done").click()
    expect(menu).to_have_count(0)

    song_row(page, name).click(button="right")
    was = page.evaluate("ed.id")
    menu.get_by_role("button", name="Add a part").click()
    plays(page, name, n)
    expect(menu.get_by_label("Name of the part")).to_be_focused()    # its small menu, and its name can be typed at once
    page.keyboard.type("Outro é")
    page.screenshot(path=OUT / "desk_song_part.png")
    menu.get_by_label(f"Cut tails when switching to Part {n + 1}").check()           # the click that ends the typing counts
    page.keyboard.press("Escape")
    expect(menu).to_have_count(0)
    saved(page)
    plays(page, name, n)
    assert song(name)["parts"][-1]["cut"]
    s = song(name)
    assert s["parts"][-1]["name"] == "Outro e" and s["parts"][-1]["tone"] == was
    assert [1, n] in [s["buttons"][i:i + 2] for i in range(0, 12, 2)]                # on a button that did nothing

    part_row(page, "Outro e").click(button="right")
    page.screenshot(path=OUT / "desk_part_menu.png")
    expect(menu.get_by_label("Name of the song")).to_have_count(0)   # small: only the part
    assert box(menu)["width"] < 340
    menu.get_by_label("Name of the part").fill("End")
    page.get_by_label("Search songs").click()                        # beside it: closed, and what was typed is kept
    expect(menu).to_have_count(0)
    expect(part_row(page, "End")).to_be_visible()
    saved(page)
    assert song(name)["parts"][-1]["name"] == "End"
    part_row(page, "End").click(button="right")
    menu.get_by_label("Name of the part").fill("Not this")
    page.keyboard.press("Escape")
    expect(menu).to_have_count(0)
    page.wait_for_timeout(700)
    assert song(name)["parts"][-1]["name"] == "End"

    part_row(page, "End").click(button="right")
    menu.get_by_label("Sound of End").select_option(label="Lead Boost")
    page.wait_for_function("id => ed.id === id", arg=tone("Lead Boost")["id"])
    plays(page, name, n)
    menu.get_by_role("button", name="Move up").click()
    page.wait_for_function("i => song(now.song).parts[i].name === 'End'", arg=n - 1)
    plays(page, name, n - 1)                                         # it still plays, at its new place
    expect(menu.get_by_label("Name of the part")).to_have_value("End")
    menu.get_by_role("button", name="Remove").click()
    page.wait_for_function("([id, n]) => song(id).parts.length === n", arg=[song(name)["id"], n])
    plays(page, name, n - 1)
    assert "End" not in [p["name"] for p in song(name)["parts"]]
    expect(menu).to_have_count(0)
    song_row(page, name).click(button="right")
    menu.get_by_role("button", name="Standard layout").click()
    expect(menu.get_by_label("Top left")).to_have_value("0,0")
    page.keyboard.press("Escape")
    expect(menu).to_have_count(0)
    saved(page)
    assert "buttons" not in song(name)


def test_wide_new_song_beside_sounds(wide):
    page = wide
    pick(page, "Lead Boost")
    songs_side(page)
    n = len(dev.S["lib"]["songs"])
    menu = page.locator("#menu")
    page.get_by_role("button", name="New song").click()
    menu.get_by_label("Name", exact=True).fill("Zebra")
    menu.get_by_label("Tempo (BPM)").fill("98.5")
    menu.get_by_role("button", name="Add and play").click()
    plays(page, "Zebra", 0)
    s = song("Zebra")
    assert s["bpm"] == 98.5 and s["parts"][0]["tone"] == tone("Lead Boost")["id"] and len(dev.S["lib"]["songs"]) == n + 1
    expect(song_row(page, "Zebra")).to_be_in_viewport()
    song_row(page, "Zebra").click(button="right")
    menu.get_by_label("Tempo (BPM)").fill("101")
    menu.get_by_role("button", name="Done").click()
    saved(page)
    assert song("Zebra")["bpm"] == 101
    song_row(page, "Zebra").click(button="right")
    menu.get_by_role("button", name="Duplicate").click()
    page.wait_for_function("() => song(now.song)?.name === 'Zebra (copy)' && !going")
    plays(page, "Zebra (copy)", 0)
    song_row(page, "Zebra (copy)").click(button="right")
    menu.get_by_role("button", name="Delete").click()
    expect(song_row(page, "Zebra (copy)")).to_have_count(0)
    song_row(page, "Zebra").click(button="right")
    menu.get_by_role("button", name="Open the song's page").click()
    expect(page.get_by_label("Name of the song")).to_have_value("Zebra")
    expect(menu).to_have_count(0)


def test_wide_song_part_without_a_sound(wide):
    page = wide
    name = two_parts()[0]
    song(name)["parts"][1]["tone"] = 65535
    dev.S["rev"] += 1
    page.wait_for_timeout(2000)
    songs_side(page)
    page.evaluate("id => openPart(id, 0)", song(name)["id"])
    plays(page, name, 0)
    page.locator(".names li.part button").nth(1).click()
    expect(page.get_by_text("has no sound yet")).to_be_visible()
    assert dev.S["part"] == 1 and not dev.S["edit"]["hear"]
    page.locator(".names li.part button").nth(1).click(button="right")
    page.locator("#menu select").select_option(label="Lead Boost")
    plays(page, name, 1)


def test_footswitches_follow_the_parts(page):
    fit = lambda buttons, order, tidy=False: page.evaluate("""([b, order, tidy]) => { const s = {parts: [], buttons: b.flat()};
        const left = fitButtons(s, order, tidy); return [s.buttons ? buttonsOf(s).map(x => x.join()).join(' ') : 'standard', left]; }""", [buttons, order, tidy])
    tap, dly, mod, rev, none, hold = [2, 0], [3, 9], [3, 7], [3, 10], [0, 0], [4, 8]
    p = [[1, i] for i in range(6)]
    assert fit([none, none, none, p[0], none, none], [0, 1]) == ["standard", []]                    # a second part
    assert fit([tap, dly, mod, p[0], none, none], [0, 1]) == ["2,0 3,9 3,7 1,0 1,1 0,0", []]        # what else is there was chosen
    assert fit([tap, dly, hold, p[0], p[1], none], [0, 1, 2]) == ["2,0 3,9 4,8 1,0 1,1 1,2", []]
    assert fit([tap, dly, mod, p[0], rev, none], [0, 1]) == ["2,0 3,9 3,7 1,0 3,10 1,1", []]        # switch 2 has something else: the next free one
    assert fit([tap, none, hold, p[0], p[1], p[2]], [0, 1, 2, 3]) == ["2,0 1,3 4,8 1,0 1,1 1,2", []]
    assert fit([rev, none, p[3], p[0], p[1], p[2]], [0, 1, 2, 3, 4]) == ["3,10 1,3 1,4 1,0 1,1 1,2", []]
    assert fit([tap, dly, hold, p[0], p[1], p[2]], [0, 1, 2, 3]) == ["2,0 3,9 4,8 1,0 1,1 1,2", [3]]             # nor for a part
    assert fit([tap, rev, hold, p[0], p[1], p[2]], [0, 1, 2, 3]) == ["2,0 3,10 4,8 1,0 1,1 1,2", [3]]            # all taken
    assert fit([rev, dly, mod, p[1], p[0], none], [0, 1, 2]) == ["3,10 3,9 3,7 1,1 1,0 1,2", []]    # swapped by the player: kept with a new part
    assert fit([rev, dly, mod, p[1], p[0], none], [1, 0], True) == ["3,10 3,9 3,7 1,0 1,1 0,0", []]              # but not when parts are moved
    assert fit([rev, dly, mod, p[0], p[1], p[2]], [0, 2]) == ["3,10 3,9 3,7 1,0 1,1 0,0", []]       # one removed
    assert fit([rev, dly, p[3], p[0], p[1], p[2]], [1, 2, 3]) == ["3,10 3,9 0,0 1,0 1,1 1,2", []]
    assert fit([rev, none, none, p[0], p[1], none], [1, 0], True) == ["3,10 0,0 0,0 1,0 1,1 0,0", []]


def drag_part(page, i, to, dy=10):                                   # part i to where part `to` is, or beyond
    rows = page.locator(".names li.part button")
    a, b = box(rows.nth(i)), box(rows.nth(to))
    page.mouse.move(a["x"] + 60, a["y"] + 15)
    page.mouse.down()
    end = b["y"] + b["height"] / 2 + dy
    for k in range(1, 11):
        page.mouse.move(a["x"] + 60, a["y"] + 15 + (end - a["y"] - 15) * k / 10)
    page.mouse.up()


def test_wide_drag_parts(wide):
    page = wide
    name = two_parts()[0]
    s = song(name)
    s["parts"] = [{"name": n, "role": 0, "tone": tone(t)["id"]} for n, t in (("One", "Lead Boost"), ("Two", "Test Tremolo"), ("Three", "Lead Boost"))]
    s["buttons"] = [3, 10, 3, 9, 3, 7, 1, 0, 1, 1, 1, 2]
    dev.S["rev"] += 1
    page.wait_for_timeout(2000)
    songs_side(page)
    page.evaluate("id => openPart(id, 1)", s["id"])
    plays(page, name, 1)
    parts = lambda: [p["name"] for p in song(name)["parts"]]
    n = page.evaluate("playTurn")
    expect(page.locator(".names li.part").first).to_be_in_viewport()   # though the list was at the song that played
    drag_part(page, 1, 2)
    expect(page.locator(".names li.part span")).to_have_text(["One", "Three", "Two"])
    saved(page)
    assert parts() == ["One", "Three", "Two"] == page.locator(".names li.part span").all_text_contents()
    assert dev.S["part"] == 2 and song(name)["buttons"][6:] == [1, 0, 1, 1, 1, 2]          # switch 3 plays it now
    plays(page, name, 2)
    assert page.evaluate("playTurn") == n                            # and nothing was started again, nor clicked
    expect(page.locator(".names li.part.here.on span")).to_have_text("Two")
    expect(page.get_by_text(f"Two, {name}", exact=True)).to_be_visible()
    drag_part(page, 0, 2, 400)                                       # far below, over other songs: the last of its own
    expect(page.locator(".names li.part span")).to_have_text(["Three", "Two", "One"])
    saved(page)
    assert parts() == ["Three", "Two", "One"] and dev.S["part"] == 1
    expect(page.locator(".names li.open + li.part span").first).to_have_text("Three")
    drag_part(page, 2, 0, -300)                                      # and above the song: its first
    expect(page.locator(".names li.part span")).to_have_text(["One", "Three", "Two"])
    saved(page)
    assert parts() == ["One", "Three", "Two"] and dev.S["part"] == 2
    page.screenshot(path=OUT / "desk_songs_dragged.png")
    names = page.locator(".names li[data-song] span").all_text_contents()
    row = box(song_row(page, names[3]))                              # songs stay in alphabetical order
    page.mouse.move(row["x"] + 60, row["y"] + 15)
    page.mouse.down()
    page.mouse.move(row["x"] + 60, row["y"] - 90, steps=6)
    page.mouse.up()
    assert page.locator(".names li[data-song] span").all_text_contents() == names
    page.evaluate("id => { arrangeParts(song(id), [2, 0, 1]); addPart(song(id), {name: 'New', role: 0}); arrangeParts(song(id), [1, 0, 3, 2]); edited(); }", s["id"])
    saved(page)                                                      # several changes in one save
    assert parts() == ["One", "Two", "New", "Three"] and dev.S["part"] == 1


def test_wide_column_width(wide):
    page = wide
    wide_is = lambda: page.evaluate("Math.round(document.querySelector('aside').getBoundingClientRect().width)")
    edge = page.get_by_role("separator", name="Width of the list")

    def drag(by):
        b = edge.bounding_box()
        page.mouse.move(b["x"] + 6, 500)
        page.mouse.down()
        page.mouse.move(b["x"] + 6 + by, 500, steps=5)
        page.mouse.up()

    songs_side(page)
    song_row(page, two_parts()[0]).click()
    page.wait_for_function("() => !going")
    assert page.locator(".names").bounding_box()["x"] == 0 and wide_is() == 270
    drag(150)
    assert wide_is() == 420 and not page.evaluate("paused")
    page.get_by_role("button", name="Amp presets", exact=True).click()   # the same for each list
    assert wide_is() == 420
    songs_side(page)
    page.reload()                                                    # and kept
    page.get_by_role("button", name="Sounds", exact=True).first.click()
    assert wide_is() == 420
    drag(2000)                                                       # it leaves room for the sound
    assert wide_is() == round(2048 * .38)
    drag(-10)                                                        # and follows at once from there
    assert wide_is() == round(2048 * .38) - 10
    drag(-2000)
    assert wide_is() == 260
    edge.focus()
    page.keyboard.press("ArrowRight")
    assert wide_is() == 280
    edge.dblclick()
    assert wide_is() == 270 and page.evaluate("localStorage.getItem('sidewidth')") is None
