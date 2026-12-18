"""Log the blue wire sniffer's USB output to a file, each line prefixed with wall-clock time.

Usage (from the repo root):
  uv run --with pyserial python tools/capture.py /dev/cu.usbserial-0001 captures/run.log [minutes]
"""
import datetime
import sys
import time

import serial

port, path = sys.argv[1], sys.argv[2]
minutes = float(sys.argv[3]) if len(sys.argv) > 3 else 30.0

s = serial.Serial()
s.port, s.baudrate, s.timeout = port, 115200, 0.5
s.dtr = s.rts = False  # set before open, or the board floods the line / resets
s.open()
end = time.time() + minutes * 60
pending = b""
with open(path, "a", buffering=1) as out:
    out.write(f"# capture start {datetime.datetime.now().isoformat(timespec='seconds')} port={port}\n")
    while time.time() < end:
        pending += s.read(4096)
        *lines, pending = pending.split(b"\n")
        stamp = datetime.datetime.now().strftime("%H:%M:%S.%f")[:-3]
        for line in lines:
            out.write(f"{stamp} {line.decode(errors='replace').rstrip()}\n")
    out.write(f"# capture end {datetime.datetime.now().isoformat(timespec='seconds')}\n")
s.close()
