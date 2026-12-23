#!/usr/bin/env python3
# SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""
KISS-over-TCP bridge for the C62's APRS mode (CONFIG_APRS), over the
programming cable's PC link (platform/targets/c62/pclink_c62.h).

Frames the radio decodes (PCLINK_APRS packets) go to every KISS client as
data frames and are printed as TNC2 text. Data frames from a client (port 0,
command 0) go to the radio as "@x <base64>" lines, to transmit in the APRS
mode; the radio's answer comes back in its info ("ax" field), printed here.
Raw KISS can't share the cable: a 0 byte reads as a PTT press, and the DSP
mixes its debug text into what the radio sends.

  pip install pyserial
  c62_kiss.py --port COM17                                # KISS on localhost:8001
  c62_kiss.py --port COM17 --tcp 8001
  c62_kiss.py --port COM17 --monitor                      # live RX monitor only
  c62_kiss.py --port COM17 --send-test VK5URD "C62 test"  # send one test frame
  c62_kiss.py --selftest                                  # offline checks, no radio

YAAC, Xastir, APRSIS32 and PinPoint connect to it as a "KISS over TCP" TNC.
"""

import argparse
import base64
import queue
import socket
import struct
import sys
import threading
import time

MAGIC = b"\xda\xa5\xbe\xc3"
PCLINK_INFO = 3
PCLINK_APRS = 7
PCLINK_VERSION = 2
PAYLOAD_MAX = 8192  # pclink_c62.c SETTINGS_MAX

AX25_MIN_FRAME = 15
AX25_MAX_FRAME = 330
KISS_MAX_FRAME = 1024
CLIENT_QUEUE_MAX = 64

FEND, FESC, TFEND, TFESC = 0xC0, 0xDB, 0xDC, 0xDD

# What the PC link is not: the log and the DSP's text, all ASCII
TEXT_BYTES = bytes(range(0x80))

# APRS Data Type Identifiers passed through verbatim by --send-test
APRS_DTI = frozenset("!=@/>:;)`'")


def crc16(data):
    """CRC-16/CCITT-FALSE, matching pclink_c62.c."""
    crc = 0xFFFF
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) if (crc & 0x8000) else (crc << 1)
            crc &= 0xFFFF
    return crc


# ---- PC link (pclink_c62.c, frame()) ----

def unpack7(wire):
    """Wire bytes (0x80 | 7 bits, LSB first) to bytes."""
    out = bytearray()
    acc = bits = 0
    for b in wire:
        acc |= (b & 0x7F) << bits
        bits += 7
        if bits >= 8:
            out.append(acc & 0xFF)
            acc >>= 8
            bits -= 8
    return bytes(out)


def pack7(packet):
    """bytes to wire bytes, as the radio sends them (for the self-test)."""
    out = bytearray()
    acc = bits = 0
    for b in packet:
        acc |= b << bits
        bits += 8
        while bits >= 7:
            out.append(0x80 | (acc & 0x7F))
            acc >>= 7
            bits -= 7
    if bits:
        out.append(0x80 | (acc & 0x7F))
    return bytes(out)


def pclink_packet(ptype, payload, version=PCLINK_VERSION):
    """A whole packet on the wire, magic included (for the self-test)."""
    p = struct.pack("<BBH", ptype, version, len(payload)) + payload
    return MAGIC + pack7(p + struct.pack("<H", crc16(p)))


class PclinkReader:
    """Bytes from the cable in, (type, payload) packets out."""

    def __init__(self):
        self.buf = bytearray()

    def reset(self):
        self.buf.clear()

    def feed(self, data):
        if not data:
            return []
        self.buf += data.translate(None, TEXT_BYTES)
        out = []
        while True:
            at = self.buf.find(MAGIC)
            if at < 0:
                del self.buf[:max(0, len(self.buf) - 3)]
                return out
            del self.buf[:at]
            wire = self.buf[4:]
            if len(wire) < 5:
                return out
            ptype, ver, n = struct.unpack("<BBH", unpack7(wire[:5])[:4])
            if ver != PCLINK_VERSION or n > PAYLOAD_MAX:
                del self.buf[:1]
                continue
            size = 4 + n + 2
            need = (size * 8 + 6) // 7
            if len(wire) < need:
                return out
            p = unpack7(wire[:need])[:size]
            if struct.unpack("<H", p[-2:])[0] != crc16(p[:-2]):
                del self.buf[:1]  # a magic look-alike in the data, or damage
                continue
            del self.buf[:4 + need]
            out.append((ptype, bytes(p[4:-2])))


# ---- KISS ----

def kiss_encode(frame, port=0):
    body = bytes([port << 4]) + frame
    body = body.replace(bytes([FESC]), bytes([FESC, TFESC]))
    body = body.replace(bytes([FEND]), bytes([FESC, TFEND]))
    return bytes([FEND]) + body + bytes([FEND])


class KissDecoder:
    """Bytes from a KISS client in, (port, command, data) frames out."""

    def __init__(self, max_len=KISS_MAX_FRAME):
        self.buf = bytearray()
        self.in_esc = False
        self.overflow = False
        self.max_len = max_len

    def feed(self, data):
        out = []
        for b in data:
            if b == FEND:
                if self.buf and not self.overflow:
                    raw = bytes(self.buf)
                    out.append((raw[0] >> 4, raw[0] & 0x0F, raw[1:]))
                self.buf.clear()
                self.in_esc = False
                self.overflow = False
                continue
            if self.overflow:
                continue
            if self.in_esc:
                self.in_esc = False
                if b == TFEND:
                    b = FEND
                elif b == TFESC:
                    b = FESC
            elif b == FESC:
                self.in_esc = True
                continue
            if len(self.buf) < self.max_len:
                self.buf.append(b)
            else:
                self.overflow = True
        return out


def tx_line(frame):
    """The command that has the radio send an AX.25 frame (no FCS)."""
    return b"@x " + base64.b64encode(frame) + b"\n"


# ---- AX.25 to TNC2 text ----

def ax25_call(a):
    call = "".join(chr(c >> 1) for c in a[:6]).strip()
    ssid = (a[6] >> 1) & 0x0F
    return "%s-%d" % (call, ssid) if ssid else call


def tnc2(frame):
    """'SRC>DST,DIGI*,...:info' for a frame without FCS."""
    addrs = []
    i = 0
    while i + 7 <= len(frame):
        addrs.append(frame[i:i + 7])
        i += 7
        if frame[i - 1] & 1:
            break
    if len(addrs) < 2 or not (addrs[-1][6] & 1):
        return "(bad frame) " + frame.hex()
    path = [ax25_call(addrs[0])]
    for d in addrs[2:]:
        path.append(ax25_call(d) + ("*" if d[6] & 0x80 else ""))
    info = frame[i + 2:].decode("latin-1") if i + 2 <= len(frame) else ""
    info = "".join(c if " " <= c <= "~" else "<%02x>" % ord(c) for c in info)
    return "%s>%s:%s" % (ax25_call(addrs[1]), ",".join(path), info)


def ax25_frame(src, dst, digis, info):
    """Build an AX.25 UI frame without FCS."""
    if len(digis) > 8:
        raise ValueError("at most 8 digipeaters")
    calls = [dst, src] + list(digis)
    out = bytearray()
    for n, raw_c in enumerate(calls):
        c = raw_c.strip().upper()
        h = 0x80 if c.endswith("*") else 0
        call, sep, ssid_s = c.rstrip("*").partition("-")
        if not call or len(call) > 6 or any(ord(ch) < 0x20 or ord(ch) > 0x7E
                                             for ch in call):
            raise ValueError("invalid AX.25 callsign: %r" % (raw_c,))
        ssid = int(ssid_s) if sep else 0
        if ssid < 0 or ssid > 15:
            raise ValueError("invalid AX.25 SSID: %r" % (raw_c,))
        a = bytes((ord(ch) << 1) for ch in call.ljust(6))
        last = 1 if n == len(calls) - 1 else 0
        out += a + bytes([h | 0x60 | (ssid << 1) | last])
    frame = bytes(out) + b"\x03\xf0" + info
    if len(frame) > AX25_MAX_FRAME:
        raise ValueError("frame too long (%d > %d)" % (len(frame), AX25_MAX_FRAME))
    return frame


def format_test_info(message):
    """Format a CLI test message as an APRS info field (status by default)."""
    if not message:
        message = "C62 APRS test"
    if message[0] not in APRS_DTI:
        message = ">" + message
    return message.encode("ascii", "replace")


def timestamp():
    return time.strftime("%H:%M:%S")


# ---- The bridge ----

class _KissClient:
    """Per-client bounded TX queue; dropped on overflow without stalling RX."""

    def __init__(self, conn, addr, maxsize=CLIENT_QUEUE_MAX):
        self.conn = conn
        self.addr = addr
        self.queue = queue.Queue(maxsize=maxsize)
        self._lock = threading.Lock()
        self.closed = False

    def drop(self):
        with self._lock:
            if self.closed:
                return
            self.closed = True
        try:
            self.conn.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass
        try:
            self.conn.close()
        except OSError:
            pass
        while True:
            try:
                self.queue.get_nowait()
            except queue.Empty:
                break
        try:
            self.queue.put_nowait(None)
        except queue.Full:
            pass


class Bridge:
    def __init__(self, port, baud=115200, serial_factory=None, autostart=True,
                 autostart_interval=5.0):
        self.port = port
        self.baud = baud
        self.serial_factory = serial_factory
        self.autostart = autostart
        self.autostart_interval = autostart_interval
        self._last_autostart_ts = 0.0
        self.ser = None
        self.ser_lock = threading.Lock()
        self.clients = []
        self.clients_lock = threading.Lock()
        self.seq = None
        self.axn = None
        self.last_info = {}
        self.info_cond = threading.Condition()
        self.stop_event = threading.Event()
        self._last_radio_summary = None

    def _send_autostart(self, reason="connect"):
        if not self.autostart:
            return False
        now = time.monotonic()
        if (self._last_autostart_ts > 0.0
                and (now - self._last_autostart_ts) < self.autostart_interval):
            return False
        with self.ser_lock:
            ser = self.ser
            if ser is None:
                return False
            try:
                ser.write(b"@A 1\n")
                if hasattr(ser, "flush"):
                    ser.flush()
            except Exception as exc:
                print("[%s] APRS autostart write error: %s"
                      % (timestamp(), exc), flush=True)
                return False
        self._last_autostart_ts = now
        print("[%s] Starting APRS mode on radio (@A 1, %s); pass --no-autostart to disable"
              % (timestamp(), reason), flush=True)
        return True

    def _open_serial(self):
        if self.serial_factory is not None:
            return self.serial_factory(self.port, self.baud)
        import serial
        return serial.Serial(self.port, self.baud, timeout=0.1)

    def _close_serial(self):
        with self.ser_lock:
            ser = self.ser
            self.ser = None
        if ser is not None:
            try:
                ser.close()
            except Exception:
                pass

    def stop(self):
        self.stop_event.set()
        self._close_serial()
        with self.clients_lock:
            clients = list(self.clients)
            self.clients.clear()
        for c in clients:
            c.drop()

    def send_frame(self, frame):
        if len(frame) < AX25_MIN_FRAME or len(frame) > AX25_MAX_FRAME:
            print("[%s] TX ignored: bad length %d (need %d..%d)"
                  % (timestamp(), len(frame), AX25_MIN_FRAME, AX25_MAX_FRAME),
                  flush=True)
            return False
        line = tx_line(frame)
        with self.ser_lock:
            if self.ser is None:
                print("[%s] TX dropped: radio serial not connected"
                      % timestamp(), flush=True)
                return False
            try:
                self.ser.write(line)
                if hasattr(self.ser, "flush"):
                    self.ser.flush()
            except Exception as exc:
                print("[%s] TX serial error: %s" % (timestamp(), exc),
                      flush=True)
                return False
        print("[%s] TX %s" % (timestamp(), tnc2(frame)), flush=True)
        return True

    def radio_loop(self):
        reader = PclinkReader()
        first_connect = True
        while not self.stop_event.is_set():
            if self.ser is None:
                try:
                    ser = self._open_serial()
                except Exception as exc:
                    if first_connect:
                        print("[%s] Waiting for %s (%s)..."
                              % (timestamp(), self.port, exc), flush=True)
                        first_connect = False
                    self.stop_event.wait(1.0)
                    continue
                with self.ser_lock:
                    self.ser = ser
                reader.reset()
                self.seq = None
                self._last_autostart_ts = 0.0
                if not first_connect:
                    print("[%s] Reconnected to %s" % (timestamp(), self.port),
                          flush=True)
                first_connect = False
                self._send_autostart("on connect")

            try:
                with self.ser_lock:
                    ser = self.ser
                if ser is None:
                    continue
                chunk = ser.read(256)
            except Exception as exc:
                if self.stop_event.is_set():
                    break
                print("[%s] Serial lost (%s), reconnecting..."
                      % (timestamp(), exc), flush=True)
                self._close_serial()
                self.stop_event.wait(1.0)
                continue

            if not chunk:
                continue
            for ptype, payload in reader.feed(chunk):
                if ptype == PCLINK_APRS and len(payload) > 4:
                    self.received(payload)
                elif ptype == PCLINK_INFO:
                    self.info(payload)

    def received(self, payload):
        seq = struct.unpack("<I", payload[:4])[0]
        frame = payload[4:]
        if self.seq is not None and seq > self.seq + 1:
            print("[%s] (%d frames missed)" % (timestamp(), seq - self.seq - 1),
                  flush=True)
        self.seq = seq
        print("[%s] RX %d %s" % (timestamp(), seq, tnc2(frame)), flush=True)
        data = kiss_encode(frame)
        stalled = []
        with self.clients_lock:
            for c in list(self.clients):
                try:
                    c.queue.put_nowait(data)
                except queue.Full:
                    self.clients.remove(c)
                    stalled.append(c)
        for c in stalled:
            print("[%s] KISS client %s:%d stalled, dropping"
                  % (timestamp(), c.addr[0], c.addr[1]), flush=True)
            c.drop()

    def info(self, payload):
        f = dict(kv.split("=", 1) for kv in
                 payload.decode("ascii", "replace").split("\t") if "=" in kv)
        summary = (f.get("aprs"), f.get("af"))
        if summary != (None, None) and summary != self._last_radio_summary:
            self._last_radio_summary = summary
            freq_s = f.get("af", "?")
            try:
                freq_s = "%.4f MHz" % (int(freq_s) / 1e6)
            except ValueError:
                pass
            print("[%s] Radio: aprs=%s freq=%s arx=%s atx=%s"
                  % (timestamp(), f.get("aprs", "?"), freq_s,
                     f.get("arx", "?"), f.get("atx", "?")), flush=True)
        if f.get("aprs") == "0":
            self._send_autostart("radio reported aprs=0")
        with self.info_cond:
            prev_axn = self.axn
            self.last_info = f
            if "axn" in f and f["axn"] != prev_axn:
                if prev_axn is not None:
                    print("[%s] TX result: %s (aprs=%s af=%s atx=%s)"
                          % (timestamp(), f.get("ax"), f.get("aprs"),
                             f.get("af"), f.get("atx")), flush=True)
                self.axn = f["axn"]
            self.info_cond.notify_all()

    def send_test_and_wait(self, frame, timeout=5.0):
        """Send a test frame and wait for the radio's ax/axn confirmation."""
        deadline = time.monotonic() + timeout
        # Wait for serial connection before reading baseline axn.
        while self.ser is None and time.monotonic() < deadline:
            time.sleep(0.1)
        if self.ser is None:
            print("[%s] Timed out waiting for radio serial connection"
                  % timestamp(), flush=True)
            return False

        # Wait briefly for an initial info packet so we know the baseline axn.
        init_deadline = min(deadline, time.monotonic() + 2.0)
        with self.info_cond:
            while self.axn is None and time.monotonic() < init_deadline:
                rem = init_deadline - time.monotonic()
                if rem <= 0:
                    break
                self.info_cond.wait(min(0.2, rem))
            base_axn = self.axn

        if base_axn is None:
            print("[%s] No initial radio info packet received before TX"
                  % timestamp(), flush=True)
            return False

        if not self.send_frame(frame):
            return False

        with self.info_cond:
            while time.monotonic() < deadline:
                if self.axn is not None and self.axn != base_axn:
                    return self.last_info.get("ax") == "ok"
                rem = deadline - time.monotonic()
                if rem <= 0:
                    break
                self.info_cond.wait(min(0.2, rem))
        print("[%s] Timed out waiting for radio TX confirmation"
              % timestamp(), flush=True)
        return False

    def _client_writer(self, client):
        try:
            while True:
                data = client.queue.get()
                if data is None or client.closed:
                    break
                client.conn.sendall(data)
        except OSError:
            pass
        finally:
            with self.clients_lock:
                if client in self.clients:
                    self.clients.remove(client)
            client.drop()

    def client(self, conn, addr):
        print("[%s] KISS client %s:%d" % (timestamp(), addr[0], addr[1]),
              flush=True)
        cli = _KissClient(conn, addr)
        writer = threading.Thread(target=self._client_writer, args=(cli,),
                                  daemon=True)
        with self.clients_lock:
            self.clients.append(cli)
        writer.start()
        dec = KissDecoder()
        try:
            while True:
                data = conn.recv(1024)
                if not data:
                    break
                for port, cmd, frame in dec.feed(data):
                    if port != 0 or cmd != 0:
                        continue  # TXDELAY and friends: the radio's own
                    self.send_frame(frame)
        except OSError:
            pass
        with self.clients_lock:
            if cli in self.clients:
                self.clients.remove(cli)
        cli.drop()
        writer.join(timeout=1.0)
        print("[%s] KISS client %s:%d gone" % (timestamp(), addr[0], addr[1]),
              flush=True)


