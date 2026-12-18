// Scheduled runs, temperature holds (scheduled or on demand) and the run-time limit (logic and
// rules in HeaterProto's schedule_logic.h). A list of up to 8 schedules, plus a shared run limit
// and time zone. The room temperature for holds is the display's own sensor, which it only sends
// in thermostat mode; while holding, the heater is sent the top of the band as its setpoint
// (holdSetpoint, read by mitm.h). Everything, including any
// run in progress, is kept in flash (NVS namespace "sched"), so a reboot or an update mid-run
// still stops the heater on time. Times are local, from NTP plus the time zone set on the web
// page. Without a clock (no Wi-Fi or NTP since boot) no scheduled start happens; the run limit
// works regardless.
// Included from heater_link.ino after requestCommand() and before web.h.
#pragma once

#include <Preferences.h>
#include <esp_timer.h>
#include <schedule_logic.h>
#include <sys/time.h>

namespace sched {

const char* kDefaultTz = "UTC0";  // UTC until set on the page
sch::Scheduler s;
String tz, lastNote = "";
int16_t defTgt = 222;  // the thermostat target the page starts from, 0.1 °C (72 °F)
uint8_t defBand = 11;  // and its range each side (± 2 °F)
Preferences prefs;

// How a schedule is stored in flash (the "list" blob holds `count` of these).
struct __attribute__((packed)) Stored {
  uint8_t enabled, hour, minute, days;
  uint16_t durationMin;
  int64_t armedAt, lastFired;
  uint8_t hold;
  int16_t targetDeci;
  uint8_t bandDeci;
};

int64_t nowEpoch() {
  struct timeval tv;
  gettimeofday(&tv, nullptr);
  return tv.tv_sec;
}
bool clockOk() { return nowEpoch() >= sch::kClockValid; }
int64_t uptimeS() { return esp_timer_get_time() / 1000000; }  // 64-bit: no wrap like millis()

void applyTz() {
  setenv("TZ", tz.c_str(), 1);
  tzset();
}

// POSIX TZ strings only use these characters; anything else is refused.
bool tzLooksValid(const String& t) {
  if (t.length() < 3 || t.length() > 48) return false;
  for (char ch : t)
    if (!isalnum((unsigned char)ch) && !strchr("<>+-,./:", ch)) return false;
  return true;
}

void save() {
  Stored st[sch::kMaxEntries];
  for (int i = 0; i < s.count; i++) {
    const sch::Entry& e = s.list[i];
    st[i] = {(uint8_t)e.enabled, e.hour, e.minute, e.days, e.durationMin, e.armedAt, e.lastFired,
             (uint8_t)e.hold, e.targetDeci, e.bandDeci};
  }
  // An empty list is stored as a one-byte marker: a zero-length blob isn't written, and a missing
  // key would look like a board that has never saved a list.
  if (s.count) prefs.putBytes("list", st, sizeof(Stored) * s.count);
  else prefs.putBytes("list", "", 1);
  prefs.putUShort("cap", s.capMin);
  prefs.putUShort("lvc", lvcDeci);
  prefs.putLong64("rstart", s.runStart);
  prefs.putLong64("rend", s.runEnd);
  prefs.putBool("rsaw", s.sawRunning);
  prefs.putBool("rhold", s.hold);
  prefs.putShort("rtgt", s.holdTarget);
  prefs.putUChar("rband", s.holdBand);
  prefs.putBool("rours", s.ourStop);
  prefs.putString("tz", tz);
  prefs.putShort("dtgt", defTgt);
  prefs.putUChar("dband", defBand);
  s.dirty = false;
}

void load() {
  s.count = 0;
  if (prefs.isKey("list")) {
    Stored st[sch::kMaxEntries];
    size_t n = prefs.getBytesLength("list") / sizeof(Stored);
    if (n > (size_t)sch::kMaxEntries) n = sch::kMaxEntries;
    if (n) prefs.getBytes("list", st, n * sizeof(Stored));
    for (size_t i = 0; i < n; i++) {
      sch::Entry& e = s.list[s.count++];
      e.enabled = st[i].enabled;
      e.hour = st[i].hour;
      e.minute = st[i].minute;
      e.days = st[i].days;
      e.durationMin = st[i].durationMin;
      e.armedAt = st[i].armedAt;
      e.lastFired = st[i].lastFired;
      e.hold = st[i].hold;
      e.targetDeci = st[i].targetDeci;
      e.bandDeci = st[i].bandDeci;
    }
  } else if (prefs.isKey("h")) {  // v4 kept a single schedule in separate keys: make it the first entry
    sch::Entry& e = s.list[s.count++];
    e.enabled = prefs.getBool("en", false);
    e.hour = prefs.getUChar("h", 6);
    e.minute = prefs.getUChar("m", 0);
    e.durationMin = prefs.getUShort("dur", 60);
    e.days = prefs.getUChar("days", 0x7F);
    e.armedAt = prefs.getLong64("armed", 0);
    e.lastFired = prefs.getLong64("fired", 0);
    for (const char* k : {"en", "h", "m", "dur", "days", "armed", "fired"}) prefs.remove(k);
    s.dirty = true;  // written in the new form below
  }
  s.capMin = prefs.getUShort("cap", 240);
  lvcDeci = prefs.getUShort("lvc", 115);
  s.runStart = prefs.getLong64("rstart", 0);
  s.runEnd = prefs.getLong64("rend", 0);
  s.sawRunning = prefs.getBool("rsaw", false);
  s.hold = prefs.getBool("rhold", false);
  s.holdTarget = prefs.getShort("rtgt", 220);
  s.holdBand = prefs.getUChar("rband", 28);
  s.ourStop = prefs.getBool("rours", false);  // mid-hold reboot: whether we had stopped it
  tz = prefs.getString("tz", kDefaultTz);
  defTgt = prefs.getShort("dtgt", 222);   // 72 °F
  defBand = prefs.getUChar("dband", 11);  // ± 2 °F
  if (!tzLooksValid(tz)) tz = kDefaultTz;
}

String fmtLocal(int64_t e, const char* fmt) {
  time_t t = (time_t)e;
  struct tm lt;
  localtime_r(&t, &lt);
  char b[32];
  strftime(b, sizeof b, fmt, &lt);
  return String(b);
}

void note(const char* event, int idx = -1) {
  lastNote = (clockOk() ? fmtLocal(nowEpoch(), "%a %H:%M ") : String("")) + event;
  bool bad = strstr(event, "missed") || strstr(event, "not confirmed") || strstr(event, "giving up");
  elog::add(bad ? 'w' : 'i', "schedule: %s", event);
  char b[320];
  int n = snprintf(b, sizeof b, "\"kind\":\"schedule\",\"event\":\"%s\",\"schedules\":%d,\"run_limit_min\":%u,\"state\":%d",
                   event, s.count, s.capMin, haveHtr ? lastHtr[2] : -1);
  if (idx >= 0 && idx < s.count && n > 0 && n < (int)sizeof b) {
    const sch::Entry& e = s.list[idx];
    snprintf(b + n, sizeof b - n, ",\"entry\":%d,\"enabled\":%s,\"start\":\"%02u:%02u\",\"duration_min\":%u,\"days\":%u",
             idx + 1, e.enabled ? "true" : "false", e.hour, e.minute, e.durationMin, e.days);
  }
  hec::push(hec::envelope("diesel_heater:command", String(b)));
}

void begin() {
  prefs.begin("sched", false);
  load();
  if (s.dirty) save();
  applyTz();  // after hec::begin(): configTime() there resets TZ to UTC
  Serial.printf("-- schedule: %d schedule(s), run limit %u min, TZ %s%s\n", s.count, s.capMin, tz.c_str(),
                s.runActive() ? ", a scheduled run is in progress" : "");
}

// A scheduled start in the next 10 minutes (or a scheduled run in progress): updates wait.
bool busySoon() {
  if (s.runActive()) return true;
  if (!clockOk()) return false;
  int64_t now = nowEpoch(), occ, next = s.nextStart(now);
  return s.dueEntry(now, &occ) >= 0 || (next && next - now < 600);
}

// The room temperature from the display's own sensor, or NAN. It's only sent in thermostat mode
// (fixed-power mode sends 0), from a recent display frame, and must look like a room temperature.
float roomC() {
  if (!haveDisplay || millis() - displayFrameMs > 5000 || displayFrame[13] != 0x32) return NAN;
  int r = (int8_t)displayFrame[3];
  return r >= -20 && r <= 50 ? (float)r : NAN;
}

void loop() {
  static uint32_t lastTickMs = 0;
  uint32_t ms = millis();
  if (ms - lastTickMs < 1000) return;
  lastTickMs = ms;
  int64_t now = nowEpoch();
  int state = haveHtr && ms - lastHtrMs <= 3000 ? lastHtr[2] : -1;
  sch::Decision d = s.step(now, uptimeS(), state, roomC());
  if (d.event) note(d.event);
  if (d.act == sch::Act::Start) {
    int idx = s.pendingIdx;
    bool restart = s.pendingRestart;
    if (requestCommand(Cmd::Start, restart ? (s.hold ? "thermostat" : "on demand") : "schedule")) {
      s.startAccepted(now);
      if (!restart) note("scheduled start sent", idx);
    } else {
      s.startRefused(now, lastRefusalBattery ? 300 : sch::kRetryS);  // the refusal itself is logged
    }
  } else if (d.act == sch::Act::Stop) {
    requestCommand(Cmd::Stop, s.stopReason);
  }
  holdSetpoint = s.setpointC();
  if (s.dirty) save();
}

String jsonStr(const String& v) { return "\"" + v + "\""; }

// Status for the web page: the list, shared settings, board time, what happens next.
String statusFields() {
  int64_t now = nowEpoch();
  bool clock = clockOk();
  String j = "\"sched\":{\"lvc\":" + String(lvcDeci) + ",\"cap\":" + String(s.capMin) + ",\"tz\":" + jsonStr(tz) + ",\"max\":" + String(sch::kMaxEntries);
  j += ",\"clock\":";
  j += clock ? "true" : "false";
  j += ",\"now\":" + jsonStr(clock ? fmtLocal(now, "%a %H:%M") : String(""));
  int nextIdx = -1;
  int64_t next = clock ? s.nextStart(now, &nextIdx) : 0;
  j += ",\"next\":" + jsonStr(next ? fmtLocal(next, "%a %d %b %H:%M") : String(""));
  j += ",\"next_dur\":" + String(next && nextIdx >= 0 ? s.list[nextIdx].durationMin : 0);
  j += ",\"run_end\":" + jsonStr(s.runActive() && clock ? fmtLocal(s.runEnd, "%H:%M") : String(""));
  int64_t capAt = s.capStopAtUp();
  String limitAt;
  if (capAt >= 0) {
    int64_t left = capAt - uptimeS();
    limitAt = clock ? fmtLocal(now + left, "%H:%M") : String("in ") + (long)(left / 60) + " min";
  }
  j += ",\"limit_at\":" + jsonStr(limitAt);
  float r = roomC();
  j += ",\"room\":" + (isnan(r) ? String("null") : String((int)r));
  j += ",\"hold\":";
  j += s.runActive() && s.hold ? "true" : "false";
  j += ",\"tgt\":" + String(s.holdTarget) + ",\"band\":" + String(s.holdBand);
  j += ",\"dtgt\":" + String(defTgt) + ",\"dband\":" + String(defBand);
  j += ",\"heating\":";
  j += s.runActive() && s.hold && !s.ourStop ? "true" : "false";
  j += ",\"note\":" + jsonStr(lastNote) + ",\"list\":[";
  for (int i = 0; i < s.count; i++) {
    const sch::Entry& e = s.list[i];
    int64_t n = clock && e.enabled ? sch::nextOccurrence(e, now) : 0;
    if (i) j += ",";
    j += "{\"en\":";
    j += e.enabled ? "true" : "false";
    j += ",\"h\":" + String(e.hour) + ",\"m\":" + String(e.minute) + ",\"dur\":" + String(e.durationMin) +
         ",\"days\":" + String(e.days) + ",\"hold\":" + (e.hold ? "true" : "false") + ",\"tgt\":" +
         String(e.targetDeci) + ",\"band\":" + String(e.bandDeci) +
         ",\"next\":" + jsonStr(n ? fmtLocal(n, "%a %d %b") : String("")) + "}";
  }
  j += "]}";
  return j;
}

// Add (i = -1) or replace schedule i. Returns an error, or "" if saved.
String putEntry(int i, bool en, int h, int m, int dur, int days, bool hold, int tgt, int band) {
  sch::Entry e;
  e.enabled = en;
  e.hold = hold;
  e.targetDeci = tgt < -32000 ? 0 : tgt;
  e.bandDeci = band < 0 || band > 255 ? 0 : band;
  e.hour = h < 0 ? 255 : h;
  e.minute = m < 0 ? 255 : m;
  e.durationMin = dur < 0 ? 0 : dur;
  e.days = days < 0 || days > 0x7F ? 0xFF : days;
  if (const char* why = sch::validate(e, s.capMin)) return why;
  if (i >= s.count) return "that schedule no longer exists: reload the page";
  int at = s.put(i, e, nowEpoch());
  if (at < 0) return String("the list is full (") + sch::kMaxEntries + " schedules)";
  save();
  note(i < 0 ? "schedule added" : "schedule changed", at);
  return "";
}

String removeEntry(int i) {
  if (!s.remove(i)) return "that schedule no longer exists: reload the page";
  save();
  note("schedule deleted");
  return "";
}

// Hold a temperature from now, on demand. Returns an error, or "" if holding.
String holdNow(int tgt, int band, int dur) {
  uint32_t ms = millis();
  int state = haveHtr && ms - lastHtrMs <= 3000 ? lastHtr[2] : -1;
  const char* why = s.holdNow(nowEpoch(), state, roomC(), tgt < -32000 ? 0 : tgt, band < 0 || band > 255 ? 0 : band,
                              dur < 0 ? 0 : dur);
  if (why) return why;
  holdSetpoint = s.setpointC();
  save();
  char b[96];
  snprintf(b, sizeof b, "hold now: %.1f C +/- %.1f C for %d min", tgt / 10.0, band / 10.0, dur);
  note(b);
  return "";
}

// Run on demand (no thermostat) for dur minutes. Returns an error, or "".
String runNow(int dur) {
  uint32_t ms = millis();
  int state = haveHtr && ms - lastHtrMs <= 3000 ? lastHtr[2] : -1;
  if (const char* why = s.runNow(nowEpoch(), state, dur < 0 ? 0 : dur)) return why;
  holdSetpoint = -1;
  save();
  char b[64];
  snprintf(b, sizeof b, "on demand: run for %d min", dur);
  note(b);
  return "";
}

// The thermostat target (from + and - on the page): kept as the default for the next time, and
// applied to the thermostat session in progress, if any. Returns an error, or "".
String setTarget(int tgt, int band) {
  if (tgt < 50 || tgt > 330) return "target must be 5 to 33 °C (41 to 91 °F)";
  if (band < 10 || band > 60) return "range must be 1 to 6 °C (2 to 11 °F) each side";
  defTgt = tgt;
  defBand = band;
  if (s.adjustHold(tgt, band)) holdSetpoint = s.setpointC();
  save();
  return "";
}

// End the session in progress (hold or scheduled) and stop the heater if it's on.
String endNow() {
  if (!s.runActive()) return "nothing to end";
  s.endSession();
  holdSetpoint = -1;
  save();
  note("session ended from the web page");
  uint32_t ms = millis();
  bool fresh = haveHtr && ms - lastHtrMs <= 3000;
  if (!fresh || sch::active(lastHtr[2])) requestCommand(Cmd::Stop, "web");
  return "";
}

// Shared settings: run limit and time zone.
String putSettings(int cap, const String& newTz, int lvc) {
  if (cap < 0) return "missing run limit";
  if (lvc != 0 && (lvc < 100 || lvc > 130)) return "low-battery cutout must be off or 10.0 to 13.0 V";
  if (const char* why = sch::validateCap(cap)) return why;
  for (int i = 0; i < s.count; i++)
    if (cap && !s.list[i].hold && s.list[i].durationMin > cap) return "a schedule runs longer than that limit: shorten it first";
  if (!tzLooksValid(newTz)) return "bad time zone";
  s.capMin = cap;
  lvcDeci = lvc;
  tz = newTz;
  applyTz();
  save();
  note("run limit, low-battery cutout and time zone saved");
  return "";
}

}  // namespace sched
