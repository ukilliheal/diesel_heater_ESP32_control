// Settings that are secrets (Wi-Fi password, Splunk HEC token, OTA password) live in the board's
// own flash (NVS namespace "cfg"), not in the firmware image, so release builds published on
// Gitea contain none of them.
//
// How they get there: a build made with heater_link/home_config.h present (any USB or `--ota`
// build from the Mac) writes that file's values to flash at boot, when they differ. Release
// builds (RELEASE_BUILD=1) are compiled without home_config.h and only read what's in flash.
#pragma once

#include <Preferences.h>

namespace cfg {

String ssid, pass, ntpHost, hecHost, hecToken, otaPass;
// Per-board, set on the web page (not secrets, not from home_config.h): the name shown on the
// page and in the browser tab, and the web address (<mdns>.local), so two heaters on one network
// don't clash. One firmware for every board; these stay in its flash across updates.
String name = "Diesel heater", mdns = "heater";
uint16_t hecPort = 8088;
bool seeded = false;  // this boot copied the compiled-in values to flash

void putIfDifferent(Preferences& p, const char* key, const char* value) {
  if (p.getString(key, "") != value) {
    p.putString(key, value);
    seeded = true;
  }
}

void load() {
  Preferences p;
  p.begin("cfg", false);
  if (strlen(HOME_SSID)) {  // a build with home_config.h: it is the source of truth
    putIfDifferent(p, "ssid", HOME_SSID);
    putIfDifferent(p, "pass", HOME_PASS);
    putIfDifferent(p, "ntp", NTP_HOST);
    putIfDifferent(p, "hech", HEC_HOST);
    putIfDifferent(p, "hect", HEC_TOKEN);
    putIfDifferent(p, "otap", OTA_PASSWORD);
    if (p.getUShort("hecp", 0) != HEC_PORT) p.putUShort("hecp", HEC_PORT);
  }
  ssid = p.getString("ssid", "");
  pass = p.getString("pass", "");
  ntpHost = p.getString("ntp", "pool.ntp.org");
  hecHost = p.getString("hech", "splunk.local");
  hecToken = p.getString("hect", "");
  otaPass = p.getString("otap", "");
  hecPort = p.getUShort("hecp", 8088);
  name = p.getString("name", "Diesel heater");
  mdns = p.getString("mdns", "heater");
  p.end();
  Serial.printf("-- settings: %s (Wi-Fi %s, Splunk token %s, OTA password %s)\n",
                seeded ? "written to flash from home_config.h" : "from flash", ssid.length() ? "set" : "MISSING",
                hecToken.length() ? "set" : "missing", otaPass.length() ? "set" : "missing");
}

// A host name or IPv4 address, as typed on the page (letters, digits, dots and hyphens).
bool hostOk(const String& h) {
  if (h.length() < 1 || h.length() > 63) return false;
  for (char ch : h)
    if (!isalnum((unsigned char)ch) && ch != '.' && ch != '-') return false;
  return true;
}

// Log server and time server from the page (hec::setServers checks them and applies them).
void saveServers(const String& host, uint16_t port, const String& token, const String& ntp) {
  Preferences p;
  p.begin("cfg", false);
  p.putString("hech", host);
  p.putUShort("hecp", port);
  p.putString("hect", token);
  p.putString("ntp", ntp);
  p.end();
}

// Name and web address from the page. Returns an error, or "" if saved.
String setIdentity(const String& newName, const String& newMdns) {
  String n = newName, m = newMdns;
  n.trim();
  m.trim();
  m.toLowerCase();
  if (m.endsWith(".local")) m.remove(m.length() - 6);
  if (n.length() < 1 || n.length() > 32) return "name must be 1 to 32 characters";
  for (char ch : n)
    if ((uint8_t)ch < 0x20 || strchr("\"\\<>", ch)) return "name can't contain quotes, backslashes or < >";
  if (m.length() < 1 || m.length() > 24) return "web address must be 1 to 24 characters";
  for (char ch : m)
    if (!isdigit((unsigned char)ch) && !(ch >= 'a' && ch <= 'z') && ch != '-') return "web address: letters, digits and - only";
  if (m.startsWith("-") || m.endsWith("-")) return "web address can't start or end with -";
  Preferences p;
  p.begin("cfg", false);
  p.putString("name", n);
  p.putString("mdns", m);
  p.end();
  name = n;
  mdns = m;
  return "";
}

}  // namespace cfg
