// Scheduled runs, temperature holds and the run-time limit for heater_link. Plain C++ with no
// Arduino dependencies, so it is unit tested on the Mac (firmware/test/test_schedule.cpp).
//
// There is a list of up to kMaxEntries schedules, each with its own start time, duration, days and
// on/off switch. The run limit and the time zone are shared.
//
// The caller ticks step() about once a second with the wall-clock time (local time comes from the
// TZ environment variable), an uptime in seconds, the heater's run state from a fresh report (-1
// when there's no recent report) and the room temperature (NAN when there's no valid reading).
// step() says what to send; the caller sends it through the same checks as any command and
// reports back with startAccepted() / startRefused().
//
// A schedule's window is its start time plus its duration. While a window is open there is a
// "session". Two kinds:
//
// Plain schedule: start at the start time, stop at the end.
//  - The start fires at the most recent allowed start time, if that is no older than kGraceS (a
//    reboot or slow Wi-Fi around the start time still catches it) and the schedule was saved
//    before it (saving at 07:03 for 07:00 means tomorrow).
//  - The start is sent only if the heater is off. If it's already running (started by hand), the
//    start is skipped, and the schedule doesn't stop a run it didn't start.
//  - If the heater is seen stopping or off during the window (stopped by hand, or a fault), the
//    session is over: nothing more is sent.
//
// Hold schedule ("hold a temperature"): keep the room between target - band and target + band
// during the window, by starting and stopping the heater. The room reading is the display's own
// sensor (only sent in thermostat mode).
//  - At the start time: start if the room is below the target (or there's no reading: then it
//    runs like a plain schedule until a reading appears). If it's already at or above the target,
//    wait.
//  - Stop when the room reaches target + band, once the heater has run kMinRunS since our start
//    (sooner if the room overshoots by kOvershootC).
//  - Restart when the room is down to target - band, the heater is fully off (state 0), it has
//    been off at least kMinOffS, and at least kMinWorthS of the window is left.
//  - No reading: don't start; a run already going carries on (the window end and the run limit
//    still stop it).
//  - The heater stopped by someone else during the window (by hand, a fault): the session ends.
//  - The first start of a session that began by waiting (room already warm, on-demand hold) or
//    after a reboot happens below the target rather than at the bottom of the band.
//  - On demand: holdNow() opens a hold session from now for a chosen time, without a schedule.
//    It needs a room reading. A heater already running is taken over (it may stop as soon as the
//    room reaches the top); one that's off starts on the next tick if the room is below the
//    target. endSession() ends any session (the caller stops the heater).
//  - While holding, setpointC() gives a setpoint for the heater's own thermostat (the top of the
//    band), so it runs hard until we stop it instead of idling at minimum power.
//
// Both kinds:
//  - One session at a time. A schedule that comes due during a session joins it: the window is
//    extended to that schedule's end if that's later, and the session takes that schedule's hold
//    settings.
//  - At the window's end the heater is stopped if it's on. The stop is repeated every minute until
//    a fresh report shows it stopping or off (for up to kStopGiveUpS).
//  - Editing, switching off or deleting a schedule doesn't end a session already in progress.
//  - The run limit applies to every run, however it was started: once the heater has been seen
//    running for capMin minutes without a break, it is stopped. It counts from when this board
//    first saw it running (a reboot restarts the count), and needs no clock. In a hold, a run
//    stopped by the limit can restart when the room is low again.
#pragma once

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

