/**
 * CSK6 (Retevis C62) Web Serial Flashing Protocol
 * Pure ES module — zero external dependencies.
 *
 * Implements the open LISTENAI cskburn SLIP-framed command protocol for
 * booting the RAM burner, writing flash partitions, reading full backups,
 * and verifying contents with hardware MD5.
 */

export const SLIP_END = 0xC0;
export const SLIP_ESC = 0xDB;
export const SLIP_ESC_END = 0xDC;
export const SLIP_ESC_ESC = 0xDD;

export const CMD = Object.freeze({
  FLASH_BEGIN: 0x02,
  FLASH_DATA:  0x03,
  FLASH_END:   0x04,
  MEM_BEGIN:   0x05,
  MEM_END:     0x06,
  MEM_DATA:    0x07,
  SYNC:        0x08,
  FLASH_READ:  0x0E,
  SET_BAUD:    0x0F,
  FLASH_MD5:   0x13,
});

export const FLASH_ADDR = Object.freeze({
  FIRMWARE:    0x000000,
  DSP:         0x100000,
  SETTINGS:    0x2B0000,
  CHANNELS:    0x2C0000,
  CALIBRATION: 0x3B0000,
  FULL:        0x000000,
});

export const FLASH_LIMITS = Object.freeze({
  FIRMWARE_MAX:     0x100000, // 1,048,576 bytes (1 MB)
  DSP_MAX:          0x100000, // 1,048,576 bytes (1 MB, 0x100000..0x1FFFFF)
  SETTINGS_SIZE:    0x010000, // 65,536 bytes (64 KB, 0x2B0000..0x2BFFFF)
  CHANNELS_MAX:     0x010000, // 65,536 bytes (64 KB, 0x2C0000..0x2CFFFF)
  CALIBRATION_SIZE: 0x010000, // 65,536 bytes (64 KB, 0x3B0000..0x3BFFFF)
  FULL_SIZE:        0x400000, // 4,194,304 bytes (4 MB)
});

const MEM_BLOCK_SIZE = 2048;
const FLASH_BLOCK_SIZE = 4096;
const FLASH_READ_CHUNK = 64;
const DEFAULT_BAUD = 115200;
const MAX_FRAME_BYTES = 65536;

export class BurnError extends Error {
  /**
   * @param {string} message
   * @param {string} [code]
   */
  constructor(message, code = 'BURN_ERROR') {
    super(message);
    this.name = 'BurnError';
    this.code = code;
  }
}

/**
 * Sleep helper.
 * @param {number} ms
 * @returns {Promise<void>}
 */
function sleep(ms) {
  return new Promise((resolve) => setTimeout(resolve, ms));
}

/**
 * Convert a byte array to lowercase hex string.
 * @param {Uint8Array} bytes
 * @returns {string}
 */
export function toHex(bytes) {
  let out = '';
  for (let i = 0; i < bytes.length; i++) {
    out += bytes[i].toString(16).padStart(2, '0');
  }
  return out;
}

/**
 * Pack 32-bit unsigned integers as little-endian bytes.
 * @param {...number} words
 * @returns {Uint8Array}
 */
function packU32(...words) {
  const buf = new Uint8Array(words.length * 4);
  const view = new DataView(buf.buffer);
  for (let i = 0; i < words.length; i++) {
    view.setUint32(i * 4, words[i] >>> 0, true);
  }
  return buf;
}

/**
 * Concatenate multiple Uint8Arrays.
 * @param {...Uint8Array} arrays
 * @returns {Uint8Array}
 */
function concatBytes(...arrays) {
  let total = 0;
  for (const a of arrays) total += a.length;
  const out = new Uint8Array(total);
  let offset = 0;
  for (const a of arrays) {
    out.set(a, offset);
    offset += a.length;
  }
  return out;
}

/**
 * Check whether two Uint8Arrays have identical contents.
 * @param {Uint8Array} a
 * @param {Uint8Array} b
 * @returns {boolean}
 */
function bytesEqual(a, b) {
  if (a.length !== b.length) return false;
  for (let i = 0; i < a.length; i++) {
    if (a[i] !== b[i]) return false;
  }
  return true;
}

/**
 * Compute CSK6 / esptool XOR checksum starting at 0xEF.
 * @param {Uint8Array} bytes
 * @returns {number}
 */
export function xorChecksum(bytes) {
  let chk = 0xEF;
  for (let i = 0; i < bytes.length; i++) {
    chk ^= bytes[i];
  }
  return chk & 0xFF;
}

