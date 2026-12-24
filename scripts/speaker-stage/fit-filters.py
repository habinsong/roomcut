#!/usr/bin/env python3
"""Fits the filters of core/dsp/TransauralFilter.hpp and writes its table.

A loudspeaker pair that is symmetric about the listener splits into two
independent problems: the sum of the two signals (mid) and their difference
(side). One filter on each is all a stage needs. This script fits two such
pairs for a range of speaker angles:

  panned   a source panned hard to one side reaches the ears with the
           interaural ratio a real source beside the listener produces
  diffuse  an uncorrelated left/right pair (ambience, reverberation) reaches the
           ears uncorrelated again, with the spectrum it had: sum and difference
           arrive equally strong at every frequency

Everything is computed from the scattering of a point source by a rigid sphere
(Duda & Martens, JASA 104(5), 1998); no measured HRTF is used. The fit is a
compromise over three head radii and five lateral head positions, which is what
keeps the filters gentle: an exact inverse for one head in one place is not
usable by anybody else.

    python3 scripts/speaker-stage/fit-filters.py            # fit and report
    python3 scripts/speaker-stage/fit-filters.py --write    # also write the table

Needs numpy. About a minute.
"""
import sys
from multiprocessing import Pool
from pathlib import Path

import numpy as np

FS = 48000.0
SPEED = 343.0
EAR = np.radians(100.0)              # ears sit a little behind the axis
HEADS = (0.080, 0.0875, 0.095)       # m
OFFSETS = (-0.04, -0.02, 0.0, 0.02, 0.04)   # m, head to the side of the axis
DISTANCE = 1.0                       # m to each speaker
ANGLES = (8, 10, 12.5, 15, 18, 22, 26, 30, 35, 40)
START = 22                           # fitted first; the others continue from it
SIDE0 = ((250, 4, 1), (500, 5, 1), (900, 4, 1), (1800, -3, 1), (3500, -3, 1), (7000, 0, 1))
MID0 = ((700, 0, 1), (1500, 2, 1), (3000, 3, 1), (6000, 0, 1))
SIDE_MAX_DB, SIDE_MIN_DB, MID_MAX_DB = 11.0, -12.0, 6.0
WEIGHT = dict(itd=1.0, ild=0.5, colour=0.7, spread=0.6, effort=1.0, mid=0.6)
EFFORT_DB = 10.0                     # side gain that costs nothing
BASS_HZ, BASS_DB = 120.0, 5.0        # and below this frequency, where it costs headroom and cone travel

F = np.geomspace(45.0, 16000.0, 104)


def sphere(cosine, f, r, a):
    """Pressure at a point on a rigid sphere, re the free field at its centre."""
    mu = 2 * np.pi * f * a / SPEED
    rho = r / a
    zr, za = 1 / (1j * mu * rho), 1 / (1j * mu)
    qr2, qr1, qa2, qa1, p2, p1 = zr, zr * (1 - zr), za, za * (1 - za), 1.0, cosine
    total = zr / (za * (za - 1)) + 3 * cosine * zr * (zr - 1) / (za * (2 * za ** 2 - 2 * za + 1))
    live = np.ones(len(f), bool)
    with np.errstate(all="ignore"):
        for m in range(2, int(2 * mu.max()) + 40):
            qr, qa = -(2 * m - 1) * zr * qr1 + qr2, -(2 * m - 1) * za * qa1 + qa2
            p = ((2 * m - 1) * cosine * p1 - (m - 1) * p2) / m
            term = (2 * m + 1) * p * qr / ((m + 1) * za * qa - qa1)
            live &= np.isfinite(term)
            total = np.where(live, total + np.where(live, term, 0), total)
            qr2, qr1, qa2, qa1, p2, p1 = qr1, qr, qa1, qa, p1, p
        return np.conj(rho * np.exp(-1j * mu) * total / (1j * mu))


def ear(source, x, side, f, a):
    """Speaker at `source` (x right, y front) to one ear of a head at (x, 0)."""
    dx, dy = source[0] - x, source[1]
    r = np.hypot(dx, dy)
    return sphere(np.cos(np.arctan2(dx, dy) - side * EAR), f, r, a) * np.exp(-2j * np.pi * f * r / SPEED) / r


def peak(z, hz, db, q, fs=FS):
    """RBJ peaking section, the one the engine runs."""
    amp, w = 10 ** (db / 40), 2 * np.pi * hz / fs
    alpha, c = np.sin(w) / (2 * q), np.cos(w)
    return ((1 + alpha * amp - 2 * c * z + (1 - alpha * amp) * z * z)
            / (1 + alpha / amp - 2 * c * z + (1 - alpha / amp) * z * z))