namespace sch {

constexpr int kMaxEntries = 8;
constexpr int64_t kGraceS = 600;        // start up to 10 min late (reboot, Wi-Fi, NTP)
constexpr int64_t kRetryS = 15;         // start refused for a passing reason: try again after this
constexpr int64_t kStartConfirmS = 180; // no sign of the heater running this long after a start: give up
constexpr int64_t kStopEveryS = 60;     // repeat a stop this often until the heater confirms
constexpr int64_t kStopGiveUpS = 900;   // and give up after this (heater unreachable)
// Hold timings (v7: 10/5/10 min, were 20/15/20). The heater's ECU enforces its own minimum off
// time anyway: it only accepts a start once post-glow and cooldown are done (state 0, ~5 min
// after a stop), and we only restart from state 0. A start takes ~6 min to reach full running, so
// a 10-minute minimum run is only ~4 min at full flame: short cycles wear the glow plug and build
// carbon faster, they aren't a safety problem.
constexpr int64_t kMinRunS = 10 * 60;   // hold: run at least this long before stopping on temperature
constexpr int64_t kMinOffS = 5 * 60;    // hold: stay off at least this long before restarting
constexpr int64_t kMinWorthS = 10 * 60; // hold: don't restart with less window than this left
constexpr uint16_t kMaxHoldNowMin = 3 * 24 * 60;  // thermostat from the home screen: up to 3 days
constexpr float kOvershootC = 1.5f;     // hold: this far over the top, stop even before kMinRunS
constexpr int64_t kClockValid = 1700000000;

struct Entry {
  bool enabled = true;
  uint8_t hour = 6, minute = 0;
  uint8_t days = 0x7F;      // bit 0 = Sunday ... bit 6 = Saturday; 0 = once, then switches off
  uint16_t durationMin = 60;
  bool hold = false;        // hold a temperature during the window
  int16_t targetDeci = 220; // hold target, 0.1 °C
  uint8_t bandDeci = 28;    // hold band (each side of the target), 0.1 °C
  int64_t armedAt = 0;      // when it was saved: start times before this don't count
  int64_t lastFired = 0;    // the start time most recently acted on
};

// Checks an entry from the web page against the run limit. Returns an error, or nullptr if fine.
inline const char* validate(const Entry& e, uint16_t capMin) {
  if (e.hour > 23 || e.minute > 59) return "start time out of range";
  if (e.days > 0x7F) return "bad days";
  if (e.hold) {
    if (e.durationMin < 30 || e.durationMin > 1440) return "a hold lasts 30 minutes to 24 hours";
    if (e.targetDeci < 50 || e.targetDeci > 330) return "hold target must be 5 to 33 °C (41 to 91 °F)";
    if (e.bandDeci < 10 || e.bandDeci > 60) return "hold band must be 1 to 6 °C (2 to 11 °F) each side";
    return nullptr;  // longer than the run limit is fine: the limit stops any single run
  }
  if (e.durationMin < 5 || e.durationMin > 720) return "duration must be 5 to 720 minutes";
  if (capMin != 0 && e.durationMin > capMin) return "duration is longer than the run limit";
  return nullptr;
}

inline const char* validateCap(uint16_t capMin) {
  if (capMin != 0 && (capMin < 30 || capMin > 1440)) return "run limit must be off or 30 to 1440 minutes";
  return nullptr;
}

inline bool active(int s) { return s >= 1 && s <= 5; }        // starting or running
inline bool offOrStopping(int s) { return s == 0 || s >= 6; } // s == -1 (unknown) is neither

// Start time `daysOffset` days from now's local date, and whether that day is allowed.
inline int64_t startOnDay(const Entry& c, int64_t now, int daysOffset, bool* allowed) {
  time_t t = (time_t)now;
  struct tm o;
  localtime_r(&t, &o);
  o.tm_mday += daysOffset;
  o.tm_hour = c.hour;
  o.tm_min = c.minute;
  o.tm_sec = 0;
  o.tm_isdst = -1;  // let mktime work out daylight saving for that date
  int64_t e = (int64_t)mktime(&o);  // also normalizes o, so tm_wday is that day's weekday
  *allowed = c.days == 0 || ((c.days >> o.tm_wday) & 1);
  return e;
}

// The most recent allowed start time at or before `now`, or 0 if none in the last week.
inline int64_t lastOccurrence(const Entry& c, int64_t now) {
  for (int d = 0; d >= -8; d--) {
    bool ok;
    int64_t e = startOnDay(c, now, d, &ok);
    if (ok && e <= now) return e;
  }
  return 0;
}

// The next allowed start time after `now`, or 0.
inline int64_t nextOccurrence(const Entry& c, int64_t now) {
  for (int d = 0; d <= 8; d++) {
    bool ok;
    int64_t e = startOnDay(c, now, d, &ok);
    if (ok && e > now) return e;
  }
  return 0;
}

enum class Act : uint8_t { None, Start, Stop };

struct Decision {
  Act act = Act::None;
  const char* event = nullptr;  // something to log (start skipped, run finished...), or nullptr
};

class Scheduler {
 public:
  // Persisted by the caller (save when `dirty` is set), so a reboot mid-session still ends it.
  Entry list[kMaxEntries];
  int count = 0;
  uint16_t capMin = 240;   // run limit for any run; 0 = no limit
  int64_t runStart = 0;    // a session in progress: when it started (0 = none)
  int64_t runEnd = 0;      //   and when its window closes
  bool sawRunning = false; //   the heater has been seen starting or running since our last start
  bool hold = false;       //   it holds a temperature
  int16_t holdTarget = 0;  //   0.1 °C
  uint8_t holdBand = 0;    //   0.1 °C
  bool dirty = false;

