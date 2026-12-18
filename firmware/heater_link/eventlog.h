// Event log for the web page's log panel: the last kLines events, in RAM (lost on a restart).
// Only events go here, a few a minute at most (state changes, faults, commands, schedule and
// update actions, Wi-Fi, display link), never the 3-a-second frame traffic. Each line is also
// printed on serial.
//
// Kinds: 'i' info, 'w' warning (fault, refused or failed command, lost link), 'd' detail
// (once-a-minute link statistics; the page hides these unless "Details" is ticked).
//
// GET /api/log?since=<seq> returns the lines after seq, oldest first, one per line:
//   <seq>\t<kind>\t<epoch s, 0 if the clock wasn't set>\t<uptime s>\t<text>
#pragma once

#include <WebServer.h>
#include <esp_timer.h>
#include <sys/time.h>

namespace elog {

constexpr int kLines = 120, kLen = 120;

struct Line {
  uint32_t seq, up;
  int64_t epoch;
  char kind;
  char text[kLen];
};

Line lines[kLines];
uint32_t nextSeq = 1;
portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;  // callers on either core (Splunk task) stay safe

void add(char kind, const char* fmt, ...) {
  char text[kLen];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(text, sizeof text, fmt, ap);
  va_end(ap);
  for (char* p = text; *p; p++)
    if (*p == '\t' || *p == '\n' || *p == '\r') *p = ' ';
  struct timeval tv;
  gettimeofday(&tv, nullptr);
  portENTER_CRITICAL(&mux);
  Line& l = lines[nextSeq % kLines];
  l.seq = nextSeq++;
  l.up = (uint32_t)(esp_timer_get_time() / 1000000);
  l.epoch = tv.tv_sec > 1700000000 ? tv.tv_sec : 0;
  l.kind = kind;
  memcpy(l.text, text, kLen);
  portEXIT_CRITICAL(&mux);
  Serial.printf("-- %s\n", text);
}

void serve(WebServer& server, uint32_t since) {
  String out;
  out.reserve(2048);
  uint32_t last = nextSeq - 1, first = last >= (uint32_t)kLines ? last - kLines + 1 : 1;
  if (since + 1 > first) first = since + 1;
  char row[kLen + 48];
  for (uint32_t s = first; s <= last; s++) {
    Line l;
    portENTER_CRITICAL(&mux);
    l = lines[s % kLines];
    portEXIT_CRITICAL(&mux);
    if (l.seq != s) continue;  // overwritten meanwhile
    snprintf(row, sizeof row, "%lu\t%c\t%lld\t%lu\t%s\n", (unsigned long)l.seq, l.kind, (long long)l.epoch,
             (unsigned long)l.up, l.text);
    out += row;
  }
  server.send(200, "text/plain; charset=utf-8", out);
}

}  // namespace elog