def selftest():
    frame = ax25_frame("VK5URD-9", "APRS", ["WIDE1-1*", "WIDE2-1"],
                       b"!3455.00S/13836.00E>test \xc0\xdb end")
    k = kiss_encode(frame)
    assert k[0] == FEND and k[-1] == FEND and FEND not in k[1:-1]
    assert bytes([FESC, TFEND]) in k and bytes([FESC, TFESC]) in k

    # Split across reads (1 byte at a time, splitting FESC/TFEND escapes),
    # with a TXDELAY command and empty FENDs in front
    dec = KissDecoder()
    got = []
    blob = b"\xc0\xc0\x01\x1e\xc0" + k
    for i in range(len(blob)):
        got += dec.feed(blob[i:i + 1])
    assert got == [(0, 1, b"\x1e"), (0, 0, frame)], got

    # Escape edge cases: frame containing literal FESC+TFEND and FESC+TFESC
    tricky = ax25_frame("VK5URD", "APZ062", [], b">a\xdb\xdcb\xdb\xddc")
    assert KissDecoder().feed(kiss_encode(tricky)) == [(0, 0, tricky)]

    # Oversized malformed KISS stream is dropped cleanly and decoder recovers
    dec2 = KissDecoder(max_len=64)
    assert dec2.feed(b"\xc0\x00" + b"A" * 100 + b"\xc0" + kiss_encode(tricky)) == [
        (0, 0, tricky)
    ]

    # @x line format and CMD_LINE_MAX (448) fit
    line = tx_line(frame)
    assert line.startswith(b"@x ") and line.endswith(b"\n")
    assert b"\0" not in line
    assert base64.b64decode(line[3:-1]) == frame
    big = tx_line(bytes(AX25_MAX_FRAME))
    assert len(big) <= 447, len(big)  # CMD_LINE_MAX 448, with its NUL

    # Test-mode frame helper (--send-test)
    assert format_test_info("C62 test") == b">C62 test"
    assert format_test_info("!3455.00S/13836.00E>hi") == b"!3455.00S/13836.00E>hi"
    tframe = ax25_frame("vk5urd", "APZ062", ["WIDE1-1"],
                        format_test_info("C62 APRS test"))
    assert tnc2(tframe) == "VK5URD>APZ062,WIDE1-1:>C62 APRS test", tnc2(tframe)

    # A PCLINK_APRS packet, the DSP's text cut into it, after a broken one and
    # a wrong-version packet
    wire = pclink_packet(PCLINK_APRS, struct.pack("<I", 42) + frame)
    bad_ver = pclink_packet(PCLINK_APRS, b"12345", version=99)
    info = pclink_packet(PCLINK_INFO, b"bat=80\taprs=1\taf=145175000\tax=ok\taxn=1")
    stream = (b"[00:00:01.000] [DBG] x\r\n" + bad_ver + wire[:-9] + wire[:17]
              + b"text\r\n" + wire[17:] + info)
    reader = PclinkReader()
    pkts = []
    for i in range(0, len(stream), 7):
        pkts += reader.feed(stream[i:i + 7])
    assert [p[0] for p in pkts] == [PCLINK_APRS, PCLINK_INFO], pkts
    payload = pkts[0][1]
    assert struct.unpack("<I", payload[:4])[0] == 42
    assert payload[4:] == frame
    assert KissDecoder().feed(kiss_encode(payload[4:]))[0][2] == frame

    text = tnc2(payload[4:])
    assert text.startswith("VK5URD-9>APRS,WIDE1-1*,WIDE2-1:!3455.00S"), text

    # Bridge send_test_and_wait with mock serial (autostart @A 1 -> initial info -> @x -> ok info)
    class FakeSerial:
        def __init__(self, initial_aprs="1"):
            self.sent = []
            self.rx = bytearray(pclink_packet(
                PCLINK_INFO,
                ("bat=80\taprs=%s\taf=145175000\tax=\taxn=0" % initial_aprs).encode("ascii")))
            self.lock = threading.Lock()
            self.closed = False

        def read(self, n):
            with self.lock:
                if self.rx:
                    out = bytes(self.rx[:n])
                    del self.rx[:n]
                    return out
            time.sleep(0.02)
            return b""

        def write(self, data):
            with self.lock:
                self.sent.append(data)
                if data.startswith(b"@x "):
                    self.rx += pclink_packet(
                        PCLINK_INFO, b"bat=80\taprs=1\taf=145175000\tax=ok\taxn=1")

        def flush(self):
            pass

        def close(self):
            self.closed = True

    fake = FakeSerial()
    br = Bridge("MOCK", 115200, serial_factory=lambda p, b: fake, autostart=True)
    t = threading.Thread(target=br.radio_loop, daemon=True)
    t.start()
    try:
        assert br.send_test_and_wait(tframe, timeout=2.0) is True
        assert fake.sent == [b"@A 1\n", tx_line(tframe)], fake.sent
    finally:
        br.stop()
        t.join(timeout=1.0)

    # Verify --no-autostart suppresses @A 1 and aprs=0 rate-limits autostart
    fake_no = FakeSerial(initial_aprs="0")
    br_no = Bridge("MOCK", 115200, serial_factory=lambda p, b: fake_no, autostart=False)
    t_no = threading.Thread(target=br_no.radio_loop, daemon=True)
    t_no.start()
    try:
        assert br_no.send_test_and_wait(tframe, timeout=2.0) is True
        assert fake_no.sent == [tx_line(tframe)], fake_no.sent
    finally:
        br_no.stop()
        t_no.join(timeout=1.0)

    fake_auto = FakeSerial(initial_aprs="0")
    br_auto = Bridge("MOCK", 115200, serial_factory=lambda p, b: fake_auto,
                     autostart=True, autostart_interval=5.0)
    br_auto.ser = fake_auto
    br_auto.info(b"bat=80\taprs=0\taf=145175000")
    br_auto.info(b"bat=80\taprs=0\taf=145175000")
    assert fake_auto.sent == [b"@A 1\n"], fake_auto.sent
    br_auto.ser = None

    # Stalled KISS client must not block received() or healthy RX-only clients
    class StalledSocket:
        def __init__(self):
            self.entered_send = threading.Event()
            self.unblock = threading.Event()
            self.shutdown_called = False
            self.closed = False

        def recv(self, _n):
            self.unblock.wait(timeout=5.0)
            return b""

        def sendall(self, _data):
            self.entered_send.set()
            self.unblock.wait(timeout=5.0)
            raise OSError("stalled client dropped")

        def shutdown(self, _how):
            self.shutdown_called = True
            self.unblock.set()

        def close(self):
            self.closed = True
            self.unblock.set()

    class HealthySocket:
        def __init__(self):
            self.buf = bytearray()
            self.cond = threading.Condition()
            self.closed = False

        def recv(self, _n):
            with self.cond:
                while not self.closed:
                    self.cond.wait(timeout=0.5)
            return b""

        def sendall(self, data):
            with self.cond:
                if self.closed:
                    raise OSError("closed")
                self.buf.extend(data)
                self.cond.notify_all()

        def shutdown(self, _how):
            with self.cond:
                self.closed = True
                self.cond.notify_all()

        def close(self):
            self.shutdown(socket.SHUT_RDWR)

    br2 = Bridge("MOCK", 115200)
    stalled_sock = StalledSocket()
    healthy_sock = HealthySocket()
    t_stalled = threading.Thread(target=br2.client,
                                 args=(stalled_sock, ("127.0.0.1", 10001)),
                                 daemon=True)
    t_healthy = threading.Thread(target=br2.client,
                                 args=(healthy_sock, ("127.0.0.1", 10002)),
                                 daemon=True)
    t_stalled.start()
    t_healthy.start()
    try:
        # Wait for both clients to register
        deadline = time.monotonic() + 2.0
        while time.monotonic() < deadline:
            with br2.clients_lock:
                if len(br2.clients) == 2:
                    break
            time.sleep(0.01)
        with br2.clients_lock:
            assert len(br2.clients) == 2

        # Trigger stalled sendall() on first frame, then overflow its queue
        n_frames = CLIENT_QUEUE_MAX + 8
        t0 = time.monotonic()
        br2.received(struct.pack("<I", 1) + tframe)
        assert stalled_sock.entered_send.wait(timeout=2.0)
        for seq in range(2, n_frames + 1):
            br2.received(struct.pack("<I", seq) + tframe)
        elapsed = time.monotonic() - t0
        assert elapsed < 1.0, "received() blocked on stalled client: %.2fs" % elapsed

        t_stalled.join(timeout=2.0)
        assert not t_stalled.is_alive(), "stalled client thread did not exit"
        assert stalled_sock.shutdown_called and stalled_sock.closed

        # Healthy RX-only client (never wrote to bridge) receives every frame
        expected_bytes = len(kiss_encode(tframe)) * n_frames
        deadline = time.monotonic() + 2.0
        with healthy_sock.cond:
            while len(healthy_sock.buf) < expected_bytes and time.monotonic() < deadline:
                healthy_sock.cond.wait(timeout=0.1)
            raw = bytes(healthy_sock.buf)
        assert not healthy_sock.closed
        rx_frames = KissDecoder().feed(raw)
        assert len(rx_frames) == n_frames, len(rx_frames)
        assert all(f == (0, 0, tframe) for f in rx_frames)
        with br2.clients_lock:
            assert len(br2.clients) == 1
    finally:
        br2.stop()
        t_stalled.join(timeout=1.0)
        t_healthy.join(timeout=1.0)

    print("KISS frame:", kiss_encode(payload[4:]).hex())
    print("@x line:   ", line.decode().strip())
    print("TNC2:      ", text)
    print("selftest OK")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--port", help="the radio's serial port, e.g. COM17")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--tcp", type=int, default=8001, help="KISS TCP port")
    ap.add_argument("--host", default="127.0.0.1",
                    help="listen address (0.0.0.0 for the whole network)")
    ap.add_argument("--monitor", action="store_true",
                    help="print decoded RX frames & radio info without KISS TCP server")
    ap.add_argument("--send-test", nargs=2, metavar=("CALLSIGN", "MESSAGE"),
                    help="send a test APRS frame (e.g. --send-test VK5URD 'C62 test')")
    ap.add_argument("--dest", default="APZ062",
                    help="destination callsign for --send-test (default: APZ062)")
    ap.add_argument("--path", default="WIDE1-1",
                    help="comma-separated digi path for --send-test (default: WIDE1-1)")
    ap.add_argument("--no-autostart", action="store_true",
                    help="do not automatically send '@A 1' to start APRS mode on the radio")
    ap.add_argument("--selftest", action="store_true")
    args = ap.parse_args()

    if args.selftest:
        selftest()
        return 0
    if not args.port:
        ap.error("--port is required")

    bridge = Bridge(args.port, args.baud, autostart=not args.no_autostart)
    threading.Thread(target=bridge.radio_loop, daemon=True).start()

    if args.send_test:
        call, msg = args.send_test
        digis = [d.strip() for d in args.path.split(",") if d.strip()]
        try:
            frame = ax25_frame(call, args.dest, digis, format_test_info(msg))
        except ValueError as exc:
            ap.error(str(exc))
        ok = bridge.send_test_and_wait(frame)
        if not args.monitor:
            bridge.stop()
            return 0 if ok else 1

    if args.monitor:
        print("Monitoring APRS on %s (Ctrl+C to stop)" % args.port, flush=True)
        try:
            while True:
                time.sleep(0.5)
        except KeyboardInterrupt:
            pass
        bridge.stop()
        return 0

    srv = socket.create_server((args.host, args.tcp))
    print("KISS over TCP on %s:%d, radio on %s"
          % (args.host, args.tcp, args.port), flush=True)
    try:
        while True:
            conn, addr = srv.accept()
            threading.Thread(target=bridge.client, args=(conn, addr),
                             daemon=True).start()
    except KeyboardInterrupt:
        pass
    finally:
        srv.close()
        bridge.stop()
    return 0


if __name__ == "__main__":
    sys.exit(main())
