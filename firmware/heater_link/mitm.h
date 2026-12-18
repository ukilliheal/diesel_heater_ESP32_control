// Man-in-the-middle mode (LINK_MODE=2): the blue wire is cut and the ESP32 sits between the two
// halves, each through its own level converter channel and UART, both one-wire open drain.
//
//   heater half  -- HV1/LV1 -- GPIO16 (Serial2): the ESP32 is the controller. It sends a frame
//                   every 312 ms, like the display did, and reads the heater's reply.
//   display half -- HV2/LV2 -- GPIO4  (Serial1): the ESP32 is the heater. It answers each display
//                   frame with the heater's latest real reply, but only while that reply is
//                   fresh: if the heater goes quiet, the display stops getting answers and shows
//                   its own communication fault, like it would without the ESP32.
//
// What goes to the heater: the display's latest settings (mode, room temperature, mixture limits,
// voltage, prime...), with these changes:
//   - the command byte: a pending start/stop, from the display's own button (its one-shot A0/05
//     frame becomes a request) or the web page, after the same checks as any command;
//   - the level, when set from the web page: it holds until the display's own level changes
//     (whoever changed it last wins). The display keeps showing its own number meanwhile.
// Before any display frame arrives (boot, display unplugged), it uses the last display frame
// saved in flash, or the one captured on 2026-12-11. The ESP32 keeps the heater talking without
// the display, so the web page still works; if the ESP32 itself stops, the heater times out and
// shuts down with E-08, the same as with a dead display.
#pragma once

#include <Preferences.h>

