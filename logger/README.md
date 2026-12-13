# Karoq Logger v0.1

Records data from a Skoda Karoq 2.0 TDI with an ESP32 CYD (2.8" ILI9341) and a Vgate iCar Pro 2S.
Purpose: check the candidate fuel flow addresses while driving, and get real recordings to develop
the gauge firmware at the desk.

## Upload

1. Insert a microSD card (FAT32, up to 32 GB) into the board.
2. Connect the board to the PC with USB-C.
3. In this folder:
   ```
   python -m platformio run -t upload
   ```
   If no port is found, the USB-serial driver may be missing (CH340 or CP2102 chip).

To watch the USB serial port:
```
python -m platformio device monitor
```

## First start

- 2.5 s colour test: four bars from left to right should be RED, GREEN, BLUE, WHITE.
  If the colours don't match the labels, set `CYD_INVERT_COLORS=1` in `platformio.ini`.
- Then a Bluetooth scan (10 s). It connects to the first device whose name contains
  vlink/obd/icar/vgate/elm and remembers its address.
- **If Car Scanner on the phone is connected to the adapter, the ESP32 can't connect.** Turn off the phone's Bluetooth.
- PINs 1234, 0000, 6789 are tried in turn; the one that works is remembered (`#BT_PIN_OK`).
- While not connected, tap the screen (BT SCAN) for a 10 s scan and a device list.
  The device you tap is saved as the adapter. The panel is resistive: use a stylus or press a bit.

## DID sweep

After start-up, if the engine is running (rpm > 500) and the car is standing, the whole
`22 1000`–`22 12FF` range is queried **once** (768 addresses, ~1 min). The top bar shows
`DID 320/768 +45` (progress / positive answers) and the LED is cyan. Don't move the car until it ends.
Log lines are named `sweep`, between `#SWEEP_START` / `#SWEEP_END`.
Purpose: if none of the candidate addresses works, find the fuel flow in the recording.

## LED

| Colour | Meaning |
|---|---|
| Red | No Bluetooth connection |
| Blue | Adapter connected, ECU not answering (ignition off?) |
| Blinking green | Recording |

## Screen

- Top lines: BT device, ELM version, log file and row count, loop rate (Hz), error count.
- Yellow column: candidate UDS addresses. **The one showing ~0.9 L/h at idle is right.** "n/a" = not supported by the car.
- Cyan column: calculated flows (MAF + lambda, injection quantity + rpm).

## Log format

`/log_NNNN.csv`, a new file at every start. One line each: `t_ms,cmd,name,raw,value`

- `raw` is always the raw ELM answer, so values can be recalculated later even if a formula was wrong.
- Lines starting with `#` are events (BT_SEEN, INIT, DISABLED, ECU_LOST, ECU_BACK…).
- The file is flushed every second; if power drops with the ignition, at most ~1 s is lost.

## Test drive

1. Turn the ignition on, wait until the LED blinks green.
2. Reset the "Since start" trip computer in the car.
3. Drive 10-15 min: city + waiting, a few coasts with the foot off the throttle, some constant speed.
4. At the end, take a photo of the car's trip screen and copy the latest `log_NNNN.csv` from the SD card.
