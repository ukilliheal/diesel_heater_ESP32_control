// Native test of the schedule and run-limit logic.
//   c++ -std=c++17 -Wall -I ../libraries/HeaterProto/src test_schedule.cpp -o /tmp/t && /tmp/t
#include <stdio.h>
#include <stdlib.h>

#include "schedule_logic.h"

static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

using namespace sch;

// Local epoch for a date and time in the TZ set in main().
static int64_t at(int y, int mo, int d, int h, int mi, int s = 0) {
  struct tm t = {};
  t.tm_year = y - 1900; t.tm_mon = mo - 1; t.tm_mday = d; t.tm_hour = h; t.tm_min = mi; t.tm_sec = s; t.tm_isdst = -1;
  return (int64_t)mktime(&t);
}

static Entry entry(int h, int m, int dur, uint8_t days = 0x7F) {
  Entry e;
  e.enabled = true; e.hour = h; e.minute = m; e.durationMin = dur; e.days = days;
  return e;
}

// Ticks the scheduler second by second, with the heater reduced to: a start makes it run
// (state 5) and a stop makes it stopping (7). Counts starts and stops, and when they happened.
struct Sim {
  Scheduler s;
  int state = 0;
  int starts = 0, stops = 0;
  int64_t lastStartAt = 0, lastStopAt = 0;
  bool refuseStarts = false;
  void run(int64_t from, int64_t to, int64_t upAtFrom = 1000) {
    for (int64_t t = from; t < to; t++) {
      Decision d = s.step(t, upAtFrom + (t - from), state);
      if (d.act == Act::Start) {
        if (refuseStarts) s.startRefused(t);
        else { starts++; lastStartAt = t; s.startAccepted(t); state = 5; }
      } else if (d.act == Act::Stop) {
        stops++;
        lastStopAt = t;
        state = 7;
      }
    }
  }
};

// The heater plus a room: +0.2 °C/min while running, -0.1 °C/min while off. A stop goes to
// state 7, then 0 after 5 min of cooldown.
struct HoldSim {
  Scheduler s;
  int state = 0;
  float room = 18;
  bool noRoom = false;
  int starts = 0, stops = 0, setpointSeen = -1;
  int64_t firstStart = 0, lastStartAt = 0, lastStopAt = 0, stoppedAt = 0, minOffGap = 1 << 30;
  float maxRoomInWindow = -100, minRoomAfterWarm = 100, firstRoomAtStart = -100;
  bool warmed = false;
  void run(int64_t from, int64_t to) {
    for (int64_t t = from; t < to; t++) {
      if (state == 5) room += 0.2f / 60; else room -= 0.1f / 60;
      if (state == 7 && t - stoppedAt >= 300) state = 0;
      Decision d = s.step(t, 100000 + t, state, noRoom ? NAN : room);
      if (s.runActive()) {
        if (room > maxRoomInWindow) maxRoomInWindow = room;
        if (room >= 26.7f) warmed = true;
        if (warmed && room < minRoomAfterWarm) minRoomAfterWarm = room;
        if (s.setpointC() >= 0) setpointSeen = s.setpointC();
      }
      if (d.act == Act::Start && state == 0) {
        if (lastStopAt && t - lastStopAt < minOffGap) minOffGap = t - lastStopAt;
        starts++;
        if (!firstStart) { firstStart = t; firstRoomAtStart = room; }
        lastStartAt = t;
        s.startAccepted(t);
        state = 5;
      } else if (d.act == Act::Stop && state == 5) {
        stops++;
        lastStopAt = stoppedAt = t;
        state = 7;
      }
    }
  }
};

