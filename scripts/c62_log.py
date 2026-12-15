#!/usr/bin/env python3
#
# SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
#
"""Show and save the C62 TETRA log (C62_TETRA_LOG) from the programming cable.

Each line is printed and appended to a file, prefixed with the computer's
clock time; the radio's own time (seconds since power on) follows it. (In
TETRA-only debug builds without Band Scope, side key + 0 dumps the stored
log between "--- stored log" lines; on Ultra 62, side key + 0 opens Band
Scope.) Stop with Ctrl+C.

The DSP firmware writes its own debug lines to the same port ("[DBG]
undefined: write blocked ...", audio track starts and stops): they are left
out, colour codes removed, unless --all is given. Its error lines (<err>,
crashes) are always kept. A line of ours that the DSP wrote into the middle
of can still come out garbled. The PC link (C62_PCLINK: audio and call
status for the browser page, all bytes from 0x80 up) is taken out.

    pip install pyserial
    python3 scripts/c62_log.py -p /dev/ttyUSB0 -o ride.log
"""

import argparse
import datetime
import re
import sys

try:
    import serial
except ImportError:
    sys.exit("pyserial is missing: pip install pyserial")


ANSI = re.compile(r"\x1b\[[0-9;]*m")
# A DSP debug line: its own uptime stamp, then a level that is not an error
DSP_DEBUG = re.compile(r"^\[\d\d:\d\d:\d\d\.\d{3}\]\s*\[(DBG|INF|WRN)\]")


# The PC link (platform/targets/c62/pclink_c62.h) sends only bytes from 0x80
# up; the log is ASCII
LINK_BYTES = bytes(range(0x80, 0x100))


def strip_link(data):
    """Take the PC link's bytes out of the bytes read."""
    return data.translate(None, LINK_BYTES)


def wanted(text):
    """Leave out the DSP's debug lines, and lines left empty by them."""
    if not text.strip():
        return False
    return not DSP_DEBUG.match(text)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("-p", "--port", required=True,
                    help="serial port, e.g. /dev/ttyUSB0 or COM3")
    ap.add_argument("-b", "--baud", type=int, default=115200,
                    help="baud rate (default 115200)")
    ap.add_argument("-o", "--output",
                    help="file to append to (default c62_YYYYMMDD_HHMMSS.log)")
    ap.add_argument("--all", action="store_true",
                    help="keep the DSP's debug lines and colour codes")
    args = ap.parse_args()

    out = args.output or datetime.datetime.now().strftime(
        "c62_%Y%m%d_%H%M%S.log")

    with serial.Serial(args.port, args.baud, timeout=1) as port, \
            open(out, "a", encoding="utf-8") as f:
        print(f"Logging {args.port} at {args.baud} baud to {out}",
              file=sys.stderr)
        partial = b""
        try:
            while True:
                partial += strip_link(port.read(port.in_waiting or 1))
                *lines, partial = partial.split(b"\n")
                for raw in lines:
                    text = raw.rstrip(b"\r").decode("ascii", "replace")
                    if not args.all:
                        text = ANSI.sub("", text)
                        if not wanted(text):
                            continue
                    stamp = datetime.datetime.now().strftime("%H:%M:%S")
                    line = f"{stamp}  {text}"
                    print(line, flush=True)
                    f.write(line + "\n")
                f.flush()
        except KeyboardInterrupt:
            print(f"\nSaved to {out}", file=sys.stderr)


if __name__ == "__main__":
    main()