/**
 * SLIP-encode a packet payload: [0xC0, ...escaped, 0xC0].
 * @param {Uint8Array} payload
 * @returns {Uint8Array}
 */
export function slipEncode(payload) {
  let extra = 0;
  for (let i = 0; i < payload.length; i++) {
    if (payload[i] === SLIP_END || payload[i] === SLIP_ESC) {
      extra++;
    }
  }
  const out = new Uint8Array(payload.length + extra + 2);
  let pos = 0;
  out[pos++] = SLIP_END;
  for (let i = 0; i < payload.length; i++) {
    const b = payload[i];
    if (b === SLIP_END) {
      out[pos++] = SLIP_ESC;
      out[pos++] = SLIP_ESC_END;
    } else if (b === SLIP_ESC) {
      out[pos++] = SLIP_ESC;
      out[pos++] = SLIP_ESC_ESC;
    } else {
      out[pos++] = b;
    }
  }
  out[pos++] = SLIP_END;
  return out;
}

/**
 * Streaming SLIP frame decoder.
 */
export class SlipDecoder {
  constructor() {
    this.reset();
  }

  reset() {
    this._inFrame = false;
    this._escaped = false;
    this._buf = [];
  }

  /**
   * Feed raw serial bytes and return any completed frames.
   * @param {Uint8Array} chunk
   * @returns {Uint8Array[]}
   */
  feed(chunk) {
    const frames = [];
    for (let i = 0; i < chunk.length; i++) {
      const b = chunk[i];
      if (b === SLIP_END) {
        if (this._inFrame && !this._escaped && this._buf.length > 0) {
          frames.push(Uint8Array.from(this._buf));
        }
        this._buf = [];
        this._escaped = false;
        this._inFrame = true;
        continue;
      }

      if (!this._inFrame) {
        continue;
      }

      if (this._escaped) {
        this._escaped = false;
        if (b === SLIP_ESC_END) {
          this._buf.push(SLIP_END);
        } else if (b === SLIP_ESC_ESC) {
          this._buf.push(SLIP_ESC);
        } else {
          // Malformed escape sequence — discard partial frame
          this._buf = [];
          this._inFrame = false;
          continue;
        }
      } else if (b === SLIP_ESC) {
        this._escaped = true;
      } else {
        this._buf.push(b);
      }

      if (this._buf.length > MAX_FRAME_BYTES) {
        this._buf = [];
        this._escaped = false;
        this._inFrame = false;
      }
    }
    return frames;
  }
}

/**
 * Build an unescaped CSK6 command request packet.
 * Format: [0x00, cmd, len_lo, len_hi, chk_u32_le, ...payload]
 * @param {number} cmd
 * @param {Uint8Array} payload
 * @param {number} [checksum=0]
 * @returns {Uint8Array}
 */
export function buildRequest(cmd, payload = new Uint8Array(0), checksum = 0) {
  const pkt = new Uint8Array(8 + payload.length);
  const view = new DataView(pkt.buffer);
  pkt[0] = 0x00;
  pkt[1] = cmd & 0xFF;
  view.setUint16(2, payload.length, true);
  view.setUint32(4, checksum >>> 0, true);
  if (payload.length > 0) {
    pkt.set(payload, 8);
  }
  return pkt;
}

/**
 * Parse a decoded SLIP frame as a CSK6 response packet.
 * Format: [0x01, cmd, len_lo, len_hi, val_u32_le, ...data]
 * @param {Uint8Array} frame
 * @returns {{ cmd: number, len: number, val: number, data: Uint8Array } | null}
 */
export function parseResponse(frame) {
  if (!frame || frame.length < 8) return null;
  if (frame[0] !== 0x01) return null;
  const view = new DataView(frame.buffer, frame.byteOffset, frame.byteLength);
  return {
    cmd: frame[1],
    len: view.getUint16(2, true),
    val: view.getUint32(4, true),
    data: frame.subarray(8),
  };
}

// ---------------------------------------------------------------------------
// Pure-JS RFC 1321 MD5
// ---------------------------------------------------------------------------

const MD5_S = new Uint8Array([
  7, 12, 17, 22,  7, 12, 17, 22,  7, 12, 17, 22,  7, 12, 17, 22,
  5,  9, 14, 20,  5,  9, 14, 20,  5,  9, 14, 20,  5,  9, 14, 20,
  4, 11, 16, 23,  4, 11, 16, 23,  4, 11, 16, 23,  4, 11, 16, 23,
  6, 10, 15, 21,  6, 10, 15, 21,  6, 10, 15, 21,  6, 10, 15, 21,
]);

