// Optional signed updates (from v11). Off unless this folder has update_key.h.
//
// With update_key.h (made by tools/update_key.py new; gitignored, one key per owner) the board
// installs only images signed with the matching private key: Gitea releases and pushes from a
// computer (ArduinoOTA) alike. Anything else is refused before it can run, however it arrived
// (a tampered download, a fake server, a compromised release page). The private key never
// leaves the owner's computer; tools/release.sh and build.sh --ota sign with it.
//
// Without update_key.h, updates work as before (unsigned). The Update library is always built
// with UPDATE_SIGN (build_opt.h), so the check is there to switch on.
//
// Scheme: ECDSA P-256 over SHA-256, the signature (DER, zero-padded to 512 bytes) appended to the
// image: the ESP32 Arduino core's own format (tools/bin_signing.py).
//
// Not secure boot: anyone with the board and a USB cable can still flash it.
#pragma once

#include <Update.h>

#if defined(UPDATE_SIGN) && __has_include("update_key.h")
#include "update_key.h"
#define SIGNED_UPDATES 1

namespace signing {
constexpr bool kOn = true;
UpdaterECDSAVerifier* verifier = nullptr;
bool ready = false;  // the check is installed: only then may an update start

// Before any update can start (setup, ahead of OTA and Gitea). A key that doesn't parse makes
// the verifier reject everything: closed, not open.
void begin() {
  verifier = new UpdaterECDSAVerifier(PUBLIC_KEY, PUBLIC_KEY_LEN, HASH_SHA256);
  ready = Update.installSignature(verifier);
  Serial.printf("-- updates: only images signed with this board's key%s\n",
                ready ? "" : " (the check didn't install: all updates refused)");
}
}  // namespace signing

#else
#define SIGNED_UPDATES 0

namespace signing {
constexpr bool kOn = false;
constexpr bool ready = true;
void begin() {}
}  // namespace signing

#endif
