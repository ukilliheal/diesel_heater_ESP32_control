// A simple model of the HCALORY heater's ECU, for bench simulation. Timings and values come from
// the run recorded on 2026-12-11 (see README.md, "Findings from the first runs").
// It is not a combustion model: it only has to answer a controller convincingly.
// Plain C++, no Arduino dependencies, so it is unit tested on the Mac too.
#pragma once

#include <math.h>
#include <stdint.h>
#include <string.h>

#include "blue_wire.h"

namespace bw {

class HeaterModel {
 public:
  // Phase lengths in seconds, from the real run.
  float startAckS = 5, preheatS = 161, pumpStartS = 80, heatingUpS = 112, postGlowS = 150;
  float floorHz = 1.7f;       // this ECU never ran below 1.7 Hz, whatever the controller said
  float slewHzPerS = 0.1f;    // pump rate moves about 0.1 Hz per second toward its target
  float linkTimeoutS = 10;    // no controller frame this long while active: E-08, shut down
  float ambientC = 30, battV = 13.9f;

  uint8_t state = 0, errCode = 0;
  float tInState = 0, pumpHz = 0, fanRpm = 0, hxC = 34, glowV = 0, glowA = 0.04f;
  float sinceFrameS = 0;
  uint8_t last[kFrameLen] = {0x76, 0x16, 0, 0, 8, 10, 54, 0x05, 0x46, 0x10, 0xCC, 120, 1, 0xCD, 8, 35, 5, 0, 0xEB, 0x47, 0x00, 0xC8, 0, 0};
  bool haveFrame = false;

  // A controller frame arrived: take its settings, act on its command, build the reply.
  void onControllerFrame(const uint8_t* c, uint8_t* reply) {
    memcpy(last, c, kFrameLen);
    haveFrame = true;
    sinceFrameS = 0;
    if (c[2] == kCmdStart && canStart(state)) {
      errCode = 0;
      enter(1);
    } else if (c[2] == kCmdStop && canStop(state)) {
      enter(7);
    }
    buildReply(reply);
  }

  // Advance the model by dt seconds.
  void step(float dt) {
    tInState += dt;
    sinceFrameS += dt;
    float pMax = last[6] / 10.0f;
    switch (state) {
      case 0:
        target(0, 0, ambientC, dt, 60);
        glowV = 0, glowA = 0.04f;
        break;
      case 1:
        target(0, tInState > 3 ? 1700 : 0, hxC, dt, 2);
        if (tInState >= startAckS) enter(2);
        break;
      case 2: {  // glow plug ramps, fan low, fuel starts late in the phase
        float k = fminf(tInState / preheatS, 1);
        glowV = 0.3f + 6.4f * k;
        glowA = 1.2f + 5.9f * sqrtf(k);
        float p = tInState > pumpStartS ? 1.0f + 0.2f * (tInState - pumpStartS) / (preheatS - pumpStartS) : 0;
        pumpHz = p;
        target(pumpHz, 1330, ambientC + 2, dt, 30);
        if (tInState >= preheatS) {
          hxC = 51;
          enter(4);
        }
        break;
      }
      case 4:  // ignited: full power until the exchanger is hot
        glowV = tInState < 20 ? 6.7f : 0, glowA = tInState < 20 ? 7.1f : 0.03f;
        slew(pMax, dt);
        fanRpm = fanFor(pumpHz);
        hxC += (133 - 51) / heatingUpS * dt;
        if (tInState >= heatingUpS) enter(5);
        break;
      case 5:
        glowV = 0, glowA = 0.03f;
        slew(runTargetHz(), dt);
        fanRpm = fanFor(pumpHz);
        hxC += (hxFor(pumpHz) - hxC) * fminf(dt / 60, 1);
        break;
      case 7:  // post glow: fuel off, glow plug warm, fan low
        pumpHz = 0, glowV = 0.3f, glowA = 0.95f, fanRpm = 1920;
        hxC += (130 - hxC) * fminf(dt / 60, 1);
        if (tInState >= postGlowS) enter(8);
        break;
      case 8:  // cooldown until the exchanger is below ~64 C
        pumpHz = 0, glowV = 0, glowA = 0.03f, fanRpm = 2900;
        hxC += (ambientC - hxC) * fminf(dt / 120, 1);
        if (hxC < 64) enter(0);
        break;
    }
    if (state >= 1 && state <= 5 && sinceFrameS > linkTimeoutS) {  // lost the controller
      errCode = 8;
      enter(7);
    }
  }

  void buildReply(uint8_t* f) const {
    memset(f, 0, kFrameLen);
    f[0] = 0x76, f[1] = 0x16;
    f[2] = state;
    f[3] = errCode >= 2 ? errCode : (state == 0 ? 0 : 1);
    float v = battV - (glowA > 1 ? glowA * 0.17f : 0) - pumpHz * 0.05f;
    put16(f, 4, (uint16_t)lroundf(v * 10));
    put16(f, 6, (uint16_t)lroundf(fanRpm));
    put16(f, 8, (uint16_t)lroundf(fanRpm > 0 ? 1.0f + fanRpm / 1200 : 0));
    put16(f, 10, (uint16_t)lroundf(hxC));
    put16(f, 12, (uint16_t)lroundf(glowV * 10));
    put16(f, 14, (uint16_t)lroundf(glowA * 100));
    f[16] = (uint8_t)lroundf(pumpHz * 10);
    f[17] = errCode;
    f[18] = last[21];                                   // seen: altitude low byte
    f[19] = last[13] == 0x32 ? last[4] : (uint8_t)lroundf(fixedTargetHz() * 10);
    f[20] = 0x64, f[21] = 0x00;
    sealCrc(f);
  }

  // Fixed-Hz target from the level (Tx byte 4), as measured: 1.7 Hz at 8 up to max at 35.
  float fixedTargetHz() const {
    float pMax = last[6] / 10.0f;
    float lo = fmaxf(floorHz, last[5] / 10.0f);
    int set = last[4] < 8 ? 8 : last[4] > 35 ? 35 : last[4];
    return lo + (set - 8) / 27.0f * (pMax - lo);
  }

 private:
  bool thermoHigh = true;

  void enter(uint8_t s) {
    state = s;
    tInState = 0;
    if (s == 0) fanRpm = 0;
  }
  void slew(float targetHz, float dt) {
    float d = targetHz - pumpHz, m = slewHzPerS * dt;
    pumpHz += d > m ? m : d < -m ? -m : d;
  }
  void target(float pump, float fan, float hx, float dt, float tau) {
    pumpHz = pump;
    fanRpm += (fan - fanRpm) * fminf(dt / tau, 1);
    hxC += (hx - hxC) * fminf(dt / tau, 1);
  }
  float runTargetHz() {
    float pMax = last[6] / 10.0f, lo = fmaxf(floorHz, last[5] / 10.0f);
    if (last[13] != 0x32) return fixedTargetHz();
    int room = (int8_t)last[3], set = (int8_t)last[4];  // thermostat, 2 C window
    if (room <= set - 1) thermoHigh = true;
    if (room >= set + 1) thermoHigh = false;
    return thermoHigh ? pMax : lo;
  }
  float fanFor(float hz) const { return 1920 + (hz - 1.7f) * (4300 - 1920) / (5.4f - 1.7f); }
  float hxFor(float hz) const { return 120 + 23 * hz; }
};

}  // namespace bw