const MD5_K = new Uint32Array(64);
for (let i = 0; i < 64; i++) {
  MD5_K[i] = Math.floor(Math.abs(Math.sin(i + 1)) * 0x100000000) >>> 0;
}

/**
 * Compute RFC 1321 MD5 digest of a byte array.
 * @param {Uint8Array} input
 * @returns {Uint8Array} 16-byte digest
 */
export function md5Bytes(input) {
  const len = input.length;
  const paddedLen = (((len + 8) >> 6) + 1) << 6;
  const msg = new Uint8Array(paddedLen);
  msg.set(input, 0);
  msg[len] = 0x80;

  const view = new DataView(msg.buffer);
  const bitLenLo = (len << 3) >>> 0;
  const bitLenHi = Math.floor(len / 0x20000000) >>> 0;
  view.setUint32(paddedLen - 8, bitLenLo, true);
  view.setUint32(paddedLen - 4, bitLenHi, true);

  let a0 = 0x67452301;
  let b0 = 0xEFCDAB89;
  let c0 = 0x98BADCFE;
  let d0 = 0x10325476;

  const M = new Uint32Array(16);

  for (let offset = 0; offset < paddedLen; offset += 64) {
    for (let j = 0; j < 16; j++) {
      M[j] = view.getUint32(offset + j * 4, true);
    }

    let A = a0;
    let B = b0;
    let C = c0;
    let D = d0;

    for (let i = 0; i < 64; i++) {
      let F;
      let g;
      if (i < 16) {
        F = (B & C) | (~B & D);
        g = i;
      } else if (i < 32) {
        F = (D & B) | (~D & C);
        g = (5 * i + 1) & 15;
      } else if (i < 48) {
        F = B ^ C ^ D;
        g = (3 * i + 5) & 15;
      } else {
        F = C ^ (B | ~D);
        g = (7 * i) & 15;
      }

      const sum = (A + F + MD5_K[i] + M[g]) >>> 0;
      const s = MD5_S[i];
      const rot = ((sum << s) | (sum >>> (32 - s))) >>> 0;
      A = D;
      D = C;
      C = B;
      B = (B + rot) >>> 0;
    }

    a0 = (a0 + A) >>> 0;
    b0 = (b0 + B) >>> 0;
    c0 = (c0 + C) >>> 0;
    d0 = (d0 + D) >>> 0;
  }

  const digest = new Uint8Array(16);
  const outView = new DataView(digest.buffer);
  outView.setUint32(0, a0, true);
  outView.setUint32(4, b0, true);
  outView.setUint32(8, c0, true);
  outView.setUint32(12, d0, true);
  return digest;
}

// ---------------------------------------------------------------------------
// Friendly Error Formatting
// ---------------------------------------------------------------------------

/**
 * Translate Web Serial and burner errors into clear, actionable messages.
 * @param {unknown} err
 * @returns {string}
 */
export function formatSerialError(err) {
  if (!err) return 'An unknown error occurred.';

  if (err instanceof BurnError) {
    return err.message;
  }

  const name = typeof err === 'object' && 'name' in err ? String(err.name) : '';
  const msg = typeof err === 'object' && 'message' in err ? String(err.message) : String(err);

  if (name === 'NotFoundError') {
    return 'No serial port was selected. Click the button again and choose your USB programming cable.';
  }
  if (name === 'SecurityError') {
    return 'Browser blocked serial port access. Make sure you opened this page over HTTPS (or localhost) and clicked the button directly.';
  }
  if (name === 'NetworkError' || name === 'InvalidStateError' || /failed to open serial port/i.test(msg)) {
    return 'Could not open the serial port. Close any other apps using the cable (such as CHIRP, CPS, or another browser tab), unplug and re-plug the cable, and try again.';
  }
  if (name === 'AbortError') {
    return 'Operation was cancelled.';
  }
  if (/device has been lost|framing|break|overrun|parity/i.test(msg)) {
    return 'USB connection was interrupted. Push the 2-pin cable all the way in, do not press PTT, re-enter Burn Mode, and try again.';
  }

  return msg || 'An unexpected serial error occurred.';
}

// ---------------------------------------------------------------------------
// CskBurner Web Serial Client
// ---------------------------------------------------------------------------

