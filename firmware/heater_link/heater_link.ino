// heater_link: the ESP32 on the heater's blue wire. Three builds (LINK_MODE, see build.sh):
//   0 listen  (default) taps the wire through a resistor divider, never transmits.
//   1 tap     taps the wire through a level converter, and slips start/stop commands into the
//             gaps between the display's exchanges.
//   2 mitm    man in the middle: the blue wire is cut, the ESP32 is the controller to the heater
//             and the heater to the display (see mitm.h).
//
// Board: ESP32 DevKit V1 (any original ESP32), heater-side bus on GPIO16. Or an ESP32-S3 Super
// Mini (build.sh --s3), which doesn't break out GPIO16: heater side GPIO4, display side GPIO5.
// The wiring notes below give the DevKit's pins; on the Super Mini read GPIO4 for GPIO16 and
// GPIO5 for GPIO4.
//
// Listen-only wiring (LINK_MODE=0). The board never drives the wire:
//   blue wire --[R1]--+-- GPIO16 (RX2)        R1 = 100k, R2 = 2 x 100k in series
//                     |                       (or 47k / 100k: anything near 1:2)
//                    [R2]
//                     |
//   heater black (0V) +-- ESP32 GND
//   GPIO17 (TX2) is claimed by the UART driver: leave it unconnected.
//
// Tap wiring (LINK_MODE=1): GPIO16 is both RX and TX in one-wire open-drain mode.
//   Heater: blue wire -- BSS138 HV1, LV1 -- GPIO16; HV -- red (5 V), LV -- 3V3, GND -- black + GND.
//   Bench:  GPIO16 -- bus_sim's bus pin, GND -- GND, 10k from the bus to 3V3.
//   The board sends a command by copying the display's latest frame with only the command byte
//   changed, into the quiet gap after the heater's reply, and checks the heater's run state
//   confirms it (3 tries). Start only from Off; stop only while starting or running.
//
// Man-in-the-middle wiring (LINK_MODE=2): blue wire cut, red and black left joined.
//   Heater half of blue -- HV1, LV1 -- GPIO16.  Display half of blue -- HV2, LV2 -- GPIO4.
//   HV -- red (5 V), LV -- 3V3, GND -- black + ESP32 GND.
//
// Output:
//  - USB serial, 115200: one block per exchange, the controller's 24 bytes then the heater's
//    reply, as hex and decoded. If no valid frames arrive, it measures the raw pulse widths on
//    the pin, to tell what kind of signal is there (idle level, bit time, baud guess).
//  - Splunk over Wi-Fi (when home_config.h has HOME_SSID and HEC_TOKEN): decoded exchanges as
//    sourcetype diesel_heater:exchange (on change, else 1/s running, 1/30 s off),
//    diesel_heater:stats once a minute, diesel_heater:command for each command. Run the board
//    off a phone charger or power bank: the Mac must not be wired to the heater (ground loop).
//  - Web page on the home network: http://heater.local/ (or the board's IP): live status, and
//    Start / Stop buttons when transmitting is enabled, and a schedule (start time, duration,
//    days) plus a run-time limit (schedule.h). No login: home network only.
//
// Keys over the serial monitor: h = hex on/off, d = decode on/off, s = stats, p = pulse test,
// r = raw edge capture (700 ms of edge timings, for offline decoding), w = Wi-Fi/Splunk status,
// t = send a test event to Splunk, f = Splunk full rate (every exchange) on/off,
// S = start the heater, X = stop the heater (transmit builds only).

#ifndef LINK_MODE
#define LINK_MODE 0
#endif
constexpr int kMode = LINK_MODE;
constexpr bool kTxEnabled = kMode >= 1;  // drives the heater-side wire (open drain)
constexpr bool kMitm = kMode == 2;
// A constant, not a function: a function here would make the Arduino build put its generated
// prototypes above the Cmd type, and the build fails.
constexpr const char* kModeName = kMode == 2 ? "mitm" : kMode == 1 ? "tap" : "listen";

#include <blue_wire.h>
#ifndef RELEASE_BUILD
#define RELEASE_BUILD 0
#endif
#if !RELEASE_BUILD && __has_include("home_config.h")
#include "home_config.h"  // gitignored secrets; written to flash at boot (config.h)
#else
#include "home_config.example.h"  // release builds: no secrets in the image
#endif
#ifndef OTA_PASSWORD
#define OTA_PASSWORD ""
#endif
#include "version.h"
#include "config.h"
#include "hec.h"
#include "eventlog.h"
#include "soc/gpio_reg.h"
#include "soc/soc.h"

