// Fallback access point, and choosing the Wi-Fi network from the web page.
//
// Fallback: if the saved network isn't connected for kApAfterMs (from boot, or after it drops),
// the board also starts its own network, named like the board ("heater-xxxxxx"), at 192.168.4.1.
// It's open unless an AP password is set on the page (NVS cfg "appass"). The ESP32's soft AP
// has a DHCP server built in, so phones get an address by themselves. A small DNS server answers
// every name with 192.168.4.1 and the web server redirects unknown pages there, so phones show
// the heater page as a sign-in page ("captive portal").
//  - The board keeps retrying the saved network, every kRetryMs, but not while a phone is
//    connected to its own network: each retry scans the channels, which drops those phones.
//  - The fallback network goes off once the saved network has been connected for kApOffAfterMs
//    and nobody is connected to the fallback network.
//  - Splunk, NTP and Gitea need the home network; without them the board keeps working (the
//    heater link, schedules once the clock has been set, the web page over the fallback network).
//
// Choosing a network: the page scans, then tries the new name and password. They're saved to
// flash (NVS cfg "ssid"/"pass") only if the board connects within kTestMs; otherwise it goes back
// to the old ones. The password is never sent back to the page or logged. A dev build made with
// home_config.h puts its own Wi-Fi back at every boot (config.h); release builds keep the choice.
#pragma once

#include <DNSServer.h>
#include <Preferences.h>
#include <WiFi.h>