const PCLINK_MAGIC = [0xDA, 0xA5, 0xBE, 0xC3];
const NORMAL_MODE_MSG =
  'Radio is running normally (PC Link detected), not in Burn Mode! ' +
  'Turn the radio OFF, hold the lower side key (below PTT), turn it ON ' +
  '(screen must stay dark), release after 1 second, and try again.';

export class CskBurner {
  /**
   * @param {{ onLog?: (msg: string) => void }} [options]
   */
  constructor(options = {}) {
    this._onLog = typeof options.onLog === 'function' ? options.onLog : () => {};
    this._port = null;
    this._reader = null;
    this._writer = null;
    this._readLoopPromise = null;
    this._decoder = new SlipDecoder();
    this._frameQueue = [];
    this._waiter = null;
    this._closed = true;
    this._fatalError = null;
    this._pclinkMatch = 0;
    this._pclinkDetected = false;
    this._pclinkOnDetect = null;
  }

  _log(msg) {
    this._onLog(msg);
  }

  _sniffPclink(chunk) {
    for (let i = 0; i < chunk.length; i++) {
      const b = chunk[i];
      if ((b & 0x80) === 0) continue;
      if (b === PCLINK_MAGIC[this._pclinkMatch]) {
        this._pclinkMatch++;
        if (this._pclinkMatch === PCLINK_MAGIC.length) {
          this._pclinkMatch = 0;
          this._pclinkDetected = true;
          if (this._pclinkOnDetect) {
            const cb = this._pclinkOnDetect;
            this._pclinkOnDetect = null;
            cb();
          }
          return;
        }
      } else {
        this._pclinkMatch = b === PCLINK_MAGIC[0] ? 1 : 0;
      }
    }
  }

  async _refuseNormalMode(listenMs = 1500) {
    if (this._pclinkDetected) {
      throw new BurnError(NORMAL_MODE_MSG, 'NORMAL_MODE');
    }
    this._log('Checking that radio is in Burn Mode (listening passively)...');
    await new Promise((resolve) => {
      const timer = setTimeout(() => {
        if (this._pclinkOnDetect === wake) this._pclinkOnDetect = null;
        resolve();
      }, listenMs);
      const wake = () => {
        clearTimeout(timer);
        resolve();
      };
      this._pclinkOnDetect = wake;
      if (this._pclinkDetected || this._fatalError || this._closed) {
        this._pclinkOnDetect = null;
        clearTimeout(timer);
        resolve();
      }
    });
    if (this._fatalError) {
      throw this._fatalError;
    }
    if (this._pclinkDetected) {
      throw new BurnError(NORMAL_MODE_MSG, 'NORMAL_MODE');
    }
  }

  /**
   * Open the selected Web Serial port at 115200 baud and sync with CSK6 ROM.
   * @param {SerialPort} port
   */
  async connect(port) {
    if (!port) {
      throw new BurnError('No serial port provided.', 'NO_PORT');
    }

    this._port = port;
    this._decoder.reset();
    this._frameQueue = [];
    this._waiter = null;
    this._fatalError = null;
    this._closed = false;
    this._pclinkMatch = 0;
    this._pclinkDetected = false;
    this._pclinkOnDetect = null;

    this._log(`Opening serial port at ${DEFAULT_BAUD} baud...`);
    await port.open({ baudRate: DEFAULT_BAUD });

    if (!port.readable || !port.writable) {
      await this.disconnect();
      throw new BurnError('Serial port streams are unavailable.', 'STREAM_UNAVAILABLE');
    }

    this._reader = port.readable.getReader();
    this._writer = port.writable.getWriter();
    this._readLoopPromise = this._startReadLoop();

    try {
      await this._refuseNormalMode(1500);
      this._log('Waiting for radio in Burn Mode...');
      await this.sync(10000);
    } catch (err) {
      await this.disconnect();
      if (err instanceof BurnError && err.code === 'SYNC_TIMEOUT') {
        throw new BurnError(
          'Radio did not respond in Burn Mode. Turn the radio OFF, hold the lower side key (below PTT), turn it ON (screen must stay dark), release after 1 second, and try again.',
          'SYNC_TIMEOUT'
        );
      }
      throw err;
    }
    this._log('Connected to radio bootloader.');
  }