#if CONFIG_IDF_TARGET_ESP32S3
// ESP32-S3 Super Mini: only GPIO 1-13 (and the USB-serial pair) are broken out. GPIO6 is claimed
// as the unused TX in listen mode; the board's LED is an RGB LED on GPIO48.
constexpr int kRxPin = 4;
constexpr int kTxPinUnused = 6;
constexpr int kLedPin = 48;
constexpr bool kRgbLed = true;
constexpr const char* kChip = "s3";  // Gitea release images: heater_link_<mode>_s3.bin
#else
constexpr int kRxPin = 16;
constexpr int kTxPinUnused = 17;
constexpr int kLedPin = 2;
constexpr bool kRgbLed = false;
constexpr const char* kChip = "";  // the original ESP32: heater_link_<mode>.bin
#endif

constexpr uint32_t kBaud = 25000;
constexpr uint32_t kReplyWindowMs = 150;  // this heater answers ~45 ms after the controller's frame ends
constexpr uint32_t kNoFrameDiagMs = 8000;

bw::FrameFinder finder;
uint8_t pendingCtl[bw::kFrameLen];
bool havePendingCtl = false;
uint32_t pendingCtlMs = 0, lastCtlMs = 0, lastFrameMs = 0, lastValidMs = 0, lastDiagMs = 0;
uint32_t bytesIn = 0, ctlFrames = 0, heaterFrames = 0, orphanCtl = 0, orphanHeater = 0;
uint32_t periodSumMs = 0, periodCount = 0;
bool showHex = true, showDecode = true;
// Bumped from the UART event task; 32-bit reads in loop() are atomic on the ESP32.
uint32_t frameErrs = 0, parityErrs = 0, breakErrs = 0, overflowErrs = 0;

// What we know of each side, and the command in progress.

uint8_t displayFrame[bw::kFrameLen], lastHtr[bw::kFrameLen];  // latest from each side
uint32_t displayFrameMs = 0, lastHtrMs = 0, lastRxByteMs = 0;
bool haveDisplay = false, haveHtr = false, pendingIsOurs = false;
uint8_t sentFrame[bw::kFrameLen];
uint32_t sentMs = 0;

enum class Cmd : uint8_t { None, Start, Stop };
Cmd want = Cmd::None;
uint8_t attempts = 0;
uint32_t wantSinceMs = 0, sendAtMs = 0;
bool sendDue = false;
String cmdSource, cmdResult = "none yet";
constexpr uint8_t kMaxAttempts = 3;       // start: sent up to 3 times until the heater confirms
constexpr uint8_t kMaxStopAttempts = 10;  // stop: harmless to repeat, so keep sending it longer
constexpr uint32_t kCmdTimeoutMs = 5000, kStopTimeoutMs = 10000;
uint8_t maxAttempts() { return want == Cmd::Stop ? kMaxStopAttempts : kMaxAttempts; }
// While a temperature hold runs (schedule.h): the setpoint (°C) to send the heater in thermostat
// mode, the top of the hold's band, so it runs hard until the board stops it. -1 = the display's.
int holdSetpoint = -1;
// Low-battery cutout, like Afterburner's LVC (setting kept by schedule.h; 0 = off). Starts are
// refused below it, from any source (web, display, fob, schedule, hold), using the voltage the
// heater reports while it's off. While running, a sag below it by kLvcRunSagDeci for kLvcRunMs
// sends a normal stop (post-glow and cooldown run as usual). A stop is NEVER refused for battery,
// however low: stopping safely matters more than the battery.
uint16_t lvcDeci = 115;  // 11.5 V
constexpr uint16_t kLvcRunSagDeci = 5;
constexpr uint32_t kLvcRunMs = 60000;
bool lastRefusalBattery = false;  // the last refused start was for battery (schedules retry slowly)
char lvcMsg[80];
// A level change is logged to Splunk once the taps settle, not once per tap.
bool levelLogPending = false;
uint32_t levelLogAtMs = 0;
String levelLogOrigin;


// The board's LED shows the heater: half brightness while it's starting or running, a quarter
// while it's stopping or cooling down, off when it's off or there's no recent report. DevKit: the
// blue LED on GPIO2 (PWM). S3 Super Mini: the RGB LED on GPIO48, in orange.
void updateStateLed(uint32_t now) {
  static int shown = -1;
  int level = 0;  // 0 dark, 1 quarter, 2 half
  if (haveHtr && now - lastHtrMs <= 5000) level = bw::canStop(lastHtr[2]) ? 2 : lastHtr[2] >= 6 ? 1 : 0;
  if (level == shown) return;
  shown = level;
  if (kRgbLed) {
    if (level == 2) rgbLedWrite(kLedPin, 128, 40, 0);
    else if (level == 1) rgbLedWrite(kLedPin, 64, 20, 0);
    else rgbLedWrite(kLedPin, 0, 0, 0);
  } else {
    analogWrite(kLedPin, level == 2 ? 128 : level == 1 ? 64 : 0);
  }
}
// (Defined below the Cmd type: the Arduino build puts its prototypes above the first function.)

