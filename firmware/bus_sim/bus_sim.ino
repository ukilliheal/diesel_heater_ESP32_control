// Bench simulator of the heater's blue wire: plays the LCD display AND the heater, so heater_link
// can be tested on the desk without touching the real heater.
//
//  - As the display: sends a controller frame every 312 ms (like the real one), with the level,
//    mode, room temperature and a one-shot start/stop you set from the serial monitor.
//  - As the heater: answers controller frames ~45 ms later, from a model of the HCALORY ECU built
//    from the 2026-12-11 run: preheat, ignition, running, post glow, cooldown, E-08 on a lost link.
//
// Two builds (build.sh sim [--split]):
//  - one wire (SIM_SPLIT=0): display and heater share one bus, like the real wire before it was
//    cut. The heater answers its own display and anyone else's frames (heater_link --tap).
//  - split (SIM_SPLIT=1): display and heater on separate wires, like the cut wire, to test
//    heater_link --mitm in between. The heater answers only what arrives on the heater wire; the
//    display reports what it gets back on its own wire.
//
// Bench wiring (3.3 V, no heater; each bus gets one 10k pull-up to 3V3):
//   one wire: sim GPIO4 -- heater_link GPIO16
//   split:    sim GPIO4 (heater) -- heater_link GPIO16, sim GPIO5 (display) -- heater_link GPIO4
//   and GND -- GND. (Original ESP32 as the sim: GPIO16 for the heater, GPIO17 for the display.)
//
// Keys (115200): s start  x stop  + - level  m thermostat/fixed  [ ] room temp  d display on/off
//                f time x1/x10  q quiet/verbose  ? status

#include <HardwareSerial.h>
#include <blue_wire.h>
#include <heater_model.h>

#ifndef SIM_SPLIT
#define SIM_SPLIT 0
#endif
constexpr bool kSplit = SIM_SPLIT;
#if CONFIG_IDF_TARGET_ESP32S3
constexpr int kHeaterPin = 4, kDisplayPin = 5;
#else
constexpr int kHeaterPin = 16, kDisplayPin = 17;
#endif
constexpr uint32_t kBaud = 25000, kPeriodMs = 312, kReplyDelayMs = 45, kDisplayWaitMs = 250;

HardwareSerial heaterBus(1), displayBus(2);
HardwareSerial& displayOut() { return kSplit ? displayBus : heaterBus; }
bw::FrameFinder heaterFinder, displayFinder;
bw::HeaterModel heater;

// The simulated display's settings (values from the real controller).
uint8_t display[bw::kFrameLen] = {0x76, 0x16, 0x00, 0x00, 8, 10, 54, 0x05, 0x46, 0x10, 0xCC, 120, 1,
                                  0xCD, 8, 35, 5, 0, 0xEB, 0x47, 0x00, 0xC8, 0, 0};
bool displayOn = true, verbose = false;
uint8_t displayCmd = 0;  // one-shot command for the next display frame
int roomC = 23;
float timeScale = 1;

uint8_t sentCtl[bw::kFrameLen], sentHtr[bw::kFrameLen], displaySaw[bw::kFrameLen];
uint32_t sentCtlMs = 0, sentHtrMs = 0, lastHeaterRxMs = 0, lastDisplayRxMs = 0, lastDisplayMs = 0;
uint32_t displaySawMs = 0, replyAtMs = 0;
bool replyDue = false, displayAwaiting = false, displayHasSeen = false;
uint8_t reply[bw::kFrameLen];
uint32_t foreignFrames = 0, ownFrames = 0, displayGot = 0, displayMissed = 0;

void send(HardwareSerial& bus, const uint8_t* f, uint8_t* copy, uint32_t* atMs) {
  memcpy(copy, f, bw::kFrameLen);
  *atMs = millis();
  bus.write(f, bw::kFrameLen);
  bus.flush();
}

bool isEcho(const uint8_t* f, const uint8_t* sent, uint32_t sentMs) {
  return millis() - sentMs < 100 && !memcmp(f, sent, bw::kFrameLen);
}

void controllerFrame(const uint8_t* c, bool foreign) {
  uint8_t before = heater.state;
  heater.onControllerFrame(c, reply);
  replyDue = true;
  replyAtMs = millis() + kReplyDelayMs;
  if (foreign) {
    foreignFrames++;
    if (c[2] || verbose || heater.state != before) {
      const char* cmd = c[2] == bw::kCmdStart ? "START" : c[2] == bw::kCmdStop ? "STOP" : c[2] ? "?" : "none";
      Serial.printf("<- controller frame from heater_link: cmd=%s set=%d %s -> heater state %u %s\n", cmd, c[4],
                    c[13] == 0x32 ? "thermostat" : "fixed", heater.state, bw::runStateName(heater.state));
    }
  }
}

void sendDisplayFrame() {
  display[2] = displayCmd;
  display[3] = display[13] == 0x32 ? (uint8_t)roomC : 0;
  bw::sealCrc(display);
  send(displayOut(), display, sentCtl, &sentCtlMs);
  ownFrames++;
  if (displayCmd) Serial.printf("-> display sent %s\n", displayCmd == bw::kCmdStart ? "START" : "STOP");
  displayCmd = 0;
  if (kSplit) displayAwaiting = true;    // a reply should come back on the display wire
  else controllerFrame(display, false);  // one wire: we are also the heater, answer our display
}

