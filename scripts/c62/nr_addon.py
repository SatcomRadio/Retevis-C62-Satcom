#!/usr/bin/env python3
# SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""
Build nr_dsp.c into nr_dsp.aot, the file the DSP's WebAssembly runtime (WAMR
1.1.2, compiled code only) loads. Needed only after changing nr_dsp.c: the
.aot is kept with it.

  nr_addon.py --cc xtensa-nxp_imx8m_adsp_zephyr-elf- \\
      --dsp dsp_firmware.bin nr_dsp.aot

The compiler is that of the Zephyr SDK for another chip with the same DSP
core, a HiFi 4. --dsp is the DSP's program that the code
calls: its sum goes into the code, which then runs with no other.
"""

import argparse
import math
import os
import struct
import subprocess
import sys
import tempfile

BASE = 0x60000000
LOAD_AT = 0x601F4000        # Where the firmware loads the file
TEXT_AT = 0xC0              # And the code in the file
# Of the DSP's program: the engine and the others nr_dsp.c calls
CODE = ((0x6002BDC0, 0x6002D520), (0x60040718, 0x60040758),
        (0x60053680, 0x60053780), (0x6005C4A0, 0x6005C640))
FUNCTIONS = (("main", 0), ("set_model", 2), ("set_input", 2))


def program_sum(dsp):
    s = 0
    for first, last in CODE:
        for w, in struct.iter_unpack("<I", dsp[first - BASE:last - BASE]):
            s = ((s << 5 | s >> 27) & 0xFFFFFFFF) ^ w
    return s


def tables():
    """@return a header with the sigmoid and tanh of -8 to 8, 15 bits after
    the point, in steps of 1/256."""
    text = "/* Made by nr_addon.py */\n#define NR_TABLE_MIDDLE 2048\n"
    for name, f in (("nrSigmoid", lambda x: 1 / (1 + math.exp(-x))),
                    ("nrTanh", math.tanh)):
        v = [min(round(f((i + 0.5) / 256 - 8) * 32768), 32767)
             for i in range(4096)]
        text += "static const int16_t %s[%d] = {%s};\n" % (
            name, len(v), ", ".join(map(str, v)))
    return text


def compile_code(cc, total):
    """@return the code, and where each function is in it."""
    here = os.path.dirname(os.path.abspath(__file__))
    with tempfile.TemporaryDirectory() as d:
        def path(name):
            return os.path.join(d, name)
        with open(path("nr_tables.h"), "w") as f:
            f.write(tables())
        with open(path("ld"), "w") as f:
            f.write("SECTIONS { .text 0x%x : { *(.literal*) *(.text*) "
                    ". = ALIGN(16); *(.rodata*) . = ALIGN(16); *(.data*) "
                    "*(.bss*) *(COMMON) . = ALIGN(16); LONG(0) } "
                    "/DISCARD/ : { *(.comment*) *(.xt*) *(.note*) } }"
                    % (LOAD_AT + TEXT_AT))
        subprocess.check_call([cc + "gcc", "-O2", "-fno-ivopts",
                               "-fno-strict-aliasing",
                               "-funroll-loops", "-ffreestanding",
                               "-fno-builtin", "-fno-jump-tables",
                               "-mtext-section-literals", "-mlongcalls",
                               "-Wall", "-Wextra", "-I", d,
                               "-DPROGRAM_SUM=0x%08xu" % total,
                               "-DPROGRAM_PARTS=" + ",".join(
                                   "{0x%x,0x%x}" % c for c in CODE),
                               "-nostdlib", "-T", path("ld"), "-Wl,-e,0",
                               os.path.join(here, "nr_dsp.c"), "-o",
                               path("elf")])
        subprocess.check_call([cc + "objcopy", "-O", "binary", "-j", ".text",
                               path("elf"), path("bin")])
        names = subprocess.check_output([cc + "nm", path("elf")], text=True)
        at = {n: int(a, 16) - LOAD_AT - TEXT_AT for a, _, n in
              (line.split() for line in names.splitlines())}
        with open(path("bin"), "rb") as f:
            code = f.read()
    return code + bytes(-len(code) % 4), [at["addon_" + n]
                                          for n, _ in FUNCTIONS]


def wrap(code, places):
    """@return the file: the sections aot_loader.c reads, in its order."""
    def words(*w):
        return struct.pack("<%di" % len(w), *w)

    def section(kind, body):
        return words(kind, len(body)) + body + bytes(-len(body) % 4)

    # Little endian, 32 bits, run where it is, Xtensa
    target = struct.pack("<4H3I16s", 0, 0, 4, 94, 1, 0, 0, b"xtensa")
    # A page of memory, no tables; the two kinds of function: () and
    # (i32, i32), both giving an i32; and nothing imported nor global
    i32 = b"\x7f"
    data = words(0, 1, 0, 65536, 1, 1, 0) + words(0, 0, 0)
    data += words(2) + words(0, 1) + i32 + bytes(3) + words(2, 1) + i32 * 3
    data += bytes(-len(data) % 4)
    data += words(0, 0, 0)
    data += words(len(places), -1) + words(-1, 0, -1, 0, -1, 0, 0) + words(0)
    kinds = [0 if n == 0 else 1 for _, n in FUNCTIONS]
    exports = words(len(places))
    for i, (name, _) in enumerate(FUNCTIONS):
        exports += bytes(-len(exports) % 4) + words(i) + b"\0\0"
        exports += struct.pack("<H", len(name) + 1) + name.encode() + b"\0"
    head = b"\0aot" + words(3) + section(0, target) + section(1, data)
    assert len(head) + 12 == TEXT_AT
    return head + section(2, words(0) + code) + \
        section(3, words(*places) + words(*kinds)) + \
        section(4, exports) + section(5, words(0, 0, 0))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--cc", required=True, help="compiler's prefix")
    ap.add_argument("--dsp", required=True)
    ap.add_argument("output")
    a = ap.parse_args()
    with open(a.dsp, "rb") as f:
        dsp = f.read()
    if len(dsp) < CODE[-1][1] - BASE:
        sys.exit("%s: not the DSP's program" % a.dsp)
    code, places = compile_code(a.cc, program_sum(dsp))
    with open(a.output, "wb") as f:
        f.write(wrap(code, places))


if __name__ == "__main__":
    main()