void onUartError(hardwareSerial_error_t e) {
  switch (e) {
    case UART_FRAME_ERROR: frameErrs++; break;
    case UART_PARITY_ERROR: parityErrs++; break;
    case UART_BREAK_ERROR: breakErrs++; break;
    case UART_BUFFER_FULL_ERROR:
    case UART_FIFO_OVF_ERROR: overflowErrs++; break;
    default: break;
  }
}

void startUart() {
  // The core enables the RX pad's internal pull-up by default. It fights the 100k divider
  // (RX2 then never drops below ~2 V, so no start bit is ever seen): turn it off.
  uartEnableRxInternalPull(2, false);
  Serial2.setRxBufferSize(1024);
  if (kTxEnabled) {  // same pin for RX and TX: the core makes it one-wire, open drain, no pulls
    Serial2.begin(kBaud, SERIAL_8N1, kRxPin, kRxPin);
    // No internal pull-up on the heater side: the heater's output is weak, and every pull-up
    // on the wire makes its "low" shallower (2026-12-14: a 2.2k pull-up took good replies from
    // ~35% to ~5%). The converter's 10k is the pull-up. Key 'u' toggles it for experiments.
    if (kMitm) gpio_pullup_dis((gpio_num_t)kRxPin);
    else gpio_pullup_en((gpio_num_t)kRxPin);
  } else
    Serial2.begin(kBaud, SERIAL_8N1, kRxPin, kTxPinUnused);
  Serial2.onReceiveError(onUartError);
}

// ---------- printing ----------

void printFrame(const char* tag, const uint8_t* f, bool heater) {
  char line[400];
  if (showHex) {
    bw::hexLine(f, line, sizeof line);
    Serial.printf("  %s %s\n", tag, line);
  }
  if (showDecode) {
    if (heater)
      bw::describeHeater(f, line, sizeof line);
    else
      bw::describeController(f, line, sizeof line);
    Serial.printf("  %s %s\n", tag, line);
  }
}

void printExchange(const uint8_t* ctl, const uint8_t* heater, uint32_t ms, bool ours = false) {
  Serial.printf("%10.3f s%s\n", ms / 1000.0, ours ? "  (our command)" : "");
  if (ctl) printFrame(ours ? "OUR" : "CTL", ctl, false);
  else Serial.println("  CTL (not captured)");
  if (heater) printFrame("HTR", heater, true);
  else Serial.println("  HTR (no reply)");
  hec::exchange(ctl, heater, ours ? (kMitm ? "mitm" : "link") : "display", ctl && ctl[2] != 0);
}

void printStats() {
  Serial.printf(
      "-- stats: bytes=%lu ctl=%lu htr=%lu ctl-without-reply=%lu htr-without-ctl=%lu "
      "crc-fails=%lu skipped-bytes=%lu ctl-period=%lums uart-errors: frame=%lu parity=%lu "
      "break=%lu overflow=%lu\n",
      bytesIn, ctlFrames, heaterFrames, orphanCtl, orphanHeater, finder.crcFails,
      finder.droppedBytes, periodCount ? periodSumMs / periodCount : 0, frameErrs, parityErrs,
      breakErrs, overflowErrs);
  if (hec::enabled) Serial.printf("-- splunk: %s\n", hec::statusLine().c_str());
}


// ---------- frame handling ----------

void flushPendingCtl() {
  if (!havePendingCtl) return;
  printExchange(pendingCtl, nullptr, pendingCtlMs, pendingIsOurs);
  havePendingCtl = false;
  pendingIsOurs = false;
  orphanCtl++;
}

// ---------- commands ----------

const char* cmdName(Cmd c) { return c == Cmd::Start ? "start" : c == Cmd::Stop ? "stop" : "none"; }

void logCommand(Cmd c, const char* result, const String& detail) {
  cmdResult = String(cmdName(c)) + ": " + result + (detail.length() ? " (" + detail + ")" : "");
  bool bad = !strcmp(result, "refused") || !strcmp(result, "failed") || !strcmp(result, "unconfirmed");
  elog::add(bad ? 'w' : 'i', "command %s, from %s", cmdResult.c_str(), cmdSource.c_str());
  char b[300];
  snprintf(b, sizeof b,
           "\"kind\":\"command\",\"action\":\"%s\",\"result\":\"%s\",\"detail\":\"%s\",\"origin\":\"%s\","
           "\"attempts\":%u,\"state\":%u,\"state_name\":\"%s\"",
           cmdName(c), result, detail.c_str(), cmdSource.c_str(), attempts, haveHtr ? lastHtr[2] : 255,
           haveHtr ? bw::runStateName(lastHtr[2]) : "unknown");
  hec::push(hec::envelope("diesel_heater:command", String(b)));
}

