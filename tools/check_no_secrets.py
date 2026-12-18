"""Fail if any secret from heater_link/home_config.h appears in a firmware image.

  python3 tools/check_no_secrets.py firmware/heater_link/build-mode2-release/heater_link.ino.bin
Prints which setting leaked (by name), never its value.
"""
import pathlib
import re
import sys

cfg = (pathlib.Path(__file__).resolve().parents[1] / "firmware" / "heater_link" / "home_config.h").read_text()
secrets = {k: v for k, v in re.findall(r'^\s*#define\s+(HOME_SSID|HOME_PASS|HEC_TOKEN|OTA_PASSWORD)\s+"([^"]*)"', cfg, re.M) if len(v) >= 4}
bad = 0
for path in sys.argv[1:]:
    data = pathlib.Path(path).read_bytes()
    leaked = [k for k, v in secrets.items() if v.encode() in data]
    print(f"{path}: {'LEAKS ' + ', '.join(leaked) if leaked else 'no secrets found'} (checked {len(secrets)} settings)")
    bad += bool(leaked)
sys.exit(1 if bad else 0)
