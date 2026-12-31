"""Pickup revoicing, prototype for the pedal: the pickup you play (source) made to sound like another (target).

A pickup is modelled as
  coil     inductance against its own and the cable's capacitance: a low-pass with a peak, 2nd order
  window   the length of string it senses, and for a humbucker the second coil 13 to 19 mm away: treble lost, more
           on the low strings. Averaged over the six strings, as one filter can't tell them apart
  output   how loud it is
The effect is target / source. Coil and window each come to one biquad (their common part cancels), so nothing can
run away: both ends of the spectrum have a fixed gain. BODY is an extra low-mid lift, not physics.

Values: inductance ranges for Strat, P-90 and PAF from published measurements (planetz.com/pickup-inductance);
the others are estimates to be set by ear.
"""
import sys

import numpy as np
from scipy.optimize import least_squares
from scipy.signal import lfilter

SR = 48000
CABLE = 500e-12
# name: inductance H, own capacitance pF, load kOhm (pots, amp), losses (cover, steel: 1 = none), window mm,
#       coil spacing mm (0 = one coil), output dB against the S-type
PICKUPS = {
    "S-Type SC":  (2.2, 110, 111, 0.85, 10, 0, 0.0),
    "Hot S-Type": (3.6, 130, 111, 0.85, 10, 0, 3.0),
    "T-Type SC":  (3.0, 120, 111, 0.75, 10, 0, 1.0),
    "JM-Type SC": (4.0, 130, 250, 0.60, 16, 0, 1.0),
    "Stacked SC": (3.2, 180, 111, 0.65, 10, 0, 0.0),
    "Soapbar":    (5.8, 120, 200, 0.75, 15, 0, 4.0),
    "Hot Soapbar": (7.5, 140, 200, 0.70, 15, 0, 6.0),
    "Vintage HB": (3.9, 120, 200, 0.65, 10, 18.5, 4.0),
    "Modern HB":  (5.5, 140, 200, 0.70, 10, 18.5, 6.0),
    "Hot HB":     (7.5, 150, 200, 0.70, 10, 18.5, 8.0),
    "Ceramic HB": (6.5, 150, 200, 0.80, 10, 18.5, 8.0),
    "Active HB":  (4.0, 300, 90, 0.80, 12, 18.5, 7.0),
    "FT-Type HB": (1.8, 100, 200, 0.55, 9, 17, 1.0),
    "Mini HB":    (2.8, 110, 200, 0.65, 8, 13, 2.0),
    "FB-Type HB": (2.8, 110, 200, 0.55, 7, 13, 2.0),
    "WR-Type HB": (4.5, 130, 250, 0.75, 10, 19, 3.0),
}
STRINGS = 2 * 0.648 * np.array([82.41, 110, 146.83, 196, 246.94, 329.63])  # wave speed, m/s


def coil(p):
    """Resonance Hz and Q, with the cable on."""
    l, c, r, loss = p[0], p[1] * 1e-12 + CABLE, p[2] * 1e3, p[3]
    f = 1 / (2 * np.pi * np.sqrt(l * c))
    return f, loss * r / (2 * np.pi * f * l)


def window(p, f):
    """Gain over f, power average of the strings."""
    x = np.asarray(f)[:, None] / STRINGS[None, :]
    return np.sqrt(np.mean((np.sinc(x * p[4] * 1e-3) * np.cos(np.pi * x * p[5] * 1e-3)) ** 2, axis=1))


def quad(f, q):
    """2nd-order polynomial in z of a resonance, 1 at DC."""
    w = 2 * np.pi * min(f, 0.45 * SR) / SR
    al = np.sin(w) / (2 * q)
    a = np.array([1 + al, -2 * np.cos(w), 1 - al])
    return a / a.sum()


def fit_windows():
    """One polynomial per pickup over a common one, 1 at DC; the common one cancels in target / source."""
    f = np.geomspace(100, 9000, 80)
    z = np.exp(-2j * np.pi * f / SR)
    want = np.array([20 * np.log10(window(p, f)) for p in PICKUPS.values()])
    n = len(PICKUPS)

    def polys(v):
        return [quad(np.exp(v[2 * i]), np.exp(v[2 * i + 1])) for i in range(n + 1)]

    def err(v):
        ps = polys(v)
        db = [20 * np.log10(np.abs(np.polyval(q[::-1], z))) for q in ps]
        return np.concatenate([db[i] - db[n] - want[i] for i in range(n)])
    v = np.tile([np.log(6000.0), np.log(0.6)], n + 1)
    s = least_squares(err, v, bounds=(np.tile([np.log(800), np.log(0.2)], n + 1), np.tile([np.log(20000), np.log(4)], n + 1)))
    ps = polys(s.x)
    return dict(zip(PICKUPS, ps[:n])), np.abs(s.fun).max(), np.sqrt(np.mean(s.fun ** 2))


WINDOWS, FIT_MAX, FIT_RMS = fit_windows()


def body(db, f=350.0, q=0.6):
    w, a = 2 * np.pi * f / SR, 10 ** (db / 40)
    al = np.sin(w) / (2 * q)
    return np.array([1 + al * a, -2 * np.cos(w), 1 - al * a]) / (1 + al / a), \
        np.array([1 + al / a, -2 * np.cos(w), 1 - al / a]) / (1 + al / a)


def design(source, target, body_db=0.0):
    s, t = PICKUPS[source], PICKUPS[target]
    return [(quad(*coil(s)), quad(*coil(t))), (WINDOWS[target], WINDOWS[source]), body(body_db)]


def response(sections, f):
    z = np.exp(-2j * np.pi * np.asarray(f) / SR)
    h = 1
    for b, a in sections:
        h = h * np.polyval(b[::-1], z) / np.polyval(a[::-1], z)
    return 20 * np.log10(np.abs(h))


def revoice(x, source, target, body_db=0.0, output=1.0):
    """output: 0 = as loud as designed at low notes, 1 = the target's own output as well."""
    for b, a in design(source, target, body_db):
        x = lfilter(b / a[0], a / a[0], x)
    return x * 10 ** (output * (PICKUPS[target][6] - PICKUPS[source][6]) / 20)


if __name__ == "__main__":
    f = [100, 200, 400, 800, 1500, 2500, 3500, 5000, 7000, 10000]
    print(f"window fit: {FIT_RMS:.2f} dB rms, {FIT_MAX:.2f} dB worst")
    print(f"{'':12s}  peak Hz    Q  | S-type to it at " + ' '.join(f"{v:6d}" for v in f))
    for name, p in PICKUPS.items():
        fr, q = coil(p)
        print(f"{name:12s} {fr:7.0f} {q:5.2f}  |                " + ' '.join(f"{v:6.1f}" for v in response(design("S-Type SC", name), f)))
    worst = max((max(response(design(a, b), np.geomspace(50, 20000, 300))), a, b) for a in PICKUPS for b in PICKUPS)
    poles = max(np.abs(np.roots(a)).max() for s in PICKUPS for t in PICKUPS for _, a in design(s, t))
    print(f"most boost of all pairs: {worst[0]:.1f} dB, {worst[1]} -> {worst[2]}; largest pole radius {poles:.4f}")
    if "--table" in sys.argv:              # for the pedal's fw/pickup.h
        for name, p in PICKUPS.items():
            fr, q = coil(p)
            w = WINDOWS[name]
            print(f"    {{ {np.log2(fr):.5f}f, {np.log2(q):+.5f}f, {{ {w[0]:.6f}f, {w[1]:.6f}f, {w[2]:.6f}f }}, {p[6]:.1f}f }}, /* {name}: {fr:.0f} Hz */")
