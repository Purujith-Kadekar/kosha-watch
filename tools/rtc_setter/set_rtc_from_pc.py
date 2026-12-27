#!/usr/bin/env python3
"""Send this PC's exact UTC time to rtc_setter.ino.   Usage:  python set_rtc_from_pc.py COM5
Needs pyserial:  pip install pyserial.  Close the Arduino Serial Monitor first (it holds the port)."""
import sys, time, datetime
import serial   # pyserial

port = sys.argv[1] if len(sys.argv) > 1 else None
if not port:
    sys.exit("usage: python set_rtc_from_pc.py <serial port, e.g. COM5 or /dev/ttyACM0>")
with serial.Serial(port, 115200, timeout=2) as s:
    time.sleep(1.5)                                   # the board may reset when the port opens
    s.reset_input_buffer()
    now = datetime.datetime.now(datetime.timezone.utc)
    # wait for the next whole second so the RTC starts in step with the PC clock
    time.sleep(1 - now.microsecond / 1e6)
    now = datetime.datetime.now(datetime.timezone.utc)
    s.write(f"setutc {now:%Y-%m-%d %H:%M:%S}\n".encode())
    end = time.time() + 4
    while time.time() < end:
        line = s.readline().decode(errors="replace").strip()
        if line.startswith(("setutc", "PASS", "FAIL", "ERROR")):
            print(line)
        if line.startswith(("PASS", "FAIL", "ERROR")):
            break