  async _startReadLoop() {
    try {
      while (!this._closed && this._reader) {
        const { value, done } = await this._reader.read();
        if (done) break;
        if (!value || value.length === 0) continue;

        this._sniffPclink(value);
        const frames = this._decoder.feed(value);
        for (const frame of frames) {
          if (this._waiter) {
            const resolve = this._waiter.resolve;
            this._waiter = null;
            resolve(frame);
          } else {
            this._frameQueue.push(frame);
          }
        }
      }
    } catch (err) {
      if (!this._closed) {
        this._fatalError = new BurnError(
          'USB connection was lost. Make sure the 2-pin cable is pushed all the way in and do not press PTT while flashing.',
          'LINK_LOST'
        );
        if (this._waiter) {
          const reject = this._waiter.reject;
          this._waiter = null;
          reject(this._fatalError);
        }
      }
    }
  }

  _clearFrames() {
    this._frameQueue.length = 0;
  }

  /**
   * Wait for the next SLIP frame up to timeoutMs; returns null on timeout.
   * @param {number} timeoutMs
   * @returns {Promise<Uint8Array | null>}
   */
  _nextFrame(timeoutMs) {
    if (this._fatalError) {
      return Promise.reject(this._fatalError);
    }
    if (this._frameQueue.length > 0) {
      return Promise.resolve(this._frameQueue.shift());
    }
    if (this._closed) {
      return Promise.reject(new BurnError('Serial port is closed.', 'PORT_CLOSED'));
    }

    return new Promise((resolve, reject) => {
      const timer = setTimeout(() => {
        if (this._waiter && this._waiter.timer === timer) {
          this._waiter = null;
          resolve(null);
        }
      }, timeoutMs);

      this._waiter = {
        timer,
        resolve: (frame) => {
          clearTimeout(timer);
          resolve(frame);
        },
        reject: (err) => {
          clearTimeout(timer);
          reject(err);
        },
      };
    });
  }

  /**
   * Send a command and wait for a response matching `cmd` within `timeoutMs`.
   * Returns parsed response or `null` if timed out.
   * @param {number} cmd
   * @param {Uint8Array} payload
   * @param {number} checksum
   * @param {number} timeoutMs
   */
  async _sendCommandRaw(cmd, payload, checksum, timeoutMs) {
    if (!this._writer || this._closed) {
      throw new BurnError('Serial port is not connected.', 'PORT_CLOSED');
    }
    if (this._fatalError) {
      throw this._fatalError;
    }

    const packet = buildRequest(cmd, payload, checksum);
    const encoded = slipEncode(packet);
    await this._writer.write(encoded);

    const deadline = Date.now() + timeoutMs;
    while (true) {
      const remaining = deadline - Date.now();
      if (remaining <= 0) return null;

      const frame = await this._nextFrame(remaining);
      if (!frame) return null;

      const resp = parseResponse(frame);
      if (resp && resp.cmd === cmd) {
        return resp;
      }
    }
  }

  /**
   * Send a command and assert a valid OK response (data.length >= 2 && data[0] === 0).
   * @param {number} cmd
   * @param {Uint8Array} payload
   * @param {number} checksum
   * @param {number} timeoutMs
   * @param {string} label
   */
  async _command(cmd, payload, checksum, timeoutMs, label) {
    const resp = await this._sendCommandRaw(cmd, payload, checksum, timeoutMs);
    if (!resp) {
      throw new BurnError(`${label} timed out waiting for radio response.`, 'TIMEOUT');
    }
    if (resp.data.length < 2) {
      throw new BurnError(`${label} returned a malformed response (${resp.data.length} bytes).`, 'BAD_RESPONSE');
    }
    if (resp.data[0] !== 0) {
      throw new BurnError(
        `${label} failed (status=${resp.data[0]}, error=${resp.data[1]}).`,
        'CMD_ERROR'
      );
    }
    return resp;
  }

  /**
   * Synchronize with bootloader or RAM burner.
   * @param {number} [timeoutMs=10000]
   */
  async sync(timeoutMs = 10000) {
    const syncPayload = new Uint8Array(36);
    syncPayload[0] = 0x07;
    syncPayload[1] = 0x07;
    syncPayload[2] = 0x12;
    syncPayload[3] = 0x20;
    syncPayload.fill(0x55, 4);

    const deadline = Date.now() + timeoutMs;
    while (Date.now() < deadline) {
      if (this._pclinkDetected) {
        throw new BurnError(NORMAL_MODE_MSG, 'NORMAL_MODE');
      }
      const resp = await this._sendCommandRaw(CMD.SYNC, syncPayload, 0, 100);
      if (this._pclinkDetected) {
        throw new BurnError(NORMAL_MODE_MSG, 'NORMAL_MODE');
      }
      if (resp && resp.data.length >= 2 && resp.data[0] === 0) {
        await sleep(50);
        this._clearFrames();
        return;
      }
    }

    throw new BurnError('Timed out syncing with radio.', 'SYNC_TIMEOUT');
  }

