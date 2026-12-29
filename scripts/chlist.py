#!/usr/bin/env python3
#
# SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
#
"""Build a channel list image, or show what one holds.

A channel list is a text file of entries, the format of
platform/drivers/CPS/cps_io_builtin.c and
openrtx/include/protocols/TETRA/TetraIds.h:

    CPS_CHANNEL("Name", frequency_hz, OPMODE_FM | OPMODE_M17 | OPMODE_TETRA
                                      | OPMODE_DMR | OPMODE_NXDN | OPMODE_P25
                                      | OPMODE_YSF)
    FM_CHANNEL("Name", rx_hz, tx_hz, width_hz, rx_tone, tx_tone)
    TETRA_FILTER(ID, "Name")
    TETRA_ID(ssi, "Name", TF(ID) | TF(OTHER))      # or 0, TF_EVERY; also
                                                   # | TF_ALARM, TF_SAVE,
                                                   # TF_PRIORITY(n)
    TETRA_LA(la, "Name")
    TETRA_ID_RANGE(first, last, "Run %u", base, TF(ID))
    DMR_ID(id, "Name" [, DMR_PRIVATE | DMR_BLOCK | DMR_PRIO(n)])
    DMR_CHANNEL("Name", rx_hz, "key" [, tg [, cc [, ts]]][, PRIVATE][, TX|RX_ONLY])
    NXDN_CHANNEL("Name", rx_hz [, tx_hz | +/-shift][, ran [, tg]][, LCN(n)][, TX|RX_ONLY])
    NXDN_ID(id, "Name")                            # an NXDN group or unit
    P25_CHANNEL("Name", rx_hz [, tx_hz | TX(tx_hz) | +/-shift][, nac][, TG(tg)][, TX|RX_ONLY])
    P25_SITE("Name", cc1_hz, cc2_hz, ...)          # P25 trunked site CCs
    P25_TG(tgid, "Alias" [, P25_ALLOW | P25_BLOCK | P25_SAVE | P25_PRIORITY(n)][, SYS(sysId)])
    P25_RID(rid, "Name")                           # P25 radio ID alias
    YSF_CHANNEL("Name", rx_hz [, tx_hz | TX(tx_hz) | +/-shift][, rx_dgid [, tx_dgid]][, TX|RX_ONLY])
    DSTAR_CHANNEL("Name", rx_hz [, tx_hz | TX(tx_hz) | +/-shift][, TX | RX_ONLY])

with C comments. CPS_CHANNEL channels are receive only, 25 kHz, without
tones. FM_CHANNEL is an FM channel with all its settings: tx_hz the
transmit frequency (0: receive only), width_hz 12500 or 25000, and the
tones: CTCSS in tenths of Hz (885 for 88.5 Hz), a DCS code as D023N
(normal) or D023I (inverted), or 0 for none.
TF_PRIORITY(n), n from 1 (lowest) to 15, gives a
talkgroup's calls priority over others; alarm talkgroups have 15 unless
given another. DMR_ID names a DMR radio ID or talkgroup: the DMR screens
show the name in place of the number. DMR_CHANNEL is a simplex DMR channel
that transmits; with a key (1 to 10 hex digits, fewer taken as the low
digits: "12345678" is 0012345678), its calls are encrypted and decrypted
with Motorola's Enhanced Privacy (RC4, key ID 1); RX_ONLY after the key
makes it receive only. NXDN_CHANNEL is an NXDN48 channel, 12.5 kHz filter,
for N mode, receive only unless TX follows the frequency. NXDN_ID names
an NXDN talkgroup or unit (1 to 65535), as DMR_ID does for DMR: kept with
the DMR names, apart from them (bit 24 set). The image
(openrtx/include/core/chlist.h) is flashed apart
from the firmware, so one firmware serves everyone:

    python3 scripts/chlist.py my_channels.h -o channels.bin
    python3 scripts/chlist.py --show channels.bin
"""

import argparse
import ast
import re
import struct
import sys
import zlib

VERSION = 3
READ_VERSIONS = (1, 2, 3)  # 1: no priorities, 1 and 2: no power
DEFAULT_POWER = 50  # Hundreds of mW: 5 W (50 to 100, in tens)
HEADER_SIZE = 32
MAX_FILTERS = 30
OPMODES = {"OPMODE_FM": 1, "OPMODE_DMR": 2, "OPMODE_M17": 3,
           "OPMODE_TETRA": 4, "OPMODE_NXDN": 5, "OPMODE_P25": 7,
           "OPMODE_YSF": 8, "OPMODE_DSTAR": 9}
MODE_NAMES = {v: k[7:] for k, v in OPMODES.items()}
BW_12_5 = 0
BW_25 = 1
TONE_ON = 0x80
# Tone flags byte of a channel (openrtx/include/core/chlist.h)
RX_DCS, TX_DCS, RX_DCS_INV, TX_DCS_INV = 0x01, 0x02, 0x04, 0x08
DCS = (0o23, 0o25, 0o26, 0o31, 0o32, 0o36, 0o43, 0o47, 0o51, 0o53, 0o54, 0o65,
       0o71, 0o72, 0o73, 0o74, 0o114, 0o115, 0o116, 0o122, 0o125, 0o131,
       0o132, 0o134, 0o143, 0o145, 0o152, 0o155, 0o156, 0o162, 0o165, 0o172,
       0o174, 0o205, 0o212, 0o223, 0o225, 0o226, 0o243, 0o244, 0o245, 0o246,
       0o251, 0o252, 0o255, 0o261, 0o263, 0o265, 0o266, 0o271, 0o274, 0o306,
       0o311, 0o315, 0o325, 0o331, 0o332, 0o343, 0o346, 0o351, 0o356, 0o364,
       0o365, 0o371, 0o411, 0o412, 0o413, 0o423, 0o431, 0o432, 0o445, 0o446,
       0o452, 0o454, 0o455, 0o462, 0o464, 0o465, 0o466, 0o503, 0o506, 0o516,
       0o523, 0o526, 0o532, 0o546, 0o565, 0o606, 0o612, 0o624, 0o627, 0o631,
       0o632, 0o654, 0o662, 0o664, 0o703, 0o712, 0o723, 0o731, 0o732, 0o734,
       0o743, 0o754)
# CTCSS tones, tenths of Hz: the index is what the image keeps
# (openrtx/src/core/cps.c)
CTCSS = (670, 693, 719, 744, 770, 797, 825, 854, 885, 915, 948, 974, 1000,
         1035, 1072, 1109, 1148, 1188, 1230, 1273, 1318, 1365, 1413, 1462,
         1514, 1567, 1598, 1622, 1655, 1679, 1713, 1738, 1773, 1799, 1835,
         1862, 1899, 1928, 1966, 1995, 2035, 2065, 2107, 2181, 2257, 2291,
         2336, 2418, 2503, 2541)
