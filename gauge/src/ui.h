#pragma once
#include "view.h"

void uiBegin(bool backlightOn = true);
// Firmware version, shown small on the boot summary and the WiFi screen
void uiSetVersion(const char* v);
void uiSleep();  // panel off before deep sleep
// Draws the view. Static parts are redrawn only when the screen changes;
// numbers are drawn through sprites so they do not flicker.
void uiDraw(const View& v);
// Backlight 0..255 (PWM on GPIO21)
void uiBacklight(uint8_t level);
// Small debug text in the top bar (empty string clears it)
void uiDebug(const char* text);

// WiFi screen (shown instead of the gauge while the access point is on).
// secsLeft < 0: kept open (phone connected / transfer running)
void uiWifi(const char* ssid, const char* pass, int clients, int secsLeft);