  /**
   * Upload and start the CSK6 RAM flasher stub (`burner_venus.bin`), then confirm baud.
   * @param {Uint8Array} burnerBytes
   * @param {{ onProgress?: (sent: number, total: number) => void }} [opts]
   */
  async loadBurner(burnerBytes, { onProgress } = {}) {
    if (!burnerBytes || burnerBytes.length === 0) {
      throw new BurnError('Burner stub binary is empty.', 'INVALID_ARG');
    }

    const totalLen = burnerBytes.length;
    const numBlocks = Math.ceil(totalLen / MEM_BLOCK_SIZE);

    this._log(`Loading RAM burner (${totalLen.toLocaleString()} bytes)...`);
    await this._command(
      CMD.MEM_BEGIN,
      packU32(totalLen, numBlocks, MEM_BLOCK_SIZE, 0),
      0,
      200,
      'MEM_BEGIN'
    );

    for (let seq = 0; seq < numBlocks; seq++) {
      const offset = seq * MEM_BLOCK_SIZE;
      const block = burnerBytes.subarray(offset, Math.min(offset + MEM_BLOCK_SIZE, totalLen));
      const payload = concatBytes(packU32(block.length, seq, 0, 0), block);
      const chk = xorChecksum(block);

      await this._command(CMD.MEM_DATA, payload, chk, 500, `MEM_DATA #${seq}`);
      if (onProgress) onProgress(offset + block.length, totalLen);
    }

    await this._command(CMD.MEM_END, packU32(0, 0), 0, 200, 'MEM_END');
    await sleep(500);
    await this.sync(2000);

    await this._command(
      CMD.SET_BAUD,
      packU32(DEFAULT_BAUD, DEFAULT_BAUD),
      0,
      1000,
      'SET_BAUD'
    );
    await sleep(200);
    await this.sync(2000);

    this._log('RAM burner is ready.');
  }

  /**
   * Write a buffer to flash at a 4096-byte-aligned address.
   * Refuses writes overlapping factory calibration (0x3B0000..0x3C0000) unless
   * `allowCalibrationOverwrite` is explicitly set to `true`.
   * @param {number} addr
   * @param {Uint8Array} data
   * @param {{ onProgress?: (sent: number, total: number) => void, allowCalibrationOverwrite?: boolean }} [opts]
   */
  async flashWrite(addr, data, { onProgress, allowCalibrationOverwrite = false } = {}) {
    if (!Number.isInteger(addr) || addr < 0) {
      throw new BurnError(`Invalid flash address: ${addr}.`, 'INVALID_ARG');
    }
    if (addr % FLASH_BLOCK_SIZE !== 0) {
      throw new BurnError(
        `Flash address 0x${addr.toString(16)} must be aligned to ${FLASH_BLOCK_SIZE} bytes.`,
        'UNALIGNED_ADDR'
      );
    }
    if (!data || data.length === 0) {
      throw new BurnError('Cannot write empty data to flash.', 'INVALID_ARG');
    }
    if (addr + data.length > FLASH_LIMITS.FULL_SIZE) {
      throw new BurnError(
        `Write at 0x${addr.toString(16)} (${data.length.toLocaleString()} bytes) exceeds 4 MB flash boundary.`,
        'TOO_LARGE'
      );
    }
    const calStart = FLASH_ADDR.CALIBRATION;
    const calEnd = calStart + FLASH_LIMITS.CALIBRATION_SIZE;
    if (!allowCalibrationOverwrite && addr < calEnd && addr + data.length > calStart) {
      throw new BurnError(
        `Refusing write overlapping factory calibration partition (0x3B0000..0x3C0000).`,
        'CALIBRATION_PROTECTED'
      );
    }

    const totalLen = data.length;
    const numBlocks = Math.ceil(totalLen / FLASH_BLOCK_SIZE);

    this._log(`Writing ${totalLen.toLocaleString()} bytes to 0x${addr.toString(16).padStart(6, '0')}...`);
    await this._command(
      CMD.FLASH_BEGIN,
      packU32(totalLen, numBlocks, FLASH_BLOCK_SIZE, addr),
      0,
      200,
      'FLASH_BEGIN'
    );

    const MAX_RETRIES = 3;
    for (let seq = 0; seq < numBlocks; seq++) {
      const offset = seq * FLASH_BLOCK_SIZE;
      const block = data.subarray(offset, Math.min(offset + FLASH_BLOCK_SIZE, totalLen));
      const payload = concatBytes(packU32(block.length, seq, 0, 0), block);
      const chk = xorChecksum(block);

      let written = false;
      for (let attempt = 0; attempt <= MAX_RETRIES; attempt++) {
        const resp = await this._sendCommandRaw(CMD.FLASH_DATA, payload, chk, 2000);
        if (resp && resp.data.length >= 2 && resp.data[0] === 0) {
          written = true;
          break;
        }

        const isTimeout = resp === null;
        const isRetryable = resp !== null && resp.data.length >= 1 && resp.data[0] === 10;

        if ((isTimeout || isRetryable) && attempt < MAX_RETRIES) {
          this._log(
            `Retrying block ${seq + 1}/${numBlocks} (${isTimeout ? 'timeout' : 'busy status 10'})...`
          );
          await sleep(250);
          this._clearFrames();
          continue;
        }

        if (isTimeout) {
          throw new BurnError(
            `Flash write timed out at block ${seq + 1}/${numBlocks} (0x${(addr + offset).toString(16)}).`,
            'FLASH_TIMEOUT'
          );
        }
        throw new BurnError(
          `Flash write failed at block ${seq + 1}/${numBlocks} (status=${resp.data[0]}, error=${resp.data[1] ?? 0}).`,
          'FLASH_ERROR'
        );
      }

      if (!written) {
        throw new BurnError(`Flash write failed at block ${seq + 1}/${numBlocks}.`, 'FLASH_ERROR');
      }

      if (onProgress) onProgress(offset + block.length, totalLen);
    }

    await this._command(CMD.FLASH_END, packU32(0xFF), 0, 2000, 'FLASH_END');
  }

