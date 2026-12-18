// Chinese diesel heater "blue wire" protocol helpers.
// Byte meanings from Ray Jones, "Hacking the Chinese Diesel Heater Communications Protocol"
// Rev 9 (2018). Plain C++ with no Arduino dependencies, so it can be unit tested on the Mac.
#pragma once

#include <stdint.h>
#include <stdio.h>
#include <string.h>

namespace bw {

constexpr int kFrameLen = 24;

// CRC-16/MODBUS: init 0xFFFF, reflected poly 0xA001, over bytes 0..21, stored big-endian.
inline uint16_t crc16Modbus(const uint8_t* d, size_t n) {
  uint16_t crc = 0xFFFF;
  for (size_t i = 0; i < n; i++) {
    crc ^= d[i];
    for (int b = 0; b < 8; b++) crc = (crc & 1) ? (crc >> 1) ^ 0xA001 : crc >> 1;
  }
  return crc;
}

inline bool crcOk(const uint8_t* f) {
  uint16_t c = crc16Modbus(f, 22);
  return f[22] == (c >> 8) && f[23] == (c & 0xFF);
}

inline uint16_t u16(const uint8_t* f, int i) { return (uint16_t(f[i]) << 8) | f[i + 1]; }

inline void put16(uint8_t* f, int i, uint16_t v) {
  f[i] = v >> 8;
  f[i + 1] = v & 0xFF;
}

// Writes the CRC into bytes 22-23.
inline void sealCrc(uint8_t* f) { put16(f, 22, crc16Modbus(f, 22)); }

// Controller command byte (Tx byte 2): sent for one frame only, 00 otherwise.
constexpr uint8_t kCmdNone = 0x00, kCmdStart = 0xA0, kCmdStop = 0x05;

// A copy of the display's latest frame with only the command byte changed, so every setting the
// heater gets is exactly what the display is already sending.
inline void makeCommandFrame(const uint8_t* displayFrame, uint8_t cmd, uint8_t* out) {
  memcpy(out, displayFrame, kFrameLen);
  out[2] = cmd;
  sealCrc(out);
}

// Run states (Rx byte 2) and what a controller may ask for in each.
inline bool canStart(uint8_t state) { return state == 0; }
inline bool canStop(uint8_t state) { return state >= 1 && state <= 5; }
inline bool isStoppingOrOff(uint8_t state) { return state == 0 || state >= 6; }

// Heater replies carry 0x64 0x00 in bytes 20-21 (constant in every capture so far).
// Controller frames carry altitude there. Used only as a cross-check on the timing.
inline bool looksLikeHeaterFrame(const uint8_t* f) { return f[20] == 0x64 && f[21] == 0x00; }

inline const char* runStateName(uint8_t s) {
  switch (s) {
    case 0: return "Off";
    case 1: return "Start ack";
    case 2: return "Glow preheat";
    case 3: return "Ignition failed, retrying";
    case 4: return "Ignited, heating up";
    case 5: return "Running";
    case 6: return "Stop ack";
    case 7: return "Stopping (post glow)";
    case 8: return "Cooldown";
    default: return "?";
  }
}

// Rx byte 17. The controller displays E-(code-1).
inline const char* errorName(uint8_t e) {
  switch (e) {
    case 0: return "no error";
    case 1: return "no error, started";
    case 2: return "voltage too low";
    case 3: return "voltage too high";
    case 4: return "glow plug failure";
    case 5: return "pump failure";
    case 6: return "overheat";
    case 7: return "fan motor failure";
    case 8: return "serial link lost";
    case 9: return "flame out";
    case 10: return "temperature sensor failure";
    case 11: return "ignition failed";
    case 12: return "first ignition attempt failed";
    case 13: return "excess fuel usage";
    default: return "?";
  }
}

inline int hexLine(const uint8_t* f, char* out, size_t n) {
  int w = 0;
  for (int i = 0; i < kFrameLen && w < (int)n; i++) w += snprintf(out + w, n - w, "%02X ", f[i]);
  if (w > 0 && w <= (int)n) out[w - 1] = 0;  // drop trailing space
  return w;
}

// Controller -> heater frame.
inline int describeController(const uint8_t* f, char* out, size_t n) {
  const char* cmd = f[2] == 0xA0 ? "START" : f[2] == 0x05 ? "STOP" : f[2] == 0x00 ? "none" : "?";
  const char* mode = f[13] == 0x32 ? "thermostat" : f[13] == 0xCD ? "fixed Hz" : "?";
  return snprintf(out, n,
                  "%s cmd=%s room=%dC set=%dC mode=%s pump=%.1f-%.1fHz fan=%u-%urpm "
                  "sys=%.1fV SN-%u limits=%d-%dC PF-%u prime=%s b18-19=%04X alt=%um",
                  f[0] == 0x76 ? "LCD" : f[0] == 0x78 ? "rotary" : "?", cmd, (int8_t)f[3],
                  (int8_t)f[4], mode, f[5] / 10.0, f[6] / 10.0, u16(f, 7), u16(f, 9), f[11] / 10.0,
                  f[12], (int8_t)f[14], (int8_t)f[15], f[16], f[17] == 0x5A ? "YES" : "no",
                  u16(f, 18), u16(f, 20));
}

// Heater -> controller frame.
inline int describeHeater(const uint8_t* f, char* out, size_t n) {
  char err[48];
  if (f[17] >= 2)
    snprintf(err, sizeof err, "E-%02u %s", f[17] - 1, errorName(f[17]));
  else
    snprintf(err, sizeof err, "%s", errorName(f[17]));
  return snprintf(out, n,
                  "state=%u %s | err=%s (b3=%u) | supply=%.1fV fan=%urpm %.1fV | "
                  "hx=%dC | glow=%.1fV %.2fA | pump=%.1fHz fixedHz=%.1f b20=%u",
                  f[2], runStateName(f[2]), err, f[3], u16(f, 4) / 10.0, u16(f, 6),
                  u16(f, 8) / 10.0, (int16_t)u16(f, 10), u16(f, 12) / 10.0, u16(f, 14) / 100.0,
                  f[16] / 10.0, f[19] / 10.0, f[20]);
}

// Finds CRC-valid 24-byte frames in a byte stream, resyncing a byte at a time.
class FrameFinder {
 public:
  uint32_t droppedBytes = 0;  // bytes skipped while hunting for a header
  uint32_t crcFails = 0;      // header looked right but the CRC did not match

  // Feed one byte. Returns true and fills `frame` when a valid frame completes.
  bool push(uint8_t b, uint8_t* frame) {
    buf_[len_++] = b;
    while (len_ > 0) {
      if (buf_[0] != 0x76 && buf_[0] != 0x78) { drop(); continue; }
      if (len_ >= 2 && buf_[1] != 0x16) { drop(); continue; }
      if (len_ < kFrameLen) return false;
      if (crcOk(buf_)) {
        memcpy(frame, buf_, kFrameLen);
        len_ = 0;
        return true;
      }
      crcFails++;
      drop();
    }
    return false;
  }

 private:
  void drop() {
    memmove(buf_, buf_ + 1, --len_);
    droppedBytes++;
  }
  uint8_t buf_[kFrameLen];
  int len_ = 0;
};

}  // namespace bw
