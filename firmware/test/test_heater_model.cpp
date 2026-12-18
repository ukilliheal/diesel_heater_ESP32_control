// Native test of the command frame builder and the bench heater model.
//   c++ -std=c++17 -Wall -I ../libraries/HeaterProto/src test_heater_model.cpp -o /tmp/t && /tmp/t
#include <assert.h>
#include <stdio.h>

#include "heater_model.h"

static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

// The real display frame from 2026-12-11 (level 8, fixed Hz).
static const uint8_t kDisplay[24] = {0x76, 0x16, 0x00, 0x00, 0x08, 0x0A, 0x36, 0x05, 0x46, 0x10, 0xCC, 0x78,
                                     0x01, 0xCD, 0x08, 0x23, 0x05, 0x00, 0xEB, 0x47, 0x00, 0xC8, 0x60, 0x6C};

// Feed display frames every 312 ms for `seconds`, returning the last reply.
static void run(bw::HeaterModel& h, const uint8_t* ctl, float seconds, uint8_t* reply) {
  for (float t = 0; t < seconds; t += 0.312f) {
    h.step(0.312f);
    h.onControllerFrame(ctl, reply);
  }
}

int main() {
  CHECK(bw::crcOk(kDisplay), "captured display frame CRC");

  uint8_t start[24], stop[24], reply[24];
  bw::makeCommandFrame(kDisplay, bw::kCmdStart, start);
  bw::makeCommandFrame(kDisplay, bw::kCmdStop, stop);
  CHECK(bw::crcOk(start) && start[2] == 0xA0 && !memcmp(start + 3, kDisplay + 3, 19), "start frame = display frame + A0");
  CHECK(bw::crcOk(stop) && stop[2] == 0x05, "stop frame");

  bw::HeaterModel h;
  h.onControllerFrame(kDisplay, reply);
  CHECK(bw::crcOk(reply) && bw::looksLikeHeaterFrame(reply) && reply[2] == 0, "idle reply valid, state 0");
  CHECK(fabsf(h.fixedTargetHz() - 1.7f) < 0.01f, "level 8 -> 1.7 Hz (got %.2f)", h.fixedTargetHz());

  h.onControllerFrame(stop, reply);
  CHECK(reply[2] == 0, "stop while off is ignored");

  h.onControllerFrame(start, reply);
  CHECK(reply[2] == 1, "start acknowledged in the same reply (got %u)", reply[2]);
  run(h, kDisplay, 6, reply);
  CHECK(reply[2] == 2, "glow preheat after ~5 s (got %u)", reply[2]);
  CHECK(bw::u16(reply, 14) > 100, "glow plug drawing current");
  run(h, kDisplay, 165, reply);  // preheat is 161 s
  CHECK(reply[2] == 4, "ignited after preheat (got %u)", reply[2]);
  run(h, kDisplay, 115, reply);
  CHECK(reply[2] == 5, "running after heating up (got %u)", reply[2]);
  run(h, kDisplay, 60, reply);
  CHECK(fabsf(reply[16] / 10.0f - 1.7f) < 0.15f, "running at level 8 settles near 1.7 Hz (got %.1f)", reply[16] / 10.0f);

  uint8_t lvl35[24];
  memcpy(lvl35, kDisplay, 24);
  lvl35[4] = 35;
  bw::sealCrc(lvl35);
  run(h, lvl35, 60, reply);
  CHECK(reply[16] >= 53, "level 35 reaches ~5.4 Hz within a minute (got %.1f)", reply[16] / 10.0f);
  CHECK(reply[19] == 54, "byte 19 reports the 5.4 Hz target (got %u)", reply[19]);

  h.onControllerFrame(start, reply);
  CHECK(reply[2] == 5, "start while running is ignored");
  h.onControllerFrame(stop, reply);
  CHECK(reply[2] == 7, "stop -> post glow (got %u)", reply[2]);
  run(h, kDisplay, 155, reply);
  CHECK(reply[2] == 8, "cooldown after post glow (got %u)", reply[2]);
  run(h, kDisplay, 600, reply);
  CHECK(reply[2] == 0, "off once cool (got %u)", reply[2]);

  // Lost controller while running: E-08 and shut down.
  bw::HeaterModel h2;
  h2.onControllerFrame(start, reply);
  run(h2, kDisplay, 10, reply);
  for (int i = 0; i < 40; i++) h2.step(0.312f);  // 12.5 s with no frames
  h2.buildReply(reply);
  CHECK(reply[17] == 8 && reply[2] == 7, "lost link -> E-08 and stopping (err %u state %u)", reply[17], reply[2]);

  printf(fails ? "%d FAILED\n" : "OK: command frames and heater model\n", fails);
  return fails != 0;
}