// Ask for a command. Returns false (with the reason in cmdResult) if it can't be sent now.
bool requestCommand(Cmd c, const char* source) {
  uint32_t now = millis();
  cmdSource = source;
  bool fresh = haveHtr && now - lastHtrMs <= 3000;
  const char* why = nullptr;
  if (!kTxEnabled) why = "this build only listens (LINK_MODE=0)";
  else if (!kMitm && (!haveDisplay || now - displayFrameMs > 3000)) why = "no recent frame from the display to copy";
  else if (c == Cmd::Stop) {
    // Stop is always sent unless we know for sure the heater is already off or stopping. It is
    // harmless if repeated, and must never be refused just because heater reports are being lost,
    // nor for a low battery: a safe stop always wins over the battery.
    // A start still in progress is replaced by the stop.
    if (want == Cmd::Stop) why = "a stop is already being sent";
    else if (fresh && bw::isStoppingOrOff(lastHtr[2])) why = "heater is already off or stopping";
  } else {  // start: only with a fresh report saying the heater is off
    if (!fresh) why = "no recent report from the heater";
    else if (want != Cmd::None) why = "another command is still in progress";
    else if (!bw::canStart(lastHtr[2])) why = "heater is not off";
    else if (lvcDeci && bw::u16(lastHtr, 4) < lvcDeci) {  // starts only: never applied to a stop
      snprintf(lvcMsg, sizeof lvcMsg, "battery low: %.1f V, starts need %.1f V", bw::u16(lastHtr, 4) / 10.0,
               lvcDeci / 10.0);
      why = lvcMsg;
    }
  }
  lastRefusalBattery = why == lvcMsg;
  if (why) {
    logCommand(c, "refused", why);
    return false;
  }
  if (want == Cmd::Start && c == Cmd::Stop) logCommand(Cmd::Start, "cancelled", "stop requested");
  want = c;
  attempts = 0;
  wantSinceMs = now;
  cmdResult = String(cmdName(c)) + (fresh ? ": sending" : ": sending (no recent heater report to check against)");
  return true;
}

// Heater reply seen: is the command done?
void checkCommand(const uint8_t* h, bool replyToOurs) {
  if (want == Cmd::None) return;
  bool done = want == Cmd::Start ? (h[2] >= 1 && h[2] <= 5) : bw::isStoppingOrOff(h[2]);
  if (done) {
    logCommand(want, "confirmed", String("heater state ") + h[2] + " " + bw::runStateName(h[2]));
    want = Cmd::None;
    sendDue = false;
  } else if (replyToOurs && attempts >= maxAttempts()) {
    logCommand(want, "failed", String("heater stayed in state ") + h[2]);
    want = Cmd::None;
    sendDue = false;
  }
}

void sendCommandFrame() {
  uint8_t f[bw::kFrameLen];
  bw::makeCommandFrame(displayFrame, want == Cmd::Start ? bw::kCmdStart : bw::kCmdStop, f);
  flushPendingCtl();
  memcpy(sentFrame, f, bw::kFrameLen);
  sentMs = millis();
  Serial2.write(f, bw::kFrameLen);
  Serial2.flush();
  attempts++;
  // Expect the heater's reply to this frame, like any controller frame.
  memcpy(pendingCtl, f, bw::kFrameLen);
  pendingCtlMs = millis();
  havePendingCtl = true;
  pendingIsOurs = true;
}

void onFrame(const uint8_t* f, uint32_t now) {
  lastValidMs = now;
  // Our own transmission comes back on the shared wire: already handled in sendCommandFrame().
  if (kTxEnabled && now - sentMs < 100 && !memcmp(f, sentFrame, bw::kFrameLen)) return;
  // Tell the two apart by content: heater replies carry 64 00 in bytes 20-21, controller frames
  // carry the altitude there. Timing alone misfiled a heater reply as a controller frame whenever
  // noise had corrupted the controller frame before it (seen 2026-12-11 during glow preheat).
  bool fromHeater = bw::looksLikeHeaterFrame(f);

  if (fromHeater) {
    memcpy(lastHtr, f, bw::kFrameLen);
    lastHtrMs = now;
    haveHtr = true;
  }
  if (fromHeater && havePendingCtl && (now - pendingCtlMs) < kReplyWindowMs) {
    heaterFrames++;
    bool ours = pendingIsOurs;
    printExchange(pendingCtl, f, pendingCtlMs, ours);
    havePendingCtl = false;
    pendingIsOurs = false;
    checkCommand(f, ours);
    // A command waiting: send it in the gap after this reply (the display's next frame is
    // ~250 ms away; ours plus the heater's answer take ~70 ms).
    if (want != Cmd::None && kTxEnabled && !ours) {
      sendDue = true;
      sendAtMs = now + 25;
    }
  } else if (fromHeater) {
    // A heater reply whose controller frame was lost to noise.
    flushPendingCtl();
    orphanHeater++;
    printExchange(nullptr, f, now);
    checkCommand(f, false);
  } else {
    flushPendingCtl();
    memcpy(displayFrame, f, bw::kFrameLen);
    displayFrameMs = now;
    haveDisplay = true;
    ctlFrames++;
    if (lastCtlMs && now - lastCtlMs < 5000) {
      periodSumMs += now - lastCtlMs;
      periodCount++;
    }
    lastCtlMs = now;
    memcpy(pendingCtl, f, bw::kFrameLen);
    pendingCtlMs = now;
    havePendingCtl = true;
  }
  lastFrameMs = now;
}