int main() {
  setenv("TZ", "EST5EDT,M3.2.0,M11.1.0", 1);
  tzset();

  CHECK(validate(entry(7, 0, 60), 240) == nullptr, "valid entry");
  CHECK(validate(entry(7, 0, 300), 240) != nullptr, "duration over the run limit is refused");
  CHECK(validate(entry(7, 0, 300), 0) == nullptr, "any duration with no run limit");
  CHECK(validate(entry(24, 0, 60), 240) != nullptr, "hour 24 refused");
  CHECK(validateCap(10) != nullptr && validateCap(0) == nullptr && validateCap(240) == nullptr, "run limit range");

  // Occurrences, including days of the week. 2026-12-14 is a Monday.
  Entry c = entry(7, 0, 60);
  CHECK(lastOccurrence(c, at(2026, 12, 14, 7, 0)) == at(2026, 12, 14, 7, 0), "exactly at start");
  CHECK(lastOccurrence(c, at(2026, 12, 14, 6, 59)) == at(2026, 12, 13, 7, 0), "before start: yesterday's");
  CHECK(nextOccurrence(c, at(2026, 12, 14, 7, 0)) == at(2026, 12, 15, 7, 0), "next after start is tomorrow");
  c.days = 1 << 6;  // Saturdays only
  CHECK(nextOccurrence(c, at(2026, 12, 14, 12, 0)) == at(2026, 12, 19, 7, 0), "next Saturday");
  CHECK(lastOccurrence(c, at(2026, 12, 14, 12, 0)) == at(2026, 12, 12, 7, 0), "last Saturday");

  // Daylight saving: 7:00 local stays 7:00 across the change (2026-03-08 in the US).
  c = entry(7, 0, 60);
  CHECK(nextOccurrence(c, at(2026, 3, 7, 12, 0)) == at(2026, 3, 8, 7, 0), "DST day start");
  CHECK(at(2026, 3, 8, 7, 0) - at(2026, 3, 7, 7, 0) == 23 * 3600, "DST day is 23 h");

  // A full daily run: starts at 07:00, stops at 08:00, once, and again the next day.
  {
    Sim m;
    m.s.put(-1, entry(7, 0, 60), at(2026, 12, 14, 6, 0));
    m.run(at(2026, 12, 14, 6, 55), at(2026, 12, 14, 8, 5));
    CHECK(m.starts == 1 && m.stops == 1, "daily run: starts %d stops %d", m.starts, m.stops);
    CHECK(!m.s.runActive() && m.state == 7, "run over");
    m.state = 0;
    m.run(at(2026, 12, 15, 6, 55), at(2026, 12, 15, 8, 5));
    CHECK(m.starts == 2 && m.stops == 2, "second day: starts %d stops %d", m.starts, m.stops);
    CHECK(m.s.list[0].enabled, "daily stays on");
  }

  // Two schedules in a day: morning and evening, each runs.
  {
    Sim m;
    m.s.put(-1, entry(7, 0, 30), at(2026, 12, 14, 6, 0));
    m.s.put(-1, entry(18, 0, 60), at(2026, 12, 14, 6, 0));
    m.run(at(2026, 12, 14, 6, 55), at(2026, 12, 14, 7, 40));
    m.state = 0;  // cooled down
    m.run(at(2026, 12, 14, 17, 55), at(2026, 12, 14, 19, 10));
    CHECK(m.starts == 2 && m.stops == 2, "two schedules: starts %d stops %d", m.starts, m.stops);
    CHECK(m.lastStopAt >= at(2026, 12, 14, 19, 0) && m.lastStopAt < at(2026, 12, 14, 19, 1), "evening run stops at 19:00");
  }

  // Back to back (07:00 for 1 h, 08:00 for 1 h): one run, 07:00 to 09:00.
  {
    Sim m;
    m.s.put(-1, entry(7, 0, 60), at(2026, 12, 14, 6, 0));
    m.s.put(-1, entry(8, 0, 60), at(2026, 12, 14, 6, 0));
    m.run(at(2026, 12, 14, 6, 55), at(2026, 12, 14, 9, 5));
    CHECK(m.starts == 1 && m.stops == 1, "back to back: starts %d stops %d", m.starts, m.stops);
    CHECK(m.lastStopAt >= at(2026, 12, 14, 9, 0) && m.lastStopAt < at(2026, 12, 14, 9, 1), "stopped at 09:00");
  }

  // Overlapping, the second inside the first (07:00 for 2 h, 07:30 for 30 min): stops at 09:00.
  {
    Sim m;
    m.s.put(-1, entry(7, 0, 120), at(2026, 12, 14, 6, 0));
    m.s.put(-1, entry(7, 30, 30), at(2026, 12, 14, 6, 0));
    m.run(at(2026, 12, 14, 6, 55), at(2026, 12, 14, 9, 5));
    CHECK(m.starts == 1 && m.stops == 1, "inside: starts %d stops %d", m.starts, m.stops);
    CHECK(m.lastStopAt >= at(2026, 12, 14, 9, 0) && m.lastStopAt < at(2026, 12, 14, 9, 1), "inside: stopped at 09:00");
  }

  // Switched-off schedule doesn't run; deleting one leaves the others.
  {
    Sim m;
    Entry off = entry(7, 0, 60);
    off.enabled = false;
    m.s.put(-1, off, at(2026, 12, 14, 6, 0));
    m.s.put(-1, entry(12, 0, 30), at(2026, 12, 14, 6, 0));
    m.run(at(2026, 12, 14, 6, 55), at(2026, 12, 14, 7, 20));
    CHECK(m.starts == 0, "switched off: no start");
    CHECK(m.s.remove(0) && m.s.count == 1 && m.s.list[0].hour == 12, "delete keeps the others");
    m.run(at(2026, 12, 14, 11, 55), at(2026, 12, 14, 12, 40));
    CHECK(m.starts == 1 && m.stops == 1, "remaining schedule runs");
    CHECK(!m.s.remove(5), "delete out of range refused");
  }

  // Editing a schedule mid-run doesn't end the run; deleting it doesn't either.
  {
    Sim m;
    m.s.put(-1, entry(7, 0, 60), at(2026, 12, 14, 6, 0));
    m.run(at(2026, 12, 14, 6, 59), at(2026, 12, 14, 7, 10));
    m.s.put(0, entry(9, 0, 30), at(2026, 12, 14, 7, 10));
    m.run(at(2026, 12, 14, 7, 10), at(2026, 12, 14, 7, 30));
    m.s.remove(0);
    m.run(at(2026, 12, 14, 7, 30), at(2026, 12, 14, 8, 5));
    CHECK(m.starts == 1 && m.stops == 1 && m.lastStopAt >= at(2026, 12, 14, 8, 0), "run kept its end after edit and delete");
  }

  // The list is limited.
  {
    Scheduler s;
    for (int i = 0; i < kMaxEntries; i++) s.put(-1, entry(i, 0, 30), 0);
    CHECK(s.put(-1, entry(23, 0, 30), 0) == -1, "list full");
  }

  // Saved after today's start time: nothing until tomorrow.
  {
    Sim m;
    m.s.put(-1, entry(7, 0, 60), at(2026, 12, 14, 7, 3));
    m.run(at(2026, 12, 14, 7, 3), at(2026, 12, 14, 9, 0));
    CHECK(m.starts == 0, "saved late: no start today");
  }

  // Board comes up 4 minutes late (reboot): still starts. 12 minutes late: doesn't.
  {
    Sim m;
    m.s.put(-1, entry(7, 0, 60), at(2026, 12, 14, 6, 0));
    m.run(at(2026, 12, 14, 7, 4), at(2026, 12, 14, 7, 6));
    CHECK(m.starts == 1, "late by 4 min: started");
    Sim n;
    n.s.put(-1, entry(7, 0, 60), at(2026, 12, 14, 6, 0));
    n.run(at(2026, 12, 14, 7, 12), at(2026, 12, 14, 7, 20));
    CHECK(n.starts == 0, "late by 12 min: not started");
  }

  // One-off: runs once, then switches itself off (stays in the list).
  {
    Sim m;
    m.s.put(-1, entry(7, 0, 30, 0), at(2026, 12, 14, 6, 0));
    m.run(at(2026, 12, 14, 6, 59), at(2026, 12, 14, 7, 40));
    CHECK(m.starts == 1 && m.stops == 1 && !m.s.list[0].enabled && m.s.count == 1, "one-off ran and switched off");
    m.state = 0;
    m.run(at(2026, 12, 15, 6, 59), at(2026, 12, 15, 7, 40));
    CHECK(m.starts == 1, "one-off doesn't repeat");
  }

  // Heater already running at the start time: skipped, and not stopped by the schedule.
  {
    Sim m;
    m.state = 5;
    m.s.capMin = 0;
    m.s.put(-1, entry(7, 0, 60), at(2026, 12, 14, 6, 0));
    m.run(at(2026, 12, 14, 6, 59), at(2026, 12, 14, 8, 30));
    CHECK(m.starts == 0 && m.stops == 0, "running by hand: left alone (starts %d stops %d)", m.starts, m.stops);
  }

  // Stopped by hand mid-run, then restarted by hand: the schedule doesn't stop the manual run.
  {
    Sim m;
    m.s.capMin = 0;
    m.s.put(-1, entry(7, 0, 60), at(2026, 12, 14, 6, 0));
    m.run(at(2026, 12, 14, 6, 59), at(2026, 12, 14, 7, 20));
    m.state = 7;  // stopped by hand
    m.run(at(2026, 12, 14, 7, 20), at(2026, 12, 14, 7, 30));
    CHECK(!m.s.runActive(), "manual stop ends the scheduled run");
    m.state = 5;  // started by hand
    m.run(at(2026, 12, 14, 7, 30), at(2026, 12, 14, 9, 0));
    CHECK(m.stops == 0, "manual restart not stopped (stops %d)", m.stops);
  }

  // Start refused (no fresh report) keeps retrying within the window, then gives up.
  {
    Sim m;
    m.s.put(-1, entry(7, 0, 60), at(2026, 12, 14, 6, 0));
    int64_t t0 = at(2026, 12, 14, 7, 0);
    int tries = 0;
    for (int64_t t = t0; t < t0 + 900; t++) {
      Decision d = m.s.step(t, 1000 + t - t0, 0);
      if (d.act == Act::Start) { tries++; m.s.startRefused(t); }
    }
    CHECK(tries == 40, "retries every 15 s for 10 min: %d", tries);
    CHECK(m.s.list[0].lastFired == t0, "missed start recorded");
  }

  // Reboot mid-run: the persisted end still stops it, even if the board was down at the end time.
  {
    Scheduler s;
    s.put(-1, entry(7, 0, 60), at(2026, 12, 14, 6, 0));
    s.list[0].lastFired = at(2026, 12, 14, 7, 0);
    s.runStart = at(2026, 12, 14, 7, 0);
    s.runEnd = at(2026, 12, 14, 8, 0);
    s.sawRunning = true;
    Decision d = s.step(at(2026, 12, 14, 8, 2), 20, -1);  // stale report after boot
    CHECK(d.act == Act::Stop, "stop sent after reboot even without a fresh report");
    d = s.step(at(2026, 12, 14, 8, 2, 30), 50, 5);
    CHECK(d.act == Act::None, "not repeated within a minute");
    d = s.step(at(2026, 12, 14, 8, 3, 1), 81, 5);
    CHECK(d.act == Act::Stop, "repeated after a minute while still running");
    d = s.step(at(2026, 12, 14, 8, 3, 5), 85, 7);
    CHECK(d.act == Act::None && !s.runActive() && d.event, "ends when the heater stops");
  }

  // No clock: nothing scheduled happens.
  {
    Scheduler s;
    s.put(-1, entry(7, 0, 60), 0);
    Decision d = s.step(1000, 1000, 0);
    CHECK(d.act == Act::None, "no clock, no start");
  }

  // Run limit applies to a manual run, without a clock, and repeats while it keeps running.
  {
    Scheduler s;
    s.capMin = 30;
    int stops = 0;
    for (int64_t up = 0; up < 30 * 60 + 70; up++)
      if (s.step(0, up, 5).act == Act::Stop) stops++;
    CHECK(stops == 2, "run limit: stop at 30 min, again a minute later (%d)", stops);
    Decision d = s.step(0, 30 * 60 + 80, 7);
    CHECK(d.act == Act::None && s.activeSinceUp < 0, "limit resets once stopping");
    Scheduler t;
    t.capMin = 30;
    t.step(0, 0, 5);
    CHECK(t.step(0, 40 * 60, -1).act == Act::None, "no stop on a stale report");
    CHECK(t.step(0, 40 * 60 + 1, 5).act == Act::Stop, "stop on the next fresh report");
  }

  // ---- holding a temperature ----
  {
    Entry h = entry(6, 0, 480, 1 << 1);  // Mondays 06:00 for 8 h
    h.hold = true; h.targetDeci = 267; h.bandDeci = 28;  // 80 °F ± 5 °F
    CHECK(validate(h, 240) == nullptr, "an 8 h hold is allowed with a 4 h run limit");
    Entry bad = h; bad.bandDeci = 5;
    CHECK(validate(bad, 240) != nullptr, "band under 1 °C refused");
    bad = h; bad.targetDeci = 400;
    CHECK(validate(bad, 240) != nullptr, "target 40 °C refused");
  }
  {
    HoldSim m;
    Entry h = entry(6, 0, 480, 1 << 1);
    h.hold = true; h.targetDeci = 267; h.bandDeci = 28;
    m.s.put(-1, h, at(2026, 12, 14, 5, 0));
    m.room = 18;
    m.run(at(2026, 12, 14, 5, 50), at(2026, 12, 14, 15, 0));
    CHECK(m.starts >= 3, "hold cycles: %d starts", m.starts);
    CHECK(m.firstStart >= at(2026, 12, 14, 6, 0) && m.firstStart < at(2026, 12, 14, 6, 1), "first start at 06:00");
    CHECK(m.lastStartAt <= at(2026, 12, 14, 14, 0) - kMinWorthS, "no start in the last 10 min of the window");
    CHECK(m.maxRoomInWindow <= 29.4f + 0.3f, "room stayed under the top (max %.1f)", m.maxRoomInWindow);
    CHECK(m.minRoomAfterWarm >= 23.9f - 0.3f, "room stayed over the bottom once warm (min %.1f)", m.minRoomAfterWarm);
    CHECK(m.minOffGap >= kMinOffS, "off at least 5 min between runs (%lld s)", (long long)m.minOffGap);
    CHECK(m.state == 0 && !m.s.runActive(), "off and over after the window");
    CHECK(m.lastStopAt >= at(2026, 12, 14, 13, 0), "last stop near the window end");
    CHECK(m.setpointSeen == 30, "heater setpoint while holding = top of band rounded up (%d)", m.setpointSeen);
    // Tuesday: not a hold day.
    int before = m.starts;
    m.room = 15;
    m.run(at(2026, 12, 15, 5, 50), at(2026, 12, 15, 7, 0));
    CHECK(m.starts == before, "not on Tuesday");
  }
  {  // Room already warm at the start time: waits, starts once it's below the target.
    HoldSim m;
    Entry h = entry(6, 0, 480, 0x7F);
    h.hold = true; h.targetDeci = 267; h.bandDeci = 28;
    m.s.put(-1, h, at(2026, 12, 14, 5, 0));
    m.room = 28;
    m.run(at(2026, 12, 14, 5, 59), at(2026, 12, 14, 6, 10));
    CHECK(m.starts == 0 && m.s.runActive(), "warm: window open, not started");
    m.run(at(2026, 12, 14, 6, 10), at(2026, 12, 14, 7, 0));
    CHECK(m.starts == 1 && m.firstRoomAtStart < 26.7f, "started below the target (%.1f)", m.firstRoomAtStart);
  }
  {  // A plain schedule comes due while a hold has the heater off: it starts the heater and runs to its end.
    HoldSim m;
    Entry h = entry(6, 0, 120, 0x7F);
    h.hold = true; h.targetDeci = 150; h.bandDeci = 10;  // 15 °C: the room (28, cooling) stays above it
    m.s.put(-1, h, at(2026, 12, 14, 5, 0));
    m.s.put(-1, entry(7, 30, 120, 0x7F), at(2026, 12, 14, 5, 0));  // plain, 07:30 to 09:30
    m.room = 28;  // warm: the hold waits with the heater off
    m.run(at(2026, 12, 14, 5, 59), at(2026, 12, 14, 7, 29));
    CHECK(m.starts == 0 && m.s.runActive() && m.s.hold, "hold waiting, heater off (starts %d)", m.starts);
    m.run(at(2026, 12, 14, 7, 29), at(2026, 12, 14, 7, 32));
    CHECK(m.starts == 1 && m.state == 5 && m.s.runActive() && !m.s.hold, "plain schedule started it (starts %d)", m.starts);
    m.run(at(2026, 12, 14, 7, 32), at(2026, 12, 14, 10, 0));
    CHECK(m.stops == 1 && m.lastStopAt >= at(2026, 12, 14, 9, 30) && m.lastStopAt < at(2026, 12, 14, 9, 31),
          "ran to the plain schedule's end (stops %d)", m.stops);
    CHECK(!m.s.runActive(), "session over");
  }
  {  // On demand: start now, run 2 h, stop. Refused over the run limit.
    Sim m;
    m.s.capMin = 240;
    CHECK(m.s.runNow(at(2026, 12, 14, 10, 0), 0, 300) != nullptr, "on demand longer than the run limit refused");
    CHECK(m.s.runNow(at(2026, 12, 14, 10, 0), 0, 120) == nullptr, "on demand 2 h accepted");
    m.run(at(2026, 12, 14, 10, 0), at(2026, 12, 14, 13, 0));
    CHECK(m.starts == 1 && m.stops == 1, "on demand: starts %d stops %d", m.starts, m.stops);
    CHECK(m.lastStartAt < at(2026, 12, 14, 10, 0, 5), "on demand starts at once");
    CHECK(m.lastStopAt >= at(2026, 12, 14, 12, 0) && m.lastStopAt < at(2026, 12, 14, 12, 1), "on demand stops after 2 h");
    CHECK(!m.s.runActive(), "on demand over");
  }
  {  // On demand while it's already running: taken over, stopped at the end, no extra start.
    Sim m;
    m.state = 5;
    CHECK(m.s.runNow(at(2026, 12, 14, 10, 0), 5, 60) == nullptr, "on demand over a running heater");
    m.run(at(2026, 12, 14, 10, 0), at(2026, 12, 14, 11, 30));
    CHECK(m.starts == 0 && m.stops == 1, "taken over: starts %d stops %d", m.starts, m.stops);
  }
  {  // Thermostat for 3 days; the target changes mid-session.
    HoldSim m;
    m.room = 18;
    CHECK(m.s.holdNow(at(2026, 12, 14, 10, 0), 0, 18, 222, 11, 3 * 24 * 60 + 1) != nullptr, "over 3 days refused");
    CHECK(m.s.holdNow(at(2026, 12, 14, 10, 0), 0, 18, 222, 11, 3 * 24 * 60) == nullptr, "3 days accepted");
    m.run(at(2026, 12, 14, 10, 0), at(2026, 12, 14, 16, 0));
    CHECK(m.starts >= 2 && m.s.runActive(), "cycling, still on after 6 h (starts %d)", m.starts);
    CHECK(m.maxRoomInWindow <= 23.3f + 1.0f, "72 F +/- 2: room stayed near the top (max %.1f)", m.maxRoomInWindow);
    CHECK(m.s.adjustHold(180, 11), "target changed");
    m.run(at(2026, 12, 14, 16, 0), at(2026, 12, 14, 18, 0));  // cools down to the new range first
    m.maxRoomInWindow = -100;
    m.run(at(2026, 12, 14, 18, 0), at(2026, 12, 14, 22, 0));
    CHECK(m.maxRoomInWindow <= 19.1f + 1.0f, "lower target followed (max %.1f)", m.maxRoomInWindow);
    m.run(at(2026, 12, 14, 22, 0), at(2026, 12, 17, 10, 30));
    CHECK(!m.s.runActive() && m.state != 5, "over after 3 days");
    CHECK(!Scheduler().adjustHold(200, 11), "no session: nothing to adjust");
  }
  {  // Stopped by hand during a hold: the session ends, no restart.
    HoldSim m;
    Entry h = entry(6, 0, 480, 0x7F);
    h.hold = true; h.targetDeci = 267; h.bandDeci = 28;
    m.s.put(-1, h, at(2026, 12, 14, 5, 0));
    m.room = 18;
    m.run(at(2026, 12, 14, 5, 59), at(2026, 12, 14, 6, 30));
    m.state = 7; m.stoppedAt = at(2026, 12, 14, 6, 30);  // by hand
    m.run(at(2026, 12, 14, 6, 30), at(2026, 12, 14, 9, 0));
    CHECK(m.starts == 1 && !m.s.runActive(), "manual stop ends the hold (starts %d)", m.starts);
  }
  {  // No room reading: a scheduled hold starts by time, doesn't restart, stops at the end.
    HoldSim m;
    m.noRoom = true;
    Entry h = entry(6, 0, 60, 0x7F);
    h.hold = true; h.targetDeci = 267; h.bandDeci = 28;
    m.s.put(-1, h, at(2026, 12, 14, 5, 0));
    m.run(at(2026, 12, 14, 5, 59), at(2026, 12, 14, 7, 10));
    CHECK(m.starts == 1 && m.stops == 1 && m.lastStopAt >= at(2026, 12, 14, 7, 0), "no reading: runs the window");
  }
  {  // On demand.
    HoldSim m;
    m.room = 20;
    CHECK(m.s.holdNow(at(2026, 12, 14, 10, 0), 0, NAN, 267, 28, 120) != nullptr, "hold now needs a reading");
    CHECK(m.s.holdNow(1000, 0, 20, 267, 28, 120) != nullptr, "hold now needs a clock");
    CHECK(m.s.holdNow(at(2026, 12, 14, 10, 0), 0, 20, 267, 28, 180) == nullptr, "hold now accepted");
    m.run(at(2026, 12, 14, 10, 0), at(2026, 12, 14, 13, 30));
    CHECK(m.firstStart < at(2026, 12, 14, 10, 0, 5), "started at once");
    CHECK(m.starts >= 2 && m.maxRoomInWindow <= 29.7f, "on-demand hold cycles (%d starts, max %.1f)", m.starts, m.maxRoomInWindow);
    CHECK(!m.s.runActive() && m.state != 5, "ends after 3 h");
  }
  {  // On demand while already running: taken over, stops at the top without waiting 10 min.
    HoldSim m;
    m.room = 29;
    m.state = 5;
    m.s.capMin = 0;
    CHECK(m.s.holdNow(at(2026, 12, 14, 10, 0), 5, 29, 267, 28, 120) == nullptr, "hold now while running");
    m.run(at(2026, 12, 14, 10, 0), at(2026, 12, 14, 10, 10));
    CHECK(m.stops == 1 && m.lastStopAt < at(2026, 12, 14, 10, 5), "taken over and stopped at the top");
    m.s.endSession();
    CHECK(!m.s.runActive() && m.s.setpointC() == -1, "end session");
  }

  printf(fails ? "%d FAILED\n" : "schedule: all passed\n", fails);
  return fails ? 1 : 0;
}
