"""Listening clips for pickup.py: recordings of a dry guitar through OpenRig's own amp models, loudness matched.
  python pickup_clips.py OUT_DIR WORK_DIR name=take.wav ...      (needs WSL with gcc; WORK_DIR gets the amp program)
Every clip of a take has the same length, so they can be stacked on tracks and soloed."""
import os, struct, subprocess, sys, wave
from concurrent.futures import ThreadPoolExecutor
import numpy as np
from scipy.signal import butter, lfilter, sosfilt, welch
import pickup as P

SR, HERE = P.SR, os.path.dirname(os.path.abspath(__file__))
FW = "C:/projects/openrig-sitar/tonex-one/nam-a2/fw"
VOICES = [("1 Strat as played", None, 0), ("2 P-90", "Soapbar", 0), ("3 P-90 with extra body", "Soapbar", 3.0),
          ("4 Vintage humbucker", "Vintage HB", 0)]
AMPS = [("Clean Twin", 1, 40), ("Crunch AC30", 5, 70)]
BANDS = [80, 200, 400, 800, 1600, 3200, 6400]
wsl = lambda p: "/mnt/" + p[0].lower() + p[2:].replace("\\", "/")


def load(path):
    b = open(path, "rb").read()
    i = 12
    while i + 8 <= len(b):
        k, n = b[i:i + 4], struct.unpack("<I", b[i + 4:i + 8])[0]
        if k == b"fmt ":
            _, ch, sr, _, _, bits = struct.unpack("<HHIIHH", b[i + 8:i + 24])
        if k == b"data":
            a = np.frombuffer(b[i + 8:i + 8 + n // 3 * 3], np.uint8).reshape(-1, 3).astype(np.int32)
            break
        i += 8 + n + (n & 1)
    assert (sr, bits) == (SR, 24), (sr, bits)
    return ((a[:, 0] << 8 | a[:, 1] << 16 | a[:, 2] << 24).astype(np.int32) / 2 ** 31).reshape(-1, ch)[:, 0]


def cab(y):
    y = sosfilt(butter(2, 85, "hp", fs=SR, output="sos"), y)
    for db, f, q in ((4, 2600, .9), (2.5, 120, 1.0)):
        b, a = P.body(db, f, q)
        y = lfilter(b / a[0], a / a[0], y)
    return sosfilt(butter(4, 4800, "lp", fs=SR, output="sos"), y)


def loud(y):
    b, a = butter(1, 1500, "hp", fs=SR)
    return np.sqrt(np.mean((sosfilt(butter(2, 100, "hp", fs=SR, output="sos"), y) + .6 * lfilter(b, a, y)) ** 2))


def save(path, y):
    with wave.open(path, "wb") as w:
        w.setparams((1, 3, SR, 0, "NONE", ""))
        w.writeframes((np.clip(y, -1, 1) * 8388607).astype("<i4").view(np.uint8).reshape(-1, 4)[:, :3].tobytes())


def main(out, work, takes):
    subprocess.run(["wsl", "-e", "gcc", "-std=c11", "-O2", "-w", "-I" + wsl(FW), "-ffunction-sections", "-Wl,--gc-sections",
                    "-o", wsl(work) + "/amp", wsl(HERE.replace("\\", "/")) + "/amp_host.c", "-lm"], check=True, stderr=subprocess.DEVNULL)

    def amp(job):
        n, x, (_, model, gain) = job
        f = f"{work}/amp{n}"
        np.pad(x, (0, -len(x) % 48)).astype("<f4").tofile(f + ".in")
        subprocess.run(["wsl", "-e", wsl(work) + "/amp", wsl(f) + ".in", wsl(f) + ".out", str(model), str(gain), "64", "64", "64"],
                       check=True, stderr=subprocess.DEVNULL)
        return cab(np.fromfile(f + ".out", "<f4").astype(float))
    jobs = []
    for name, path in takes:
        x = load(path)
        for a in AMPS:
            for _, target, body in VOICES:
                jobs.append((len(jobs), x if target is None else P.revoice(x, "S-Type SC", target, body), a))
    with ThreadPoolExecutor(8) as ex:
        done = list(ex.map(amp, jobs))
    assert all(np.isfinite(y).all() for y in done)
    for t, (name, _) in enumerate(takes):
        for i, a in enumerate(AMPS):
            k = (t * len(AMPS) + i) * len(VOICES)
            ys = [y / loud(y) for y in done[k:k + len(VOICES)]]
            top = max(np.abs(y).max() for y in ys)
            seq, ref = [], None
            for (v, _, _), y in zip(VOICES, ys):
                y = y * .7 / top
                f, q = welch(y, SR, nperseg=4096)
                d = np.array([10 * np.log10(q[(f >= lo) & (f < hi)].sum()) for lo, hi in zip(BANDS, BANDS[1:])])
                ref = d if ref is None else ref
                print(f"{name:8s}{a[0]:12s}{v:24s} crest {20 * np.log10(np.abs(y).max() / y.std()):4.1f}  " + " ".join(f"{u:+5.1f}" for u in d - ref))
                save(f"{out}/{name} - {a[0]} - {v}.wav", y)
                seq += [y, np.zeros(SR // 2)]
            save(f"{out}/{name} - {a[0]} - all in order.wav", np.concatenate(seq))


if __name__ == "__main__":
    os.makedirs(sys.argv[1], exist_ok=True)
    main(sys.argv[1], sys.argv[2], [a.split("=", 1) for a in sys.argv[3:]])