RX_ONLY = 0x01
TF_ALARM = 1
TF_SAVE = 0x80000000  # Calls saved with Save calls set to Marked
MAX_PRIORITY = 15
SSI_MASK = 0xFFFFFF  # SSIs are 24-bit: priority in bits 24-31
TF_EVERY = 0x7FFFFFFE
MACROS = ("CPS_CHANNEL", "FM_CHANNEL", "TETRA_FILTER", "TETRA_ID",
          "TETRA_LA", "TETRA_ID_RANGE", "DMR_ID", "DMR_CHANNEL",
          "NXDN_CHANNEL", "NXDN_ID", "P25_CHANNEL", "P25_SITE",
          "P25_TG", "P25_RID", "YSF_CHANNEL", "DSTAR_CHANNEL")
# NXDN names sit with the DMR ones, marked in the ID's top byte
NXDN_NAME_FLAG = 1 << 24
# Optional flags in top byte of DMR contact IDs (bits 25..31, core/chlist.h)
DMR_PRIVATE = 0x02000000
DMR_BLOCK = 0x04000000
DMR_PRIO_SHIFT = 27
DMR_PRIO_MASK = 0x78000000
DMR_FLAGS_MASK = DMR_PRIVATE | DMR_BLOCK | DMR_PRIO_MASK
DMR_SORT_MASK = 0x01FFFFFF
# DMR contacts: an extension after the image (core/chlist.h)
DMR_MAGIC = b"DMRC"
DMR_VERSION = 2
DMR_HEADER_SIZE = 20
DMR_KEY_ID = 1
# P25X extension (core/chlist.h)
P25_MAGIC = b"P25X"
P25_VERSION = 1
P25_HEADER_SIZE = 20
P25_ALLOW = 0x01
P25_BLOCK = 0x02
P25_SAVE = 0x04
P25_CH_SITE = 0x01
P25_CH_TXTG = 0x02  # TX TG: reserved = low byte, extra = high byte
P25_NO_SITE = 0xFF
FORMAT_RE = re.compile(r"%(%|[0-]*\d{0,2}u|.?)")
TX_WRAP_RE = re.compile(r"^\s*TX\s*\((.+)\)\s*$")
LCN_WRAP_RE = re.compile(r"^\s*LCN\s*\((.+)\)\s*$")
SYS_WRAP_RE = re.compile(r"^\s*SYS\s*\((.+)\)\s*$")
TG_WRAP_RE = re.compile(r"^\s*TG\s*\((.+)\)\s*$")


def warn_band(freq_hz, line, label="frequency"):
    """Warn (non-fatally) when a channel frequency lies outside C62 RX/TX bands."""
    if label.startswith("TX"):
        bands, name = ((100, 107.999999), (137, 180), (200, 600)), "transmit"
    else:
        bands, name = ((100, 180), (200, 600)), "receive"
    if not any(lo * 1_000_000 <= freq_hz <= hi * 1_000_000 for lo, hi in bands):
        print(f"chlist: line {line}: warning: {label} {freq_hz / 1e6:.5f} MHz "
              f"is outside the C62 {name} bands "
              f"({' / '.join(f'{lo}-{hi}' for lo, hi in bands)} MHz)",
              file=sys.stderr)


class ListError(Exception):
    pass


def strip_comments(text):
    """Remove C comments and preprocessor lines, keeping string literals
    and line numbers."""
    out, i, n = [], 0, len(text)
    while i < n:
        c = text[i]
        if c == '"':
            j = i + 1
            while j < n and text[j] != '"':
                j += 2 if text[j] == "\\" else 1
            out.append(text[i:j + 1])
            i = j + 1
        elif text.startswith("/*", i):
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            out.append("\n" * text.count("\n", i, j))
            i = j
        elif text.startswith("//", i):
            j = text.find("\n", i)
            i = n if j < 0 else j
        else:
            out.append(c)
            i += 1
    lines = "".join(out).split("\n")
    return "\n".join("" if l.lstrip().startswith("#") else l for l in lines)


def split_args(s):
    args, depth, cur, i = [], 0, [], 0
    while i < len(s):
        c = s[i]
        if c == '"':
            j = i + 1
            while j < len(s) and s[j] != '"':
                j += 2 if s[j] == "\\" else 1
            cur.append(s[i:j + 1])
            i = j + 1
            continue
        if c == "(":
            depth += 1
        elif c == ")":
            depth -= 1
        elif c == "," and depth == 0:
            args.append("".join(cur).strip())
            cur = []
            i += 1
            continue
        cur.append(c)
        i += 1
    args.append("".join(cur).strip())
    return args


def entries(text):
    """(line, macro, [args]) for each entry, read left to right; anything
    else than entries and whitespace is an error."""
    text = strip_comments(text)
    i, n = 0, len(text)
    while i < n:
        if text[i].isspace() or text[i] == ";":
            i += 1
            continue
        line = text.count("\n", 0, i) + 1
        m = re.match(r"[A-Za-z_]\w*", text[i:])
        if not m:
            raise ListError(f"line {line}: unexpected {text[i]!r}")
        name = m.group(0)
        j = i + m.end()
        while j < n and text[j].isspace():
            j += 1
        if name not in MACROS or j >= n or text[j] != "(":
            raise ListError(f"line {line}: unknown entry {name}")
        k, depth = j + 1, 1
        while k < n and depth:
            if text[k] == '"':
                k += 1
                while k < n and text[k] != '"':
                    k += 2 if text[k] == "\\" else 1
            elif text[k] == "(":
                depth += 1
            elif text[k] == ")":
                depth -= 1
            k += 1
        if depth:
            raise ListError(f"line {line}: {name}( is not closed")
        yield line, name, split_args(text[j + 1:k - 1])
        i = k


def string(arg, line):
    parts = re.findall(r'"((?:[^"\\]|\\.)*)"', arg)
    if not parts or re.sub(r'"(?:[^"\\]|\\.)*"', "", arg).strip():
        raise ListError(f"line {line}: expected a string, got {arg}")
    s = re.sub(r"\\(.)", lambda m: {"n": "\n", "t": "\t"}.get(
        m.group(1), m.group(1)), "".join(parts))
    try:
        return s.encode("ascii")
    except UnicodeEncodeError:
        raise ListError(f"line {line}: {s!r}: use ASCII characters only")


