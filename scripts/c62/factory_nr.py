#!/usr/bin/env python3
# SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""
Run the C62 factory firmware's noise reduction on a PC, on a WAV file.

The network and its tables belong to the radio's maker and are not part of
this program: they are read from a factory dump (4 MB) of your own radio.
Everything else here was written from scratch.

  factory_nr.py --dump factory.bin in.wav out.wav

The network is of the MTFAA kind: 16 kHz, 32 ms windows, two of them a step.
How it is stored follows LISTENAI's open source thinker (Apache-2.0); the
stages around it were worked out from the DSP program. It is a reference for
the radio's own version, not that version: nothing of it runs on the radio.

Needs numpy. The input is any mono or stereo PCM16 WAV; the output is 16 kHz.
"""

import argparse
import struct
import sys
import wave
import zlib

import numpy as np

PACKAGE = 0x100000            # Of the DSP, in the dump
MODEL_CRC = 0x97B811BB        # The one version known
TABLES = PACKAGE + 0x1000 + 0x91BA8
TABLES_BASE = 0x5FEB9460      # Where the DSP has them
TABLES_SIZE = 0x610
TABLES_CRC = 0xFA637709

BINS = 256
FFT = 512
RATE = 16000
TYPES = {0x6901: np.int8, 0x6902: np.int16, 0x6904: np.int32}


def round_half_up(x):
    return np.floor(x + 0.5)


def read_dump(path):
    """@return the network and the tables of a factory dump."""
    with open(path, "rb") as f:
        dump = f.read()
    if len(dump) != 0x400000 or \
            struct.unpack_from("<I", dump, PACKAGE)[0] != 0x594C4649:
        raise ValueError("not a 4 MB factory dump: no DSP package at 0x100000")
    for i in range(struct.unpack_from("<I", dump, PACKAGE + 16)[0]):
        tag, off, size, crc = struct.unpack_from("<4sIII", dump,
                                                 PACKAGE + 32 + 16 * i)
        if tag[::-1] == b"CMLP" or tag == b"CMLP":
            model = dump[PACKAGE + off:PACKAGE + off + size]
            tables = dump[TABLES:TABLES + TABLES_SIZE]
            if crc != MODEL_CRC or zlib.crc32(model) != crc or \
                    zlib.crc32(tables) != TABLES_CRC:
                raise ValueError("another factory version, or a bad dump")
            return model, tables
    raise ValueError("no network in the DSP package")


class Network:
    """The int8 network, a layer at a time as its own file lists them."""

    def __init__(self, m):
        _, ten, _, op, io = struct.unpack_from("<5I", m, 20)
        par = struct.unpack_from("<I", m, 52)[0]
        n, size, _, first = struct.unpack_from("<4I", m, ten)
        self.t = []
        for i in range(n):
            p = ten + first + i * size
            _, _, dt, mem, q, _ = struct.unpack_from("<BBHifi", m, p)
            nd, *dims = struct.unpack_from("<8I", m, p + 16)
            off = struct.unpack_from("<Q", m, p + 48)[0]
            self.t.append((dt, mem, int(q), tuple(dims[:nd]), off))
        self.const = {}
        self.load_constants(m, par)
        count, kinds, klen, _, kinds_at, ops_at, _ = \
            struct.unpack_from("<HHBBHII", m, op)
        names = [m[op + kinds_at + i * klen:][:klen].split(b"\0")[0].decode()
                 for i in range(kinds)]
        self.ops = []
        p = op + ops_at
        for _ in range(count):
            k, attr, ids, _, total, ni, no, nt, _ = \
                struct.unpack_from("<7HBB", m, p)
            tid = struct.unpack_from("<%dI" % (ni + no), m, p + ids)
            self.ops.append((names[k], m[p + attr:p + ids], tid[:ni],
                             tid[ni:]))
            p += total
        for kind, attr, a, _ in self.ops:
            if kind in ("Conv2dInt", "ConvTranspose2dInt"):
                self.const[a[1]] = self.unpack(kind, attr, self.const[a[1]])
        ni, no, _, _, at, _ = struct.unpack_from("<HHHHII", m, io)
        ids = struct.unpack_from("<%di" % (ni + no), m, io + at)
        self.inputs, self.outputs = ids[:ni], ids[ni:]
        self.reset()

    def load_constants(self, m, par):
        count, size, _, first = struct.unpack_from("<4I", m, par)
        blocks = {}
        for i in range(count):
            p = par + first + i * size
            mem = struct.unpack_from("<H", m, p + 2)[0]
            off = struct.unpack_from("<I", m, p + 4)[0]
            blocks[mem] = par + first + off
        for i, (dt, mem, _, dims, off) in enumerate(self.t):
            if mem in blocks and dt in TYPES:
                self.const[i] = np.frombuffer(
                    m, TYPES[dt], int(np.prod(dims)), blocks[mem] + off
                ).reshape(dims).astype(np.float64)

    @staticmethod
    def unpack(kind, attr, w):
        """Weights as (out, time, frequency, in), from the NPU's order."""
        n, kt, kf, c = w.shape
        if kind == "Conv2dInt" and attr[20] > 1:      # One filter a channel
            kt, kf = struct.unpack_from("<2H", attr, 4)
            w = w.reshape(n // 16, kt, kf, 16)
            return w.transpose(0, 3, 1, 2).reshape(n, kt, kf, 1)
        w = w.reshape(n // 2, kt, kf, c // 8, 2, 8).transpose(0, 4, 1, 2, 3, 5)
        w = w.reshape(n, kt, kf, c)
        return w[:, ::-1, ::-1] if kind == "ConvTranspose2dInt" else w

    def reset(self):
        self.state = {i: np.zeros(self.t[i][3]) for i in self.inputs}
        self.gru = {}

    def quant(self, x, i):
        dt, _, q, dims, _ = self.t[i]
        lim = 127 if dt == 0x6901 else 32767
        return np.clip(round_half_up(x * 2.0 ** q), -lim - 1,
                       lim).reshape(dims)

    def step(self, frames):
        v = dict(self.state)
        v[self.inputs[0]] = frames

        def real(i):
            return v[i] / 2.0 ** self.t[i][2]

        for n, (kind, attr, a, o) in enumerate(self.ops):
            if kind == "Reshape":
                v[o[0]] = v[a[0]].reshape(self.t[o[0]][3])
            elif kind == "Transpose":
                axes = struct.unpack_from("<%db" % attr[0], attr, 1)
                v[o[0]] = v[a[0]].transpose(axes)
            elif kind == "Split":
                parts = struct.unpack_from("<%di" % len(o), attr, 8)
                at = np.cumsum(parts)[:-1]
                for i, x in zip(o, np.split(v[a[0]], at, attr[0])):
                    v[i] = x
            elif kind == "iqCat":
                ax = struct.unpack_from("<b", attr)[0]
                v[o[0]] = self.quant(np.concatenate([real(a[0]), real(a[1])],
                                                    ax), o[0])
            elif kind == "Slice":
                v[o[0]] = v[a[0]][:, 1:]
            elif kind == "iqAdd":
                v[o[0]] = self.quant(real(a[0]) + real(a[1]), o[0])
            elif kind == "iqMul":
                v[o[0]] = self.quant(real(a[0]) * real(a[1]), o[0])
            elif kind == "Requant":
                v[o[0]] = self.quant(real(a[0]), o[0])
            elif kind == "iqTanh":
                v[o[0]] = self.quant(np.tanh(real(a[0])), o[0])
            elif kind == "LinearInt":
                q = 2.0 ** (self.t[a[0]][2] + self.t[a[1]][2])
                y = (v[a[0]] @ self.const[a[1]] + self.const[a[2]]) / q
                v[o[0]] = self.quant(y, o[0])
            elif kind == "LayerNormInt":
                x = v[a[0]]
                x = x - x.mean(-1, keepdims=True)
                sd = np.sqrt((x * x).mean(-1, keepdims=True)
                             + 1e-5 * 4.0 ** self.t[a[0]][2])
                y = (x / sd * self.const[a[1]] / 2.0 ** 15
                     + self.const[a[2]] / 2.0 ** 25)
                v[o[0]] = self.quant(y, o[0])
            elif kind == "GRUInt":
                self.run_gru(n, attr, v, a, o)
            elif kind in ("Conv2dInt", "ConvTranspose2dInt"):
                self.run_conv(kind, attr, v, a, o)
            else:
                raise ValueError(kind)
        # What it remembers: two frames back for the convolutions
        for i, src in zip(self.inputs[1:10], (0, 1, 2, 4, 5, 6, 8, 9, 10)):
            self.state[i] = np.concatenate(
                [self.state[i][:, 1:], v[self.outputs[src]]], 1)
        self.state[self.inputs[10]] = v[self.outputs[12]]
        return v[self.outputs[13]]

    def run_gru(self, n, attr, v, a, o):
        forward, hidden, _ = struct.unpack_from("<3H", attr)
        x = v[a[0]]
        qx, qw, qh, qr = (self.t[i][2] for i in (a[0], a[1], o[0], a[2]))
        wx, wh, bx, bh = (self.const[i] for i in a[1:5])
        batch, length, _ = x.shape
        # Over time: 64 bins, each with its own state kept between steps.
        # Over frequency: one row, both ways, from nothing.
        remember = batch > 1
        h = self.gru.get(n) if remember else None
        if h is None:
            h = np.zeros((batch, hidden))
        y = np.zeros((batch, length, hidden))
        order = range(length) if forward else range(length - 1, -1, -1)
        for t in order:
            i = (x[:, t] @ wx + bx) / 2.0 ** (qx + qw)
            r = (h @ wh + bh) / 2.0 ** (qh + qr)
            s = 1 / (1 + np.exp(-(i[:, :2 * hidden] + r[:, :2 * hidden])))
            reset, keep_old = s[:, :hidden], s[:, hidden:]
            c = np.tanh(i[:, 2 * hidden:] + reset * r[:, 2 * hidden:])
            h = np.clip(round_half_up(h + (1 - keep_old)
                                      * (c * 2.0 ** qh - h)), -128, 127)
            y[:, t] = h
        if remember:
            self.gru[n] = h
        v[o[0]] = y

    def run_conv(self, kind, attr, v, a, o):
        """NCHW, one batch; weights are out, time, frequency, in."""
        x, w = v[a[0]][0], self.const[a[1]]
        b = self.const[a[2]]
        kt, kf = struct.unpack_from("<2H", attr, 4)
        q = 2.0 ** (self.t[a[0]][2] + self.t[a[1]][2])
        top, left, _, right = attr[10:14]
        if kind == "Conv2dInt":
            sf, group, relu = attr[17], attr[20], attr[25] == 1
            x = np.pad(x, ((0, 0), (0, 0), (left, right)))
            nf = (x.shape[2] - kf) // sf + 1
            win = x[:, :, np.arange(nf)[:, None] * sf + np.arange(kf)]
            if group > 1:
                y = np.einsum("ctfk,ctk->cf", win, w[..., 0], optimize=True)
            else:
                y = np.einsum("ctfk,otkc->of", win, w, optimize=True)
            y = y + b[:, None]
        else:
            # The attributes end where they were cut to 32 bytes
            relu, st = attr[31] == 1, attr[22]
            _, nt, nf = x.shape
            y = np.zeros((w.shape[0], (nt - 1) * st + kt, (nf - 1) * 4 + kf
                          + 3))
            for t in range(nt):
                part = np.einsum("cf,otkc->otfk", x[:, t], w, optimize=True)
                for k in range(kf):
                    y[:, st * t:st * t + kt, k:k + 4 * nf:4] += part[..., k]
            _, _, ht, wf = self.t[o[0]][3]
            y = y[:, top:top + ht, left:left + wf] + b[:, None, None]
        y = y / q
        v[o[0]] = self.quant(np.maximum(y, 0) if relu else y, o[0])



class Denoiser:
    """Audio in, audio out, 256 samples at 16 kHz a frame."""

    def __init__(self, dump, scale=0.05, spectra=(1, 1, 0)):
        model, tables = read_dump(dump)
        self.net = Network(model)
        self.f = np.frombuffer(tables, "<f4").astype(np.float64)
        self.scale, self.spectra = scale, spectra
        t = self.table
        # Three spectra (the microphone, that less the echo, and the echo's
        # reference, silent here), two complex filters each, three frames
        self.enc = [(t(wr, 2, 3) + 1j * t(wi, 2, 3), t(br, 2), t(bi, 2))
                    for wr, wi, br, bi in (
                        (0x5FEB94C0, 0x5FEB94A0, 0x5FEB9838, 0x5FEB9830),
                        (0x5FEB9480, 0x5FEB9460, 0x5FEB9828, 0x5FEB9820),
                        (0x5FEB9500, 0x5FEB94E0, 0x5FEB9848, 0x5FEB9840))]
        self.mix = t(0x5FEB96A0, 16, 6) + 1j * t(0x5FEB9520, 16, 6)
        self.mix_r, self.mix_i = t(0x5FEB98D0, 16), t(0x5FEB9850, 16)
        self.taps, self.taps_b = t(0x5FEB9920, 3, 16), t(0x5FEB9910, 3)
        self.turn, self.turn_b = t(0x5FEB99F0, 2, 16), t(0x5FEB99E0, 2)
        self.window = np.sqrt(np.hanning(FFT + 1)[:FFT])

    def table(self, address, *shape):
        i = (address - TABLES_BASE) // 4
        return self.f[i:i + int(np.prod(shape))].reshape(shape)

    def encode(self, history):
        """@param history: three frames of three spectra (3, 3, BINS)."""
        parts = []
        for k, (w, br, bi) in enumerate(self.enc):
            # Real filters on each part: the biases add up as they do there
            parts.append(w @ history[:, k] + ((br - bi)
                                              + 1j * (br + bi))[:, None])
        z = self.mix @ np.concatenate(parts)
        z += ((self.mix_r - self.mix_i)
              + 1j * (self.mix_r + self.mix_i))[:, None]
        return np.clip(round_half_up(np.sqrt(np.abs(z)) * 4), -128, 127)

    def decode(self, out, before, now, after):
        """@param out: (16, BINS) of the network, for the frame now."""
        out = out / 32.0
        taps = self.taps @ out + self.taps_b[:, None]
        turn = self.turn @ out + self.turn_b[:, None]
        level = (taps[0] * np.abs(before) + taps[1] * np.abs(now)
                 + taps[2] * np.abs(after))
        level = level * np.tanh(np.hypot(turn[0], turn[1]))
        return level * np.exp(1j * (np.angle(now)
                                    + np.arctan2(turn[1], turn[0])))

    def run(self, x):
        """@param x: samples, -1 to 1. @return as many, cleaned."""
        n = len(x)
        x = np.concatenate([np.zeros(FFT), x, np.zeros(4 * FFT)])
        frames = (len(x) - FFT) // 256 // 2 * 2
        spec = np.zeros((frames + 2, BINS), complex)
        for i in range(frames):
            spec[i + 2] = np.fft.rfft(x[256 * i:256 * i + FFT]
                                      * self.window)[:BINS] * self.scale
        use = np.array(self.spectra)[None, :, None]
        feat = np.zeros((frames + 1, 16, BINS))
        for i in range(frames):
            feat[i + 1] = self.encode(spec[i:i + 3, None, :] * use)
        y = np.zeros(len(x) + FFT)
        self.net.reset()
        for i in range(0, frames, 2):
            # The frame before and two new ones; out: the frame before, now
            r = self.net.step(feat[i:i + 3].transpose(1, 0, 2)[None])[0]
            for j in (0, 1):
                k = i + j - 1
                if k < 0:
                    continue
                s = self.decode(r[:, j], spec[k + 1], spec[k + 2],
                                spec[k + 3])
                y[256 * k:256 * k + FFT] += np.fft.irfft(
                    np.append(s, 0), FFT) * self.window
        return y[FFT:FFT + n] / self.scale


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--dump", required=True, help="factory dump, 4 MB")
    ap.add_argument("input")
    ap.add_argument("output")
    a = ap.parse_args()
    try:
        denoiser = Denoiser(a.dump)
    except (OSError, ValueError) as e:
        sys.exit("%s: %s" % (a.dump, e))
    with wave.open(a.input) as w:
        if w.getsampwidth() != 2:
            sys.exit("16 bit WAV files only")
        rate, ch = w.getframerate(), w.getnchannels()
        x = np.frombuffer(w.readframes(w.getnframes()), "<i2")
    x = x.reshape(-1, ch)[:, 0] / 32768.0
    if rate != RATE:                    # Band limited, by the whole spectrum
        n = int(len(x) * RATE / rate)
        s = np.fft.rfft(x)[:n // 2 + 1]
        x = np.fft.irfft(np.pad(s, (0, n // 2 + 1 - len(s))), n) * n / len(x)
    y = denoiser.run(x)
    with wave.open(a.output, "wb") as w:
        w.setparams((1, 2, RATE, 0, "NONE", ""))
        w.writeframes((np.clip(y, -1, 1) * 32767).astype("<i2").tobytes())


if __name__ == "__main__":
    main()
