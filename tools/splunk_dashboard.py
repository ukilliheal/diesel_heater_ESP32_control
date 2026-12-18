"""Push splunk/diesel_heater_dashboard.xml to Splunk as the "Diesel Heater Live" dashboard.

Uses the Splunk REST login in splunk/api.json, or the path in SPLUNK_API_JSON (never printed).
The file in git is the master copy: edit it, then push.

  python3 tools/splunk_dashboard.py          # compare the file with Splunk's copy
  python3 tools/splunk_dashboard.py --push   # create or replace Splunk's copy
"""
import json
import os
import pathlib
import ssl
import sys
import urllib.error
import urllib.parse
import urllib.request

NAME = "diesel_heater_live"
HERE = pathlib.Path(__file__).resolve().parents[1]
XML = HERE / "splunk" / "diesel_heater_dashboard.xml"
cfg = json.loads(pathlib.Path(os.environ.get("SPLUNK_API_JSON", HERE / "splunk" / "api.json")).read_text())
URL, TOKEN = cfg["url"].rstrip("/"), cfg["token"]
BASE = "/servicesNS/admin/search/data/ui/views"


def api(path, data=None):
    body = urllib.parse.urlencode(data).encode() if data is not None else None
    req = urllib.request.Request(f"{URL}{path}?output_mode=json", data=body, headers={"Authorization": "Bearer " + TOKEN})
    try:
        with urllib.request.urlopen(req, timeout=60, context=ssl._create_unverified_context()) as r:
            return r.status, json.loads(r.read() or b"{}")
    except urllib.error.HTTPError as e:
        return e.code, {"error": e.read().decode(errors="replace")[:400]}


mine = XML.read_text()
st, cur = api(f"{BASE}/{NAME}")
theirs = cur["entry"][0]["content"]["eai:data"] if st == 200 else None
if theirs is None:
    print("Splunk has no copy yet")
elif theirs.strip() == mine.strip():
    print("Splunk's copy matches the file")
else:
    print("Splunk's copy differs from the file")
if "--push" in sys.argv:
    if theirs is None:
        st, r = api(BASE, {"name": NAME, "eai:data": mine})
    else:
        st, r = api(f"{BASE}/{NAME}", {"eai:data": mine})
    print(f"push -> HTTP {st} {r.get('error', '')}")
    if st in (200, 201):
        print(f"open: http://splunk.local:8001/en-US/app/search/{NAME}")
