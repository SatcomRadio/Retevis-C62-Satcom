#!/usr/bin/env python3
# SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""
Make the data of the factory noise reduction, from a dump of your own radio's
factory firmware: its network and tables, and the DSP's part of this
firmware (nr_dsp.aot). It goes after the DSP's program in the flash.

  nr_image.py --dump factory.bin --addon nr_dsp.aot \\
      --dsp dsp_firmware.bin --out dsp_firmware_nr.bin \\
      [--firmware zephyr.bin --all all_in_one.bin]

The results hold data of the radio's maker: for that radio only, not to
publish. dsp_firmware_nr.bin takes the place of dsp_firmware.bin, and
all_in_one.bin is the firmware and that, to flash at 0.

The network is stored again for the DSP program's older thinker engine:

- nr_dsp.c does the GRUs, the layer normalisations and the hyperbolic
  tangents itself, as that engine does some of them in another way, or only
  in part. A GRU's matrix products are layers before it, for the NPU.
- The weights are fetched to two new buffers in turn, as there are other
  layers that need them.
- What the convolutions remember is read where nr_dsp.c keeps it.
"""

import argparse
import math
import struct
import sys
import zlib

PACKAGE = 0x100000          # Of the DSP, in the dump
NETWORK_CRC = 0x97B811BB    # The one version known
NET_MAX, ADDON_MAX = 0x80000, 0x8000     # Room for them in the firmware
IMAGE_AT = 0x72000          # In the DSP's partition, after its program
PARTITION = 0x100000
TABLES = PACKAGE + 0x1000 + 0x91BA8  # What the stages around the network use
TABLES_SIZE = 0x610
TABLES_CRC = 0xFA637709

# The DSP's fast memory: the network's own layers use it up to FETCH_AT. Then
# two buffers for weights, two for matrix products, the memories of the GRUs
# and those of the convolutions. nr_dsp.c has the last two addresses.
FETCH_AT, FETCH = 0x5D600, 0x7100
PRODUCTS_AT, PRODUCT = 0x6B800, 0x6000
MEMORIES_AT = 0x77800
HISTORY_AT = 0x79E00
SHARED = 0x88600
STAND_IN = b"Relu"          # A kind of layer the network does not have
SCRATCH = 340               # Its working memory for one layer


def read_dump(path):
    """@return the network and the tables in a factory dump."""
    with open(path, "rb") as f:
        dump = f.read()
    if len(dump) != 0x400000 or dump[PACKAGE:PACKAGE + 4] != b"IFLY":
        sys.exit("%s: not a 4 MB factory dump" % path)
    for i in range(struct.unpack_from("<I", dump, PACKAGE + 16)[0]):
        tag, at, size, crc = struct.unpack_from("<4s3I", dump,
                                                PACKAGE + 32 + 16 * i)
        if tag in (b"CMLP", b"PLMC"):
            net = dump[PACKAGE + at:PACKAGE + at + size]
            if crc == NETWORK_CRC and zlib.crc32(net) == crc:
                tables = dump[TABLES:TABLES + TABLES_SIZE]
                if zlib.crc32(tables) == TABLES_CRC:
                    return net, tables
    sys.exit("%s: another factory version, or a bad dump" % path)


def pad(b, n=16):
    return b + bytes(-len(b) % n)


def crc24(data):
    table = []
    for i in range(256):
        for _ in range(8):
            i = (i >> 1) ^ (0xC60001 if i & 1 else 0)
        table.append(i)
    c = 0
    for x in data:
        c = table[(c ^ x) & 255] ^ (c >> 8)
    return c


def rebuild(m):
    """@return the network, for the older engine."""
    mem_at, ten_at, _, op_at, io_at = struct.unpack_from("<5I", m, 20)
    dma_at = struct.unpack_from("<I", m, 56)[0]
    n, size, _, first = struct.unpack_from("<4I", m, ten_at)
    tensors = [bytearray(m[ten_at + first + i * size:][:size])
               for i in range(n)]

    def dims(i):
        nd, *d = struct.unpack_from("<8I", tensors[i], 16)
        return tuple(d[:nd])

    def scale(i):
        return struct.unpack_from("<f", tensors[i], 8)[0]

    def tensor(like, shape, at, q=None, kind=0x6901):
        t = bytearray(tensors[like])
        struct.pack_into("<H", t, 2, kind)
        if q is not None:
            struct.pack_into("<f", t, 8, q)
        struct.pack_into("<8I", t, 16, len(shape), *shape,
                         *[0] * (7 - len(shape)))
        struct.pack_into("<Q", t, 48, at)
        tensors.append(t)
        return len(tensors) - 1

    # Inputs 1 to 10, what it remembers, one after the other
    ids = struct.unpack_from("<11i", m, io_at
                             + struct.unpack_from("<I", m, io_at + 8)[0])
    at = HISTORY_AT
    for i in ids[1:]:
        struct.pack_into("<Q", tensors[i], 48, at)
        at += math.prod(dims(i))
    assert at == SHARED

    buffers = [tensor(SCRATCH, (FETCH,), FETCH_AT + k * FETCH)
               for k in (0, 1)]
    count, _, _, first = struct.unpack_from("<4I", m, dma_at)
    old = [struct.unpack_from("<4s2HQ", m, dma_at + first + 16 * i)
           for i in range(count)]
    source = {d[1]: d for d in old}
    fetches, ops = [], []

    def fetch(weights, length):
        assert length <= FETCH
        fetches.append((old[0][0], weights, buffers[len(fetches) % 2],
                        length))
        return fetches[-1][2]

    count, kinds, klen, head, kinds_at, ops_at, _ = \
        struct.unpack_from("<HHBBHII", m, op_at)
    names = [m[op_at + kinds_at + i * klen:][:klen].split(b"\0")[0]
             for i in range(kinds)]
    records, p = [], op_at + ops_at
    for _ in range(count):
        total = struct.unpack_from("<H", m, p + 8)[0]
        records.append(bytearray(m[p:p + total]))
        p += total
    linear = next(r for r in records
                  if names[struct.unpack_from("<H", r)[0]] == b"LinearInt")
    assert STAND_IN not in names and kinds == 14    # GRU_KIND in nr_dsp.c

    def record(kind, attr, inputs, outputs, extra=()):
        ids = (*inputs, *outputs, *extra)
        body = attr + struct.pack("<%dI" % len(ids), *ids)
        return pad(struct.pack("<7HBB", kind, 16, 16 + len(attr),
                               16 + len(body), len(pad(bytes(16) + body)),
                               len(inputs), len(outputs), len(extra), 0)
                   + body)

    out = bytearray(pad(m, 64))
    par = struct.unpack_from("<I", m, 52)[0]
    _, _, _, first = struct.unpack_from("<4I", m, par)
    constants = par + first + struct.unpack_from("<I", m, par + first + 4)[0]

    def place(weights, biases):
        """Swap two constants that follow each other: a matrix product takes
        its biases right after its weights."""
        at, size = (struct.unpack_from("<Q", tensors[weights], 48)[0],
                    math.prod(dims(weights)))
        assert struct.unpack_from("<Q", tensors[biases], 48)[0] == at + size
        length = 4 * math.prod(dims(biases))
        p = constants + at
        out[p:p + size + length] = \
            m[p + size:p + size + length] + m[p:p + size]
        struct.pack_into("<Q", tensors[biases], 48, at)
        struct.pack_into("<Q", tensors[weights], 48, at + length)

    def fetch_both(weights, biases):
        return fetch(weights, math.prod(dims(weights))
                     + 4 * math.prod(dims(biases)))

    def product(x, weights, biases, place):
        """A layer: the matrix product, 16 bits with 10 after the point."""
        shape = dims(x)[:-1] + dims(weights)[1:]
        assert 2 * math.prod(shape) <= PRODUCT
        assert scale(x) + scale(weights) >= 10
        result = tensor(x, shape, PRODUCTS_AT + place * PRODUCT, 10.0, 0x6902)
        ops.append(record(lin_kind, lin_attr, (x, weights, biases), (result,),
                          (SCRATCH, fetch_both(weights, biases))))
        return result

    lin_kind, lin_at, lin_end = struct.unpack_from("<3H", linear)
    lin_attr = bytes(linear[lin_at:lin_end])
    memory = MEMORIES_AT
    for r in records:
        kind, attr, where, _, _, ni, no, nt, _ = \
            struct.unpack_from("<7HBB", r)
        t = struct.unpack_from("<%dI" % (ni + no + nt), r, where)
        if names[kind] == b"GRUInt":
            x, iw, hw, ib, hb, h, h2 = t[:7]
            rows, steps, hidden = dims(h)
            place(hw, ib)
            result = product(x, iw, ib, 0)
            if steps == 1:          # Over time: remembers
                state = tensor(h, (rows, 1, hidden), memory)
                memory += rows * hidden
                ops.append(record(kinds, b"", (result,
                                               product(state, hw, hb, 1),
                                               state), (h, h2)))
            else:                   # Over frequency, up or down
                room = tensor(SCRATCH, (PRODUCT,), PRODUCTS_AT + PRODUCT)
                attr = bytes((r[attr], int(scale(h) + scale(hw)) - 10))
                ops.append(record(kind, attr, (result, hw, hb), (h,),
                                  (room, fetch_both(hw, hb))))
            continue
        if names[kind] == b"LayerNormInt":  # Reads its gains in place
            n = dims(t[0])[-1]
            ops.append(record(kind, bytes((
                int(scale(t[3])),
                round(1e-5 * 4 ** scale(t[0]) * n * n))), t[:3], t[3:4]))
            continue
        weights = [source[i] for i in t[:ni] if i in source]
        if weights:
            struct.pack_into("<I", r, where + 4 * (ni + no + nt - 1),
                             fetch(weights[0][1], weights[0][3]))
        ops.append(bytes(r))
    assert memory <= HISTORY_AT

    body = b"".join(ops)
    ops_at = 16 + (kinds + 1) * klen
    mem = bytearray(m[mem_at:mem_at + 48])
    struct.pack_into("<I", mem, 32, SHARED)
    at = []
    for section in (
            bytes(mem),
            struct.pack("<4I", len(tensors), size, 16, 16)
            + b"".join(map(bytes, tensors)),
            struct.pack("<HHBBHII", len(ops), kinds + 1, klen, head, 16,
                        ops_at, len(body))
            + m[op_at + kinds_at:][:kinds * klen]
            + STAND_IN + bytes(klen - len(STAND_IN)) + body,
            struct.pack("<4I", len(fetches), 16, 16, 16)
            + b"".join(struct.pack("<4s2HQ", *f) for f in fetches)):
        at.append(len(out))
        out += pad(section, 64)
    struct.pack_into("<2I", out, 20, at[0], at[1])
    struct.pack_into("<I", out, 32, at[2])
    struct.pack_into("<I", out, 56, at[3])
    struct.pack_into("<Q", out, 64, len(out))
    struct.pack_into("<I", out, 16, crc24(bytes(out[80:])))
    return bytes(out)


def image(net, tables, addon):
    """@return the data as the firmware reads it (struct image in
    factory_nr_c62.c)."""
    body, at = b"", []
    for part in (addon, net, tables):
        body = pad(body, 64)
        at += [64 + len(body), len(part)]
        body += part
    # The header takes 64 bytes: what it does not use counts as data
    body = bytes(28) + pad(body, 64)
    return struct.pack("<4s8I", b"FNR1", len(body), zlib.crc32(body),
                       *at) + body


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    for name in ("dump", "addon", "dsp", "out"):
        ap.add_argument("--" + name, required=True)
    ap.add_argument("--firmware")
    ap.add_argument("--all")
    a = ap.parse_args()

    def read(path):
        with open(path, "rb") as f:
            return f.read()

    def write(path, data):
        with open(path, "wb") as f:
            f.write(data)
        print("%s: %d bytes" % (path, len(data)))

    net, tables = read_dump(a.dump)
    net, addon, dsp = rebuild(net), read(a.addon), read(a.dsp)
    if len(net) > NET_MAX or len(addon) > ADDON_MAX or len(dsp) > IMAGE_AT:
        sys.exit("too large: %d %d %d" % (len(net), len(addon), len(dsp)))
    dsp += b"\xff" * (IMAGE_AT - len(dsp)) + image(net, tables, addon)
    if len(dsp) > PARTITION:
        sys.exit("does not fit after the DSP's program: %d" % len(dsp))
    write(a.out, dsp)
    if a.all:
        firmware = read(a.firmware)
        if len(firmware) > PARTITION:
            sys.exit("firmware too large")
        write(a.all, firmware + b"\xff" * (PARTITION - len(firmware)) + dsp)


if __name__ == "__main__":
    main()
