"""Turn a sniffer capture (tools/capture.py output) into a CSV and a list of events.

Usage (from the repo root):
  python3 tools/analyze.py captures/run.log            # events + summary
  python3 tools/analyze.py captures/run.log out.csv    # also write one CSV row per exchange
"""
import csv
import re
import sys

STATES = {0: "Off", 1: "Start ack", 2: "Glow preheat", 3: "Ignition retry", 4: "Heating up",
          5: "Running", 6: "Stop ack", 7: "Stopping", 8: "Cooldown"}

def crc16(d):
    c = 0xFFFF
    for b in d:
        c ^= b
        for _ in range(8):
            c = (c >> 1) ^ 0xA001 if c & 1 else c >> 1
    return c

def u16(f, i):
    return f[i] << 8 | f[i + 1]

def parse(path):
    rows, ctl = [], None
    pat = re.compile(r"^(\d\d:\d\d:\d\d\.\d+)\s+(CTL|HTR) ((?:[0-9A-F]{2} ){23}[0-9A-F]{2})\s*$")
    for line in open(path, errors="replace"):
        m = pat.match(line)
        if not m:
            continue
        t, kind, hexs = m.groups()
        f = bytes.fromhex(hexs)
        if crc16(f[:22]) != u16(f, 22):
            continue
        if kind == "CTL":
            ctl = f
            continue
        if ctl is None:
            continue
        rows.append({
            "time": t,
            "cmd": {0xA0: "START", 0x05: "STOP"}.get(ctl[2], "" if ctl[2] == 0 else f"{ctl[2]:02X}"),
            "room_c": ctl[3], "set": ctl[4],
            "mode": {0x32: "thermostat", 0xCD: "fixedHz"}.get(ctl[13], f"{ctl[13]:02X}"),
            "pump_min": ctl[5] / 10, "pump_max": ctl[6] / 10,
            "fan_min": u16(ctl, 7), "fan_max": u16(ctl, 9),
            "state": f[2], "state_name": STATES.get(f[2], "?"), "err_state": f[3],
            "supply_v": u16(f, 4) / 10, "fan_rpm": u16(f, 6), "fan_v": u16(f, 8) / 10,
            "hx_c": u16(f, 10), "glow_v": u16(f, 12) / 10, "glow_a": u16(f, 14) / 100,
            "pump_hz": f[16] / 10, "err_code": f[17], "htr_b18": f[18], "fixed_hz": f[19] / 10,
            "htr_b20": f[20], "htr_b21": f[21],
            "ctl_hex": ctl.hex(" ").upper(), "htr_hex": f.hex(" ").upper(),
        })
        ctl = None
    return rows

def main():
    rows = parse(sys.argv[1])
    if not rows:
        print("no exchanges found")
        return
    print(f"{len(rows)} exchanges, {rows[0]['time']} to {rows[-1]['time']}\n")
    print("Events (state changes, commands, setting changes, errors):")
    prev = None
    watch = ["state", "cmd", "set", "mode", "pump_min", "pump_max", "fan_min", "fan_max", "err_state", "err_code"]
    for r in rows:
        if prev is None or any(r[k] != prev[k] for k in watch):
            changed = [k for k in watch if prev is None or r[k] != prev[k]]
            print(f"  {r['time']}  state={r['state']} {r['state_name']:<13} cmd={r['cmd'] or '-':<5} "
                  f"set={r['set']:<3} mode={r['mode']:<9} err={r['err_state']}/{r['err_code']}  "
                  f"pump={r['pump_hz']:.1f}Hz fan={r['fan_rpm']}rpm hx={r['hx_c']}C "
                  f"glow={r['glow_v']:.1f}V/{r['glow_a']:.2f}A supply={r['supply_v']:.1f}V  "
                  f"[{', '.join(changed)}]")
        prev = r
    print("\nRanges:")
    for k in ["supply_v", "fan_rpm", "fan_v", "hx_c", "glow_v", "glow_a", "pump_hz", "fixed_hz", "htr_b18", "htr_b20", "htr_b21"]:
        vals = [r[k] for r in rows]
        print(f"  {k:<9} min={min(vals)} max={max(vals)}")
    if len(sys.argv) > 2:
        with open(sys.argv[2], "w", newline="") as out:
            w = csv.DictWriter(out, fieldnames=list(rows[0].keys()))
            w.writeheader()
            w.writerows(rows)
        print(f"\nCSV: {sys.argv[2]}")

main()
