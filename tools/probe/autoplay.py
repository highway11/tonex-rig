"""Drives play.py without a keyboard, and counts audio dropouts per kind of action.
Nobody should be playing: reading the counters makes small blips."""
import random
import sys
import time

import codec as c
import play
from pedal import Pedal, PedalError

METER = 584


def main() -> int:
    random.seed(1)
    with Pedal(c.SLOT) as p:
        g = p.ping()
        if g.from_flash:
            raise PedalError("RAM test only")
        src = {s: (p.read_state(s), p.read_assets(s), b"") for s in (0, 1, 3, 4)}
        rig = play.Rig(p, src)
        rig.show = lambda what: None
        for _ in rig.fill(0, 0):
            pass
        rig.go(0)

        def wait(s: float) -> None:
            end = time.perf_counter() + s
            while time.perf_counter() < end:
                if not rig.work():
                    time.sleep(0.002)

        def measure(label: str, n: int, fn, gap: float) -> None:
            wait(1.0)
            p.pings.clear()
            a = p.audio_stats()
            for i in range(n):
                fn(i)
                wait(gap)
            x = p.audio_stats().since(a).underruns - METER
            p.ping()
            print(f"  {label:44} x{n:3}: {x:5} samples missing, {x / n / 48:6.2f} ms each; "
                  f"CPU up to {max(q.cpu for q in p.pings)}%", flush=True)

        try:
            for part in range(4):
                rig.go(part)
                measure(f"just sitting on part {part + 1} {rig.parts[part][0]}", 1, lambda i: None, 2)
            measure("part changes, nothing loading", 40, lambda i: rig.go(i % 4), 0.4)
            measure("same amp capture (part 1 again)", 20, lambda i: rig.go(0), 0.4)
            rig.preload_next()
            measure("next song, preloaded", 10, lambda i: rig.go_song(1), 1.5)
            rig.stress = True
            rig.preload_next()
            measure("part changes while loading non-stop", 40, lambda i: rig.go(i % 4), 0.4)
            rig.stress = False
            measure("rapid random parts, 60 ms apart", 60, lambda i: rig.go(random.randrange(4)), 0.06)
            measure("jump back a song (not preloaded)", 5, lambda i: rig.go_song(-1), 1.0)
            rig.go(0)
            measure("delay on/off", 20, lambda i: rig.toggle(play.DELAY), 0.2)
            measure("glide on/off", 20, lambda i: rig.toggle(play.PITCH), 0.3)
            measure("delay type change, live", 16, lambda i: rig.change_type(play.DELAY, 9, [0, 1, 2, 3]), 0.4)
            measure("drive type change, live", 16, lambda i: rig.change_type(play.DRIVE, 3, [0, 1, 2, 4]), 0.4)
            measure("delay mix sweep", 2, lambda i: rig.sweep(), 0.3)
            measure("master EQ steps", 20, lambda i: rig.master(0, 3 if i % 2 else -3), 0.05)
            measure("master EQ on/off", 10, lambda i: rig.toggle(play.MASTER), 0.2)
        finally:
            p.select(g.active)
            p.barrier()
            print(f"Back on slot {g.active + 1}. {rig.loads} presets loaded.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