namespace mitm {

#if CONFIG_IDF_TARGET_ESP32S3
constexpr int kDisplayPin = 5;          // ESP32-S3 Super Mini (GPIO4 is the heater side there)
#else
constexpr int kDisplayPin = 4;          // DevKit V1: D4, right column, 5th from the bottom
#endif
constexpr uint32_t kPollMs = 312;       // the real display's period
constexpr uint32_t kReplyWaitMs = 200;  // heater answers ~45 ms after our frame ends
constexpr uint32_t kDisplayReplyDelayMs = 40;
constexpr uint32_t kFreshMs = 5000;     // heater status older than this is not passed on to the display
// The heater is polled right after we've answered the display, so the two wires are never busy at
// the same moment (on 2026-12-14, overlapping traffic put single-bit errors on the heater side).
constexpr uint32_t kPollAfterDisplayMs = 70;  // our reply to the display is done by ~+52 ms
constexpr uint32_t kDisplayActiveMs = 1000;   // no display frame this long: poll on our own timer

HardwareSerial displayBus(1);
bw::FrameFinder heaterFinder, displayFinder;
Preferences prefs;

uint8_t tmpl[bw::kFrameLen] = {0x76, 0x16, 0x00, 0x00, 0x08, 0x0A, 0x36, 0x05, 0x46, 0x10, 0xCC, 0x78,
                               0x01, 0xCD, 0x08, 0x23, 0x05, 0x00, 0xEB, 0x47, 0x00, 0xC8, 0x00, 0x00};
uint8_t polled[bw::kFrameLen], sentHeaterSide[bw::kFrameLen], sentDisplaySide[bw::kFrameLen];
uint32_t sentHeaterSideMs = 0, sentDisplaySideMs = 0, lastHeaterRxMs = 0, lastDisplayRxMs = 0;
uint32_t nextPollMs = 0, polledMs = 0, displayReplyAtMs = 0, savedMs = 0, syncPollAtMs = 0;
bool saveDue = false;  // a display setting changed and isn't in flash yet
bool syncPollDue = false;
bool awaitingReply = false, polledCarriesCmd = false, displayReplyDue = false;
int levelOverride = -1;  // -1: follow the display
int lastDisplayLevel = -1;
uint32_t displayFrames = 0, displayReplies = 0, displayUnanswered = 0, heaterReplies = 0, heaterTimeouts = 0;
// Diagnostics: frames that shouldn't be on a wire (a sign the blue wire isn't fully cut, or swapped).
uint8_t rawAfterPoll[64];
int rawAfterPollN = 0;
uint32_t rawDumps = 0;
uint32_t heaterSideForeign = 0, displaySideHeaterFrames = 0, heaterSideBytes = 0, displaySideBytes = 0;

void sendOn(HardwareSerial& bus, const uint8_t* f, uint8_t* copy, uint32_t* atMs) {
  memcpy(copy, f, bw::kFrameLen);
  *atMs = millis();
  bus.write(f, bw::kFrameLen);
  bus.flush();
}

bool isEcho(const uint8_t* f, const uint8_t* sent, uint32_t sentMs) {
  return millis() - sentMs < 100 && !memcmp(f, sent, bw::kFrameLen);
}

// Settings the heater remembers or acts on (everything but command, room temperature and CRC).
bool settingsDiffer(const uint8_t* a, const uint8_t* b) {
  return memcmp(a + 4, b + 4, 13) || memcmp(a + 17, b + 17, 5);
}

void saveTemplate() {
  prefs.putBytes("tmpl", tmpl, bw::kFrameLen);
  savedMs = millis();
  saveDue = false;
}

void setLevel(int level) {
  levelOverride = level < 8 ? 8 : level > 35 ? 35 : level;
}

// ---- display side: we are the heater ----

void onDisplayFrame(const uint8_t* f, uint32_t now) {
  if (bw::looksLikeHeaterFrame(f)) {  // a heater reply on the display wire that we didn't send
    displaySideHeaterFrames++;
    if (displaySideHeaterFrames <= 3 || displaySideHeaterFrames % 50 == 0)
      Serial.printf("!! display side: a heater frame we didn't send (%lu so far)\n", displaySideHeaterFrames);
    return;
  }
  displayFrames++;
  memcpy(displayFrame, f, bw::kFrameLen);  // shared with the web page and Splunk
  displayFrameMs = now;
  haveDisplay = true;

  if (f[2] == bw::kCmdStart) requestCommand(Cmd::Start, "display");
  else if (f[2] == bw::kCmdStop) requestCommand(Cmd::Stop, "display");

  // The display's own level changed, or it changed mode (fixed Hz <-> thermostat): the display
  // wins again. A mode change must clear it too: in thermostat mode byte 4 is the setpoint, and on
  // 2026-12-11 the display kept the same number (8) in byte 4 across the switch.
  if (f[4] != lastDisplayLevel || f[13] != tmpl[13]) {
    if (levelOverride >= 0) elog::add('i', "display changed its %s: web level cleared", f[4] != lastDisplayLevel ? "level" : "mode");
    levelOverride = -1;
    lastDisplayLevel = f[4];
  }
  bool changed = settingsDiffer(tmpl, f);
  memcpy(tmpl, f, bw::kFrameLen);
  tmpl[2] = bw::kCmdNone;
  if (changed) saveDue = true;  // saved at most every 10 s (flash wear); see loop() for the last one

  if (haveHtr && now - lastHtrMs < kFreshMs) {
    displayReplyDue = true;
    displayReplyAtMs = now + kDisplayReplyDelayMs;
  } else {
    displayUnanswered++;
  }
  syncPollDue = true;
  syncPollAtMs = now + kPollAfterDisplayMs;
}

// ---- heater side: we are the controller ----

void pollHeater(uint32_t now) {
  if (awaitingReply) {
    if (now - polledMs > kReplyWaitMs) {
      awaitingReply = false;
      heaterTimeouts++;
      if (rawDumps < 20) {  // what actually arrived after our frame, for diagnosing bad replies
        rawDumps++;
        Serial.printf("!! no valid reply; %d bytes after our frame:", rawAfterPollN);
        for (int i = 0; i < rawAfterPollN; i++) Serial.printf(" %02X", rawAfterPoll[i]);
        Serial.println();
      }
      printExchange(polled, nullptr, polledMs, true);
    }
    return;
  }
  // No "wait for a quiet line" here: on this wire we are the only controller and the heater
  // only ever answers us, and we never send while a reply is still due. (A quiet-line check let
  // electrical noise on an unconnected pin stop polling altogether.)
  bool displayActive = haveDisplay && now - displayFrameMs < kDisplayActiveMs;
  if (displayActive) {  // paced by the display: poll once per display frame, after answering it
    if (!syncPollDue || (int32_t)(now - syncPollAtMs) < 0 || displayReplyDue) return;
    syncPollDue = false;
  } else {              // no display: our own timer
    if ((int32_t)(now - nextPollMs) < 0) return;
  }
  nextPollMs = now + kPollMs;

  memcpy(polled, tmpl, bw::kFrameLen);
  if (levelOverride >= 0 && tmpl[13] == 0xCD) polled[4] = (uint8_t)levelOverride;  // fixed-Hz mode only
  if (holdSetpoint >= 8 && tmpl[13] == 0x32) polled[4] = (uint8_t)holdSetpoint;   // thermostat mode, holding
  polledCarriesCmd = false;
  if (want != Cmd::None && attempts < maxAttempts()) {
    polled[2] = want == Cmd::Start ? bw::kCmdStart : bw::kCmdStop;
    attempts++;
    polledCarriesCmd = true;
  }
  bw::sealCrc(polled);
  rawAfterPollN = 0;
  sendOn(Serial2, polled, sentHeaterSide, &sentHeaterSideMs);
  polledMs = millis();
  awaitingReply = true;
}

void onHeaterFrame(const uint8_t* f, uint32_t now) {
  if (!bw::looksLikeHeaterFrame(f)) {  // a controller frame that isn't ours: someone else is on this wire
    heaterSideForeign++;
    if (heaterSideForeign <= 3 || heaterSideForeign % 50 == 0) {
      char line[80];
      bw::hexLine(f, line, sizeof line);
      Serial.printf("!! heater side: a controller frame that isn't ours (%lu so far): %s\n", heaterSideForeign, line);
    }
    return;
  }
  heaterReplies++;
  memcpy(lastHtr, f, bw::kFrameLen);
  lastHtrMs = now;
  haveHtr = true;
  lastValidMs = now;
  if (awaitingReply) {
    awaitingReply = false;
    printExchange(polled, f, polledMs, true);
  } else {
    printExchange(nullptr, f, now, true);
  }
  checkCommand(f, polledCarriesCmd);
}

void begin() {
  prefs.begin("heater", false);
  uint8_t saved[bw::kFrameLen];
  if (prefs.getBytes("tmpl", saved, bw::kFrameLen) == bw::kFrameLen && saved[0] == 0x76 && saved[1] == 0x16 &&
      bw::crcOk(saved)) {
    memcpy(tmpl, saved, bw::kFrameLen);
    Serial.println("-- mitm: settings from the last display frame saved in flash");
  } else {
    bw::sealCrc(tmpl);
    Serial.println("-- mitm: no saved display frame, using the 2026-12-11 capture");
  }
  tmpl[2] = bw::kCmdNone;
  displayBus.setRxBufferSize(1024);
  displayBus.begin(kBaud, SERIAL_8N1, kDisplayPin, kDisplayPin);  // one-wire, open drain
  gpio_pullup_en((gpio_num_t)kDisplayPin);  // idle high when unconnected (see startUart)
  nextPollMs = millis() + 500;
}

void loop() {
  uint8_t f[bw::kFrameLen];
  uint32_t now = millis();
  if (saveDue && now - savedMs > 10000) saveTemplate();
  while (Serial2.available()) {
    int b = Serial2.read();
    if (b < 0) break;
    bytesIn++;
    heaterSideBytes++;
    if (rawAfterPollN < (int)sizeof rawAfterPoll) rawAfterPoll[rawAfterPollN++] = (uint8_t)b;
    lastHeaterRxMs = millis();
    if (heaterFinder.push((uint8_t)b, f) && !isEcho(f, sentHeaterSide, sentHeaterSideMs)) onHeaterFrame(f, millis());
  }
  while (displayBus.available()) {
    int b = displayBus.read();
    if (b < 0) break;
    lastDisplayRxMs = millis();
    displaySideBytes++;
    if (displayFinder.push((uint8_t)b, f) && !isEcho(f, sentDisplaySide, sentDisplaySideMs)) onDisplayFrame(f, millis());
  }
  now = millis();
  if (displayReplyDue && (int32_t)(now - displayReplyAtMs) >= 0 && now - lastDisplayRxMs >= 5) {
    displayReplyDue = false;
    if (haveHtr && now - lastHtrMs < kFreshMs) {
      sendOn(displayBus, lastHtr, sentDisplaySide, &sentDisplaySideMs);
      displayReplies++;
    } else {
      displayUnanswered++;
    }
  }
  pollHeater(now);
}

String statusFields() {
  char b[600];
  snprintf(b, sizeof b,
           "\"level_override\":%d,\"display_frames\":%lu,\"display_replies\":%lu,\"display_unanswered\":%lu,"
           "\"heater_replies\":%lu,\"heater_timeouts\":%lu,\"heater_side_bytes\":%lu,\"heater_side_crc_fails\":%lu,"
           "\"heater_side_foreign\":%lu,\"display_side_bytes\":%lu,\"display_side_crc_fails\":%lu,"
           "\"display_side_heater_frames\":%lu",
           levelOverride, displayFrames, displayReplies, displayUnanswered, heaterReplies, heaterTimeouts,
           heaterSideBytes, heaterFinder.crcFails, heaterSideForeign, displaySideBytes, displayFinder.crcFails,
           displaySideHeaterFrames);
  return String(b);
}

}  // namespace mitm