// ---------- raw pulse diagnostic ----------
// Measures how long the line stays high or low between edges, binned by width.
// Bit time 40us = 25000 baud, 208us = 4800, 417us = 2400; ~12ms bits = the "PWM" protocol.

const uint32_t kBinEdgesUs[] = {10, 30, 60, 150, 300, 600, 1500, 5000, 20000, 100000};
constexpr int kBins = sizeof(kBinEdgesUs) / sizeof(kBinEdgesUs[0]) + 1;
// Written only by the ISR while attached; read after detachInterrupt(), so no volatile needed.
uint32_t edgeCount, lastEdgeUs, minHighUs, minLowUs;
uint32_t highBins[kBins], lowBins[kBins];
constexpr int kRawMax = 1500;
uint32_t rawT[kRawMax];
uint8_t rawL[kRawMax];
int rawN = 0;
bool rawOn = false;

void IRAM_ATTR onEdge() {
  uint32_t now = micros();
  uint32_t levelNow = (REG_READ(GPIO_IN_REG) >> kRxPin) & 1;
  uint32_t w = now - lastEdgeUs;
  lastEdgeUs = now;
  if (rawOn) {
    if (rawN < kRawMax) {
      rawT[rawN] = now;
      rawL[rawN] = levelNow;
      rawN++;
    }
    return;
  }
  if (edgeCount++ == 0) return;
  int bin = 0;
  while (bin < kBins - 1 && w >= kBinEdgesUs[bin]) bin++;
  if (levelNow) {  // line just went high, so the pulse that ended was low
    lowBins[bin]++;
    if (w >= 3 && w < minLowUs) minLowUs = w;
  } else {
    highBins[bin]++;
    if (w >= 3 && w < minHighUs) minHighUs = w;
  }
}

void pulseDiagnostic(uint32_t durationMs) {
  Serial.printf("-- pulse test on GPIO%d for %lu ms (UART paused)\n", kRxPin, durationMs);
  Serial2.end();
  pinMode(kRxPin, INPUT);
  int idleBefore = digitalRead(kRxPin);
  edgeCount = 0;
  minHighUs = minLowUs = UINT32_MAX;
  for (int i = 0; i < kBins; i++) highBins[i] = lowBins[i] = 0;
  lastEdgeUs = micros();
  attachInterrupt(digitalPinToInterrupt(kRxPin), onEdge, CHANGE);
  delay(durationMs);
  detachInterrupt(digitalPinToInterrupt(kRxPin));
  int idleAfter = digitalRead(kRxPin);

  Serial.printf("   edges=%lu  level at start=%d end=%d  (idle-high is normal UART)\n", edgeCount,
                idleBefore, idleAfter);
  if (edgeCount < 2) {
    Serial.println("   no activity: check wiring, ground, and that the heater and controller are powered");
  } else {
    Serial.printf("   shortest high=%luus low=%luus", minHighUs, minLowUs);
    uint32_t m = minHighUs < minLowUs ? minHighUs : minLowUs;
    if (m != UINT32_MAX) Serial.printf("  -> bit time ~%luus, baud ~%lu", m, 1000000UL / m);
    Serial.println();
    Serial.println("   width bin (us)        high    low");
    for (int i = 0; i < kBins; i++) {
      if (!highBins[i] && !lowBins[i]) continue;
      uint32_t lo = i ? kBinEdgesUs[i - 1] : 0;
      if (i < kBins - 1)
        Serial.printf("   %6lu - %-8lu   %6lu %6lu\n", lo, kBinEdgesUs[i], highBins[i], lowBins[i]);
      else
        Serial.printf("   %6lu +           %6lu %6lu\n", lo, highBins[i], lowBins[i]);
    }
  }
  startUart();
  lastDiagMs = millis();
}