  // Not persisted.
  int64_t retryAt = 0, firstStopAt = 0, lastStopAt = 0;
  int pendingIdx = -1;     // a new session's start is pending (entry), or
  bool pendingRestart = false;  // a hold's restart is pending
  int64_t pendingOcc = 0;
  int64_t lastStartAt = 0; // hold: when we last started the heater (0 = not this boot)
  int64_t offSince = 0;    // hold: when we last stopped it on temperature (or decided to wait)
  bool ourStop = false;    // hold: the heater is off because we stopped it (or never started it)
  bool warnedNoRoom = false;
  int64_t activeSinceUp = -1, lastCapStopUp = -1000;  // uptime seconds
  const char* stopReason = "";
  char msg[112];           // formatted event text

  bool runActive() const { return runEnd != 0; }
  float lowC() const { return (holdTarget - holdBand) / 10.0f; }
  float highC() const { return (holdTarget + holdBand) / 10.0f; }

  // The setpoint to give the heater's thermostat while holding (°C), or -1.
  int setpointC() const {
    if (!runActive() || !hold) return -1;
    int s = (int)ceilf(highC());
    return s < 8 ? 8 : s > 35 ? 35 : s;
  }

  // Uptime at which the run limit will stop the current run, or -1.
  int64_t capStopAtUp() const { return capMin && activeSinceUp >= 0 ? activeSinceUp + capMin * 60 : -1; }

  // The start time of entry i if it's due now, else 0.
  int64_t dueAt(int i, int64_t now) const {
    const Entry& e = list[i];
    if (!e.enabled || now < kClockValid) return 0;
    int64_t occ = lastOccurrence(e, now);
    if (!occ || occ <= e.lastFired || occ < e.armedAt || now - occ >= kGraceS) return 0;
    return occ;
  }

  // The entry due now with the earliest start time, or -1.
  int dueEntry(int64_t now, int64_t* occOut) const {
    int best = -1;
    int64_t bestOcc = 0;
    for (int i = 0; i < count; i++) {
      int64_t o = dueAt(i, now);
      if (o && (best < 0 || o < bestOcc)) { best = i; bestOcc = o; }
    }
    *occOut = bestOcc;
    return best;
  }

  // The next start of any switched-on schedule after now (0 if none), and which.
  int64_t nextStart(int64_t now, int* idx = nullptr) const {
    int64_t best = 0;
    for (int i = 0; i < count; i++) {
      if (!list[i].enabled) continue;
      int64_t o = nextOccurrence(list[i], now);
      if (o && (!best || o < best)) { best = o; if (idx) *idx = i; }
    }
    return best;
  }