def cascade(x, f=F):
    z = np.exp(-2j * np.pi * f / FS)
    h = np.ones(len(f), complex)
    for hz, db, q in x.reshape(-1, 3):
        h = h * peak(z, 2 ** hz, db, 2 ** q)
    return h


def plants(angle):
    t = np.radians(angle)
    left, right = (-DISTANCE * np.sin(t), DISTANCE * np.cos(t)), (DISTANCE * np.sin(t), DISTANCE * np.cos(t))
    out = []
    for a in HEADS:
        for x in OFFSETS:
            paths = [ear(s, x, e, F, a) for e in (-1, 1) for s in (left, right)]
            out.append((np.exp(-0.5 * (x / 0.025) ** 2) ** 0.5, a, paths))
    return out


def targets():
    """Far ear over near ear for a source at 90 degrees."""
    return {a: ear((2.0, 0.0), 0.0, -1, F, a) / ear((2.0, 0.0), 0.0, 1, F, a) for a in HEADS}


def db20(x):
    return 20 * np.log10(np.abs(x) + 1e-9)


def residual(side, mid, geometry, target):
    low = 1 / (1 + (F / 1400) ** 6)            # interaural phase counts here,
    high = 1 - low                             # the level difference here
    bass = 1 / (1 + (110 / F) ** 4)
    r = []
    for k, a, (ll, lr, rl, rr) in geometry:
        for sign in (1, -1):
            drive_l, drive_r = 0.5 * (mid + sign * side), 0.5 * (mid - sign * side)
            at_l, at_r = ll * drive_l + lr * drive_r, rl * drive_l + rr * drive_r
            near, far, dry = (at_l, at_r, ll) if sign > 0 else (at_r, at_l, rr)
            ratio = far / near
            error = (ratio - target[a]) * low * bass
            r += [k * WEIGHT["itd"] * error.real, k * WEIGHT["itd"] * error.imag]
            excess = np.maximum(0, db20(ratio) - np.maximum(db20(target[a]), -14))
            r.append(k * WEIGHT["ild"] * excess * high / 10)
            r.append(k * WEIGHT["colour"] * (db20(near) - db20(dry)) / 10)
        spread = ((np.abs(mid * (ll + lr)) ** 2 + np.abs(side * (ll - lr)) ** 2) / 2
                  / (np.abs(ll) ** 2 + np.abs(lr) ** 2))
        r.append(k * WEIGHT["spread"] * np.log10(spread))
    limit = BASS_DB + (EFFORT_DB - BASS_DB) / (1 + (BASS_HZ / F) ** 6)
    r.append(WEIGHT["effort"] * np.maximum(0, db20(side) - limit) / 3)
    r.append(WEIGHT["mid"] * db20(mid) / 10)
    return np.concatenate(r)


def diffuse_goal(geometry):
    """Side and mid gain, dB, that keep uncorrelated sound uncorrelated."""
    power = sum_ = difference = 0
    for k, _, (ll, lr, rl, rr) in geometry:
        for i, c in ((ll, lr), (rr, rl)):
            power = power + k * k * (np.abs(i) ** 2 + np.abs(c) ** 2)
            sum_ = sum_ + k * k * np.abs(i + c) ** 2
            difference = difference + k * k * np.abs(i - c) ** 2
    limit = BASS_DB + (EFFORT_DB - BASS_DB) / (1 + (BASS_HZ / F) ** 6)
    side = np.minimum(10 * np.log10(power / difference), limit)
    # What the limited side leaves short, the mid makes up.
    mid = 10 * np.log10(np.maximum(2 * power - 10 ** (side / 10) * difference, 0.2 * power) / sum_)
    return side, np.clip(mid, -MID_MAX_DB, MID_MAX_DB)


def solve(fun, x, lo, hi, iterations=60):
    """Levenberg-Marquardt with a numerical Jacobian and box bounds."""
    r = fun(x)
    cost, damping = r @ r, 1e-2
    for _ in range(iterations):
        jacobian = np.empty((len(r), len(x)))
        for i in range(len(x)):
            step = x.copy()
            step[i] += 1e-3
            jacobian[:, i] = (fun(step) - r) / 1e-3
        normal, gradient = jacobian.T @ jacobian, jacobian.T @ r
        for _ in range(8):
            y = np.clip(x - np.linalg.solve(normal + damping * np.diag(np.diag(normal) + 1e-6), gradient), lo, hi)
            ry = fun(y)
            if ry @ ry < cost:
                break
            damping *= 4
        else:
            break
        settled = cost - ry @ ry < 1e-6 * cost
        x, r, cost, damping = y, ry, ry @ ry, max(damping / 5, 1e-6)
        if settled:
            break
    return x, cost