// Records every edge (time, level after the edge) for one window, starting at a quiet gap, and
// prints them for offline decoding: "RAW <us since first edge>:<level after edge>" lists.
void rawCapture(uint32_t windowMs) {
  Serial2.end();
  pinMode(kRxPin, INPUT);
  uint32_t t0 = millis(), quietSince = micros();
  while (millis() - t0 < 2000) {  // wait for 5 ms of idle line so we start between bursts
    if (!digitalRead(kRxPin)) quietSince = micros();
    if (micros() - quietSince > 5000) break;
  }
  rawN = 0;
  rawOn = true;
  attachInterrupt(digitalPinToInterrupt(kRxPin), onEdge, CHANGE);
  delay(windowMs);
  detachInterrupt(digitalPinToInterrupt(kRxPin));
  rawOn = false;
  Serial.printf("-- raw capture: %d edges in %lu ms (idle level 1 before start)\n", rawN, windowMs);
  uint32_t base = rawN ? rawT[0] : 0;
  for (int i = 0; i < rawN; i++) {
    if (i % 12 == 0) Serial.print(i ? "\nRAW " : "RAW ");
    Serial.printf("%lu:%u ", rawT[i] - base, rawL[i]);
  }
  Serial.println("\n-- raw end");
  startUart();
  lastDiagMs = millis();
}

#include "mitm.h"

// Level from the web page or serial (man-in-the-middle only). Holds until the display's own
// level changes. Fixed-Hz mode only: in thermostat mode the same byte is the set temperature.
bool requestLevel(int level, const char* source) {
  cmdSource = source;
  if (!kMitm) {
    cmdResult = "level: only in man-in-the-middle mode";
    return false;
  }
  if (mitm::tmpl[13] != 0xCD) {
    cmdResult = "level: the display is in thermostat mode";
    return false;
  }
  mitm::setLevel(level);
  levelLogPending = true;  // logged to Splunk once the taps settle (see loop)
  levelLogAtMs = millis();
  levelLogOrigin = source;
  cmdResult = String("level ") + mitm::levelOverride + " (from " + source + ")";
  Serial.printf("-- %s\n", cmdResult.c_str());
  return true;
}

#include "schedule.h"
#include "history.h"
#include "wifi_ap.h"
#include "web.h"
#include "signing.h"
#include "ota.h"
#include "gitea_update.h"

// The forgotten-password way out: the board's BOOT button (GPIO0) held 5 s turns the controls
// password off. GPIO0 only matters at power-up (held then, it starts the ROM bootloader).
void bootButtonLoop(uint32_t now) {
  static uint32_t downSince = 0;
  if (digitalRead(0) != LOW) {
    downSince = 0;
    return;
  }
  if (!downSince) downSince = now ? now : 1;
  else if (now - downSince >= 5000 && auth::on) auth::reset("BOOT button held 5 s");
}

// Low-battery cutout while running (heating up or running, not the glow-plug phase, which sags).
void lvcLoop(uint32_t now) {
  static uint32_t lowSince = 0;
  static bool sent = false;
  bool fresh = haveHtr && now - lastHtrMs <= 3000;
  bool running = fresh && (lastHtr[2] == 4 || lastHtr[2] == 5);
  if (!lvcDeci || !running) {
    lowSince = 0;
    if (fresh && bw::isStoppingOrOff(lastHtr[2])) sent = false;
    return;
  }
  uint16_t v = bw::u16(lastHtr, 4);
  if (v + kLvcRunSagDeci >= lvcDeci) {
    lowSince = 0;
    return;
  }
  if (!lowSince) lowSince = now;
  if (!sent && now - lowSince >= kLvcRunMs) {
    sent = true;
    elog::add('w', "battery low while running: %.1f V for %lu s (limit %.1f V less %.1f): stopping", v / 10.0,
              kLvcRunMs / 1000, lvcDeci / 10.0, kLvcRunSagDeci / 10.0);
    requestCommand(Cmd::Stop, "low battery");
  }
}