def number(arg, line, filters=None):
    """An integer expression: numbers, OPMODE_x, TF(x), TF_EVERY,
    TF_ALARM, TF_SAVE, TF_PRIORITY(n), with | + - * << and parentheses.
    TF_PRIORITY(n) gives n << 32, above the 32-bit filter mask."""
    def tf(m):
        if filters is None or m.group(1) not in filters:
            raise ListError(f"line {line}: unknown filter {m.group(1)}")
        return str(1 << filters[m.group(1)])

    def prio(m):
        try:
            n = int(m.group(1), 0)
        except ValueError:
            raise ListError(f"line {line}: TF_PRIORITY({m.group(1)}): "
                            f"priority 1 to {MAX_PRIORITY}")
        if not 1 <= n <= MAX_PRIORITY:
            raise ListError(f"line {line}: TF_PRIORITY({m.group(1)}): "
                            f"priority 1 to {MAX_PRIORITY}")
        return str(n << 32)

    def dmr_prio(m):
        try:
            n = int(m.group(1), 0)
        except ValueError:
            raise ListError(f"line {line}: DMR_PRIO({m.group(1)}): "
                            f"priority 0 to {MAX_PRIORITY}")
        if not 0 <= n <= MAX_PRIORITY:
            raise ListError(f"line {line}: DMR_PRIO({m.group(1)}): "
                            f"priority 0 to {MAX_PRIORITY}")
        return str((n & 0xF) << DMR_PRIO_SHIFT)

    expr = re.sub(r"\b(?:TF|P25)_PRIORITY\s*\(\s*(\w+)\s*\)", prio, arg)
    if re.search(r"\b(?:TF|P25)_PRIORITY\b", expr):
        raise ListError(f"line {line}: priority needs a number, "
                        f"1 to {MAX_PRIORITY}")
    expr = re.sub(r"\bDMR_PRIO\s*\(\s*(\w+)\s*\)", dmr_prio, expr)
    if re.search(r"\bDMR_PRIO\b", expr):
        raise ListError(f"line {line}: DMR_PRIO needs a number, "
                        f"0 to {MAX_PRIORITY}")
    expr = re.sub(r"\bTF\s*\(\s*([A-Za-z_]\w*)\s*\)", tf, expr)
    names = dict(OPMODES, TF_EVERY=TF_EVERY, TF_ALARM=TF_ALARM,
                 TF_SAVE=TF_SAVE, P25_ALLOW=P25_ALLOW, P25_BLOCK=P25_BLOCK,
                 P25_SAVE=P25_SAVE, DMR_PRIVATE=DMR_PRIVATE,
                 DMR_BLOCK=DMR_BLOCK)
    expr = re.sub(r"\b(\d+|0[xX][0-9a-fA-F]+)[uUlL]*\b", r"\1", expr)
    try:
        tree = ast.parse(expr, mode="eval")
    except SyntaxError:
        raise ListError(f"line {line}: cannot read {arg}")

    def ev(n):
        if isinstance(n, ast.Expression):
            return ev(n.body)
        if isinstance(n, ast.Constant) and isinstance(n.value, int):
            return n.value
        if isinstance(n, ast.Name) and n.id in names:
            return names[n.id]
        if isinstance(n, ast.UnaryOp):
            if isinstance(n.op, ast.USub):
                return -ev(n.operand)
            if isinstance(n.op, ast.UAdd):
                return +ev(n.operand)
        if isinstance(n, ast.BinOp):
            ops = {ast.BitOr: lambda a, b: a | b, ast.Add: lambda a, b: a + b,
                   ast.Sub: lambda a, b: a - b, ast.Mult: lambda a, b: a * b,
                   ast.LShift: lambda a, b: a << b}
            if type(n.op) in ops:
                return ops[type(n.op)](ev(n.left), ev(n.right))
        raise ListError(f"line {line}: cannot read {arg}")

    return ev(tree)


def parse_tx_freq(arg, rx_hz, line):
    """Parse an absolute TX frequency or signed shift (+5000000 / -600000)."""
    s = arg.strip()
    m = TX_WRAP_RE.match(s)
    if m:
        s = m.group(1).strip()
    val = number(s, line)
    if s.startswith(("+", "-")):
        tx = rx_hz + val
    else:
        tx = val
    if not 1 <= tx < 1 << 32:
        raise ListError(f"line {line}: bad TX frequency {arg}")
    return tx


def tone(arg, line):
    """A tone as the image keeps it: (byte, DCS, inverted). CTCSS in tenths
    of Hz, a DCS code as D023N or D023I, or 0 for none."""
    m = re.fullmatch(r"\s*D([0-7]{3})([NIni]?)\s*", arg)
    if m:
        code = int(m.group(1), 8)
        if code not in DCS:
            raise ListError(f"line {line}: {arg}: not a standard DCS code")
        return TONE_ON | DCS.index(code), True, m.group(2).upper() == "I"
    v = number(arg, line)
    if v == 0:
        return 0, False, False
    if v not in CTCSS:
        near = min(CTCSS, key=lambda t: abs(t - v))
        raise ListError(f"line {line}: {arg}: not a CTCSS tone (tenths of "
                        f"Hz; nearest {near // 10}.{near % 10} Hz is {near})")
    return TONE_ON | CTCSS.index(v), False, False


def ssi(arg, line):
    """An SSI: 24 bits, the image keeps a priority above them."""
    v = number(arg, line)
    if not 0 <= v <= SSI_MASK:
        raise ListError(f"line {line}: {arg}: an SSI is 0 to {SSI_MASK}")
    return v