  // now: epoch seconds (below kClockValid = clock not set). up: uptime seconds. state: heater run
  // state from a fresh report, or -1. roomC: room temperature, NAN if none.
  Decision step(int64_t now, int64_t up, int state, float roomC = NAN) {
    Decision d;
    bool clock = now >= kClockValid;
    bool room = !isnan(roomC);

    // Run limit, for any run.
    if (active(state)) {
      if (activeSinceUp < 0) activeSinceUp = up;
    } else if (offOrStopping(state)) {
      activeSinceUp = -1;
    }
    if (capMin && active(state) && up - activeSinceUp >= (int64_t)capMin * 60 && up - lastCapStopUp >= kStopEveryS) {
      lastCapStopUp = up;
      stopReason = "run limit";
      if (runActive() && hold) {  // a hold may restart it later, when the room is low again
        ourStop = true;
        offSince = now;
        dirty = true;
      }
      d.act = Act::Stop;
      d.event = "run limit reached: stopping";
      return d;
    }

    // A session in progress.
    if (runActive() && clock) {
      if (active(state) && !sawRunning) {
        sawRunning = true;
        dirty = true;
      }
      // Another schedule coming due joins this session (unless we're already ending it).
      int64_t occ;
      int i = firstStopAt ? -1 : dueEntry(now, &occ);
      if (i >= 0) {
        const Entry& e = list[i];
        int64_t end = occ + (int64_t)e.durationMin * 60;
        fired(i, occ);
        bool longer = end > runEnd;
        if (longer) runEnd = end;
        // A plain schedule joining a hold that has the heater off (stopped on temperature): the
        // session becomes a plain run, and plainStep() starts the heater once it's off.
        if (hold && !e.hold && ourStop) retryAt = 0;
        hold = e.hold;
        holdTarget = e.targetDeci;
        holdBand = e.bandDeci;
        d.event = longer ? "a schedule came due during a scheduled session: window extended"
                         : "a schedule came due during a scheduled session that already covers it";
        return d;
      }
      if (now >= runEnd) {
        if (offOrStopping(state)) {
          endRun();
          d.event = firstStopAt ? "scheduled session finished" : "scheduled session over: heater already off";
          return d;
        }
        if (!firstStopAt) firstStopAt = now;
        if (now - firstStopAt >= kStopGiveUpS) {
          endRun();
          d.event = "scheduled stop not confirmed by the heater: giving up";
          return d;
        }
        if (now - lastStopAt >= kStopEveryS) {
          lastStopAt = now;
          stopReason = "schedule";
          d.act = Act::Stop;
          d.event = lastStopAt == firstStopAt ? "scheduled time is up: stopping" : nullptr;
        }
        return d;
      }
      return hold ? holdStep(now, state, roomC, room) : plainStep(now, state);
    }

    // A start we kept retrying that has slipped out of its window.
    if (pendingIdx >= 0 && clock && now - pendingOcc >= kGraceS) {
      if (pendingIdx < count && pendingOcc > list[pendingIdx].lastFired) {
        fired(pendingIdx, pendingOcc);
        d.event = "scheduled start missed: the heater never reported in to start it";
      }
      pendingIdx = -1;
      return d;
    }

    // A start due?
    int64_t occ;
    int i = dueEntry(now, &occ);
    if (i < 0) return d;
    if (state > 0) {  // already on, or stopping or cooling down: not ours to start or stop
      fired(i, occ);
      d.event = "scheduled start skipped: the heater is not off";
      return d;
    }
    const Entry& e = list[i];
    if (e.hold && room && roomC * 10 >= e.targetDeci) {  // warm enough already: open the window, wait
      fired(i, occ);
      openSession(e, now, occ);
      ourStop = true;
      offSince = now - kMinOffS;  // free to start as soon as it's low
      snprintf(msg, sizeof msg, "hold started: room %.0f C is at or above the %.1f C target, waiting", roomC,
               e.targetDeci / 10.0);
      d.event = msg;
      return d;
    }
    if (now < retryAt && pendingIdx == i && pendingOcc == occ) return d;
    pendingIdx = i;
    pendingOcc = occ;
    pendingRestart = false;
    d.act = Act::Start;
    return d;
  }