def fit(angle, start, anchor=0.0, kind="panned"):
    ns = len(SIDE0)
    base = np.array([(np.log2(f), g, np.log2(q)) for f, g, q in SIDE0 + MID0])
    lo, hi = base.copy(), base.copy()
    lo[:, 0] -= 0.8
    hi[:, 0] += 0.8
    lo[:ns, 1], hi[:ns, 1] = SIDE_MIN_DB, SIDE_MAX_DB
    lo[ns:, 1], hi[ns:, 1] = -MID_MAX_DB, MID_MAX_DB
    lo[:, 2], hi[:, 2] = -1.5, 1.6
    x = base.ravel() if start is None else start.copy()
    geometry, target = plants(angle), targets()
    goal = np.concatenate(diffuse_goal(geometry))
    scale = np.tile([1.0, 0.1, 1.0], len(base))

    def fun(y):
        side, mid = cascade(y[:3 * ns]), cascade(y[3 * ns:])
        r = residual(side, mid, geometry, target) if kind == "panned" else np.r_[db20(side), db20(mid)] - goal
        # Neighbouring rows are interpolated, so a row must not wander off into
        # another arrangement of the same filters.
        return r if start is None else np.concatenate([r, anchor * scale * (y - start)])

    return solve(fun, x, lo.ravel(), hi.ravel())


def chain(args):
    kind, angles = args
    start, _ = fit(START, None, kind=kind)
    rows = [(START, start)] if angles[0] > START else []
    for angle in angles:
        start, _ = fit(angle, start, anchor=1.0, kind=kind)
        rows.append((angle, start))
    return rows


def fit_all():
    """Two lists of (half angle, parameters): panned, diffuse."""
    up = [a for a in ANGLES if a > START]
    down = [a for a in reversed(ANGLES) if a < START]
    with Pool(4) as pool:
        parts = pool.map(chain, [(kind, side) for kind in ("panned", "diffuse") for side in (up, down)])
    return [sorted(parts[i] + parts[i + 1], key=lambda row: row[0]) for i in (0, 2)]


HEADER = Path(__file__).resolve().parents[2] / "core/dsp/TransauralTable.hpp"


def write(panned, diffuse):
    def sections(x):
        return ", ".join(f"{{{hz:.4f}, {db:.3f}, {q:.4f}}}" for hz, db, q in x.reshape(-1, 3))

    ns = 3 * len(SIDE0)
    lines = [
        "// Written by scripts/speaker-stage/fit-filters.py; do not edit by hand.",
        "// Peaking sections per speaker half angle: log2 Hz, dB, log2 Q.",
        "#ifndef ROOMCUT_TRANSAURAL_TABLE_HPP",
        "#define ROOMCUT_TRANSAURAL_TABLE_HPP",
        "",
        "#include <cstddef>",
        "",
        "namespace roomcut::transaural {",
        "",
        "struct Section { double log2Hz, db, log2Q; };",
        f"constexpr std::size_t kSideSections = {len(SIDE0)}, kMidSections = {len(MID0)};",
        "struct Pair { Section side[kSideSections]; Section mid[kMidSections]; };",
        "struct Row { double halfAngle; Pair panned, diffuse; };",
        "",
        "constexpr Row kRows[] = {",
    ]
    for (angle, p), (_, d) in zip(panned, diffuse):
        lines.append(f"    {{{angle:.1f},")
        lines.append(f"     {{{{{sections(p[:ns])}}},\n      {{{sections(p[ns:])}}}}},")
        lines.append(f"     {{{{{sections(d[:ns])}}},\n      {{{sections(d[ns:])}}}}}}},")
    lines += ["};", "", "} // namespace roomcut::transaural", "", "#endif // ROOMCUT_TRANSAURAL_TABLE_HPP", ""]
    HEADER.write_text("\n".join(lines))


if __name__ == "__main__":
    fitted = fit_all()
    ns = 3 * len(SIDE0)
    probe = np.array([60, 100, 150, 250, 500, 1000, 2000, 4000, 8000, 12000.0])
    for name, rows in zip(("panned", "diffuse"), fitted):
        print(name + ": half angle, side dB | mid dB at", " ".join(f"{p:.0f}" for p in probe))
        for angle, x in rows:
            print(f"{angle:5}  ", " ".join(f"{v:5.1f}" for v in db20(cascade(x[:ns], probe))), "|",
                  " ".join(f"{v:5.1f}" for v in db20(cascade(x[ns:], probe))))
    if "--write" in sys.argv:
        write(*fitted)
        print("wrote", HEADER)