def parse(text):
    channels, filters, ids, las, ranges, dmr = [], {}, [], [], [], {}
    keys = []  # (channel index, key bytes)
    p25_tgs, p25_rids, p25_sites = {}, {}, []
    filter_names = []
    items = list(entries(text))

    for line, name, args in items:
        if name == "TETRA_FILTER":
            if len(args) != 2:
                raise ListError(f"line {line}: TETRA_FILTER(ID, \"Name\")")
            if args[0] in filters:
                raise ListError(f"line {line}: filter {args[0]} twice")
            if len(filters) == 30:
                # Bit 0 is TF_ALARM, bit 31 TF_SAVE
                raise ListError(f"line {line}: at most 30 filters")
            filters[args[0]] = len(filters) + 1
            filter_names.append(string(args[1], line))
    if len(filters) > MAX_FILTERS:
        raise ListError(f"{len(filters)} filters: at most {MAX_FILTERS}")

    for line, name, args in items:
        if name == "P25_CHANNEL":
            pflags = RX_ONLY
            pargs = list(args)
            if len(pargs) >= 3 and pargs[-1].strip() in ("TX", "RX_ONLY"):
                pflags = 0 if pargs.pop().strip() == "TX" else RX_ONLY
            tgs = [a for a in pargs[2:] if TG_WRAP_RE.match(a)]
            if len(tgs) > 1:
                raise ListError(f"line {line}: P25_CHANNEL TG specified twice")
            pargs = [a for a in pargs if a not in tgs]
            tx_tg = number(TG_WRAP_RE.match(tgs[0]).group(1), line) if tgs else 0
            if not 0 <= tx_tg <= 0xFFFF:
                raise ListError(f"line {line}: P25 TG {tx_tg}: 0 to 65535")
            if len(pargs) < 2 or len(pargs) > 4:
                raise ListError(f"line {line}: P25_CHANNEL takes 2 to 4 "
                                "arguments (plus optional TX/RX_ONLY)")
            freq = number(pargs[1], line)
            if not 1 <= freq < 1 << 32:
                raise ListError(f"line {line}: bad frequency {pargs[1]}")
            tx_freq = freq
            has_tx = False
            rx_nac = 0
            has_nac = False
            for extra_arg in pargs[2:]:
                s_arg = extra_arg.strip()
                if TX_WRAP_RE.match(s_arg) or s_arg.startswith(("+", "-")):
                    if has_tx:
                        raise ListError(f"line {line}: P25_CHANNEL TX specified twice")
                    tx_freq = parse_tx_freq(s_arg, freq, line)
                    has_tx = True
                else:
                    val = number(s_arg, line)
                    if val > 0xFFF:
                        if has_tx:
                            raise ListError(f"line {line}: P25_CHANNEL TX specified twice")
                        if not 1 <= val < 1 << 32:
                            raise ListError(f"line {line}: bad TX frequency {extra_arg}")
                        tx_freq = val
                        has_tx = True
                    else:
                        if has_nac:
                            raise ListError(f"line {line}: P25_CHANNEL NAC specified twice")
                        if not 0 <= val <= 0xFFF:
                            raise ListError(f"line {line}: P25 NAC {extra_arg}: 0 to 0xFFF")
                        rx_nac = val + 1
                        has_nac = True
            warn_band(freq, line, "RX")
            if tx_freq != freq:
                warn_band(tx_freq, line, "TX")
            channels.append((freq, tx_freq, string(pargs[0], line),
                             OPMODES["OPMODE_P25"], BW_12_5, pflags,
                             rx_nac & 0xFF, (rx_nac >> 8) & 0xFF,
                             P25_CH_TXTG if tx_tg else 0,
                             tx_tg & 0xFF if tx_tg else P25_NO_SITE,
                             tx_tg >> 8))
            continue
        if name == "P25_SITE":
            if len(args) < 2 or len(args) > 17:
                raise ListError(f"line {line}: P25_SITE needs a name and "
                                "1 to 16 control channel frequencies")
            if len(p25_sites) >= 255:
                raise ListError(f"line {line}: at most 255 P25 sites")
            sname = string(args[0], line)
            ccs = []
            for cc_arg in args[1:]:
                freq = number(cc_arg, line)
                if not 1 <= freq < 1 << 32:
                    raise ListError(f"line {line}: bad frequency {cc_arg}")
                warn_band(freq, line, "P25 CC")
                ccs.append(freq)
            site_idx = len(p25_sites)
            p25_sites.append((sname, ccs))
            channels.append((ccs[0], ccs[0], sname, OPMODES["OPMODE_P25"],
                             BW_12_5, RX_ONLY, 0, 0, P25_CH_SITE, site_idx, 0))
            continue
        if name == "P25_TG":
            if len(args) not in (2, 3, 4):
                raise ListError(f"line {line}: P25_TG takes 2 to 4 arguments")
            tgid = number(args[0], line)
            if not 1 <= tgid <= 0xFFFF:
                raise ListError(f"line {line}: P25 TG {args[0]}: 1 to 65535")
            alias = string(args[1], line)
            sys_id = 0
            flag_args = []
            for extra_arg in args[2:]:
                sm = SYS_WRAP_RE.match(extra_arg)
                if sm:
                    sys_id = number(sm.group(1), line)
                    if not 0 <= sys_id <= 0xFFFF:
                        raise ListError(f"line {line}: P25 SYS {extra_arg}: 0 to 0xFFFF")
                else:
                    flag_args.append(extra_arg)
            if len(flag_args) > 1:
                raise ListError(f"line {line}: P25_TG unexpected extra argument {flag_args[1]}")
            if (tgid, sys_id) in p25_tgs:
                raise ListError(f"line {line}: P25 TG {tgid} (SYS 0x{sys_id:03X}) twice")
            v = number(flag_args[0], line) if flag_args else 0
            low32 = v & 0xFFFFFFFF
            if low32 & ~(P25_ALLOW | P25_BLOCK | P25_SAVE):
                raise ListError(f"line {line}: unknown P25_TG flags {flag_args[0]}")
            tg_flags = low32 & 0xFF
            if tg_flags & P25_SAVE:
                print(f"chlist: line {line}: warning: P25_SAVE is reserved and "
                      "not yet implemented in firmware", file=sys.stderr)
            prio = (v >> 32) & 0xFF
            p25_tgs[(tgid, sys_id)] = (alias, tg_flags, prio, 0, sys_id)
            continue
        if name == "P25_RID":
            if len(args) != 2:
                raise ListError(f"line {line}: P25_RID takes 2 arguments")
            rid = number(args[0], line)
            if not 1 <= rid < 1 << 24:
                raise ListError(f"line {line}: P25 RID {args[0]}: 1 to "
                                "16777215")
            if rid in p25_rids:
                raise ListError(f"line {line}: P25 RID {rid} twice")
            p25_rids[rid] = string(args[1], line)
            continue
        if name == "YSF_CHANNEL":
            yflags = RX_ONLY
            yargs = list(args)
            if len(yargs) >= 3 and yargs[-1].strip() in ("TX", "RX_ONLY"):
                yflags = 0 if yargs.pop().strip() == "TX" else RX_ONLY
            if len(yargs) < 2 or len(yargs) > 5:
                raise ListError(f"line {line}: YSF_CHANNEL takes 2 to 5 "
                                "arguments (plus optional TX/RX_ONLY)")
            freq = number(yargs[1], line)
            if not 1 <= freq < 1 << 32:
                raise ListError(f"line {line}: bad frequency {yargs[1]}")
            tx_freq = freq
            rest_args = yargs[2:]
            if rest_args:
                s0 = rest_args[0].strip()
                is_signed_shift = s0.startswith(("+", "-")) and number(s0, line) != -1
                if TX_WRAP_RE.match(s0) or is_signed_shift:
                    tx_freq = parse_tx_freq(s0, freq, line)
                    rest_args = rest_args[1:]
                else:
                    v0 = number(s0, line)
                    if v0 >= 100_000_000:
                        if not 1 <= v0 < 1 << 32:
                            raise ListError(f"line {line}: bad TX frequency {s0}")
                        tx_freq = v0
                        rest_args = rest_args[1:]
            if len(rest_args) > 2:
                raise ListError(f"line {line}: YSF_CHANNEL has too many arguments")
            rx_dgid = 0
            tx_dgid = 0
            if len(rest_args) >= 1:
                rx_dgid = number(rest_args[0], line)
                if not 0 <= rx_dgid <= 99:
                    raise ListError(f"line {line}: YSF DG-ID {rest_args[0]}: 0 to 99")
            if len(rest_args) >= 2:
                tx_dgid = number(rest_args[1], line)
                if not 0 <= tx_dgid <= 100:
                    raise ListError(f"line {line}: YSF TX DG-ID {rest_args[1]}: "
                                    "0 (settings) or 1..100 (DG 00..99)")
            warn_band(freq, line, "RX")
            if tx_freq != freq:
                warn_band(tx_freq, line, "TX")
            channels.append((freq, tx_freq, string(yargs[0], line),
                             OPMODES["OPMODE_YSF"], BW_12_5, yflags,
                             rx_dgid, tx_dgid, 0, 0, 0))
            continue

        if name == "DSTAR_CHANNEL":
            dflags = 0
            dargs = list(args)
            if len(dargs) >= 3 and dargs[-1].strip() in ("TX", "RX_ONLY"):
                dflags = RX_ONLY if dargs.pop().strip() == "RX_ONLY" else 0
            if len(dargs) not in (2, 3):
                raise ListError(f"line {line}: DSTAR_CHANNEL takes 2 or 3 "
                                "arguments (plus optional TX/RX_ONLY)")
            freq = number(dargs[1], line)
            if not 1 <= freq < 1 << 32:
                raise ListError(f"line {line}: bad frequency {dargs[1]}")
            tx_freq = freq
            if len(dargs) == 3:
                tx_freq = parse_tx_freq(dargs[2], freq, line)
            warn_band(freq, line, "RX")
            if tx_freq != freq:
                warn_band(tx_freq, line, "TX")
            channels.append((freq, tx_freq, string(dargs[0], line),
                             OPMODES["OPMODE_DSTAR"], BW_12_5, dflags,
                             0, 0, 0, 0, 0))
            continue

        if name == "DMR_CHANNEL":
            dargs = list(args)
            tx_word = None
            priv = False
            while len(dargs) > 3 and dargs[-1].strip() in ("TX", "RX_ONLY", "PRIVATE", "DMR_PRIVATE"):
                tok = dargs.pop().strip()
                if tok in ("TX", "RX_ONLY"):
                    tx_word = tok
                else:
                    priv = True
            if len(dargs) < 3 or len(dargs) > 6:
                raise ListError(f"line {line}: DMR_CHANNEL takes 3 to 6 "
                                "arguments (plus optional PRIVATE, TX/RX_ONLY)")
            freq = number(dargs[1], line)
            if not 1 <= freq < 1 << 32:
                raise ListError(f"line {line}: bad frequency {dargs[1]}")
            key = string(dargs[2], line).decode()
            if key:
                if not re.fullmatch(r"[0-9A-Fa-f]{1,10}", key):
                    raise ListError(f"line {line}: key {key!r}: 1 to 10 hex digits")
                keys.append((len(channels), int(key, 16).to_bytes(5, "big")))
            tx_tg = 0
            cc_enc = 0
            ts_enc = 0
            if len(dargs) >= 4:
                tx_tg = number(dargs[3], line)
                if not 0 <= tx_tg <= 0xFFFFFF:
                    raise ListError(f"line {line}: DMR TG {dargs[3]}: 0 to 16777215")
            if len(dargs) >= 5:
                cc = number(dargs[4], line)
                if cc == -1:
                    cc_enc = 0
                elif 0 <= cc <= 15:
                    cc_enc = cc + 1
                else:
                    raise ListError(f"line {line}: DMR CC {dargs[4]}: 0 to 15 (or -1 for settings)")
            if len(dargs) >= 6:
                ts_enc = number(dargs[5], line)
                if not 0 <= ts_enc <= 2:
                    raise ListError(f"line {line}: DMR TS {dargs[5]}: 0 (settings), 1, or 2")
            res = (cc_enc & 0x1F) | ((ts_enc & 0x03) << 5) | (0x80 if priv else 0)
            warn_band(freq, line, "RX")
            channels.append((freq, freq, string(dargs[0], line),
                             OPMODES["OPMODE_DMR"], BW_12_5,
                             RX_ONLY if tx_word == "RX_ONLY" else 0,
                             tx_tg & 0xFF, (tx_tg >> 8) & 0xFF,
                             (tx_tg >> 16) & 0xFF, res, 0))
            continue

        if name == "NXDN_CHANNEL":
            nargs = list(args)
            nflags = RX_ONLY
            lcn = 0
            pos_args = []
            if len(nargs) < 2:
                raise ListError(f"line {line}: NXDN_CHANNEL needs at least 2 arguments")
            pos_args.append(nargs[0])
            pos_args.append(nargs[1])
            for a in nargs[2:]:
                sa = a.strip()
                if sa in ("TX", "RX_ONLY"):
                    nflags = 0 if sa == "TX" else RX_ONLY
                elif LCN_WRAP_RE.match(sa):
                    lcn = number(LCN_WRAP_RE.match(sa).group(1), line)
                    if not 0 <= lcn <= 0xFFFF:
                        raise ListError(f"line {line}: NXDN LCN {a}: 0 to 65535")
                else:
                    pos_args.append(a)
            freq = number(pos_args[1], line)
            if not 1 <= freq < 1 << 32:
                raise ListError(f"line {line}: bad frequency {pos_args[1]}")
            tx_freq = freq
            rest_args = pos_args[2:]
            if rest_args:
                s0 = rest_args[0].strip()
                is_signed_shift = s0.startswith(("+", "-")) and number(s0, line) != -1
                if TX_WRAP_RE.match(s0) or is_signed_shift:
                    tx_freq = parse_tx_freq(s0, freq, line)
                    rest_args = rest_args[1:]
                else:
                    v0 = number(s0, line)
                    if v0 >= 100_000_000:
                        if not 1 <= v0 < 1 << 32:
                            raise ListError(f"line {line}: bad TX frequency {s0}")
                        tx_freq = v0
                        rest_args = rest_args[1:]
            if len(rest_args) > 2:
                raise ListError(f"line {line}: NXDN_CHANNEL has too many arguments")
            ran_enc = 0
            tx_tg = 0
            if len(rest_args) >= 1:
                ran = number(rest_args[0], line)
                if ran == -1:
                    ran_enc = 0
                elif 0 <= ran <= 63:
                    ran_enc = ran + 1
                else:
                    raise ListError(f"line {line}: NXDN RAN {rest_args[0]}: 0 to 63 (or -1 for settings)")
            if len(rest_args) >= 2:
                tx_tg = number(rest_args[1], line)
                if not 0 <= tx_tg <= 0xFFFF:
                    raise ListError(f"line {line}: NXDN TG {rest_args[1]}: 0 to 65535")
            warn_band(freq, line, "RX")
            if tx_freq != freq:
                warn_band(tx_freq, line, "TX")
            channels.append((freq, tx_freq, string(pos_args[0], line),
                             OPMODES["OPMODE_NXDN"], BW_12_5, nflags,
                             ran_enc, tx_tg & 0xFF, (tx_tg >> 8) & 0xFF,
                             lcn & 0xFF, (lcn >> 8) & 0xFF))
            continue

        if name == "DMR_ID":
            if len(args) not in (2, 3):
                raise ListError(f"line {line}: DMR_ID takes 2 or 3 arguments")
            ident = number(args[0], line)
            if not 1 <= ident < 1 << 24:
                raise ListError(f"line {line}: DMR ID {args[0]}: 1 to 16777215")
            if ident in dmr:
                raise ListError(f"line {line}: DMR ID {ident} twice")
            dflags = number(args[2], line) if len(args) == 3 else 0
            if dflags & ~DMR_FLAGS_MASK:
                raise ListError(f"line {line}: unknown DMR_ID flags {args[2]}")
            dmr[ident] = (ident | dflags, string(args[1], line))
            continue

        want = {"CPS_CHANNEL": 3, "FM_CHANNEL": 6, "TETRA_FILTER": 2,
                "TETRA_ID": 3, "TETRA_LA": 2, "TETRA_ID_RANGE": 5,
                "NXDN_ID": 2}[name]
        if len(args) != want:
            raise ListError(f"line {line}: {name} takes {want} arguments")
        if name == "CPS_CHANNEL":
            freq = number(args[1], line)
            mode = number(args[2], line)
            if mode not in MODE_NAMES:
                raise ListError(f"line {line}: unknown mode {args[2]}")
            if not 1 <= freq < 1 << 32:
                raise ListError(f"line {line}: bad frequency {args[1]}")
            warn_band(freq, line, "RX")
            res = P25_NO_SITE if mode == OPMODES["OPMODE_P25"] else 0
            channels.append((freq, freq, string(args[0], line), mode, BW_25,
                             RX_ONLY, 0, 0, 0, res, 0))
        elif name == "FM_CHANNEL":
            rx = number(args[1], line)
            tx = number(args[2], line)
            width = number(args[3], line)
            if not 1 <= rx < 1 << 32:
                raise ListError(f"line {line}: bad frequency {args[1]}")
            if not 0 <= tx < 1 << 32:
                raise ListError(f"line {line}: bad frequency {args[2]}")
            if width not in (12500, 25000):
                raise ListError(f"line {line}: width {args[3]}: 12500 or "
                                f"25000")
            rxt, rxd, rxi = tone(args[4], line)
            txt, txd, txi = tone(args[5], line)
            tflags = ((RX_DCS if rxd else 0) | (TX_DCS if txd else 0)
                      | (RX_DCS_INV if rxi else 0) | (TX_DCS_INV if txi else 0))
            warn_band(rx, line, "RX")
            if tx:
                warn_band(tx, line, "TX")
            channels.append((rx, tx if tx else rx, string(args[0], line),
                             OPMODES["OPMODE_FM"],
                             BW_12_5 if width == 12500 else BW_25,
                             0 if tx else RX_ONLY, rxt, txt, tflags, 0, 0))
        elif name == "TETRA_ID":
            v = number(args[2], line, filters)
            ids.append((ssi(args[0], line), string(args[1], line),
                        v & 0xFFFFFFFF, v >> 32))
        elif name == "TETRA_LA":
            las.append((number(args[0], line) & 0xFFFF,
                        string(args[1], line)))
        elif name == "TETRA_ID_RANGE":
            fmt = string(args[2], line)
            conv = FORMAT_RE.findall(fmt.decode())
            if [c for c in conv if c != "%"] != [c for c in conv
                                                  if c.endswith("u")] \
                    or sum(c.endswith("u") for c in conv) != 1:
                raise ListError(f"line {line}: the name needs exactly one "
                                "%u, e.g. \"Run %u\"")
            v = number(args[4], line, filters)
            ranges.append((ssi(args[0], line), ssi(args[1], line), fmt,
                           number(args[3], line), v & 0xFFFFFFFF, v >> 32))
        elif name == "NXDN_ID":
            ident = number(args[0], line)
            if not 1 <= ident < 1 << 16:
                raise ListError(f"line {line}: NXDN ID {args[0]}: 1 to 65535")
            key_id = ident | NXDN_NAME_FLAG
            if key_id in dmr:
                raise ListError(f"line {line}: NXDN ID {ident} twice")
            dmr[key_id] = (key_id, string(args[1], line))

    return (channels, filter_names, ids, las, ranges, (dmr, keys),
            (p25_tgs, p25_rids, p25_sites))


