#!/usr/bin/env python3
"""Car Scanner CSV özeti (Python 3, yalnızca standart kütüphane).

Kullanım: python tools/carscanner_summary.py data/*.csv
OBD başlangıcına bağlı 0,25 sn'lik ızgarada sol uçtaki son ölçüm
tutulur. Son aralık gerekirse kısaltılır; gelecekteki ölçüm kullanılmaz.
İlk ölçümden önceki ve geçersiz değerli aralıklar hesaba katılmaz.
ECM ortalaması zaman ağırlıklıdır. Hız km/h, MAF g/s, ECM debisi L/h
ve lambda boyutsuz kabul edilir. GPS PID'leri adındaki GPS ile ayrılır.
"""

import argparse
import csv
import glob
import math
import sys
import unicodedata
from collections import defaultdict
from pathlib import Path


STEP = 0.25


def normalized(text):
    text = text.replace("ı", "i").replace("İ", "I").casefold()
    return " ".join("".join(
        c for c in unicodedata.normalize("NFKD", text)
        if not unicodedata.combining(c)
    ).split())


def number(text):
    try:
        value = float(text.strip().replace(",", "."))
        return value if math.isfinite(value) else None
    except (ValueError, AttributeError):
        return None


def read_csv(path):
    series = defaultdict(list)
    times, obd_times = [], []
    day, previous = 0, None
    with path.open(encoding="utf-8-sig", newline="") as handle:
        reader = csv.DictReader(handle, delimiter=";")
        if not {"SECONDS", "PID", "VALUE"}.issubset(reader.fieldnames or []):
            raise ValueError("SECONDS, PID ve VALUE sütunları gerekli")
        for row in reader:
            seconds = number(row.get("SECONDS"))
            pid = (row.get("PID") or "").strip()
            if seconds is None or seconds < 0 or not pid:
                continue
            # Gece yarısı geçişi; küçük sıra sapmalarını gün sayma.
            if previous is not None and previous - seconds > 43200:
                day += 86400
            previous = seconds
            time = day + seconds
            times.append(time)
            if "gps" not in normalized(pid):
                obd_times.append(time)
                # Geçersiz ölçüm önceki değerin süresiz tutulmasını önler.
                series[pid].append((time, number(row.get("VALUE"))))
    for samples in series.values():
        samples.sort(key=lambda sample: sample[0])
    return series, times, obd_times


def find_pid(series, kind):
    for pid in series:
        name = normalized(pid)
        if kind == "speed" and name == "arac hizi":
            return pid
        if kind == "maf" and name == "maf hava debisi":
            return pid
        if kind == "lambda" and name.startswith(
                "oksijen sensoru 1 genis aralik yakit-hava karisimi orani"):
            return pid
        if kind == "ecm" and name == "[ecm] instant fuel flow":
            return pid
    return None


def clock_time(seconds):
    milliseconds = round(seconds * 1000)
    days, milliseconds = divmod(milliseconds, 86400000)
    hours, milliseconds = divmod(milliseconds, 3600000)
    minutes, milliseconds = divmod(milliseconds, 60000)
    secs, millis = divmod(milliseconds, 1000)
    suffix = f" (+{days} gün)" if days else ""
    return f"{hours:02}:{minutes:02}:{secs:02}.{millis:03}{suffix}"


