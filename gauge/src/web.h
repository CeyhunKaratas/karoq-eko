#pragma once
// WiFi access point "Karoq-Eko" with a phone page:
//   /              status, trips, tanks, download, firmware update
//   /package.zip   zip of the CSV files, ?raw=1 adds the raw drive logs
//   /file?name=    one file from the SD card
//   /time?epoch=   the page sends the phone's clock
//   /update        firmware upload (OTA)

#include <stdint.h>

#include "config_secrets.h"
#include "trip.h"

static const char* const WIFI_SSID = "Karoq-Eko";
static const char* const WIFI_PASS = SECRET_WIFI_PASS;  // from secrets.h

void webStart(const TripState* st, const char* fwVersion);
void webStop();
void webLoop();
bool webActive();
int webClients();        // phones connected to the access point
bool webBusy();          // a download or an update is running
