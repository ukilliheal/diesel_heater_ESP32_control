// Recent history for the web page's graphs: one sample every 30 s for the last 24 h, in RAM
// (lost on reboot; Splunk keeps the long-term record). Each sample is the latest heater report,
// or a gap when there was no fresh report. Served by /api/history as plain text, streamed in
// chunks so no large String is built:
//   first line:  "now=<uptime s>,step=<s>"
//   then rows:   "<uptime s>,<state>,<hx °C>,<room °C>,<pump 0.1 Hz>,<fan rpm>,<supply 0.1 V>"
//   state 255 = no fresh report (gap); room is empty unless the display is in thermostat mode
//   (in fixed-Hz mode it sends 0 there, not a temperature).
// Times are board uptime; the page turns them into clock times with its own clock.
// At most kMaxRows rows per request (longer ranges send every Nth sample), and the heater link is
// serviced between chunks, so a graph request never holds up the blue wire for long.
// Included from heater_link.ino after the globals it reads, before web.h.
#pragma once

#include <WebServer.h>
#include <esp_timer.h>

namespace hist {

constexpr uint32_t kStepS = 30;
constexpr int kSamples = 24 * 3600 / kStepS;  // 2880 x 12 bytes = ~35 KB
constexpr int8_t kNoRoom = -128;
constexpr int kMaxRows = 720;

struct Sample {
  uint32_t t;      // uptime, s
  int16_t hx;      // °C
  uint16_t fan;    // rpm
  uint16_t volts;  // 0.1 V
  uint8_t state;   // run state, 255 = no fresh report
  uint8_t pump;    // 0.1 Hz
  int8_t room;     // °C, kNoRoom = none
};

Sample* buf = nullptr;
int head = 0, count = 0;  // next slot to write, samples held

uint32_t upS() { return (uint32_t)(esp_timer_get_time() / 1000000); }

void begin() {
  buf = (Sample*)calloc(kSamples, sizeof(Sample));
  if (!buf) Serial.println("-- history: no memory, graphs off");
}

void record() {
  if (!buf) return;
  Sample s = {};
  s.t = upS();
  s.room = kNoRoom;
  uint32_t ms = millis();
  if (haveHtr && ms - lastHtrMs <= 5000) {
    s.state = lastHtr[2];
    s.hx = (int16_t)bw::u16(lastHtr, 10);
    s.fan = bw::u16(lastHtr, 6);
    s.volts = bw::u16(lastHtr, 4);
    s.pump = lastHtr[16];
  } else {
    s.state = 255;
  }
  if (haveDisplay && ms - displayFrameMs <= 5000 && displayFrame[13] == 0x32) s.room = (int8_t)displayFrame[3];
  buf[head] = s;
  head = (head + 1) % kSamples;
  if (count < kSamples) count++;
}

void loop() {
  static uint32_t nextS = 10;  // first sample 10 s after boot
  uint32_t now = upS();
  if (now >= nextS) {
    nextS = now + kStepS;
    record();
  }
}

// Streams samples newer than `seconds` ago.
void serve(WebServer& server, uint32_t seconds) {
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.send(200, "text/plain", "");
  uint32_t now = upS();
  char line[64];
  String chunk;
  chunk.reserve(1100);
  snprintf(line, sizeof line, "now=%lu,step=%lu\n", (unsigned long)now, (unsigned long)kStepS);
  chunk += line;
  int first = 0;  // oldest sample in range
  while (buf && first < count && now - buf[(head - count + first + kSamples) % kSamples].t > seconds) first++;
  int inRange = count - first, stride = (inRange + kMaxRows - 1) / kMaxRows;
  if (stride < 1) stride = 1;
  // Count back from the newest, so the latest sample is always included.
  int start = first + (inRange - 1) % stride;
  for (int k = start; buf && k < count; k += stride) {
    const Sample& s = buf[(head - count + k + kSamples) % kSamples];
    if (s.state == 255)
      snprintf(line, sizeof line, "%lu,255,,,,,\n", (unsigned long)s.t);
    else if (s.room == kNoRoom)
      snprintf(line, sizeof line, "%lu,%u,%d,,%u,%u,%u\n", (unsigned long)s.t, s.state, s.hx, s.pump, s.fan, s.volts);
    else
      snprintf(line, sizeof line, "%lu,%u,%d,%d,%u,%u,%u\n", (unsigned long)s.t, s.state, s.hx, s.room, s.pump, s.fan,
               s.volts);
    chunk += line;
    if (chunk.length() > 1000) {
      server.sendContent(chunk);
      chunk = "";
      if (kMitm) mitm::loop();  // keep talking to the heater and display meanwhile
    }
  }
  if (chunk.length()) server.sendContent(chunk);
  server.sendContent("");  // end of the chunked response
}

}  // namespace hist