  /**
   * Ask the radio hardware burner to compute the MD5 of a flash region.
   * @param {number} addr
   * @param {number} len
   * @returns {Promise<Uint8Array>} 16-byte MD5 digest
   */
  async flashMd5(addr, len) {
    if (!Number.isInteger(addr) || addr < 0 || !Number.isInteger(len) || len <= 0 || addr + len > FLASH_LIMITS.FULL_SIZE) {
      throw new BurnError(`Invalid MD5 flash range (0x${addr.toString(16)} + ${len}).`, 'INVALID_ARG');
    }
    const timeoutMs = Math.max(1, Math.ceil(len / 1048576)) * 1500;
    const resp = await this._command(
      CMD.FLASH_MD5,
      packU32(addr, len, 0, 0),
      0,
      timeoutMs,
      'FLASH_MD5'
    );
    if (resp.data.length < 18) {
      throw new BurnError(
        `FLASH_MD5 returned incomplete digest (${resp.data.length} bytes).`,
        'BAD_MD5_RESPONSE'
      );
    }
    return resp.data.slice(2, 18);
  }

  /**
   * Read `len` bytes from flash starting at `addr` in 64-byte chunks.
   * @param {number} addr
   * @param {number} len
   * @param {{ onProgress?: (read: number, total: number) => void }} [opts]
   * @returns {Promise<Uint8Array>}
   */
  async flashRead(addr, len, { onProgress } = {}) {
    if (!Number.isInteger(addr) || addr < 0 || !Number.isInteger(len) || len <= 0 || addr + len > FLASH_LIMITS.FULL_SIZE) {
      throw new BurnError(`Invalid flash read range (0x${addr.toString(16)} + ${len}).`, 'INVALID_ARG');
    }

    const out = new Uint8Array(len);
    const MAX_RETRIES = 3;
    let lastReported = 0;

    this._log(`Reading ${len.toLocaleString()} bytes from 0x${addr.toString(16).padStart(6, '0')}...`);

    for (let offset = 0; offset < len; offset += FLASH_READ_CHUNK) {
      const chunkLen = Math.min(FLASH_READ_CHUNK, len - offset);
      const payload = packU32(addr + offset, chunkLen);

      let received = false;
      for (let attempt = 0; attempt <= MAX_RETRIES; attempt++) {
        const resp = await this._sendCommandRaw(CMD.FLASH_READ, payload, 0, 1000);
        if (resp && resp.data.length === 2 + chunkLen && resp.data[0] === 0) {
          out.set(resp.data.subarray(2), offset);
          received = true;
          break;
        }

        if (attempt < MAX_RETRIES) {
          await sleep(100);
          this._clearFrames();
          continue;
        }

        if (!resp) {
          throw new BurnError(
            `Flash read timed out at 0x${(addr + offset).toString(16).padStart(6, '0')}.`,
            'READ_TIMEOUT'
          );
        }
        throw new BurnError(
          `Flash read failed at 0x${(addr + offset).toString(16).padStart(6, '0')} (status=${resp.data[0]}, len=${resp.data.length}).`,
          'READ_ERROR'
        );
      }

      if (!received) {
        throw new BurnError(`Flash read failed at offset ${offset}.`, 'READ_ERROR');
      }

      const doneBytes = offset + chunkLen;
      if (onProgress && (doneBytes - lastReported >= 4096 || doneBytes === len)) {
        lastReported = doneBytes;
        onProgress(doneBytes, len);
      }
    }

    return out;
  }

