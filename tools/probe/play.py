"""Phase 0 listening test: a mini song rig on the PC keyboard. Close OpenRig first.

Builds 30 songs of 4 parts from your own presets (1, 2, 4 and 5), with different effects per
song, and loads them into slots 6-13 while you play. Your slots 1-5 are only read.
"""
from __future__ import annotations

import ctypes
import msvcrt
import sys
import time

import codec as c
from pedal import Pedal, PedalError

SONGS = 30
BANKS = [[5, 6, 7, 8], [9, 10, 11, 12]]
DRIVE, MOD1, DELAY, REVERB, PITCH, MASTER = 2, 6, 7, 8, 9, 11   # MASTER borrows Mod 2
FLAT = [64, 64, 64, 42]        # 3-Band Amp Stack: presence is flat near 42, not 64
GLIDE = [95, 34, 49, 127]

HELP = """
  1 2 3 4   song part            n / b     next / previous song
  g (hold)  pitch glide          d  r      delay / reverb on-off
  t         change the DELAY TYPE while it sounds
  y         change the DRIVE TYPE while it sounds
  m         sweep delay mix down and up (2 s)
  e         master EQ on-off (flat: should sound the same)
  , .       master bass down / up      k l   master treble down / up     0  EQ flat
  s         keep loading other slots non-stop, on-off
  h         this help            q         quit
"""


def rec(on: int, cat: int, model: int, p: list[int]) -> bytes:
    return bytes([on, cat << 3 | model, *p])


def build_song(n: int, src: dict) -> list[tuple]:
    """Four parts. Effect types differ per part and song, so part changes test type changes."""
    delays = [(0, [96, 54, 30, 48]), (1, [84, 46, 30, 72]), (2, [88, 42, 30, 96]),
              (3, [76, 52, 40, 34])]
    reverbs = [(0, [62, 54, 25, 96]), (1, [64, 34, 25, 90]), (6, [60, 80, 20, 127])]
    out = []
    for part, (name, s, keep_amp2) in enumerate((("CLEAN", 4, True), ("DRIVE", 0, True),
                                                 ("LEAD", 1, False), ("CRUNCH", 3, False))):
        st, assets, _ = src[s]
        dm, dp = delays[(n + part) % len(delays)]
        rm, rp = reverbs[(n + part) % len(reverbs)]
        st = st.with_block(DELAY, rec(part != 3, 9, dm, dp))
        st = st.with_block(REVERB, rec(1, 10, rm, rp))
        st = st.with_block(MOD1, rec(part == 0 and n % 2, 6, n % 5, [28, 52, 48, 24]))
        st = st.with_block(PITCH, rec(0, 8, 7, GLIDE))
        st = st.with_block(MASTER, rec(1, 4, 0, FLAT))
        order = bytes([b for b in st["order"] if b != MASTER] + [MASTER])
        lanes = bytearray(st["lanes"])
        lanes[MASTER] = 3                          # after the two amp paths merge
        st = st.replace(order=order, lanes=bytes(lanes))
        # Two dual-amp parts per song: with the next song loaded and slots 1 and 5, that is
        # the pedal's limit of 6.
        out.append((name, st, {k: a for k, a in assets.items() if k != 1 or keep_amp2}))
    return out


