"""Reads a PGR3_PHYSREC recording (src/hooks/physics_step.cpp): the player's car object every physics step.
Plain Python (no numpy).

    py -3 -I tools/physrec.py <file> summary                the known fields over the drive
    py -3 -I tools/physrec.py <file> corr <lo> <hi> [n]     floats in car[lo:hi] (hex offsets) ranked against lateral
                                                            acceleration, yaw rate, speed and each wheel's slip angle
    py -3 -I tools/physrec.py <file> show <off> [<off>...]  a few floats over the drive (every 30th step)

Known fields (hooks/telemetry.cpp): orientation rows at +0x10 (the car's left), +0x20 (up), +0x30 (back); position
+0x40; velocity +0xA0; angular velocity +0xB0; mass +0xE0; speed +0x2340; acceleration +0x2350; inputs +0x2674
throttle, +0x2678 brake, +0x267C steering; engine +0x5B20 (rad/s), gear byte +0x5B3E; wheels at +0x55C0 + i*0x160
(0 front left, 1 front right, 2 rear left, 3 rear right): +0x08 steer angle, +0x14 load, +0x34 spin, +0xC0 hub
position, +0xE0 wheel centre.
"""
import math
import struct
import sys

WHEELS, WHEEL_STRIDE = 0x55C0, 0x160


def load(path):
    with open(path, "rb") as f:
        data = f.read()
    assert data[:8] == b"PGR3PHY1", "not a PGR3_PHYSREC file"
    _version, car_bytes = struct.unpack_from("<II", data, 8)
    rec = 24 + car_bytes
    n = (len(data) - 16) // rec
    recs = []
    for i in range(n):
        o = 16 + i * rec
        step, dt, t, _car = struct.unpack_from("<IfdI", data, o + 4)
        recs.append((step, dt, t, data[o + 24 : o + 24 + car_bytes]))
    return recs


def fl(car, off):
    v = struct.unpack_from(">f", car, off)[0]
    return v if math.isfinite(v) else float("nan")


def v3(car, off):
    return struct.unpack_from(">3f", car, off)


def dot(a, b):
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]


def cross(a, b):
    return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])


def sub(a, b):
    return (a[0] - b[0], a[1] - b[1], a[2] - b[2])


def add(a, b):
    return (a[0] + b[0], a[1] + b[1], a[2] + b[2])


def scale(a, k):
    return (a[0] * k, a[1] * k, a[2] * k)


def signals(car):
    left, up, back = v3(car, 0x10), v3(car, 0x20), v3(car, 0x30)
    pos, vel, spin, accel = v3(car, 0x40), v3(car, 0xA0), v3(car, 0xB0), v3(car, 0x2350)
    fwd = scale(back, -1)
    s = {
        "speed": fl(car, 0x2340),
        "lat_accel": dot(accel, left),
        "long_accel": dot(accel, fwd),
        "yaw_rate": dot(spin, up),
        "steer_in": fl(car, 0x267C),
    }
    for k in range(4):
        w = WHEELS + k * WHEEL_STRIDE
        steer = fl(car, w + 0x08)  # positive turns the wheel to the right (the car's -left)
        hub = v3(car, w + 0xE0)  # the wheel centre, world (+0xC0 is not a position)
        contact = add(vel, cross(spin, sub(hub, pos)))
        c, sn = math.cos(-steer), math.sin(-steer)
        heading = add(scale(fwd, c), scale(left, sn))
        lateral = sub(scale(left, c), scale(fwd, sn))
        along, across = dot(contact, heading), dot(contact, lateral)
        s[f"slip{k}"] = math.atan2(across, abs(along)) if abs(along) > 2.0 else 0.0
        s[f"load{k}"] = fl(car, w + 0x14)
        s[f"steer{k}"] = steer
    return s


def corr(a, b):
    pairs = [(x, y) for x, y in zip(a, b) if math.isfinite(x) and math.isfinite(y)]
    n = len(pairs)
    if n < 50:
        return 0.0
    mx = sum(p[0] for p in pairs) / n
    my = sum(p[1] for p in pairs) / n
    sxx = sum((p[0] - mx) ** 2 for p in pairs)
    syy = sum((p[1] - my) ** 2 for p in pairs)
    if sxx < 1e-12 or syy < 1e-12:
        return 0.0
    return sum((p[0] - mx) * (p[1] - my) for p in pairs) / math.sqrt(sxx * syy)


