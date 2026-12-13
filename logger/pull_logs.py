"""Logger'ın SD kartındaki kayıtları USB seri porttan ../data/ klasörüne çeker.

Kullanım:  python pull_logs.py [COM3]
Var olan ve boyutu aynı dosyalar atlanır.
"""
import os
import sys
import time

import serial

PORT = sys.argv[1] if len(sys.argv) > 1 else "COM3"
OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "data")


def read_until(s, marker, timeout):
    buf = b""
    end = time.time() + timeout
    while time.time() < end:
        buf += s.read(4096)
        if marker in buf:
            return buf
    return None


def main():
    s = serial.Serial()
    s.port, s.baudrate, s.timeout = PORT, 115200, 0.2
    s.dtr = s.rts = False          # açarken kartı resetleme
    s.open()

    # BT taraması sürerken (~10 sn) kart cevap vermez: tekrar sor
    listing = None
    for _ in range(20):
        s.reset_input_buffer()
        s.write(b"LS\n")
        buf = read_until(s, b"<<END>>", 3)
        if buf and b"<<LS>>" in buf:
            listing = buf.split(b"<<LS>>", 1)[1].split(b"<<END>>", 1)[0]
            break
    if listing is None:
        sys.exit("No answer from the board")

    files = []
    for line in listing.decode(errors="replace").splitlines():
        parts = line.strip().split()
        if len(parts) == 2 and parts[1].isdigit():
            files.append((parts[0].lstrip("/"), int(parts[1])))
    print("SD:", ", ".join(f"{n} ({sz} B)" for n, sz in files))

    os.makedirs(OUT, exist_ok=True)
    for name, size in files:
        if not name.lower().startswith("log_") or size == 0:
            continue
        dest = os.path.join(OUT, name)
        if os.path.exists(dest) and os.path.getsize(dest) == size:
            print(name, "already here")
            continue
        # Kart BT'ye bağlanmaya çalışırken (PIN denemeleri) ~40 sn cevap vermeyebilir.
        # Başlıktaki dosya adı istenenle aynı olmalı: geç gelen eski cevaplar atlanır.
        s.reset_input_buffer()
        s.write(f"GET {name}\n".encode())
        want, rest = None, b""
        buf, t_end = b"", time.time() + 90
        while time.time() < t_end:
            buf += s.read(4096)
            i = buf.find(b"<<BEGIN /" + name.encode() + b" ")
            if i >= 0 and b">>\n" in buf[i:]:
                head, rest = buf[i + 8:].split(b">>\n", 1)
                want = int(head.split()[-1])
                break
        if want is None:
            print(name, "ERROR: no header")
            continue
        data = rest
        t0 = time.time()
        while len(data) < want and time.time() - t0 < want / 5000 + 30:
            data += s.read(65536)
        data = data[:want]
        if len(data) != want:
            print(name, f"ERROR: {len(data)}/{want} bytes")
            continue
        with open(dest, "wb") as f:
            f.write(data)
        print(name, f"{want} B, {time.time() - t0:.0f} s")
    s.close()


if __name__ == "__main__":
    main()
