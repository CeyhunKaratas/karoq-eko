#pragma once
// Copy this file to secrets.h and fill in your own values.
// secrets.h is ignored by git; without it the build uses these defaults.

// Classic Bluetooth MAC of your ELM327 adapter, e.g. "aa:bb:cc:dd:ee:ff".
// Leave empty to connect by name instead (slower, needs the exact name).
#define SECRET_ADAPTER_ADDR ""
#define SECRET_ADAPTER_NAME "Android-Vlink"   // Vgate iCar Pro 2S classic BT name

// Password of the gauge's own WiFi access point (WPA2, at least 8 characters).
#define SECRET_WIFI_PASS    "change-me-123"
