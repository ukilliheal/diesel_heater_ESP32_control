// Self-updates from Gitea releases, plus rollback.
//
// The board asks Gitea (anonymously; the repo is readable without a login) for this repo's
// releases, picks the highest "heater-v<N>" tag, and if N > FW_VERSION downloads that release's
// "heater_link_<mode>.bin" (mode = listen, tap or mitm, matching this build; "_s3" added for an
// ESP32-S3 build, e.g. heater_link_mitm_s3.bin), writes it to the
// other app slot and reboots. Checks: 2 minutes after boot, then every 6 hours, and on demand
// (web page button, serial 'U'). By default a check only reports a newer release ("available")
// and the web page asks before installing it; with automatic updates on (checkbox on the page,
// NVS "upd/auto"), the 6-hourly check installs it by itself. Installs happen only while the
// heater is off, like push OTA.
//
// Rollback: the bootloader has CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE. A freshly installed image
// (from Gitea or a push OTA) starts "pending verify". It's confirmed once it has run 60 s with
// Wi-Fi up. If it crashes or reboots before that, the bootloader goes back to the previous image
// by itself; if it runs but never gets Wi-Fi within 5 minutes, it rolls itself back (without
// Wi-Fi it couldn't fetch a fix). A release that got rolled back is remembered (NVS "upd/bad")
// and not installed again; publish a higher version with the fix. Release images contain no
// secrets (see config.h).
#pragma once

#include <HTTPClient.h>
#include <Update.h>
#include <Preferences.h>
#include <esp_ota_ops.h>

#ifndef GITEA_URL
#define GITEA_URL "http://gitea.local:3000"
#endif
#ifndef GITEA_REPO
#define GITEA_REPO "your-user/diesel-heater"
#endif

// Tell the core not to confirm a new image at startup: upd::probationLoop() decides.
// extern "C": the core's weak default is in a C file. As plain C++ this didn't override it, and
// every new image was marked valid at boot (found 2026-12-14, heater-v2).
extern "C" bool verifyRollbackLater() { return true; }