def build_dmr(dmr, keys):
    """The DMR contacts and keys extension; empty without either."""
    if not dmr and not keys:
        return b""
    strings, offsets, body = bytearray(), {}, bytearray()
    for sort_key in sorted(dmr, key=lambda k: k & DMR_SORT_MASK):
        val = dmr[sort_key]
        if isinstance(val, tuple):
            ident_word, name = val
        else:
            ident_word, name = sort_key, val
        if name not in offsets:
            offsets[name] = len(strings)
            strings.extend(name + b"\0")
        body += struct.pack("<II", ident_word, offsets[name])
    for channel, key in keys:
        body += struct.pack("<HB5s", channel, DMR_KEY_ID, key)
    if not strings:
        strings += b"\0"
    rest = bytes(body) + bytes(strings)
    return struct.pack("<4sHHIIHH", DMR_MAGIC, DMR_VERSION, len(dmr),
                       DMR_HEADER_SIZE + len(rest),
                       zlib.crc32(rest) & 0xFFFFFFFF, len(keys), 0) + rest


def build_p25(tgs, rids, sites):
    """The optional P25X extension; empty when no P25 entries are present."""
    if not tgs and not rids and not sites:
        return b""
    strings, offsets, body = bytearray(), {}, bytearray()

    def ref(s):
        if s not in offsets:
            offsets[s] = len(strings)
            strings.extend(s + b"\0")
        return offsets[s]

    for key in sorted(tgs):
        tgid = key[0] if isinstance(key, tuple) else key
        alias, tg_flags, prio, nac, sys_id = tgs[key]
        body += struct.pack("<HBBIHH", tgid, tg_flags, prio, ref(alias),
                            nac, sys_id)
    for rid in sorted(rids):
        body += struct.pack("<II", rid, ref(rids[rid]))
    all_ccs = []
    for sname, ccs in sites:
        body += struct.pack("<IHBB", ref(sname), len(all_ccs), len(ccs), 0)
        all_ccs.extend(ccs)
    for freq in all_ccs:
        body += struct.pack("<I", freq)
    if not strings:
        strings += b"\0"
    rest = bytes(body) + bytes(strings)
    return struct.pack("<4sHHIIHH", P25_MAGIC, P25_VERSION, len(tgs),
                       P25_HEADER_SIZE + len(rest),
                       zlib.crc32(rest) & 0xFFFFFFFF,
                       len(rids), len(sites)) + rest


