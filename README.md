# Karoq eco gauge

A small **eco-driving display** for a Skoda Karoq 2.0 TDI (2020). It shows instant fuel consumption,
trip and tank averages as a colour, and counts "free km" while the fuel is cut (engine braking).
Data comes from an ELM327 adapter in the OBD port over Bluetooth.

## Hardware

- **ESP32-2432S028R** ("Cheap Yellow Display"): 2.8" 320x240 touch screen, microSD slot
- **Vgate iCar Pro 2S** (ELM327 compatible, classic Bluetooth)
- microSD card (FAT32, up to 32 GB)

## Folders

| Folder | Contents |
|---|---|
| `gauge/` | The gauge firmware (PlatformIO) |
| `gauge/lib/trip/` | Trip engine (plain C++, also builds on a PC) |
| `gauge/test_host/` | PC tests (log replay, fault code decoder) |
| `logger/` | Early firmware that recorded raw data from the car |
| `tools/` | Python tools: log analysis, replaying logs to the board over USB, font generation |

## Setup

```
python -m pip install --user platformio
cd gauge
copy src\secrets.example.h src\secrets.h     (Linux/Mac: cp)
```

Put your adapter's Bluetooth address and the gauge's WiFi password in `src/secrets.h`.
If the address is left empty, it tries to connect by name. Then plug in the board over USB:

```
python -m platformio run -t upload
```

## How it works

- Fuel flow is read from the engine ECU with UDS `22 111A` (L/h). Tested on the VAG EA288 diesel;
  other engines may use a different address.
- The colour compares with the driver's own average: 10% better is green, within ±10% white, worse orange.
- When the ignition goes off, the gauge opens a WiFi access point for 3 minutes ("Karoq-Eko", 192.168.4.1):
  trips, tank averages, fault codes, battery voltage, CSV download and firmware update over WiFi.
  Then it goes to deep sleep.
- Fault codes are **only read, never cleared**.

## Disclaimer

A personal hobby project. Anything you plug into your car's OBD port is at your own risk;
don't play with the screen while driving.

## License

MIT, see `LICENSE`. The fonts in `gauge/src/fonts/` are generated from Roboto (Apache 2.0).