// Heater state, faults, the display link and (mitm) reply quality, into the event log on change.
void logChanges(uint32_t now) {
  static int lastState = -1, lastErr = -1;
  static bool htrFresh = false, dispFresh = false;
  bool fresh = haveHtr && now - lastHtrMs <= 5000;
  if (fresh != htrFresh) {
    htrFresh = fresh;
    if (fresh) elog::add('i', "heater reporting");
    else elog::add('w', "no report from the heater for 5 s");
  }
  if (fresh && lastHtr[2] != lastState) {
    lastState = lastHtr[2];
    elog::add('i', "heater: %s (state %d)", bw::runStateName(lastHtr[2]), lastHtr[2]);
  }
  int err = fresh ? (lastHtr[17] >= 2 ? lastHtr[17] : 0) : lastErr;
  if (err != lastErr) {
    if (err >= 2) elog::add('w', "heater fault E-%02d: %s", err - 1, bw::errorName(err));
    else if (lastErr >= 2) elog::add('i', "heater fault cleared");
    lastErr = err;
  }
  if (kMitm) {
    bool d = haveDisplay && now - displayFrameMs <= 3000;
    if (d != dispFresh) {
      dispFresh = d;
      elog::add(d ? 'i' : 'w', d ? "display connected" : "display not heard from for 3 s");
    }
    // The display's mode, when first heard and whenever it changes (it may reset on power loss).
    static int lastMode = -1;
    if (d && displayFrame[13] != lastMode) {
      lastMode = displayFrame[13];
      if (lastMode == 0x32)
        elog::add('i', "display mode: thermostat, set %d C, room %d C", (int8_t)displayFrame[4], (int8_t)displayFrame[3]);
      else if (lastMode == 0xCD)
        elog::add('i', "display mode: fixed power, level %d", displayFrame[4]);
      else
        elog::add('w', "display mode: unknown (byte 13 = %02X)", lastMode);
    }
    static uint32_t nextMs = 60000, lastOk = 0, lastMiss = 0;
    if ((int32_t)(now - nextMs) >= 0) {
      nextMs = now + 60000;
      uint32_t ok = mitm::heaterReplies - lastOk, miss = mitm::heaterTimeouts - lastMiss;
      lastOk = mitm::heaterReplies;
      lastMiss = mitm::heaterTimeouts;
      if (ok + miss) elog::add('d', "link: %lu of %lu heater replies read cleanly in the last minute (%lu%%)",
                               (unsigned long)ok, (unsigned long)(ok + miss), (unsigned long)(100 * ok / (ok + miss)));
    }
  }
}

void sendStatsEvent() {
  char b[400];
  snprintf(b, sizeof b,
           "\"kind\":\"stats\",\"uptime_ms\":%lu,\"bytes\":%lu,\"ctl_frames\":%lu,\"htr_frames\":%lu,"
           "\"ctl_without_reply\":%lu,\"htr_without_ctl\":%lu,\"crc_fails\":%lu,\"skipped_bytes\":%lu,"
           "\"ctl_period_ms\":%lu,\"uart_frame_errors\":%lu,\"rssi\":%d,\"hec_sent\":%lu,"
           "\"hec_failed_posts\":%lu,\"hec_dropped\":%lu,\"free_heap\":%lu",
           millis(), bytesIn, ctlFrames, heaterFrames, orphanCtl, orphanHeater, finder.crcFails,
           finder.droppedBytes, periodCount ? periodSumMs / periodCount : 0, frameErrs, WiFi.RSSI(),
           hec::sent, hec::failedPosts, hec::dropped, (unsigned long)ESP.getFreeHeap());
  String fields = String(b) + ",\"mode\":\"" + kModeName + "\"," + upd::statusFields();
  if (kMitm) fields += "," + mitm::statusFields();
  hec::push(hec::envelope("diesel_heater:stats", fields));
}

// ---------- main ----------

void setup() {
  Serial.begin(115200);
  if (!kRgbLed) pinMode(kLedPin, OUTPUT);  // state LED, see updateStateLed()
  pinMode(0, INPUT_PULLUP);                // BOOT button: held 5 s turns the controls password off
  delay(300);
  Serial.printf("\nheater_link: mode %s, %lu baud 8N1, heater side GPIO%d%s\n", kModeName, kBaud, kRxPin,
                kMitm ? (kChip[0] ? ", display side GPIO5 (man in the middle)" : ", display side GPIO4 (man in the middle)") : kTxEnabled ? " (tap, transmit enabled)" : " (listen only)");
  Serial.println("Keys: h=hex d=decode s=stats p=pulse test r=raw edges w=wifi t=test event f=full rate"
                 " S=start X=stop + -=level (mitm) U=check Gitea for an update P=controls password off");
  Serial.printf("firmware v%d (%s build, %s)\n", FW_VERSION, RELEASE_BUILD ? "release" : "dev",
                kChip[0] ? "ESP32-S3" : "ESP32");
  cfg::load();
#ifdef CRASH_TEST  // rollback test only: a build that never gets past setup
  Serial.println("-- CRASH_TEST build: rebooting on purpose");
  delay(3000);
  ESP.restart();
#endif
  elog::add('i', "board started: firmware v%d, mode %s", FW_VERSION, kModeName);
  signing::begin();  // before anything can start an update
  upd::beginProbation();
  startUart();
  if (kMitm) mitm::begin();
  hec::begin();
  sched::begin();  // after hec::begin(): sets the time zone that configTime() reset
  hist::begin();
  net::begin();
  web::begin();
  ota::begin();
  lastValidMs = lastDiagMs = millis();
}