def build(lists):
    (channels, filter_names, ids, las, ranges, (dmr, keys),
     (p25_tgs, p25_rids, p25_sites)) = lists
    strings, offsets = bytearray(), {}

    def ref(s):
        if s not in offsets:
            offsets[s] = len(strings)
            strings.extend(s + b"\0")
        return offsets[s]

    body = bytearray()
    for ch in channels:
        if len(ch) == 10:
            rx, tx, name, mode, bw, flags, rxt, txt, tflags, res = ch
            extra = 0
        else:
            rx, tx, name, mode, bw, flags, rxt, txt, tflags, res, extra = ch
        body += struct.pack("<IIIBBBBBBBBB3x", rx, tx, ref(name), mode, bw,
                            flags, rxt, txt, tflags, res, extra, DEFAULT_POWER)
    for name in filter_names:
        body += struct.pack("<I", ref(name))
    for ident, name, mask, prio in ids:
        body += struct.pack("<III", ident | prio << 24, ref(name), mask)
    for la, name in las:
        body += struct.pack("<HxxI", la, ref(name))
    for first, last, fmt, base, mask, prio in ranges:
        body += struct.pack("<IIIII", first | prio << 24, last, ref(fmt),
                            base, mask)
    if not strings:
        strings += b"\0"

    str_at = HEADER_SIZE + len(body)
    rest = bytes(body) + bytes(strings)
    size = HEADER_SIZE + len(rest)
    header = struct.pack("<4sHHII6HI", b"OCHL", VERSION, HEADER_SIZE, size,
                         zlib.crc32(rest) & 0xFFFFFFFF, len(channels),
                         len(filter_names), len(ids), len(las), len(ranges),
                         0, str_at)
    image = header + rest
    ext = build_dmr(dmr, keys)
    if ext:
        image += b"\0" * (-len(image) % 4) + ext
    p25_ext = build_p25(p25_tgs, p25_rids, p25_sites)
    if p25_ext:
        image += b"\0" * (-len(image) % 4) + p25_ext
    return image