  /**
   * Write data to flash and verify the hardware MD5 matches the local MD5.
   * @param {number} addr
   * @param {Uint8Array} data
   * @param {{ onProgress?: (sent: number, total: number) => void, onVerifyStart?: () => void }} [opts]
   * @returns {Promise<{ md5: string, bytes: number }>}
   */
  async writeAndVerify(addr, data, { onProgress, onVerifyStart, allowCalibrationOverwrite = false } = {}) {
    await this.flashWrite(addr, data, { onProgress, allowCalibrationOverwrite });
    if (onVerifyStart) onVerifyStart();

    this._log(`Verifying MD5 at 0x${addr.toString(16).padStart(6, '0')}...`);
    const expected = md5Bytes(data);
    const actual = await this.flashMd5(addr, data.length);

    if (!bytesEqual(expected, actual)) {
      throw new BurnError(
        `MD5 mismatch at 0x${addr.toString(16).padStart(6, '0')}! Expected ${toHex(expected)}, radio reported ${toHex(actual)}. Re-enter Burn Mode and flash again.`,
        'MD5_MISMATCH'
      );
    }

    const md5Hex = toHex(expected);
    this._log(`Verified OK (MD5: ${md5Hex}).`);
    return { md5: md5Hex, bytes: data.length };
  }

  /**
   * Read flash region and verify the downloaded data matches the hardware MD5.
   * @param {number} addr
   * @param {number} len
   * @param {{ onProgress?: (read: number, total: number) => void, onVerifyStart?: () => void }} [opts]
   * @returns {Promise<{ data: Uint8Array, md5: string }>}
   */
  async readAndVerify(addr, len, { onProgress, onVerifyStart } = {}) {
    const data = await this.flashRead(addr, len, { onProgress });
    if (onVerifyStart) onVerifyStart();

    this._log('Verifying backup MD5 against radio flash...');
    const localMd5 = md5Bytes(data);
    const radioMd5 = await this.flashMd5(addr, len);

    if (!bytesEqual(localMd5, radioMd5)) {
      throw new BurnError(
        `Backup MD5 mismatch! Read ${toHex(localMd5)}, radio reported ${toHex(radioMd5)}. Please re-enter Burn Mode and back up again.`,
        'MD5_MISMATCH'
      );
    }

    const md5Hex = toHex(localMd5);
    this._log(`Backup verified OK (MD5: ${md5Hex}).`);
    return { data, md5: md5Hex };
  }

  /**
   * Gracefully close serial streams and port.
   */
  async disconnect() {
    this._closed = true;

    if (this._waiter) {
      const resolve = this._waiter.resolve;
      this._waiter = null;
      resolve(null);
    }

    const reader = this._reader;
    this._reader = null;
    if (reader) {
      try { await reader.cancel(); } catch (_) { /* ignore */ }
      try { reader.releaseLock(); } catch (_) { /* ignore */ }
    }

    if (this._readLoopPromise) {
      try { await this._readLoopPromise; } catch (_) { /* ignore */ }
      this._readLoopPromise = null;
    }

    const writer = this._writer;
    this._writer = null;
    if (writer) {
      try { writer.releaseLock(); } catch (_) { /* ignore */ }
    }

    const port = this._port;
    this._port = null;
    if (port) {
      try { await port.close(); } catch (_) { /* ignore */ }
    }
  }
}