void loop() {
  uint8_t frame[bw::kFrameLen];
  if (kMitm) {
    mitm::loop();
  } else {
    while (Serial2.available()) {
      int b = Serial2.read();
      if (b < 0) break;
      bytesIn++;
      lastRxByteMs = millis();
      if (finder.push((uint8_t)b, frame)) onFrame(frame, millis());
    }
  }

  uint32_t now = millis();
  if (!kMitm && sendDue && (int32_t)(now - sendAtMs) >= 0 && now - lastRxByteMs >= 10) {
    sendDue = false;
    sendCommandFrame();
  }
  if (want != Cmd::None && now - wantSinceMs > (want == Cmd::Stop ? kStopTimeoutMs : kCmdTimeoutMs)) {
    if (want == Cmd::Stop)
      logCommand(want, "unconfirmed", String("sent ") + attempts + " times, no heater reply confirmed it");
    else
      logCommand(want, "failed", "timed out");
    want = Cmd::None;
    sendDue = false;
  }
  if (kTxEnabled) sched::loop();
  hist::loop();
  net::loop();
  web::loop();
  now = millis();  // a long web request (history) runs the link meanwhile: lastHtrMs may now be newer than `now`
  ota::loop();
  upd::loop();
  if (havePendingCtl && now - pendingCtlMs > 200) flushPendingCtl();
  bootButtonLoop(now);

  // Nothing valid for a while: look at the raw signal, then go back to listening.
  // (Not in mitm mode: that would stop talking to the heater for 2 s.)
  if (!kMitm && now - lastValidMs > kNoFrameDiagMs && now - lastDiagMs > kNoFrameDiagMs) {
    Serial.printf("-- no valid frames for %lus (bytes received: %lu, uart frame errors: %lu)\n",
                  (now - lastValidMs) / 1000, bytesIn, frameErrs);
    pulseDiagnostic(2000);
  }

  while (Serial.available()) {
    int c = Serial.read();
    switch (c) {
      case 'h': showHex = !showHex; Serial.printf("-- hex %s\n", showHex ? "on" : "off"); break;
      case 'd': showDecode = !showDecode; Serial.printf("-- decode %s\n", showDecode ? "on" : "off"); break;
      case 's': printStats(); break;
      case 'p':
      case 'r':
        if (kMitm) Serial.println("-- not in mitm mode: it would stop talking to the heater");
        else if (c == 'p') pulseDiagnostic(2000);
        else rawCapture(700);
        break;
      case '+': if (kMitm) requestLevel(mitm::levelOverride >= 0 ? mitm::levelOverride + 1 : mitm::tmpl[4] + 1, "serial"); break;
      case '-': if (kMitm) requestLevel(mitm::levelOverride >= 0 ? mitm::levelOverride - 1 : mitm::tmpl[4] - 1, "serial"); break;
      case 'w': Serial.printf("-- splunk: %s\n", hec::statusLine().c_str()); break;
      case 't':
        hec::push(hec::envelope("diesel_heater:stats", "\"kind\":\"test\",\"note\":\"key t\""));
        Serial.println("-- test event queued");
        break;
      case 'u': {
        static bool on = !kMitm;
        on = !on;
        if (on) gpio_pullup_en((gpio_num_t)kRxPin);
        else gpio_pullup_dis((gpio_num_t)kRxPin);
        Serial.printf("-- GPIO%d internal pull-up %s\n", kRxPin, on ? "ON" : "off");
        break;
      }
      case 'U':
        upd::check(true);
        Serial.printf("-- update check: %s\n", upd::lastResult.c_str());
        break;
      case 'S': requestCommand(Cmd::Start, "serial"); break;
      case 'P':
        auth::reset("USB serial key P");
        Serial.println("-- controls password off");
        break;
      case 'X': requestCommand(Cmd::Stop, "serial"); break;
      case 'f':
        hec::fullRate = !hec::fullRate;
        Serial.printf("-- splunk rate %s\n", hec::fullRate ? "full (every exchange)" : "limited");
        break;
    }
  }

  if (levelLogPending && now - levelLogAtMs > 2000) {
    levelLogPending = false;
    char b[220];
    snprintf(b, sizeof b, "\"kind\":\"command\",\"action\":\"level\",\"result\":\"set\",\"level\":%d,\"origin\":\"%s\"",
             mitm::levelOverride, levelLogOrigin.c_str());
    elog::add('i', "level set to %d, from %s", mitm::levelOverride, levelLogOrigin.c_str());
    hec::push(hec::envelope("diesel_heater:command", String(b)));
  }

  static uint32_t lastStatsMs = 0;
  if (now - lastStatsMs > 60000) {
    lastStatsMs = now;
    printStats();
    sendStatsEvent();
  }

  // Report Wi-Fi coming up or dropping, once per change.
  static bool wasUp = false;
  bool up = WiFi.status() == WL_CONNECTED;
  if (hec::enabled && up != wasUp) {
    wasUp = up;
    elog::add(up ? 'i' : 'w', "Wi-Fi %s %s", up ? "up" : "down", up ? WiFi.localIP().toString().c_str() : "");
  }

  logChanges(now);
  updateStateLed(now);
  if (kTxEnabled) lvcLoop(now);
}
