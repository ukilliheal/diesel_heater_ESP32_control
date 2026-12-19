// Over-the-air firmware pushed from the Mac (ArduinoOTA; password from flash, see config.h).
// (Gitea releases are pulled by the board itself: gitea_update.h.)
// Upload with: ./build.sh link --mitm --ota   (or --ota <host-or-ip>; default heater.local)
//
// Updates are only accepted while the heater is off (or not reporting at all): taking an
// update and rebooting stops the link for ~30 s, which a running heater would treat as a lost
// controller (E-08, shutdown). While it runs, upload attempts simply get no answer.
#pragma once

#include <ArduinoOTA.h>


namespace ota {

constexpr uint16_t kPort = 3232;
bool enabled = false, begun = false, mdnsAnnounced = false, inProgress = false;
int lastPct = -1;

// The heater is off, or there's no heater on the wire at all.
bool heaterSafe() {
  if (!haveHtr || millis() - lastHtrMs > 15000) return true;
  return lastHtr[2] == 0;
}

void logEvent(const char* what, const String& detail) {
  char b[200];
  snprintf(b, sizeof b, "\"kind\":\"ota\",\"event\":\"%s\",\"detail\":\"%s\"", what, detail.c_str());
  elog::add('i', "push OTA: %s %s", what, detail.c_str());
  hec::push(hec::envelope("diesel_heater:command", String(b)));
}

void begin() {
  if (!hec::enabled) return;  // no Wi-Fi
  if (!cfg::otaPass.length()) {
    Serial.println("-- OTA off: no OTA password in flash");
    return;
  }
  if (!signing::ready) {
    Serial.println("-- OTA off: the update signature check didn't install");
    return;
  }
#if SIGNED_UPDATES
  ArduinoOTA.setSignature(signing::verifier);  // pushes must be signed too (build.sh --ota signs them)
#endif
  ArduinoOTA.setHostname(cfg::mdns.c_str());
  ArduinoOTA.setPort(kPort);
  ArduinoOTA.setPassword(cfg::otaPass.c_str());
  ArduinoOTA.setMdnsEnabled(false);  // web.h owns mDNS (cfg::mdns); we add the OTA service to it
  ArduinoOTA.onStart([] {
    inProgress = true;
    lastPct = -1;
    Serial.println("-- OTA: update starting (heater link paused)");
    logEvent("start", "");
  });
  ArduinoOTA.onProgress([](unsigned int done, unsigned int total) {
    int pct = total ? (int)(100ULL * done / total) : 0;
    if (pct / 10 != lastPct / 10) Serial.printf("-- OTA: %d%%\n", pct);
    lastPct = pct;
  });
  ArduinoOTA.onEnd([] { Serial.println("-- OTA: done, rebooting"); });
  ArduinoOTA.onError([](ota_error_t e) {
    inProgress = false;
    Serial.printf("-- OTA: error %u\n", (unsigned)e);
    logEvent("error", String((unsigned)e));
  });
  enabled = true;
}

void loop() {
  if (!enabled || WiFi.status() != WL_CONNECTED) return;
  if (!begun) {
    ArduinoOTA.begin();
    begun = true;
    Serial.printf("-- OTA ready on port %u (only while the heater is off)\n", kPort);
  }
  if (!mdnsAnnounced && web::mdnsStarted) {
    MDNS.enableArduino(kPort, true);
    mdnsAnnounced = true;
  }
  if (heaterSafe()) ArduinoOTA.handle();
}

bool ready() { return enabled && begun && heaterSafe(); }

}  // namespace ota
