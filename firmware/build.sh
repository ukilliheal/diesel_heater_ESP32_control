#!/bin/bash
# Build (and optionally flash) the heater firmware.
#   ./build.sh link                    heater_link, listen only (the first board, DevKit V1; resistor divider)
#   ./build.sh link --tap              heater_link tap: sends start/stop alongside the display
#                                      (level converter channel 1)
#   ./build.sh link --mitm             heater_link man in the middle: blue wire cut, converter
#                                      channels 1 (heater, GPIO16) and 2 (display, GPIO4)
#   ./build.sh link ... --s3           heater_link for an ESP32-S3 Super Mini (4 MB): heater side
#                                      GPIO4, display side GPIO5; serial over its own USB port
#   ./build.sh sim                     bus_sim for the ESP32-S3 Super Mini: display + heater on one wire
#   ./build.sh sim --split             bus_sim with display and heater on separate wires (tests --mitm)
#   ./build.sh sim --esp32 [--split]   bus_sim for an original ESP32
#   add --upload PORT to flash, e.g. --upload /dev/cu.usbserial-0001
#   or (heater_link) --ota [HOST] to flash over Wi-Fi (default heater.local; heater must be off).
#   The OTA password comes from heater_link/home_config.h and is never printed.
#   --release builds heater_link without home_config.h (no secrets in the image), for Gitea
#   releases (tools/release.sh). heater_link always uses the min_spiffs layout (two 1.9 MB app
#   slots): USB, OTA and releases must all match, or OTA breaks.
set -euo pipefail
cd "$(dirname "$0")"
what=${1:?usage: build.sh link|sim [--tap|--mitm] [--split] [--esp32] [--upload PORT]}; shift
mode=0; split=0; target=s3; port=""; ota=""; release=0; s3=0
while [ $# -gt 0 ]; do
  case "$1" in
    --tap) mode=1 ;;
    --mitm) mode=2 ;;
    --split) split=1 ;;
    --release) release=1 ;;
    --esp32) target=esp32 ;;
    --s3) s3=1 ;;
    --upload) port=${2:?--upload needs a port}; shift ;;
    --ota) if [ $# -gt 1 ] && [ "${2#--}" = "$2" ]; then ota=$2; shift; else ota=heater.local; fi ;;
    *) echo "unknown option $1"; exit 1 ;;
  esac
  shift
done
case "$what" in
  link) sketch=heater_link; fqbn=esp32:esp32:esp32:PartitionScheme=min_spiffs
        out=build-mode$mode
        if [ $s3 = 1 ]; then fqbn=esp32:esp32:esp32s3:PartitionScheme=min_spiffs,FlashSize=4M,CDCOnBoot=cdc; out=$out-s3; fi
        if [ $release = 1 ]; then out=$out-release; fi
        flags="-DLINK_MODE=$mode -DRELEASE_BUILD=$release" ;;
  sim)  sketch=bus_sim; flags="-DSIM_SPLIT=$split"
        if [ $target = s3 ]; then fqbn=esp32:esp32:esp32s3:CDCOnBoot=cdc; out=build-s3-split$split
        else fqbn=esp32:esp32:esp32; out=build-esp32-split$split; fi ;;
  *) echo "usage: build.sh link|sim ..."; exit 1 ;;
esac
if [ "$sketch" = heater_link ]; then python3 -I ../tools/gen_changelog.py; fi  # CHANGELOG.md -> changelog.h
arduino-cli compile --fqbn "$fqbn" --libraries libraries \
  --build-property "compiler.cpp.extra_flags=$flags" \
  --build-path ".cache/$sketch-$out" --output-dir "$sketch/$out" "$sketch"
if [ -n "$port" ]; then
  arduino-cli upload --fqbn "$fqbn" -p "$port" --input-dir "$sketch/$out" "$sketch"
fi
if [ -n "$ota" ]; then
  [ "$sketch" = heater_link ] || { echo "--ota is for heater_link"; exit 1; }
  pass=$(sed -n 's/^#define OTA_PASSWORD "\([^"]*\)".*/\1/p' heater_link/home_config.h)
  [ -n "$pass" ] || { echo "no OTA_PASSWORD in heater_link/home_config.h"; exit 1; }
  espota="$HOME/Library/Arduino15/packages/esp32/hardware/esp32/4.0.0/tools/espota.py"
  echo "OTA upload to $ota (refused while the heater is running)..."
  img="$sketch/$out/$sketch.ino.bin"
  if [ -f heater_link/update_key.h ]; then  # signed updates (signing.h): the board refuses unsigned pushes
    cp "$img" "$sketch/$out/$sketch.signed.bin"
    img="$sketch/$out/$sketch.signed.bin"
    python3 ../tools/update_key.py sign "$img" || exit 1
  fi
  python3 "$espota" -r -i "$ota" -p 3232 --auth="$pass" -f "$img"
fi
