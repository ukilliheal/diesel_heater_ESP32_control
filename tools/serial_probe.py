"""Read a board's USB serial for a while, optionally typing keys at set times, and print it.

Usage (from the repo root):
  uv run --with pyserial python tools/serial_probe.py /dev/cu.usbserial-0001 15 1=h 1.5=d 12=s
  (seconds to listen, then time=key pairs: at 1 s send "h", at 1.5 s "d", at 12 s "s")
Opening the port reboots a DevKit V1, so this also shows the boot.
"""
import sys
import time

import serial

port, seconds = sys.argv[1], float(sys.argv[2])
plan = []
for arg in sys.argv[3:]:
    at, key = arg.split("=", 1)
    plan.append([float(at), key.encode()])

s = serial.Serial()
s.port, s.baudrate, s.timeout = port, 115200, 0.2
s.dtr = s.rts = False  # set before open, or the board floods the line / resets
s.open()
t0 = time.time()
buf = b""
while time.time() - t0 < seconds:
    buf += s.read(8192)
    for item in plan:
        if item[1] and time.time() - t0 > item[0]:
            s.write(item[1])
            item[1] = b""
s.close()
sys.stdout.write(buf.decode(errors="replace"))