namespace upd {

constexpr const char* kTagPrefix = "heater-v";
constexpr uint32_t kFirstCheckMs = 2UL * 60 * 1000, kEveryMs = 6UL * 3600 * 1000, kRetryMs = 30UL * 60 * 1000;
constexpr uint32_t kConfirmAfterMs = 60UL * 1000, kGiveUpMs = 5UL * 60 * 1000;

uint32_t nextCheckMs = kFirstCheckMs;
bool checking = false, pendingVerify = false, autoInstall = false;
int latestSeen = 0, badVersion = 0, available = 0;  // available: a newer release not installed yet
String lastResult = "not checked yet";

String assetName() { return String("heater_link_") + kModeName + (kChip[0] ? String("_") + kChip : String("")) + ".bin"; }

void logEvent(const char* what, const String& detail) {
  char b[300];
  snprintf(b, sizeof b, "\"kind\":\"update\",\"event\":\"%s\",\"detail\":\"%s\",\"fw\":%d", what, detail.c_str(),
           FW_VERSION);
  hec::push(hec::envelope("diesel_heater:command", String(b)));
  bool bad = !strcmp(what, "failed") || !strcmp(what, "rolled_back") || !strcmp(what, "rollback");
  elog::add(bad ? 'w' : 'i', "update: %s %s", what, detail.c_str());
}

// Highest heater-v<N> among the repo's recent releases (0 if none, -1 if Gitea couldn't be read).
// The list is scanned as it arrives, never held whole: at ~3 KB a release it outgrew memory at 8
// releases, and the board then missed the newest one (v8 reported "latest heater-v7").
int latestRelease() {
  HTTPClient http;
  http.setConnectTimeout(5000);
  http.setTimeout(8000);
  http.useHTTP10(true);  // a plain body, not chunked, so the stream can be scanned directly
  http.begin(String(GITEA_URL) + "/api/v1/repos/" GITEA_REPO "/releases?limit=10");
  int code = http.GET();
  if (code != 200) {
    lastResult = String("Gitea release list: HTTP ") + code;
    http.end();
    return -1;
  }
  WiFiClient* in = http.getStreamPtr();
  static const char key[] = "\"tag_name\":\"heater-v";
  const size_t keyLen = sizeof key - 1;
  size_t matched = 0;
  int best = 0, n = -1;  // n >= 0 while reading the digits after a match
  uint32_t t0 = millis(), lastByte = t0;
  while (millis() - t0 < 15000 && millis() - lastByte < 4000) {
    int c = in->read();
    if (c < 0) {
      if (!http.connected() && !in->available()) break;
      delay(2);
      continue;
    }
    lastByte = millis();
    if (n >= 0) {
      if (c >= '0' && c <= '9' && n < 100000) {
        n = n * 10 + (c - '0');
        continue;
      }
      if (n > best) best = n;
      n = -1;
    }
    if (c == key[matched]) {
      if (++matched == keyLen) {
        matched = 0;
        n = 0;
      }
    } else {
      matched = (c == key[0]) ? 1 : 0;
    }
  }
  http.end();
  return best;
}

// Look for a newer release; install it if `install` and the heater is off.
bool check(bool install) {
  if (WiFi.status() != WL_CONNECTED) {
    lastResult = "no Wi-Fi";
    return false;
  }
  int latest = latestRelease();
  if (latest < 0) return false;
  latestSeen = latest;
  available = latest > FW_VERSION && latest != badVersion ? latest : 0;
  if (latest == badVersion) {
    lastResult = String("heater-v") + latest + " skipped: it was rolled back here before";
    return true;
  }
  if (latest <= FW_VERSION) {
    lastResult = String("up to date (running v") + FW_VERSION + (latest ? String(", latest heater-v") + latest : ", no releases yet") + ")";
    return true;
  }
  if (!install) {
    lastResult = String("heater-v") + latest + " available" + (autoInstall ? "" : ": not installed until you choose to");
    return true;
  }
  if (!ota::heaterSafe()) {
    lastResult = String("heater-v") + latest + " waiting: heater not off";
    return false;
  }
  if (want != Cmd::None) {
    lastResult = String("heater-v") + latest + " waiting: a command is in progress";
    return false;
  }
  if (sched::busySoon()) {
    lastResult = String("heater-v") + latest + " waiting: a scheduled run is due or in progress";
    return false;
  }

  String tag = String(kTagPrefix) + latest;
  {
    Preferences p;  // remember what we're trying, to spot a rollback on the next boot
    p.begin("upd", false);
    p.putInt("trying", latest);
    p.end();
  }
  String url = String(GITEA_URL) + "/" GITEA_REPO "/releases/download/" + tag + "/" + assetName();
  logEvent("download", tag + " " + assetName());
  HTTPClient dl;
  dl.setConnectTimeout(5000);
  dl.setTimeout(15000);
  dl.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  dl.begin(url);
  int code = dl.GET();
  int len = dl.getSize();
  bool ok = false;
  if (code != 200 || len <= 0) {
    lastResult = tag + ": download HTTP " + code + " (is " + assetName() + " attached?)";
  } else if (!signing::ready) {
    lastResult = tag + ": the update signature check isn't installed: not installing";
  } else if (!Update.begin(len)) {
    lastResult = tag + String(": no room for ") + len + " bytes (" + Update.errorString() + ")";
  } else {
    size_t got = Update.writeStream(*dl.getStreamPtr());
    if (got == (size_t)len && Update.end(true)) {
      ok = true;
      lastResult = tag + " installed, rebooting";
    } else {
      lastResult = tag + String(": wrote ") + got + " of " + len + " bytes (" + Update.errorString() + ")";
#if SIGNED_UPDATES
      if (Update.getError() == UPDATE_ERROR_SIGN) lastResult = tag + ": not signed with this board's key: not installed";
#endif
      Update.abort();
    }
  }
  dl.end();
  if (!ok) {  // nothing was installed: a reboot now must not look like a rollback of this version
    Preferences p;
    p.begin("upd", false);
    p.remove("trying");
    p.end();
  }
  logEvent(ok ? "installed" : "failed", lastResult);
  if (ok) {
    delay(2000);  // let the Splunk event go out
    ESP.restart();
  }
  return ok;
}

void beginProbation() {
  Preferences p;
  p.begin("upd", false);
  badVersion = p.getInt("bad", 0);
  autoInstall = p.getBool("auto", false);
  int trying = p.getInt("trying", 0);
  if (trying > FW_VERSION) {  // we installed `trying`, but we're running an older version: rolled back
    badVersion = trying;
    p.putInt("bad", trying);
    p.remove("trying");
    logEvent("rolled_back", String("heater-v") + trying + " failed; back on v" + FW_VERSION + ", it won't be reinstalled");
  } else if (trying && trying <= FW_VERSION) {
    p.remove("trying");
  }
  p.end();
  const esp_partition_t* running = esp_ota_get_running_partition();
  esp_ota_img_states_t st;
  if (esp_ota_get_state_partition(running, &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY) {
    pendingVerify = true;
    Serial.printf("-- update: new firmware v%d on probation: confirmed after %lus with Wi-Fi up, else rolled back\n",
                  FW_VERSION, kConfirmAfterMs / 1000);
  }
}

void probationLoop() {
  if (!pendingVerify) return;
  uint32_t now = millis();
  if (now > kConfirmAfterMs && WiFi.status() == WL_CONNECTED) {
    esp_ota_mark_app_valid_cancel_rollback();
    pendingVerify = false;
    logEvent("confirmed", String("v") + FW_VERSION + " kept");
  } else if (now > kGiveUpMs) {
    logEvent("rollback", String("v") + FW_VERSION + ": no Wi-Fi within 5 minutes");
    delay(1000);
    esp_ota_mark_app_invalid_rollback_and_reboot();
  }
}

void loop() {
  probationLoop();
  if (pendingVerify || (int32_t)(millis() - nextCheckMs) < 0) return;
  if (!ota::heaterSafe()) {  // a slow Gitea would pause the link for seconds: check only while off
    nextCheckMs = millis() + 60UL * 1000;
    return;
  }
  bool ok = check(autoInstall);
  nextCheckMs = millis() + (ok ? kEveryMs : kRetryMs);
  Serial.printf("-- update check: %s\n", lastResult.c_str());
}

void setAuto(bool on) {
  autoInstall = on;
  Preferences p;
  p.begin("upd", false);
  p.putBool("auto", on);
  p.end();
  logEvent("auto", on ? "automatic updates on" : "automatic updates off");
}

String statusFields() {
  char b[420];
  snprintf(b, sizeof b,
           "\"fw\":%d,\"latest_release\":%d,\"available\":%d,\"auto_update\":%s,\"update\":\"%s\",\"probation\":%s,"
           "\"signed\":%s",
           FW_VERSION, latestSeen, available, autoInstall ? "true" : "false", lastResult.c_str(),
           pendingVerify ? "true" : "false", signing::kOn ? "true" : "false");
  return String(b);
}

}  // namespace upd