def main():
    path, cmd = sys.argv[1], sys.argv[2]
    recs = load(path)
    moving = [r for r in recs if fl(r[3], 0x2340) > 5.0]
    sig = [signals(r[3]) for r in moving]
    print(f"{len(recs)} steps, dt {recs[len(recs) // 2][1]:.5f}, {len(moving)} moving")
    S = {k: [s[k] for s in sig] for k in sig[0]}
    if cmd == "summary":
        for name, v in S.items():
            v = [x for x in v if math.isfinite(x)]
            print(f"  {name:10s} min {min(v):10.3f}  max {max(v):10.3f}  mean {sum(v) / len(v):10.3f}")
        print("  steer_in vs steer0:", round(corr(S["steer_in"], S["steer0"]), 3),
              " lat_accel vs yaw_rate*speed:", round(corr(S["lat_accel"], [a * b for a, b in zip(S["yaw_rate"], S["speed"])]), 3),
              " slip0 vs slip2:", round(corr(S["slip0"], S["slip2"]), 3))
    elif cmd == "corr":
        lo, hi = int(sys.argv[3], 16), int(sys.argv[4], 16)
        count = int(sys.argv[5]) if len(sys.argv) > 5 else 40
        targets = ["lat_accel", "yaw_rate", "long_accel", "slip0", "slip1", "slip2", "slip3", "steer0"]
        rows = []
        for off in range(lo, hi, 4):
            v = [fl(r[3], off) for r in moving]
            fin = [x for x in v if math.isfinite(x)]
            if len(fin) < 50 or max(fin) - min(fin) < 1e-6:
                continue
            cs = {k: corr(v, S[k]) for k in targets}
            best = max(cs, key=lambda k: abs(cs[k]))
            rows.append((abs(cs[best]), off, best, cs[best], min(fin), max(fin)))
        rows.sort(reverse=True)
        for _, off, best, c, lo_v, hi_v in rows[:count]:
            rel = ""
            if WHEELS - 0x20 <= off < WHEELS + 4 * WHEEL_STRIDE:
                k, o = divmod(off - WHEELS, WHEEL_STRIDE)
                rel = f" (wheel {k} +0x{o:X})"
            print(f"  +0x{off:04X}{rel:20s} r={c:+.3f} vs {best:10s} range {lo_v:12.3f} .. {hi_v:12.3f}")
    elif cmd == "vcorr":
        # Three floats at every 4-byte step, projected on the car's left, forward and up axes, against lateral and
        # longitudinal acceleration (world-frame vectors: a single component turns with the car's heading).
        lo, hi = int(sys.argv[3], 16), int(sys.argv[4], 16)
        count = int(sys.argv[5]) if len(sys.argv) > 5 else 30
        min_range = float(sys.argv[6]) if len(sys.argv) > 6 else 1e-3  # e.g. 1000: force-sized only
        axes = []
        for r in moving:
            c = r[3]
            back = v3(c, 0x30)
            axes.append((v3(c, 0x10), scale(back, -1), v3(c, 0x20)))
        rows = []
        for off in range(lo, hi - 8, 4):
            vs = []
            for r in moving:
                x = struct.unpack_from(">3f", r[3], off)
                vs.append(x if all(math.isfinite(e) for e in x) else (float("nan"),) * 3)
            for ai, an in enumerate(("left", "fwd", "up")):
                proj = [dot(v, ax[ai]) for v, ax in zip(vs, axes)]
                fin = [p for p in proj if math.isfinite(p)]
                if len(fin) < 50 or max(fin) - min(fin) < min_range:
                    continue
                for tk in ("lat_accel", "long_accel"):
                    c = corr(proj, S[tk])
                    rows.append((abs(c), off, an, tk, c, min(fin), max(fin)))
        rows.sort(reverse=True)
        for _, off, an, tk, c, lo_v, hi_v in rows[:count]:
            k, o = divmod(off - WHEELS, WHEEL_STRIDE)
            print(f"  +0x{off:04X} (wheel {k} +0x{o:X}) . {an:4s} r={c:+.3f} vs {tk:10s} range {lo_v:10.1f} .. {hi_v:10.1f}")
    elif cmd == "show":
        offs = [int(x, 16) for x in sys.argv[3:]]
        for i in range(0, len(moving), 30):
            r = moving[i]
            print(f"{r[2]:7.2f}s", " ".join(f"{fl(r[3], o):10.3f}" for o in offs),
                  f"| lat {sig[i]['lat_accel']:7.2f} slip0 {sig[i]['slip0']:6.3f} slip2 {sig[i]['slip2']:6.3f} steer0 {sig[i]['steer0']:6.3f}")


if __name__ == "__main__":
    main()
