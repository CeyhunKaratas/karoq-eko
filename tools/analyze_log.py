"""Logger kaydı özeti: süre, mesafe, yakıt (111A / 1139 / MAF), ECU sayaçları, rölanti, yakıt kesik.

Kullanım: python tools/analyze_log.py data/log_0013.csv [...]
"""
import sys


def u16(h, i=0):
    return int(h[i:i + 4], 16)


def s16(h, i=0):
    v = u16(h, i)
    return v - 65536 if v >= 32768 else v


def payload(raw, prefix):
    """'7F2278|62111A0037' gibi ham cevaptan prefix sonrası hex veriyi döndürür."""
    for part in raw.split("|"):
        if part.startswith(prefix):
            return part[len(prefix):]
    return None


def load(path):
    rows = []   # (t_s, cmd, raw)
    events = []
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            line = line.rstrip("\n")
            if line.startswith("#"):
                events.append(line)
                continue
            p = line.split(",")
            if len(p) < 4 or not p[0].isdigit():
                continue
            rows.append((int(p[0]) / 1000.0, p[1], p[3]))
    return rows, events


def analyze(path):
    rows, events = load(path)
    st = {}  # son değerler
    series = {"spd": [], "rpm": [], "maf": [], "f111a": [], "q1139": [], "lam": []}
    counters = {}
    for t, cmd, raw in rows:
        if cmd == "010D" and (d := payload(raw, "410D")):
            series["spd"].append((t, int(d[:2], 16)))
        elif cmd == "010C" and (d := payload(raw, "410C")) and len(d) >= 4:
            series["rpm"].append((t, u16(d) / 4))
        elif cmd == "0110" and (d := payload(raw, "4110")) and len(d) >= 4:
            series["maf"].append((t, u16(d) / 100))
        elif cmd == "0134" and (d := payload(raw, "4134")) and len(d) >= 4:
            series["lam"].append((t, u16(d)))
        elif cmd == "22111A" and (d := payload(raw, "62111A")) and len(d) >= 4:
            series["f111a"].append((t, s16(d) / 100))
        elif cmd == "221139" and (d := payload(raw, "621139")) and len(d) >= 4:
            series["q1139"].append((t, s16(d) / 100))
        elif cmd.startswith("22") and cmd[2:] in ("1AC1", "100C") and (d := payload(raw, "62" + cmd[2:])):
            counters.setdefault(cmd[2:], []).append((t, d))

    if not series["spd"]:
        print(f"{path}: no driving data")
        return

    def at(name, t):
        """t anındaki son değer (adım fonksiyonu)."""
        s = series[name]
        v = None
        for tt, vv in s:
            if tt > t:
                break
            v = vv
        return v

    t0, t1 = series["spd"][0][0], series["spd"][-1][0]
    # mesafe: hız integrali
    dist = 0.0
    sp = series["spd"]
    for (ta, va), (tb, _) in zip(sp, sp[1:]):
        dist += va / 3600 * (tb - ta)

    def integ_lh(s):
        tot = 0.0
        for (ta, va), (tb, _) in zip(s, s[1:]):
            if tb - ta < 5:
                tot += max(va, 0) / 3600 * (tb - ta)
        return tot

    fuel_111a = integ_lh(series["f111a"])
    # 1139: mg/strok -> L/h (4 silindir, 4 zamanlı)
    inj = []
    for t, q in series["q1139"]:
        r = at("rpm", t)
        if r is not None:
            inj.append((t, q * r * 2 * 60 / 1e6 / 0.835))
    fuel_inj = integ_lh(inj)

    # rölanti ve yakıt kesik
    idle = [v for t, v in series["f111a"] if (at("spd", t) == 0 and (at("rpm", t) or 0) > 500)]
    cut = [(t, v) for t, v in series["f111a"] if (at("spd", t) or 0) > 10 and v <= 0.05]

    print(f"== {path}")
    print(f"  duration {(t1 - t0) / 60:.1f} min, distance {dist:.2f} km, max speed {max(v for _, v in sp)} km/h")
    print(f"  111A samples {len(series['f111a'])}, interval {len(series['f111a']) and (t1 - t0) / len(series['f111a']):.2f} s")
    print(f"  fuel 111A: {fuel_111a:.3f} L  -> {fuel_111a / dist * 100 if dist > 0.1 else float('nan'):.1f} L/100")
    print(f"  fuel 1139: {fuel_inj:.3f} L  -> {fuel_inj / dist * 100 if dist > 0.1 else float('nan'):.1f} L/100")
    if idle:
        idle.sort()
        print(f"  idle 111A: n={len(idle)}, median {idle[len(idle) // 2]:.2f} L/h, min {idle[0]:.2f}, max {idle[-1]:.2f}")
    print(f"  fuel cut (speed>10, 111A<=0.05): {len(cut)} samples")
    for k, v in counters.items():
        print(f"  counter {k}: first {v[0][1]} last {v[-1][1]} (n={len(v)})")

    # lambda ölçeği: MAF ve 111A'dan gerçek lambda, ham 0134 ile karşılaştır
    pairs = []
    for t, raw in series["lam"]:
        f = at("f111a", t)
        m = at("maf", t)
        if f and f > 0.3 and m:
            fuel_gs = f * 835 / 3600
            pairs.append((raw, m / (14.5 * fuel_gs)))
    if pairs:
        pairs.sort()
        print("  0134 raw vs MAF/111A lambda (samples):")
        for raw, lam in pairs[:: max(1, len(pairs) // 8)]:
            print(f"    raw {raw:5d} (0x{raw:04X})  lambda~{lam:.2f}  raw/lambda={raw / lam:.0f}")
    sweep = [e for e in events if "SWEEP" in e]
    if sweep:
        print("  " + " | ".join(sweep))


for p in sys.argv[1:]:
    analyze(p)