namespace net {

constexpr uint32_t kApAfterMs = 60000, kApOffAfterMs = 30000, kRetryMs = 60000, kTestMs = 30000;
const IPAddress kApIp(192, 168, 4, 1), kApMask(255, 255, 255, 0);

DNSServer dns;
bool apOn = false, testing = false;
String apPass, lastResult = "", testSsid, testPass, oldSsid, oldPass;
uint32_t downSinceMs = 0, upSinceMs = 0, lastRetryMs = 0, lastApClientMs = 0, testStartMs = 0;
int scanState = 0;  // 0 none, 1 running, 2 done

bool staUp() { return WiFi.status() == WL_CONNECTED; }
int apClients() { return apOn ? WiFi.softAPgetStationNum() : 0; }

void loadApPass() {
  Preferences p;
  p.begin("cfg", true);
  apPass = p.getString("appass", "");
  p.end();
}

void startAp() {
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAPConfig(kApIp, kApIp, kApMask);
  bool ok = WiFi.softAP(hec::host, apPass.length() ? apPass.c_str() : nullptr);
  dns.setErrorReplyCode(DNSReplyCode::NoError);
  dns.start(53, "*", kApIp);
  apOn = ok;
  WiFi.setAutoReconnect(false);  // we pace the retries ourselves while the AP is up
  lastApClientMs = lastRetryMs = millis();
  if (ok)
    elog::add('w', "home Wi-Fi not available: fallback network \"%s\" on (%s), page at http://192.168.4.1/", hec::host,
              apPass.length() ? "password set" : "open");
  else
    elog::add('w', "fallback network failed to start");
}

void stopAp() {
  dns.stop();
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  apOn = false;
  elog::add('i', "fallback network off: back on \"%s\"", cfg::ssid.c_str());
}

void begin() {
  loadApPass();
  downSinceMs = millis();
}

// Try a new network: called from the web page. Saved only once it connects.
String tryNetwork(const String& ssid, const String& pass) {
  if (!ssid.length() || ssid.length() > 32) return "network name must be 1 to 32 characters";
  if (pass.length() && (pass.length() < 8 || pass.length() > 63)) return "password must be 8 to 63 characters, or empty";
  if (testing) return "already trying a network";
  oldSsid = cfg::ssid;
  oldPass = cfg::pass;
  testSsid = ssid;
  testPass = pass;
  testing = true;
  testStartMs = millis();
  lastResult = "trying \"" + ssid + "\"...";
  elog::add('i', "Wi-Fi: trying \"%s\"", ssid.c_str());
  WiFi.disconnect(false, false);
  WiFi.begin(ssid.c_str(), pass.c_str());
  return "";
}

String setApPass(const String& pass) {
  if (pass.length() && (pass.length() < 8 || pass.length() > 63)) return "AP password must be 8 to 63 characters, or empty for an open network";
  Preferences p;
  p.begin("cfg", false);
  p.putString("appass", pass);
  p.end();
  apPass = pass;
  elog::add('i', "fallback network: %s", pass.length() ? "password set" : "open (no password)");
  if (apOn) {  // restart it with the new setting
    WiFi.softAPdisconnect(false);
    WiFi.softAP(hec::host, apPass.length() ? apPass.c_str() : nullptr);
  }
  return "";
}

void startScan() {
  if (scanState == 1) return;
  WiFi.scanDelete();
  WiFi.scanNetworks(true, false);
  scanState = 1;
}

// Scan results as JSON: {"state":"running"|"done","nets":[{"ssid":..,"rssi":..,"open":..}]}
String scanJson() {
  if (scanState == 1) {
    int n = WiFi.scanComplete();
    if (n == WIFI_SCAN_RUNNING) return "{\"state\":\"running\",\"nets\":[]}";
    scanState = 2;
  }
  String j = "{\"state\":\"" + String(scanState == 2 ? "done" : "none") + "\",\"nets\":[";
  int n = WiFi.scanComplete();
  bool first = true;
  for (int i = 0; i < n && i < 30; i++) {
    String ssid = WiFi.SSID(i);
    if (!ssid.length()) continue;
    bool dup = false;  // the same name on several access points: list it once (strongest first)
    for (int k = 0; k < i; k++)
      if (WiFi.SSID(k) == ssid) dup = true;
    if (dup) continue;
    String esc;
    for (char ch : ssid) {
      if (ch == '"' || ch == '\\') esc += '\\';
      if ((uint8_t)ch >= 0x20) esc += ch;
    }
    if (!first) j += ",";
    first = false;
    j += "{\"ssid\":\"" + esc + "\",\"rssi\":" + String(WiFi.RSSI(i)) + ",\"open\":" +
         (WiFi.encryptionType(i) == WIFI_AUTH_OPEN ? "true" : "false") + "}";
  }
  return j + "]}";
}

// For a JSON string: quotes and backslashes escaped, control characters dropped.
String jsonEsc(const String& in) {
  String esc;
  for (char ch : in) {
    if (ch == '"' || ch == '\\') esc += '\\';
    if ((uint8_t)ch >= 0x20) esc += ch;
  }
  return esc;
}

String statusFields() {
  String j = "\"wifi\":{\"ssid\":\"" + jsonEsc(cfg::ssid) + "\",\"sta\":";
  j += staUp() ? "true" : "false";
  j += ",\"ip\":\"" + (staUp() ? WiFi.localIP().toString() : String("")) + "\",\"rssi\":" + String(staUp() ? WiFi.RSSI() : 0);
  j += ",\"ap\":";
  j += apOn ? "true" : "false";
  j += ",\"ap_name\":\"" + String(hec::host) + "\",\"ap_clients\":" + String(apClients()) + ",\"ap_open\":";
  j += apPass.length() ? "false" : "true";
  j += ",\"testing\":";
  j += testing ? "true" : "false";
  j += ",\"result\":\"" + jsonEsc(lastResult) + "\"}";  // it quotes the network name: escape it
  return j;
}

void loop() {
  uint32_t now = millis();
  if (apOn) dns.processNextRequest();
  bool up = staUp();

  if (testing) {
    if (up && WiFi.SSID() == testSsid) {
      Preferences p;
      p.begin("cfg", false);
      p.putString("ssid", testSsid);
      p.putString("pass", testPass);
      p.end();
      cfg::ssid = testSsid;
      cfg::pass = testPass;
      testing = false;
      lastResult = "connected to \"" + testSsid + "\" and saved";
      elog::add('i', "Wi-Fi: connected to \"%s\", saved", testSsid.c_str());
      testPass = oldPass = "";
    } else if (now - testStartMs > kTestMs) {
      testing = false;
      lastResult = "couldn't connect to \"" + testSsid + "\": kept \"" + oldSsid + "\"";
      elog::add('w', "Wi-Fi: couldn't connect to \"%s\" in %lu s, back to \"%s\"", testSsid.c_str(), kTestMs / 1000,
                oldSsid.c_str());
      testPass = oldPass = "";
      WiFi.disconnect(false, false);
      if (cfg::ssid.length()) WiFi.begin(cfg::ssid.c_str(), cfg::pass.c_str());
    }
    return;
  }

  if (up) {
    if (!upSinceMs) upSinceMs = now;
    downSinceMs = 0;
  } else {
    upSinceMs = 0;
    if (!downSinceMs) downSinceMs = now;
  }

  if (!apOn && !up && now - downSinceMs >= kApAfterMs) startAp();
  if (!apOn) return;

  if (apClients() > 0) lastApClientMs = now;
  if (up && now - upSinceMs >= kApOffAfterMs && now - lastApClientMs >= kApOffAfterMs) {
    stopAp();
    return;
  }
  // Retry the saved network, but not while someone is using the fallback network.
  if (!up && cfg::ssid.length() && now - lastApClientMs >= kRetryMs && now - lastRetryMs >= kRetryMs) {
    lastRetryMs = now;
    WiFi.begin(cfg::ssid.c_str(), cfg::pass.c_str());
  }
}

// "Try the home network now" from the page (it may drop phones on the fallback network briefly).
void retryNow() {
  lastRetryMs = millis();
  if (cfg::ssid.length()) WiFi.begin(cfg::ssid.c_str(), cfg::pass.c_str());
}

}  // namespace net