void printStatus() {
  uint8_t f[bw::kFrameLen];
  char line[300];
  heater.buildReply(f);
  bw::describeHeater(f, line, sizeof line);
  Serial.printf("[sim x%.0f%s] display %s set=%u %s room=%dC | heater: %s | frames own=%lu from-link=%lu\n",
                timeScale, kSplit ? " split" : "", displayOn ? "on" : "OFF", display[4],
                display[13] == 0x32 ? "thermostat" : "fixed", roomC, line, ownFrames, foreignFrames);
  if (kSplit) {
    uint32_t age = millis() - displaySawMs;
    Serial.printf("           display sees: %s (%s), replies %lu, missed %lu\n",
                  displayHasSeen ? bw::runStateName(displaySaw[2]) : "nothing yet",
                  displayHasSeen ? (age < 1000 ? "fresh" : "STALE") : "-", displayGot, displayMissed);
  }
}

void setup() {
  Serial.begin(115200);
  delay(500);
  heaterBus.setRxBufferSize(1024);
  heaterBus.begin(kBaud, SERIAL_8N1, kHeaterPin, kHeaterPin);  // same pin RX/TX: one-wire, open drain
  if (kSplit) {
    displayBus.setRxBufferSize(1024);
    displayBus.begin(kBaud, SERIAL_8N1, kDisplayPin, kDisplayPin);
  }
  if (kSplit)
    Serial.printf("\nBus simulator, SPLIT: heater on GPIO%d, display on GPIO%d, %lu baud\n", kHeaterPin, kDisplayPin, kBaud);
  else
    Serial.printf("\nBus simulator, one wire: display + heater on GPIO%d, %lu baud\n", kHeaterPin, kBaud);
  Serial.println("Keys: s start  x stop  + - level  m mode  [ ] room  d display on/off  f time x1/x10  q verbose  ? status");
}

void loop() {
  uint32_t now = millis();
  uint8_t f[bw::kFrameLen];

  // Heater wire: controller frames for our heater.
  while (heaterBus.available()) {
    int b = heaterBus.read();
    if (b < 0) break;
    lastHeaterRxMs = millis();
    if (!heaterFinder.push((uint8_t)b, f)) continue;
    if (isEcho(f, sentCtl, sentCtlMs) || isEcho(f, sentHtr, sentHtrMs)) continue;
    if (bw::looksLikeHeaterFrame(f)) {
      Serial.println("<- a heater frame on the heater wire that we didn't send");
      continue;
    }
    controllerFrame(f, true);
  }

  // Display wire (split only): what comes back to our display.
  while (kSplit && displayBus.available()) {
    int b = displayBus.read();
    if (b < 0) break;
    lastDisplayRxMs = millis();
    if (!displayFinder.push((uint8_t)b, f) || isEcho(f, sentCtl, sentCtlMs)) continue;
    if (!bw::looksLikeHeaterFrame(f)) {
      Serial.println("<- display wire: a controller frame that isn't ours");
      continue;
    }
    uint8_t prevState = displayHasSeen ? displaySaw[2] : 255;
    memcpy(displaySaw, f, bw::kFrameLen);
    displaySawMs = millis();
    displayHasSeen = true;
    displayGot++;
    displayAwaiting = false;
    if (f[2] != prevState)
      Serial.printf("== display now shows: state %u %s%s\n", f[2], bw::runStateName(f[2]),
                    f[17] >= 2 ? " (fault)" : "");
  }
  if (kSplit && displayAwaiting && now - sentCtlMs > kDisplayWaitMs) {
    displayAwaiting = false;
    displayMissed++;
    if (displayMissed == 1 || displayMissed % 20 == 0)
      Serial.printf("!! display got no reply (%lu missed so far): a real display would show a link fault\n", displayMissed);
  }

  if (replyDue && (int32_t)(now - replyAtMs) >= 0) {
    replyDue = false;
    send(heaterBus, reply, sentHtr, &sentHtrMs);
    if (verbose) {
      char line[300];
      bw::describeHeater(reply, line, sizeof line);
      Serial.printf("   reply: %s\n", line);
    }
  }

  // Display frames every 312 ms, only onto a quiet wire and (one wire) not while our reply is due.
  uint32_t quietSince = kSplit ? lastDisplayRxMs : lastHeaterRxMs;
  if (displayOn && now - lastDisplayMs >= kPeriodMs && (kSplit || !replyDue) && now - quietSince > 20) {
    lastDisplayMs = now;
    sendDisplayFrame();
  }

  static uint32_t lastStepMs = now;
  heater.step((now - lastStepMs) / 1000.0f * timeScale);
  lastStepMs = now;

  static uint8_t lastState = 0;
  if (heater.state != lastState) {
    Serial.printf("== heater state %u -> %u %s%s\n", lastState, heater.state, bw::runStateName(heater.state),
                  heater.errCode >= 2 ? " (fault E-08: lost controller)" : "");
    lastState = heater.state;
  }

  while (Serial.available()) {
    switch (Serial.read()) {
      case 's': displayCmd = bw::kCmdStart; break;
      case 'x': displayCmd = bw::kCmdStop; break;
      case '+': if (display[4] < 35) display[4]++; printStatus(); break;
      case '-': if (display[4] > 8) display[4]--; printStatus(); break;
      case 'm': display[13] = display[13] == 0x32 ? 0xCD : 0x32; printStatus(); break;
      case '[': roomC--; printStatus(); break;
      case ']': roomC++; printStatus(); break;
      case 'd': displayOn = !displayOn; printStatus(); break;
      case 'f': timeScale = timeScale == 1 ? 10 : 1; printStatus(); break;
      case 'q': verbose = !verbose; break;
      case '?': printStatus(); break;
    }
  }

  static uint32_t lastStatusMs = 0;
  if (now - lastStatusMs > 5000) {
    lastStatusMs = now;
    printStatus();
  }
}