  // The start from step() was accepted by the command layer.
  void startAccepted(int64_t now) {
    if (pendingRestart) {
      pendingRestart = false;
      retryAt = 0;
      ourStop = false;
      sawRunning = false;
      lastStartAt = now;
      dirty = true;
      return;
    }
    int i = pendingIdx;
    if (i < 0 || i >= count) return;
    Entry e = list[i];
    int64_t occ = pendingOcc;
    fired(i, occ);
    openSession(e, now, occ);
    lastStartAt = now;
  }

  // Hold from now for durMin minutes, on demand. Replaces any session in progress. Returns an
  // error, or nullptr if the hold is on.
  const char* holdNow(int64_t now, int state, float roomC, int16_t targetDeci, uint8_t bandDeci, uint16_t durMin) {
    Entry e;
    e.hold = true;
    e.targetDeci = targetDeci;
    e.bandDeci = bandDeci;
    e.durationMin = durMin > 1440 ? 1440 : durMin;  // validate() checks a schedule's 24 h; on demand may run 3 days
    if (const char* why = validate(e, capMin)) return why;
    if (durMin > kMaxHoldNowMin) return "the thermostat runs up to 3 days";
    e.durationMin = durMin;
    if (now < kClockValid) return "the board has no clock yet";
    if (isnan(roomC)) return "no room reading: put the display in thermostat mode";
    bool was = runActive();
    int64_t keepStart = runStart;
    openSession(e, now, now);
    if (was) runStart = keepStart;
    clearPending();
    if (active(state)) {  // take over a run in progress
      sawRunning = true;
      ourStop = false;
      lastStartAt = now - kMinRunS;
    } else {              // off, stopping or unknown: start when it's off and below the target
      ourStop = true;
      lastStartAt = 0;
      offSince = state == 0 ? now - kMinOffS : now;
    }
    return nullptr;
  }

  // Run the heater from now for durMin minutes, on demand (no thermostat). Replaces any session
  // in progress. A heater already running is taken over; otherwise it's started once it's off.
  const char* runNow(int64_t now, int state, uint16_t durMin) {
    if (durMin < 15 || durMin > 720) return "an on-demand run lasts 15 minutes to 12 hours";
    if (capMin != 0 && durMin > capMin) return "that's longer than the run limit (change it under More, Settings)";
    if (now < kClockValid) return "the board has no clock yet";
    Entry e;
    e.durationMin = durMin;
    openSession(e, now, now);
    clearPending();
    if (active(state)) {
      sawRunning = true;
      ourStop = false;
      lastStartAt = now;
    } else {  // plainStep() starts it once it reports off
      ourStop = true;
      lastStartAt = 0;
    }
    return nullptr;
  }

  // Change the target and band of the thermostat session in progress. false if none.
  bool adjustHold(int16_t targetDeci, uint8_t bandDeci) {
    if (!runActive() || !hold) return false;
    holdTarget = targetDeci;
    holdBand = bandDeci;
    dirty = true;
    return true;
  }

  // Ends any session (on-demand or scheduled). The caller stops the heater if it wants to.
  void endSession() {
    if (runActive()) endRun();
  }

  // Refused for a passing reason (no fresh report, another command busy): try again shortly.
  // `after`: longer for a reason that won't pass quickly (battery low).
  void startRefused(int64_t now, int64_t after = kRetryS) { retryAt = now + after; }

  // Add (i == -1) or replace entry i from the web page. Returns its index, or -1 if the list is
  // full or i is out of range. A session in progress keeps its window and settings.
  int put(int i, Entry e, int64_t now) {
    if (i < 0) {
      if (count >= kMaxEntries) return -1;
      i = count++;
      e.lastFired = 0;
    } else if (i >= count) {
      return -1;
    } else {
      e.lastFired = list[i].lastFired;
    }
    e.armedAt = now;
    list[i] = e;
    clearPending();
    dirty = true;
    return i;
  }

  bool remove(int i) {
    if (i < 0 || i >= count) return false;
    for (int k = i; k < count - 1; k++) list[k] = list[k + 1];
    count--;
    clearPending();
    dirty = true;
    return true;
  }

