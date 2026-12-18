"""One-time Splunk setup for the heater: an index, an HEC token, and the sniffer's home_config.h.

Uses a Splunk REST login in splunk/api.json ({"url": ..., "token": ...}, gitignored; or the path
in SPLUNK_API_JSON) and the Wi-Fi already in firmware/heater_link/home_config.h (copy
home_config.example.h to it and fill in HOME_SSID and HOME_PASS first). Secrets are read,
used and written to the gitignored home_config.h here; they are never printed.

  python3 tools/splunk_setup.py            # check only: says what exists
  python3 tools/splunk_setup.py --apply    # create what's missing and write home_config.h
"""
import json
import os
import pathlib
import re
import secrets
import ssl
import sys
import urllib.error
import urllib.parse
import urllib.request

INDEX = "diesel_heater"
HEC_INPUT = "diesel_heater"
SOURCETYPE = "diesel_heater:exchange"

HERE = pathlib.Path(__file__).resolve().parents[1]
API_JSON = pathlib.Path(os.environ.get("SPLUNK_API_JSON", HERE / "splunk" / "api.json"))
OUT = HERE / "firmware" / "heater_link" / "home_config.h"

cfg = json.loads(API_JSON.read_text())
URL, TOKEN = cfg["url"].rstrip("/"), cfg["token"]
CTX = ssl._create_unverified_context()  # Splunk's own self-signed certificate, on the LAN


def api(path, data=None, params=None):
    q = urllib.parse.urlencode({"output_mode": "json", **(params or {})})
    body = urllib.parse.urlencode(data).encode() if data is not None else None
    req = urllib.request.Request(f"{URL}{path}?{q}", data=body, headers={"Authorization": "Bearer " + TOKEN})
    try:
        with urllib.request.urlopen(req, timeout=60, context=CTX) as r:
            return r.status, json.loads(r.read() or b"{}")
    except urllib.error.HTTPError as e:
        try:
            msg = json.loads(e.read()).get("messages", [{}])[0].get("text", "")
        except Exception:
            msg = ""
        return e.code, {"error": msg}


def define(text, name):
    m = re.search(rf'^\s*#define\s+{name}\s+"((?:[^"\\]|\\.)*)"', text, re.M)
    return m.group(1) if m else ""


def main():
    apply = "--apply" in sys.argv

    st, idx = api(f"/services/data/indexes/{INDEX}")
    print(f"index {INDEX}: {'exists' if st == 200 else 'missing'}")
    if st != 200 and apply:
        st, r = api("/services/data/indexes", {"name": INDEX})
        print(f"  create -> HTTP {st} {r.get('error', '')}")
        if st not in (200, 201):
            sys.exit(1)

    path = f"/servicesNS/nobody/splunk_httpinput/data/inputs/http/{urllib.parse.quote('http://' + HEC_INPUT, safe='')}"
    st, hec = api(path)
    print(f"HEC input {HEC_INPUT}: {'exists' if st == 200 else 'missing'}")
    if st != 200 and apply:
        st, hec = api("/servicesNS/nobody/splunk_httpinput/data/inputs/http",
                      {"name": HEC_INPUT, "index": INDEX, "indexes": INDEX, "sourcetype": SOURCETYPE,
                       "description": "Diesel heater blue wire sniffer"})
        print(f"  create -> HTTP {st} {hec.get('error', '')}")
        if st not in (200, 201):
            sys.exit(1)
    token = ""
    if hec.get("entry"):
        c = hec["entry"][0]["content"]
        token = c.get("token", "")
        print(f"  index={c.get('index')} disabled={c.get('disabled')} token={'present' if token else 'MISSING'}")

    if not apply:
        print("check only; run with --apply to create and write home_config.h")
        return
    cur = OUT.read_text() if OUT.exists() else ""
    ssid, pw, ntp = define(cur, "HOME_SSID"), define(cur, "HOME_PASS"), define(cur, "NTP_HOST")
    hec_host = define(cur, "HEC_HOST") or "splunk.local"
    if not ssid or not token:
        print("missing Wi-Fi name or HEC token; home_config.h not written")
        sys.exit(1)
    old_cfg = OUT.read_text() if OUT.exists() else ""
    ota = define(old_cfg, "OTA_PASSWORD") or secrets.token_urlsafe(18)
    OUT.write_text(
        "// Written by tools/splunk_setup.py. Not in git: holds the Wi-Fi password and HEC token.\n"
        "#pragma once\n"
        f'#define HOME_SSID "{ssid}"\n'
        f'#define HOME_PASS "{pw}"\n'
        f'#define NTP_HOST "{ntp or hec_host}"\n'
        f'#define HEC_HOST "{hec_host}"\n'
        "#define HEC_PORT 8088\n"
        f'#define HEC_TOKEN "{token}"\n'
        f'#define OTA_PASSWORD "{ota}"  // over-the-air updates (build.sh --ota)\n'
    )
    print(f"wrote {OUT.relative_to(HERE)} (Wi-Fi name, password, NTP host, HEC host and token, OTA password; not printed)")


main()