def summarize(path):
    series, times, obd_times = read_csv(path)
    print(f"\n{path}")
    duration = max(times) - min(times) if times else None
    file_text = f"{duration / 60:.2f} dk" if duration is not None else "veri yok"
    if not obd_times:
        print(f"1. OBD: veri yok; toplam dosya süresi: {file_text}")
        for label in ("2. Mesafe / maksimum hız", "3. MAF+lambda yakıt",
                      "4. Yakıt kesik", "5. ECM yakıt debisi"):
            print(f"{label}: veri yok")
        return

    start, end = min(obd_times), max(obd_times)
    span = end - start
    print(f"1. OBD: {clock_time(start)} – {clock_time(end)}; "
          f"{span / 60:.2f} dk; toplam dosya süresi: {file_text}")
    selected = {kind: find_pid(series, kind)
                for kind in ("speed", "maf", "lambda", "ecm")}
    samples = {kind: series.get(pid, []) for kind, pid in selected.items()}
    indices = dict.fromkeys(samples, 0)
    held = dict.fromkeys(samples)
    distance = fuel = cut_time = cut_distance = ecm_sum = 0.0
    coverage = dict.fromkeys(("speed", "fuel", "cut", "cut_distance", "ecm"), 0.0)
    ecm_values = []

    for tick in range(math.ceil(span / STEP)):
        time = start + tick * STEP
        dt = min(STEP, end - time)
        if dt <= 0:
            break
        for kind, points in samples.items():
            index = indices[kind]
            while index < len(points) and points[index][0] <= time:
                held[kind] = points[index][1]
                index += 1
            indices[kind] = index

        speed, maf, lam, ecm = (held[k] for k in ("speed", "maf", "lambda", "ecm"))
        speed_ok = speed is not None and speed >= 0
        lambda_ok = lam is not None and lam > 0
        if speed_ok:
            distance += speed * dt / 3600
            coverage["speed"] += dt
        if lambda_ok:
            coverage["cut"] += dt
            if speed_ok:
                coverage["cut_distance"] += dt
            if lam >= 15.9:
                cut_time += dt
                if speed_ok:
                    cut_distance += speed * dt / 3600
        if lambda_ok and maf is not None and maf >= 0:
            flow = 0.0 if lam >= 15.9 else maf * 3600 / (14.5 * lam) / 835
            fuel += flow * dt / 3600
            coverage["fuel"] += dt
        if ecm is not None and ecm >= 0:
            ecm_sum += ecm * dt
            coverage["ecm"] += dt
            ecm_values.append(ecm)

    speeds = [v for _, v in samples["speed"] if v is not None and v >= 0]
    distance_text = f"{distance:.3f} km" if coverage["speed"] else "veri yok"
    max_text = f"{max(speeds):.1f} km/h" if speeds else "veri yok"
    print(f"2. Mesafe: {distance_text}; maksimum hız: {max_text}")
    if coverage["fuel"]:
        consumption = f"{100 * fuel / distance:.2f} L/100 km" if distance > 0 else "veri yok"
        print(f"3. MAF+lambda yakıt: {fuel:.3f} L; tüketim: {consumption}")
    else:
        print("3. MAF+lambda yakıt: veri yok")
    if coverage["cut"]:
        cut_km = f"{cut_distance:.3f} km" if coverage["cut_distance"] else "veri yok"
        print(f"4. Yakıt kesik: {cut_time:.2f} sn; mesafe: {cut_km}")
    else:
        print("4. Yakıt kesik: veri yok")
    if coverage["ecm"]:
        print(f"5. ECM yakıt debisi (L/h): ortalama "
              f"{ecm_sum / coverage['ecm']:.3f}; min {min(ecm_values):.3f}; "
              f"max {max(ecm_values):.3f}")
    else:
        print("5. ECM yakıt debisi: veri yok")

    labels = {"speed": "hız", "fuel": "MAF+lambda", "cut": "lambda",
              "cut_distance": "lambda+hız", "ecm": "ECM"}
    partial = [f"{labels[key]} {value:.2f}/{span:.2f} sn"
               for key, value in coverage.items() if 0 < value < span - 1e-6]
    if partial:
        print("   Ölçüm bulunan süre / OBD süresi: " + "; ".join(partial))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("files", nargs="+", help="CSV dosyaları veya data/*.csv")
    args = parser.parse_args()
    failed = False
    for pattern in args.files:
        for filename in sorted(glob.glob(pattern)) or [pattern]:
            try:
                summarize(Path(filename))
            except (OSError, ValueError, csv.Error) as exc:
                print(f"{filename}: hata: {exc}", file=sys.stderr)
                failed = True
    return int(failed)


if __name__ == "__main__":
    raise SystemExit(main())
