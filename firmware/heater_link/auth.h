// Optional password for the controls on the web page (from v11). Off by default.
//
// When on, every request that changes something (start, stop, target, schedules, settings,
// Wi-Fi, updates, restart) needs one of:
//  - a login session: the password on the page gives a random session token in a cookie
//    (HttpOnly, SameSite=Strict), valid until 15 minutes after the last control used;
//  - a device on the allowlist (its IP address), e.g. a wall tablet with a reserved address.
// Reading (status, history, log) needs nothing. The heater's own display and key fob, schedules
// already set, and the USB serial keys are not affected.
//
// The password is stored as PBKDF2-HMAC-SHA256 with a random salt (NVS namespace "auth"), never
// in clear. Wrong passwords: after 5 in a row, logins wait 30 s, doubling to 15 min.
// Forgotten password: hold the board's BOOT button 5 s, or key P on USB serial: the lock goes off.
//
// Not encryption: the page is plain HTTP, so the password crosses the network readably. Fine for
// keeping guests on the home network from playing with it; on the internet, put HTTPS in front
// (a reverse proxy) or use a VPN. Behind a proxy every request comes from the proxy's address,
// so never put the proxy on the allowlist.
#pragma once

#include <PBKDF2_HMACBuilder.h>
#include <Preferences.h>
#include <SHA2Builder.h>
#include <WebServer.h>
#include <esp_random.h>