 private:
  Decision plainStep(int64_t now, int state) {
    Decision d;
    if (ourStop) {  // a hold stopped it, then a plain schedule took over the session: start again
      if (state == 0 && runEnd - now >= kMinWorthS && now >= retryAt) {
        pendingRestart = true;
        pendingIdx = -1;
        d.act = Act::Start;
        if (!retryAt) d.event = "a schedule came due while a hold had the heater off: starting";
      }
      return d;
    }
    if (sawRunning && offOrStopping(state)) {
      endRun();
      d.event = "scheduled run ended early (stopped by hand or by the heater)";
    } else if (!sawRunning && now - (lastStartAt ? lastStartAt : runStart) > kStartConfirmS) {
      endRun();
      d.event = "scheduled start not confirmed by the heater";
    }
    return d;
  }

  Decision holdStep(int64_t now, int state, float roomC, bool room) {
    Decision d;
    // Stopped by someone else (by hand, a fault): the session is over.
    if (sawRunning && offOrStopping(state) && !ourStop) {
      endRun();
      d.event = "hold ended: the heater was stopped by hand or by a fault";
      return d;
    }
    // Our start never took.
    if (!ourStop && !sawRunning && lastStartAt && now - lastStartAt > kStartConfirmS) {
      endRun();
      d.event = "hold ended: start not confirmed by the heater";
      return d;
    }
    if (!room) {
      if (!warnedNoRoom) {
        warnedNoRoom = true;
        d.event = active(state) ? "hold: no room reading (display not in thermostat mode?): running on until the window ends"
                                : "hold: no room reading (display not in thermostat mode?): not starting";
      }
      return d;
    }
    warnedNoRoom = false;
    // Warm enough: stop.
    if (active(state) && roomC >= highC() &&
        (now - lastStartAt >= kMinRunS || roomC >= highC() + kOvershootC) && now - lastStopAt >= kStopEveryS) {
      bool first = !ourStop;
      ourStop = true;
      dirty = true;
      offSince = first ? now : offSince;
      lastStopAt = now;
      stopReason = "hold";
      d.act = Act::Stop;
      if (first) {
        snprintf(msg, sizeof msg, "hold: room %.0f C reached the top of the band (%.1f C): stopping", roomC, highC());
        d.event = msg;
      }
      return d;
    }
    // Cool enough: restart (the first start of a session that began by waiting: below the target).
    bool cool = lastStartAt ? roomC <= lowC() : roomC * 10 < holdTarget;
    if (state == 0 && ourStop && cool && now - offSince >= kMinOffS && runEnd - now >= kMinWorthS && now >= retryAt) {
      pendingRestart = true;
      pendingIdx = -1;
      d.act = Act::Start;
      if (!retryAt) {
        if (lastStartAt)
          snprintf(msg, sizeof msg, "hold: room %.0f C is down to the bottom of the band (%.1f C): starting", roomC, lowC());
        else
          snprintf(msg, sizeof msg, "hold: room %.0f C is below the %.1f C target: starting", roomC, holdTarget / 10.0);
        d.event = msg;
      }
      return d;
    }
    return d;
  }

  void openSession(const Entry& e, int64_t now, int64_t occ) {
    (void)occ;
    runStart = now;
    runEnd = now + (int64_t)e.durationMin * 60;
    hold = e.hold;
    holdTarget = e.targetDeci;
    holdBand = e.bandDeci;
    sawRunning = false;
    ourStop = false;
    warnedNoRoom = false;
    firstStopAt = lastStopAt = 0;
    dirty = true;
  }
  void clearPending() {
    pendingIdx = -1;
    pendingRestart = false;
    pendingOcc = retryAt = 0;
  }
  void fired(int i, int64_t occ) {
    list[i].lastFired = occ;
    if (list[i].days == 0) list[i].enabled = false;  // a one-off
    clearPending();
    dirty = true;
  }
  void endRun() {
    runStart = runEnd = 0;
    sawRunning = false;
    hold = false;
    ourStop = false;
    lastStartAt = offSince = 0;
    firstStopAt = lastStopAt = 0;
    clearPending();
    dirty = true;
  }
};

}  // namespace sch