class Rig:
    def __init__(self, p: Pedal, src: dict):
        self.p, self.src = p, src
        self.song, self.part, self.bank = 0, 0, 0
        self.parts = build_song(0, src)
        self.live = {}
        self.eq, self.eq_on = list(FLAT), True
        self.loader = None
        self.stress = False
        self.loads = 0
        self.ready = False

    # ---- loading

    def fill(self, bank: int, song: int):
        # After a song change this bank may still be fading out, or be listed as playing by
        # an old PING reply. Wait until the pedal says otherwise.
        while self.p.sounding() & set(BANKS[bank]):
            self.p.ping()
            time.sleep(0.005)
            yield
        for slot, (_, st, assets) in zip(BANKS[bank], build_song(song, self.src)):
            st = st.with_block(MASTER, rec(self.eq_on, 4, 0, self.eq))
            yield from self.p.write_steps(slot, st, assets)
            self.loads += 1

    def preload_next(self) -> None:
        self.loader = self.fill(1 - self.bank, (self.song + 1) % SONGS)
        self.ready = False

    def work(self) -> bool:
        """One slice (a few ms) of background loading. False when there is nothing to do."""
        if self.loader is None:
            return False
        try:
            next(self.loader)
        except StopIteration:
            self.loader, self.ready = None, True
            if self.stress:                         # load it all over again, other sounds
                self.loader = self.fill(1 - self.bank, (self.loads * 7) % SONGS)
                self.ready = False
        return True

    # ---- playing

    def show(self, what: str) -> None:
        name = self.parts[self.part][0]
        print(f"  song {self.song + 1:2}/{SONGS}  part {self.part + 1} {name:7} {what}")

    def go(self, part: int) -> None:
        self.part = part
        self.p.select(BANKS[self.bank][part])
        st = self.parts[part][1]
        self.live = {b: list(st.block(b)) for b in range(c.BLOCKS)}
        self.show("")

    def go_song(self, step: int) -> None:
        target = (self.song + step) % SONGS
        if step != 1 or self.stress or not self.ready:
            # Not preloaded: load it now. The old sound keeps playing meanwhile.
            self.loader = None
            t = time.perf_counter()
            for _ in self.fill(1 - self.bank, target):
                pass
            print(f"  (not preloaded: took {(time.perf_counter() - t) * 1000:.0f} ms)")
        self.song, self.bank = target, 1 - self.bank
        self.parts = build_song(target, self.src)
        self.go(0)
        self.preload_next()

    def toggle(self, block: int) -> None:
        b = self.live[block]
        b[0] ^= 1
        self.p.send(c.msg(0x31, bytes([block, b[0]])))
        self.show(f"{c.BLOCK_NAMES[block]} {'on' if b[0] else 'off'}")

    def param(self, block: int, idx: int, v: int) -> None:
        self.live[block][2 + idx] = v
        self.p.send(c.msg(0x30, bytes([block, idx, v])))

    def glide(self) -> None:
        self.p.send(c.msg(0x31, bytes([PITCH, 1])))
        t = time.perf_counter()
        while ctypes.windll.user32.GetAsyncKeyState(ord("G")) & 0x8000:
            if not self.work():
                time.sleep(0.005)
        self.p.send(c.msg(0x31, bytes([PITCH, 0])))
        while msvcrt.kbhit():                       # key repeats
            msvcrt.getwch()
        self.show(f"glide held {time.perf_counter() - t:.1f} s")

    def change_type(self, block: int, cat: int, models: list[int]) -> None:
        sub = self.live[block][1] & 7
        new = models[(models.index(sub) + 1) % len(models)] if sub in models else models[0]
        r = self.p.request(c.msg(0x18, bytes([block, cat << 3 | new])), 0x1C)
        self.live[block][1] = r[6]
        self.show(f"{c.BLOCK_NAMES[block]} type is now {r[6] & 7}"
                  f"{'' if self.live[block][0] else '  (block is off)'}")

    def sweep(self) -> None:
        keep = self.live[DELAY][4]
        self.show("delay mix sweep")
        for i in range(200):
            x = abs(100 - i) / 100                  # 1 -> 0 -> 1
            self.param(DELAY, 2, round(100 * x))
            time.sleep(0.01)
        self.param(DELAY, 2, keep)

    def master(self, idx: int | None, step: int = 0) -> None:
        if idx is None:
            self.eq = list(FLAT)
        else:
            self.eq[idx] = max(0, min(127, self.eq[idx] + step))
        for i, v in enumerate(self.eq):
            self.param(MASTER, i, v)
        self.show(f"master bass {self.eq[0]}  treble {self.eq[2]}")

    def master_switch(self) -> None:
        self.toggle(MASTER)
        self.eq_on = bool(self.live[MASTER][0])

    def run(self) -> None:
        print("Loading the first song...")
        for _ in self.fill(0, 0):
            pass
        self.go(0)
        self.preload_next()
        print(HELP)
        while True:
            if msvcrt.kbhit():
                k = msvcrt.getwch().lower()
                if k in "1234":
                    self.go(int(k) - 1)
                elif k == "q":
                    return
                elif k == "n":
                    self.go_song(1)
                elif k == "b":
                    self.go_song(-1)
                elif k == "g":
                    self.glide()
                elif k == "d":
                    self.toggle(DELAY)
                elif k == "r":
                    self.toggle(REVERB)
                elif k == "e":
                    self.master_switch()
                elif k == "t":
                    self.change_type(DELAY, 9, [0, 1, 2, 3])
                elif k == "y":
                    self.change_type(DRIVE, 3, [0, 1, 2, 4])
                elif k == "m":
                    self.sweep()
                elif k == "0":
                    self.master(None)
                elif k in ",.kl":
                    self.master(0 if k in ",." else 2, -6 if k in ",k" else 6)
                elif k == "s":
                    self.stress = not self.stress
                    self.show(f"non-stop loading {'ON' if self.stress else 'off'} "
                              f"({self.loads} presets loaded so far)")
                    if self.stress and self.loader is None:
                        self.preload_next()
                elif k == "h":
                    print(HELP)
                continue
            if not self.work():
                time.sleep(0.002)


def main() -> int:
    with Pedal(c.SLOT) as p:
        g = p.ping()
        if g.from_flash:
            raise PedalError("firmware is installed: export an OpenRig full backup first")
        home = g.active
        if home in sum(BANKS, []):
            raise PedalError("select one of your own presets (1-5) on the pedal first")
        src = {}
        for s in (0, 1, 3, 4):
            st = p.read_state(s)
            assets = p.read_assets(s)
            if st is None or 0 not in assets:
                raise PedalError(f"slot {s + 1} has no amp capture; this test builds on it")
            src[s] = (st, assets, b"")
        rig = Rig(p, src)
        try:
            rig.run()
        finally:
            if p.sounding():
                p.select(home)
                p.barrier()
        cpu = max((x.cpu for x in p.pings), default=0)
        print(f"Back on your preset {home + 1}. {rig.loads} presets loaded, highest CPU {cpu}%.")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (PedalError, c.ProtocolError, c.NotAllowed) as e:
        print(f"FAILED: {e}", file=sys.stderr)
        sys.exit(1)