namespace auth {

constexpr uint32_t kSessionMs = 15UL * 60 * 1000;
constexpr int kMaxSessions = 4, kMaxAllow = 4;
constexpr uint32_t kIterations = 2000;
constexpr int kFreeTries = 5;

bool on = false;
uint8_t salt[16], hash[32];
IPAddress allow[kMaxAllow];
int allowCount = 0;
struct Session {
  char tok[33];
  uint32_t lastMs;
  bool used;
} sessions[kMaxSessions];
int fails = 0;
uint32_t waitUntil = 0;

void derive(const String& pw, const uint8_t* s, uint8_t* out) {
  SHA256Builder sha;
  PBKDF2_HMACBuilder kdf(&sha);
  kdf.begin();
  kdf.setPassword(pw);
  kdf.setSalt(s, 16);
  kdf.setIterations(kIterations);
  kdf.calculate();
  kdf.getBytes(out);
}

bool sameBytes(const uint8_t* a, const uint8_t* b, size_t n) {  // constant time
  uint8_t d = 0;
  for (size_t i = 0; i < n; i++) d |= a[i] ^ b[i];
  return d == 0;
}

String allowText() {
  String s;
  for (int i = 0; i < allowCount; i++) s += (i ? "," : "") + allow[i].toString();
  return s;
}

void save() {
  Preferences p;
  p.begin("auth", false);
  p.putBool("on", on);
  p.putBytes("salt", salt, sizeof salt);
  p.putBytes("hash", hash, sizeof hash);
  p.putString("allow", allowText());
  p.end();
}

void clearSessions() {
  for (auto& s : sessions) s.used = false;
}

void load() {
  Preferences p;
  if (!p.begin("auth", true)) return;  // never set: off
  on = p.getBool("on", false);
  p.getBytes("salt", salt, sizeof salt);
  p.getBytes("hash", hash, sizeof hash);
  String a = p.getString("allow", "");
  p.end();
  allowCount = 0;
  int from = 0;
  while (from < (int)a.length() && allowCount < kMaxAllow) {
    int comma = a.indexOf(',', from);
    if (comma < 0) comma = a.length();
    IPAddress ip;
    if (ip.fromString(a.substring(from, comma))) allow[allowCount++] = ip;
    from = comma + 1;
  }
  Serial.printf("-- controls password: %s%s\n", on ? "on" : "off",
                allowCount ? (", allowlist " + allowText()).c_str() : "");
}

void note(char kind, const char* event, const String& detail) {
  elog::add(kind, "controls lock: %s%s%s", event, detail.length() ? ": " : "", detail.c_str());
  char b[200];
  snprintf(b, sizeof b, "\"kind\":\"auth\",\"event\":\"%s\",\"detail\":\"%s\"", event, detail.c_str());
  hec::push(hec::envelope("diesel_heater:command", String(b)));
}

// ---- sessions ----

String newSession() {
  int pick = 0;
  for (int i = 0; i < kMaxSessions; i++) {
    if (!sessions[i].used) {
      pick = i;
      break;
    }
    if (sessions[i].lastMs < sessions[pick].lastMs) pick = i;  // else replace the oldest
  }
  uint8_t r[16];
  esp_fill_random(r, sizeof r);
  for (int i = 0; i < 16; i++) sprintf(sessions[pick].tok + i * 2, "%02x", r[i]);
  sessions[pick].lastMs = millis();
  sessions[pick].used = true;
  return String(sessions[pick].tok);
}

String cookieToken(WebServer& s) {
  String c = s.header("Cookie");
  int at = c.indexOf("hs=");
  if (at < 0 || (at > 0 && c[at - 1] != ' ' && c[at - 1] != ';')) return "";
  return c.substring(at + 3, at + 3 + 32);
}

int findSession(const String& tok) {
  if (tok.length() != 32) return -1;
  for (int i = 0; i < kMaxSessions; i++) {
    Session& s = sessions[i];
    if (!s.used) continue;
    if (millis() - s.lastMs >= kSessionMs) {
      s.used = false;  // timed out
      continue;
    }
    if (sameBytes((const uint8_t*)s.tok, (const uint8_t*)tok.c_str(), 32)) return i;
  }
  return -1;
}

bool allowlisted(const IPAddress& ip) {
  for (int i = 0; i < allowCount; i++)
    if (allow[i] == ip) return true;
  return false;
}

// Why this request may use the controls: "off" (no password), "allowlist", "session", or "" (no).
// touch: a control was used, so the session's 15 minutes start again.
const char* why(WebServer& s, bool touch, uint32_t* leftS = nullptr) {
  if (!on) return "off";
  if (allowlisted(s.client().remoteIP())) return "allowlist";
  int i = findSession(cookieToken(s));
  if (i < 0) return "";
  if (touch) sessions[i].lastMs = millis();
  if (leftS) *leftS = (kSessionMs - (millis() - sessions[i].lastMs)) / 1000;
  return "session";
}

// ---- password ----

// Checks pw, with the wait after repeated wrong ones. Returns an error, or "" if right.
String check(const String& pw, const IPAddress& from) {
  if (waitUntil && (int32_t)(waitUntil - millis()) > 0)
    return String("too many wrong passwords: try again in ") + ((waitUntil - millis()) / 1000 + 1) + " s";
  uint8_t h[32];
  derive(pw, salt, h);
  if (sameBytes(h, hash, sizeof h)) {
    fails = 0;
    waitUntil = 0;
    return "";
  }
  fails++;
  if (fails >= kFreeTries) {
    uint32_t w = 30000UL << (fails - kFreeTries < 5 ? fails - kFreeTries : 5);
    if (w > 15UL * 60 * 1000) w = 15UL * 60 * 1000;
    waitUntil = millis() + w;
  }
  note('w', "wrong password", "from " + from.toString() + " (" + fails + " in a row)");
  return "wrong password";
}

String validNew(const String& pw) {
  if (pw.length() < 6 || pw.length() > 64) return "password must be 6 to 64 characters";
  return "";
}

void setPassword(const String& pw) {
  esp_fill_random(salt, sizeof salt);
  derive(pw, salt, hash);
}

// Log in: returns an error, or "" with tokOut set.
String login(const String& pw, const IPAddress& from, String& tokOut) {
  if (!on) return "the controls aren't locked";
  String err = check(pw, from);
  if (err.length()) return err;
  tokOut = newSession();
  note('i', "logged in", "from " + from.toString());
  return "";
}

void logout(WebServer& s) {
  int i = findSession(cookieToken(s));
  if (i >= 0) sessions[i].used = false;
}

// Turn the lock on (from off), with a new password. Returns an error, or "".
String enable(const String& pw, const IPAddress& from) {
  if (on) return "already on";
  String err = validNew(pw);
  if (err.length()) return err;
  setPassword(pw);
  on = true;
  clearSessions();
  fails = 0;
  waitUntil = 0;
  save();
  note('i', "turned on", "from " + from.toString());
  return "";
}

String change(const String& cur, const String& pw, const IPAddress& from) {
  if (!on) return "the lock is off";
  String err = check(cur, from);
  if (err.length()) return err == "wrong password" ? String("current password is wrong") : err;
  err = validNew(pw);
  if (err.length()) return err;
  setPassword(pw);
  clearSessions();  // every other device logs in again
  save();
  note('i', "password changed", "from " + from.toString());
  return "";
}

String disable(const String& cur, const IPAddress& from) {
  if (!on) return "already off";
  String err = check(cur, from);
  if (err.length()) return err == "wrong password" ? String("current password is wrong") : err;
  on = false;
  clearSessions();
  save();
  note('i', "turned off", "from " + from.toString());
  return "";
}

// The forgotten-password way out (BOOT button, USB serial key).
void reset(const char* how) {
  if (!on) return;
  on = false;
  clearSessions();
  fails = 0;
  waitUntil = 0;
  save();
  note('w', "turned off", how);
}

String allowAdd(const String& ipText) {
  IPAddress ip;
  if (!ip.fromString(ipText) || ip == IPAddress(0, 0, 0, 0)) return "not an IP address";
  if (allowlisted(ip)) return "";
  if (allowCount >= kMaxAllow) return String("the allowlist holds ") + kMaxAllow + " devices";
  allow[allowCount++] = ip;
  save();
  note('i', "allowlist", "added " + ip.toString());
  return "";
}

String allowRemove(const String& ipText) {
  IPAddress ip;
  if (!ip.fromString(ipText)) return "not an IP address";
  for (int i = 0; i < allowCount; i++) {
    if (allow[i] != ip) continue;
    for (int k = i; k < allowCount - 1; k++) allow[k] = allow[k + 1];
    allowCount--;
    save();
    note('i', "allowlist", "removed " + ip.toString());
    return "";
  }
  return "not on the allowlist";
}

// For /api/status: what this client may do (the allowlist only for those who may control).
String statusFields(WebServer& s) {
  uint32_t left = 0;
  const char* w = why(s, false, &left);
  bool ok = w[0] != 0;
  String j = String("\"auth\":{\"on\":") + (on ? "true" : "false") + ",\"ok\":" + (ok ? "true" : "false") +
             ",\"why\":\"" + w + "\",\"left\":" + left + ",\"ip\":\"" + s.client().remoteIP().toString() + "\"";
  uint32_t wait = waitUntil && (int32_t)(waitUntil - millis()) > 0 ? (waitUntil - millis()) / 1000 + 1 : 0;
  j += ",\"wait\":" + String(wait) + ",\"allow\":[";
  if (ok)
    for (int i = 0; i < allowCount; i++) j += String(i ? "," : "") + "\"" + allow[i].toString() + "\"";
  return j + "]}";
}

}  // namespace auth