def show(data):
    if len(data) < HEADER_SIZE or data[:4] != b"OCHL":
        raise ListError("not a channel list image (no OCHL at the start)")
    (_, ver, hsize, size, crc, nc, nf, ni, nl, nr, _,
     str_at) = struct.unpack_from("<4sHHII6HI", data)
    if ver not in READ_VERSIONS or hsize != HEADER_SIZE:
        raise ListError(f"version {ver}, this script reads "
                        f"{', '.join(map(str, READ_VERSIONS))}")
    if size < HEADER_SIZE or size > len(data):
        raise ListError(f"bad image size {size} (file {len(data)} bytes)")
    if zlib.crc32(data[HEADER_SIZE:size]) & 0xFFFFFFFF != crc:
        raise ListError("bad CRC: the image is damaged")

    def s(ref):
        end = data.index(b"\0", str_at + ref)
        return data[str_at + ref:end].decode("ascii")

    at = HEADER_SIZE
    print(f"{size} bytes: {nc} channels, {nf} filters, {ni} identities, "
          f"{nl} location areas, {nr} ranges")
    fnames = ["All"]
    for i in range(nc):
        (rx, tx, name, mode, bw, flags, rxt, txt, tflags,
         res, ch_extra) = struct.unpack_from("<IIIBBBBBBBB", data, at)
        power = data[at + 20] if ver >= 3 else DEFAULT_POWER
        at += 24 if ver >= 3 else 20
        extra = ""
        if mode == OPMODES["OPMODE_FM"]:
            def t(v, dcs, inv):
                if not v & TONE_ON:
                    return "-"
                if dcs and (v & 0x7F) < len(DCS):
                    return f"D{DCS[v & 0x7F]:03o}{'I' if inv else 'N'}"
                if (v & 0x7F) >= len(CTCSS):
                    return "-"
                c = CTCSS[v & 0x7F]
                return f"{c // 10}.{c % 10}"
            extra = (f" {'12.5' if bw == BW_12_5 else '25'} kHz"
                     f" tones {t(rxt, tflags & RX_DCS, tflags & RX_DCS_INV)}"
                     f"/{t(txt, tflags & TX_DCS, tflags & TX_DCS_INV)}")
            if flags & RX_ONLY:
                extra += " RX only"
            elif tx != rx:
                extra += f" TX {tx / 1e6:.5f}"
        elif mode == OPMODES["OPMODE_DMR"]:
            dmr_tg = rxt | (txt << 8) | (tflags << 16)
            cc_enc = res & 0x1F
            ts_enc = (res >> 5) & 0x03
            if dmr_tg:
                extra += f" TG {dmr_tg}"
            if 1 <= cc_enc <= 16:
                extra += f" CC {cc_enc - 1}"
            if 1 <= ts_enc <= 2:
                extra += f" TS{ts_enc}"
            if res & 0x80:
                extra += " PRIV"
            extra += " RX only" if flags & RX_ONLY else " TX"
        elif mode == OPMODES["OPMODE_NXDN"]:
            tx_tg = txt | (tflags << 8)
            lcn = res | (ch_extra << 8)
            if 1 <= rxt <= 64:
                extra += f" RAN {rxt - 1}"
            if tx_tg:
                extra += f" TG {tx_tg}"
            if lcn:
                extra += f" LCN {lcn}"
            if flags & RX_ONLY:
                extra += " RX only"
            else:
                extra += f" TX {tx / 1e6:.5f}" if tx != rx else " TX"
        elif mode == OPMODES["OPMODE_DSTAR"]:
            if flags & RX_ONLY:
                extra = " RX only"
            else:
                extra = f" TX {tx / 1e6:.5f}" if tx != rx else " TX"
        elif mode == OPMODES["OPMODE_P25"]:
            rx_nac = rxt | (txt << 8)
            if tflags & P25_CH_SITE:
                extra = f" site {res}"
            else:
                if rx_nac:
                    extra = f" NAC {rx_nac - 1:03X}"
                if tflags & P25_CH_TXTG:
                    extra += f" TG {res | (ch_extra << 8)}"
                if flags & RX_ONLY:
                    extra += " RX only"
                else:
                    extra += f" TX {tx / 1e6:.5f}" if tx != rx else " TX"
        elif mode == OPMODES["OPMODE_YSF"]:
            if rxt:
                extra = f" DG-ID {rxt:02d}"
            if 1 <= txt <= 100:
                extra += f" TX-DG {txt - 1:02d}"
            if flags & RX_ONLY:
                extra += " RX only"
            else:
                extra += f" TX {tx / 1e6:.5f}" if tx != rx else " TX"
        print(f"  {i + 1:3}. {s(name):16} {rx / 1e6:11.5f} "
              f"{MODE_NAMES.get(mode, mode)}{extra} {power / 10:g} W")
    for i in range(nf):
        fnames.append(s(struct.unpack_from("<I", data, at)[0]))
        at += 4
    print("  filters: " + ", ".join(fnames))

    def masks(m, prio):
        names = [fnames[b] for b in range(1, min(len(fnames), 31))
                 if m >> b & 1]
        return ", ".join(names + (["alarm"] if m & 1 else [])
                         + (["save"] if m & TF_SAVE else [])
                         + ([f"priority {prio}"] if prio else []))

    for _ in range(ni):
        ident, name, mask = struct.unpack_from("<III", data, at)
        at += 12
        print(f"  {ident & SSI_MASK:>9} {s(name):24} "
              f"{masks(mask, ident >> 24)}")
    for _ in range(nl):
        la, name = struct.unpack_from("<HxxI", data, at)
        at += 8
        print(f"  LA {la:<6} {s(name)}")
    for _ in range(nr):
        first, last, fmt, base, mask = struct.unpack_from("<IIIII", data, at)
        at += 20
        print(f"  {first & SSI_MASK}-{last} {s(fmt)!r} - {base}  "
              f"{masks(mask, first >> 24)}")

    ext = size + (-size % 4)
    if ext + DMR_HEADER_SIZE <= len(data) and data[ext:ext + 4] == DMR_MAGIC:
        _, ver, n, esize, ecrc, nk, _ = struct.unpack_from("<4sHHIIHH", data,
                                                           ext)
        if (ver != DMR_VERSION or esize < DMR_HEADER_SIZE
                or ext + esize > len(data)
                or zlib.crc32(
                    data[ext + DMR_HEADER_SIZE:ext + esize]) & 0xFFFFFFFF != ecrc):
            print("  DMR contacts: damaged, not used")
            return
        names = ext + DMR_HEADER_SIZE + 8 * n + 8 * nk
        for i in range(nk):
            channel, kid, key = struct.unpack_from(
                "<HB5s", data, ext + DMR_HEADER_SIZE + 8 * n + 8 * i)
            print(f"  channel {channel + 1}: Enhanced Privacy key "
                  f"{key.hex().upper()}, key ID {kid}")
        print(f"  DMR contacts: {n}")
        for i in range(n):
            ident, ref = struct.unpack_from("<II", data,
                                            ext + DMR_HEADER_SIZE + 8 * i)
            end = data.index(b"\0", names + ref)
            fl = []
            if ident & NXDN_NAME_FLAG:
                fl.append("NXDN")
            else:
                if ident & DMR_PRIVATE:
                    fl.append("private")
                if ident & DMR_BLOCK:
                    fl.append("block")
                dprio = (ident & DMR_PRIO_MASK) >> DMR_PRIO_SHIFT
                if dprio:
                    fl.append(f"prio {dprio}")
            fstr = f" [{', '.join(fl)}]" if fl else ""
            print(f"  {ident & SSI_MASK:>9} {data[names + ref:end].decode()}{fstr}")
        ext += esize + (-esize % 4)

    if ext + P25_HEADER_SIZE <= len(data) and data[ext:ext + 4] == P25_MAGIC:
        _, ver, ntg, esize, ecrc, nrid, nsite = struct.unpack_from(
            "<4sHHIIHH", data, ext)
        if (ver != P25_VERSION or esize < P25_HEADER_SIZE
                or ext + esize > len(data)
                or zlib.crc32(
                    data[ext + P25_HEADER_SIZE:ext + esize]) & 0xFFFFFFFF != ecrc):
            print("  P25X: damaged, not used")
            return
        tgs_at = ext + P25_HEADER_SIZE
        rids_at = tgs_at + 12 * ntg
        sites_at = rids_at + 8 * nrid
        ccs_at = sites_at + 8 * nsite
        total_ccs = 0
        for i in range(nsite):
            _, first_cc, ncc, _ = struct.unpack_from("<IHBB", data,
                                                     sites_at + 8 * i)
            total_ccs = max(total_ccs, first_cc + ncc)
        pstr = ccs_at + 4 * total_ccs

        def ps(ref):
            end = data.index(b"\0", pstr + ref)
            return data[pstr + ref:end].decode("ascii")

        print(f"  P25X: {ntg} talkgroups, {nrid} radio IDs, {nsite} sites")
        for i in range(ntg):
            tgid, tflags, prio, ref, _, sys_id = struct.unpack_from(
                "<HBBIHH", data, tgs_at + 12 * i)
            fl = []
            if tflags & P25_ALLOW:
                fl.append("allow")
            if tflags & P25_BLOCK:
                fl.append("block")
            if tflags & P25_SAVE:
                fl.append("save")
            if prio:
                fl.append(f"prio {prio}")
            if sys_id:
                fl.append(f"SYS 0x{sys_id:03X}")
            print(f"  TG {tgid:>5} {ps(ref):24} {', '.join(fl)}")
        for i in range(nrid):
            rid, ref = struct.unpack_from("<II", data, rids_at + 8 * i)
            print(f"  RID {rid:>8} {ps(ref)}")
        for i in range(nsite):
            ref, first_cc, ncc, _ = struct.unpack_from("<IHBB", data,
                                                       sites_at + 8 * i)
            freqs = [struct.unpack_from("<I", data, ccs_at + 4 * (first_cc + j))[0]
                     for j in range(ncc)]
            fstr = ", ".join(f"{f / 1e6:.5f}" for f in freqs)
            print(f"  Site {i}: {ps(ref)} [{fstr}]")


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0],
                                 epilog=__doc__.split("\n\n", 1)[1],
                                 formatter_class=argparse.
                                 RawDescriptionHelpFormatter)
    ap.add_argument("list", nargs="?", help="channel list to build")
    ap.add_argument("-o", "--output", help="image to write")
    ap.add_argument("--show", metavar="IMAGE", help="show an image")
    ap.add_argument("--max-size", type=lambda v: int(v, 0), default=0x10000,
                    help="largest image that fits (default 0x10000, C62)")
    args = ap.parse_args()

    try:
        if args.show:
            with open(args.show, "rb") as f:
                show(f.read())
            return
        if not args.list or not args.output:
            ap.error("give a list and -o IMAGE, or --show IMAGE")
        with open(args.list, encoding="utf-8") as f:
            image = build(parse(f.read()))
        if len(image) > args.max_size:
            raise ListError(f"image of {len(image)} bytes: at most "
                            f"{args.max_size}")
        with open(args.output, "wb") as f:
            f.write(image)
        print(f"{args.output}: {len(image)} bytes", file=sys.stderr)
    except (ListError, OSError) as e:
        sys.exit(f"chlist: {e}")


if __name__ == "__main__":
    main()
