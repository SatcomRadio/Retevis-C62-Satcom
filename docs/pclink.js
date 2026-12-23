// Ultra 62 / Super62 PC Link Web Serial client, demuxer, IMA ADPCM audio decoder,
// Web Audio player, and 160x128 radio screen renderer (PCLINK_DRAW + PCLINK_SCREEN).
// Matches platform/targets/c62/pclink_c62.{h,c}, pclink_cmd_c62.c, and openrtx/src/core/graphics.c.
// Zero-dependency vanilla ES module.

import { RADIO_FONT_LIST } from "./radio_fonts.js";

export const PCLINK_TYPE = Object.freeze({
  AUDIO: 1,
  STATUS: 2,
  INFO: 3,
  SETTINGS: 4,
  SCREEN: 5,
  DRAW: 6,
  APRS: 7,
});

export const PCLINK_VERSION = 2;
export const PCLINK_RATE = 8000;
export const PCLINK_AUDIO_RESTART = 0x01;
export const SCREEN_WIDTH = 160;
export const SCREEN_HEIGHT = 128;

const MAGIC = new Uint8Array([0xDA, 0xA5, 0xBE, 0xC3]);
// Must match SETTINGS_MAX in platform/targets/c62/pclink_c62.c.  SETTINGS is
// the largest frame: settings, 90 squelch rows included.
const MAX_PAYLOAD = 8192;
const MAX_RAW_PACKET = 4 + MAX_PAYLOAD + 2;
const MAX_LOG_LINE = 4096;

// Exact 89-entry IMA ADPCM step table & 8-entry index table (pclink_c62.c).
const STEP_TABLE = new Int16Array([
  7, 8, 9, 10, 11, 12, 13, 14, 16, 17,
  19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
  50, 55, 60, 66, 73, 80, 88, 97, 107, 118,
  130, 143, 157, 173, 190, 209, 230, 253, 279, 307,
  337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
  876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
  2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358,
  5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899,
  15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767,
]);

const INDEX_TABLE = new Int8Array([-1, -1, -1, -1, 2, 4, 6, 8]);

// ============================================================================
// Pure-JS Base64 helpers (works identically in Browser & Node)
// ============================================================================

const B64_ALPHA = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
const B64_LOOKUP = new Int16Array(128).fill(-1);
for (let i = 0; i < B64_ALPHA.length; i++) {
  B64_LOOKUP[B64_ALPHA.charCodeAt(i)] = i;
}

function base64DecodeBytes(str) {
  const clean = str.replace(/=+$/, "");
  const out = new Uint8Array(Math.floor((clean.length * 3) / 4));
  let acc = 0;
  let bits = 0;
  let pos = 0;
  for (let i = 0; i < clean.length; i++) {
    const code = clean.charCodeAt(i);
    if (code >= 128) continue;
    const v = B64_LOOKUP[code];
    if (v < 0) continue;
    acc = (acc << 6) | v;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out[pos++] = (acc >>> bits) & 0xFF;
    }
  }
  return pos === out.length ? out : out.subarray(0, pos);
}

function base64EncodeBytes(bytes) {
  let out = "";
  const len = bytes.length;
  for (let i = 0; i < len; i += 3) {
    const a = bytes[i];
    const b = i + 1 < len ? bytes[i + 1] : 0;
    const c = i + 2 < len ? bytes[i + 2] : 0;
    const triple = (a << 16) | (b << 8) | c;
    out += B64_ALPHA[(triple >>> 18) & 0x3F];
    out += B64_ALPHA[(triple >>> 12) & 0x3F];
    out += i + 1 < len ? B64_ALPHA[(triple >>> 6) & 0x3F] : "=";
    out += i + 2 < len ? B64_ALPHA[triple & 0x3F] : "=";
  }
  return out;
}

// Lazy-decoded Adafruit GFX font bitmaps matching RADIO_FONT_LIST order.
const decodedFontBitmaps = RADIO_FONT_LIST.map(() => null);
function getFontBitmap(fontIndex) {
  if (fontIndex < 0 || fontIndex >= RADIO_FONT_LIST.length) return null;
  if (!decodedFontBitmaps[fontIndex]) {
    decodedFontBitmaps[fontIndex] = base64DecodeBytes(RADIO_FONT_LIST[fontIndex].bitmap);
  }
  return decodedFontBitmaps[fontIndex];
}

// ============================================================================
// CRC-16/CCITT-FALSE
// ============================================================================

/**
 * CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF, MSB-first, no reflect/xorout).
 * @param {Uint8Array} bytes
 * @param {number} [offset=0]
 * @param {number} [length=bytes.length - offset]
 * @returns {number} 16-bit unsigned CRC
 */
export function crc16CcittFalse(bytes, offset = 0, length = bytes.length - offset) {
  let crc = 0xFFFF;
  const end = offset + length;
  for (let i = offset; i < end; i++) {
    crc ^= (bytes[i] & 0xFF) << 8;
    for (let b = 0; b < 8; b++) {
      crc = (crc & 0x8000)
        ? (((crc << 1) ^ 0x1021) & 0xFFFF)
        : ((crc << 1) & 0xFFFF);
    }
  }
  return crc;
}

// ============================================================================
// IMA ADPCM Decoder (8 kHz speaker audio)
// ============================================================================

/**
 * Decode a PCLINK_AUDIO payload (IMA ADPCM, 2 samples/byte, low nibble first).
 * @param {Uint8Array} payload
 * @returns {{ seq: number, count: number, restart: boolean, pcmFloat32: Float32Array }}
 */
export function decodeImaAdpcm(payload) {
  if (!payload || payload.length < 8) {
    return { seq: 0, count: 0, restart: false, pcmFloat32: new Float32Array(0) };
  }
  const view = new DataView(payload.buffer, payload.byteOffset, payload.byteLength);
  const seq = view.getUint16(0, true);
  const rawCount = view.getUint16(2, true);
  let pred = view.getInt16(4, true);
  let index = payload[6];
  if (index > 88) index = 88;
  const flags = payload[7];
  const restart = Boolean(flags & PCLINK_AUDIO_RESTART);

  const maxSamples = (payload.length - 8) * 2;
  const count = Math.min(rawCount, maxSamples);
  const pcmFloat32 = new Float32Array(count);

  for (let i = 0; i < count; i++) {
    const byte = payload[8 + (i >> 1)];
    const code = (i & 1) ? ((byte >>> 4) & 0x0F) : (byte & 0x0F);
    const step = STEP_TABLE[index];
    let delta = step >> 3;
    if (code & 4) delta += step;
    if (code & 2) delta += step >> 1;
    if (code & 1) delta += step >> 2;
    pred += (code & 8) ? -delta : delta;
    if (pred > 32767) pred = 32767;
    else if (pred < -32768) pred = -32768;
    index += INDEX_TABLE[code & 7];
    if (index < 0) index = 0;
    else if (index > 88) index = 88;
    pcmFloat32[i] = pred / 32768;
  }

  return { seq, count, restart, pcmFloat32 };
}

// ============================================================================
// Key=Value Payload Parser
// ============================================================================

/**
 * Parse a tab-separated "key=value" ASCII payload (PCLINK_STATUS/INFO/SETTINGS).
 * @param {Uint8Array|string} payload
 * @returns {Record<string, string>}
 */
export function parseKvPayload(payload) {
  let text;
  if (typeof payload === "string") {
    text = payload;
  } else {
    let s = "";
    for (let i = 0; i < payload.length; i++) {
      s += String.fromCharCode(payload[i]);
    }
    text = s;
  }

  const out = {};
  if (!text) return out;
  const parts = text.split("\t");
  for (let i = 0; i < parts.length; i++) {
    const entry = parts[i];
    if (!entry) continue;
    const eq = entry.indexOf("=");
    if (eq > 0) {
      out[entry.slice(0, eq)] = entry.slice(eq + 1);
    }
  }
  return out;
}

// ============================================================================
// PC Link Stream Demultiplexer
// ============================================================================

/**
 * Stateful UART demultiplexer splitting interleaved 7-bit ASCII debug logs
 * ((b & 0x80) === 0) and bit-7-set binary PC-link frames ((b & 0x80) !== 0).
 */
export class PclinkDemux {
  /**
   * @param {object} [handlers]
   * @param {(pkt: { type: number, version: number, payload: Uint8Array }) => void} [handlers.onPacket]
   * @param {(line: string) => void} [handlers.onLogLine]
   * @param {(err: Error) => void} [handlers.onError]
   */
  constructor(handlers = {}) {
    this._onPacket = handlers.onPacket ?? null;
    this._onLogLine = handlers.onLogLine ?? null;
    this._onError = handlers.onError ?? null;

    this._logChars = [];
    this._raw = new Uint8Array(MAX_RAW_PACKET);
    this._wireBuf = [];

    this.packetsOk = 0;
    this.crcErrors = 0;
    this.headerErrors = 0;
    this.logLineCount = 0;
    this.bytesIn = 0;

    this._resetToHunt();
  }

  reset(clearCounters = true) {
    this._logChars.length = 0;
    this._resetToHunt();
    if (clearCounters) {
      this.packetsOk = 0;
      this.crcErrors = 0;
      this.headerErrors = 0;
      this.logLineCount = 0;
      this.bytesIn = 0;
    }
  }

  _resetToHunt() {
    this._inPacket = false;
    this._magicPos = 0;
    this._acc = 0;
    this._bits = 0;
    this._rawLen = 0;
    this._headerParsed = false;
    this._payloadLen = 0;
    this._expectedRaw = 0;
    this._wireBuf.length = 0;
  }

  /**
   * Feed incoming UART bytes. Emits callbacks and also returns decoded items.
   * @param {Uint8Array} bytes
   * @returns {{ packets: Array<{ type: number, version: number, payload: Uint8Array }>, logLines: string[] }}
   */
  feed(bytes) {
    const packets = [];
    const logLines = [];
    if (!bytes || bytes.length === 0) return { packets, logLines };

    this.bytesIn += bytes.length;
    for (let i = 0; i < bytes.length; i++) {
      const b = bytes[i];
      if ((b & 0x80) === 0) {
        this._feedAscii(b, logLines);
      } else {
        this._feedBinary(b, packets);
      }
    }
    return { packets, logLines };
  }

  _feedAscii(b, logLines) {
    if (b === 0x0D) return; // ignore CR
    if (b === 0x0A) {
      const line = this._logChars.join("");
      this._logChars.length = 0;
      this.logLineCount++;
      logLines.push(line);
      this._onLogLine?.(line);
      return;
    }
    if (b === 0x00) return;
    if (this._logChars.length < MAX_LOG_LINE) {
      this._logChars.push(String.fromCharCode(b));
    }
  }

  _startPacket() {
    this._inPacket = true;
    this._magicPos = 0;
    this._acc = 0;
    this._bits = 0;
    this._rawLen = 0;
    this._headerParsed = false;
    this._payloadLen = 0;
    this._expectedRaw = 0;
    this._wireBuf.length = 0;
  }

  _feedBinary(b, packets) {
    if (!this._inPacket) {
      if (b === MAGIC[this._magicPos]) {
        this._magicPos++;
        if (this._magicPos === MAGIC.length) {
          this._startPacket();
        }
      } else {
        this._magicPos = b === MAGIC[0] ? 1 : 0;
      }
      return;
    }

    this._wireBuf.push(b);

    this._acc |= (b & 0x7F) << this._bits;
    this._bits += 7;

    while (this._bits >= 8) {
      if (this._rawLen < MAX_RAW_PACKET) {
        this._raw[this._rawLen++] = this._acc & 0xFF;
      }
      this._acc >>>= 8;
      this._bits -= 8;
    }

    if (!this._headerParsed && this._rawLen >= 4) {
      const version = this._raw[1];
      const n = this._raw[2] | (this._raw[3] << 8);
      if (version !== PCLINK_VERSION || n > MAX_PAYLOAD) {
        this.headerErrors++;
        this._onError?.(new Error(`PC-link bad header: version=${version}, len=${n}`));
        this._resyncFromWireBuf(packets);
        return;
      }
      this._payloadLen = n;
      this._expectedRaw = 4 + n + 2;
      this._headerParsed = true;
    }

    if (this._headerParsed && this._rawLen >= this._expectedRaw) {
      const n = this._payloadLen;
      const expectedCrc = this._raw[4 + n] | (this._raw[5 + n] << 8);
      const actualCrc = crc16CcittFalse(this._raw, 0, 4 + n);
      if (actualCrc === expectedCrc) {
        const pkt = {
          type: this._raw[0],
          version: this._raw[1],
          payload: this._raw.slice(4, 4 + n),
        };
        this.packetsOk++;
        packets.push(pkt);
        this._onPacket?.(pkt);
        this._resetToHunt();
      } else {
        this.crcErrors++;
        this._onError?.(
          new Error(`PC-link CRC error: got 0x${actualCrc.toString(16)}, expected 0x${expectedCrc.toString(16)}`),
        );
        this._resyncFromWireBuf(packets);
      }
    }
  }

  _resyncFromWireBuf(packets) {
    const replay = this._wireBuf.slice();
    this._resetToHunt();
    for (let i = 0; i < replay.length; i++) {
      this._feedBinary(replay[i], packets);
    }
  }
}

// ============================================================================
// 160x128 Radio Screen Renderer (PCLINK_DRAW + PCLINK_SCREEN)
// ============================================================================

const DL_RECT = 1;
const DL_LINE = 2;
const DL_CIRCLE = 3;
const DL_PIXELS = 4;
const DL_TEXT = 5;

export class RadioScreenRenderer {
  /**
   * @param {HTMLCanvasElement|null} [canvas=null]
   */
  constructor(canvas = null) {
    this.width = SCREEN_WIDTH;
    this.height = SCREEN_HEIGHT;
    this.canvas = canvas;
    this.ctx = canvas ? canvas.getContext("2d") : null;

    // Backing RGBA framebuffer (160 x 128 x 4), always initialized to opaque black.
    this.fb = new Uint8ClampedArray(this.width * this.height * 4);
    this._offscreen = null;
    this._offCtx = null;
    this._imageData = null;

    // PCLINK_DRAW multi-part frame reassembly state.
    this._drawFrame = -1;
    this._drawParts = 0;
    this._drawChunks = [];
    this._drawCount = 0;

    this.framesRendered = 0;
    this.clear();
  }

  setCanvas(canvas) {
    this.canvas = canvas;
    this.ctx = canvas ? canvas.getContext("2d") : null;
    this._offscreen = null;
    this._offCtx = null;
    this._imageData = null;
    this.flush();
  }

  clear() {
    const fb = this.fb;
    for (let i = 0; i < fb.length; i += 4) {
      fb[i] = 0;
      fb[i + 1] = 0;
      fb[i + 2] = 0;
      fb[i + 3] = 255;
    }
    this.flush();
  }

  _setPixel(x, y, r, g, b, a = 255) {
    if (x < 0 || x >= this.width || y < 0 || y >= this.height) return;
    const idx = (y * this.width + x) * 4;
    const fb = this.fb;
    if (a >= 255) {
      fb[idx] = r;
      fb[idx + 1] = g;
      fb[idx + 2] = b;
      fb[idx + 3] = 255;
    } else if (a > 0) {
      const inv = 255 - a;
      fb[idx] = ((inv * fb[idx] + a * r) / 255) | 0;
      fb[idx + 1] = ((inv * fb[idx + 1] + a * g) / 255) | 0;
      fb[idx + 2] = ((inv * fb[idx + 2] + a * b) / 255) | 0;
      fb[idx + 3] = 255;
    }
  }

  _drawRect(x, y, w, h, fill, r, g, b, a) {
    if (w === 0 || h === 0) return;
    const xMax = x + w - 1;
    const yMax = y + h - 1;
    if (fill) {
      const x0 = Math.max(0, x);
      const y0 = Math.max(0, y);
      const x1 = Math.min(this.width - 1, xMax);
      const y1 = Math.min(this.height - 1, yMax);
      for (let py = y0; py <= y1; py++) {
        for (let px = x0; px <= x1; px++) {
          this._setPixel(px, py, r, g, b, a);
        }
      }
      return;
    }
    for (let px = x; px <= xMax; px++) {
      this._setPixel(px, y, r, g, b, a);
      this._setPixel(px, yMax, r, g, b, a);
    }
    for (let py = y + 1; py < yMax; py++) {
      this._setPixel(x, py, r, g, b, a);
      this._setPixel(xMax, py, r, g, b, a);
    }
  }

  _drawLine(x0, y0, x1, y1, r, g, b, a) {
    // Exact Bresenham matching openrtx/src/core/graphics.c
    const steep = Math.abs(y1 - y0) > Math.abs(x1 - x0);
    if (steep) {
      let t = x0; x0 = y0; y0 = t;
      t = x1; x1 = y1; y1 = t;
    }
    if (x0 > x1) {
      let t = x0; x0 = x1; x1 = t;
      t = y0; y0 = y1; y1 = t;
    }
    const dx = x1 - x0;
    const dy = Math.abs(y1 - y0);
    let err = dx >> 1;
    const ystep = y0 < y1 ? 1 : -1;
    for (; x0 <= x1; x0++) {
      if (steep) this._setPixel(y0, x0, r, g, b, a);
      else this._setPixel(x0, y0, r, g, b, a);
      err -= dy;
      if (err < 0) {
        y0 += ystep;
        err += dx;
      }
    }
  }

  _drawCircle(cx, cy, radius, r, g, b, a) {
    // Exact midpoint circle matching openrtx/src/core/graphics.c
    let f = 1 - radius;
    let ddFx = 1;
    let ddFy = -2 * radius;
    let x = 0;
    let y = radius;

    this._setPixel(cx, cy + radius, r, g, b, a);
    this._setPixel(cx, cy - radius, r, g, b, a);
    this._setPixel(cx + radius, cy, r, g, b, a);
    this._setPixel(cx - radius, cy, r, g, b, a);

    while (x < y) {
      if (f >= 0) {
        y--;
        ddFy += 2;
        f += ddFy;
      }
      x++;
      ddFx += 2;
      f += ddFx;
      this._setPixel(cx + x, cy + y, r, g, b, a);
      this._setPixel(cx - x, cy + y, r, g, b, a);
      this._setPixel(cx + x, cy - y, r, g, b, a);
      this._setPixel(cx - x, cy - y, r, g, b, a);
      this._setPixel(cx + y, cy + x, r, g, b, a);
      this._setPixel(cx - y, cy + x, r, g, b, a);
      this._setPixel(cx + y, cy - x, r, g, b, a);
      this._setPixel(cx - y, cy - x, r, g, b, a);
    }
  }

  _drawText(fontIdx, dlX, dlY, clipTop, clipBot, maxX, r, g, b, a, bytes, offset, len) {
    const font = RADIO_FONT_LIST[fontIdx];
    if (!font) return;
    const bitmap = getFontBitmap(fontIdx);
    if (!bitmap) return;

    let curX = dlX;
    for (let i = 0; i < len; i++) {
      const ch = bytes[offset + i];
      if (ch < font.first || ch > font.last) continue;
      const gi = (ch - font.first) * 6;
      let bo = font.glyphs[gi];
      const gw = font.glyphs[gi + 1];
      const gh = font.glyphs[gi + 2];
      const xAdv = font.glyphs[gi + 3];
      const xo = font.glyphs[gi + 4];
      const yo = font.glyphs[gi + 5];

      let bits = 0;
      let bit = 0;
      for (let yy = 0; yy < gh; yy++) {
        for (let xx = 0; xx < gw; xx++) {
          if ((bit++ & 7) === 0) {
            bits = bitmap[bo++];
          }
          if (bits & 0x80) {
            const px = curX + xo + xx;
            const py = dlY + yo + yy;
            if (py >= clipTop && py <= clipBot && py >= 0 && px >= 0 && px < maxX) {
              this._setPixel(px, py, r, g, b, a);
            }
          }
          bits = (bits << 1) & 0xFF;
        }
      }
      curX += xAdv;
    }
  }

  /**
   * Apply a PCLINK_DRAW chunk; executes full frame display list when all parts arrive.
   * @param {Uint8Array} payload
   * @returns {boolean} true if a complete frame was rendered
   */
  applyDrawChunk(payload) {
    if (!payload || payload.length < 4) return false;
    const view = new DataView(payload.buffer, payload.byteOffset, payload.byteLength);
    const frame = view.getUint16(0, true);
    const part = payload[2];
    const parts = payload[3];
    if (parts === 0 || part >= parts) return false;

    if (frame !== this._drawFrame || parts !== this._drawParts) {
      this._drawFrame = frame;
      this._drawParts = parts;
      this._drawChunks = new Array(parts).fill(null);
      this._drawCount = 0;
    }

    if (this._drawChunks[part] === null) {
      this._drawCount++;
    }
    this._drawChunks[part] = payload.slice(4);

    if (this._drawCount < parts) return false;

    let totalLen = 0;
    for (let i = 0; i < parts; i++) {
      if (!this._drawChunks[i]) return false;
      totalLen += this._drawChunks[i].length;
    }
    const dl = new Uint8Array(totalLen);
    let pos = 0;
    for (let i = 0; i < parts; i++) {
      dl.set(this._drawChunks[i], pos);
      pos += this._drawChunks[i].length;
    }

    this._executeDisplayList(dl);
    this.framesRendered++;
    this.flush();
    return true;
  }

  _executeDisplayList(dl) {
    // Clear backing framebuffer to solid black before replaying display list.
    const fb = this.fb;
    for (let i = 0; i < fb.length; i += 4) {
      fb[i] = 0;
      fb[i + 1] = 0;
      fb[i + 2] = 0;
      fb[i + 3] = 255;
    }

    const view = new DataView(dl.buffer, dl.byteOffset, dl.byteLength);
    let off = 0;
    const len = dl.length;

    while (off < len) {
      const op = dl[off++];
      if (op === DL_RECT) {
        if (off + 13 > len) break;
        const x = view.getInt16(off, true);
        const y = view.getInt16(off + 2, true);
        const w = view.getUint16(off + 4, true);
        const h = view.getUint16(off + 6, true);
        const fill = dl[off + 8] !== 0;
        const r = dl[off + 9];
        const g = dl[off + 10];
        const b = dl[off + 11];
        const a = dl[off + 12];
        off += 13;
        this._drawRect(x, y, w, h, fill, r, g, b, a);
      } else if (op === DL_LINE) {
        if (off + 12 > len) break;
        const x0 = view.getInt16(off, true);
        const y0 = view.getInt16(off + 2, true);
        const x1 = view.getInt16(off + 4, true);
        const y1 = view.getInt16(off + 6, true);
        const r = dl[off + 8];
        const g = dl[off + 9];
        const b = dl[off + 10];
        const a = dl[off + 11];
        off += 12;
        this._drawLine(x0, y0, x1, y1, r, g, b, a);
      } else if (op === DL_CIRCLE) {
        if (off + 10 > len) break;
        const cx = view.getInt16(off, true);
        const cy = view.getInt16(off + 2, true);
        const rad = view.getUint16(off + 4, true);
        const r = dl[off + 6];
        const g = dl[off + 7];
        const b = dl[off + 8];
        const a = dl[off + 9];
        off += 10;
        this._drawCircle(cx, cy, rad, r, g, b, a);
      } else if (op === DL_PIXELS) {
        if (off + 10 > len) break;
        const x = view.getInt16(off, true);
        const y = view.getInt16(off + 2, true);
        const count = view.getUint16(off + 4, true);
        const r = dl[off + 6];
        const g = dl[off + 7];
        const b = dl[off + 8];
        const a = dl[off + 9];
        off += 10;
        for (let k = 0; k < count; k++) {
          this._setPixel(x + k, y, r, g, b, a);
        }
      } else if (op === DL_TEXT) {
        if (off + 19 > len) break;
        const fontIdx = dl[off];
        // dl[off + 1] is align (dlX already resolved to left edge)
        const dlX = view.getInt16(off + 2, true);
        const dlY = view.getInt16(off + 4, true);
        // off + 6..7 is dlW
        const clipTop = view.getInt16(off + 8, true);
        const clipBot = view.getInt16(off + 10, true);
        const maxX = view.getUint16(off + 12, true);
        const r = dl[off + 14];
        const g = dl[off + 15];
        const b = dl[off + 16];
        const a = dl[off + 17];
        const n = dl[off + 18];
        off += 19;
        if (off + n > len) break;
        this._drawText(fontIdx, dlX, dlY, clipTop, clipBot, maxX, r, g, b, a, dl, off, n);
        off += n;
      } else {
        break;
      }
    }
  }

  /**
   * Apply a PCLINK_SCREEN RLE RGB565 packet (narrow & wide runs, e.g. waterfall/spectrum).
   * @param {Uint8Array} payload
   * @returns {boolean} true if rows were applied
   */
  applyScreenRle(payload) {
    if (!payload || payload.length < 4) return false;
    const flags = payload[0];
    const isWide = (flags & 0x01) !== 0;
    const width = payload[1];
    const height = payload[2];
    const npal = payload[3];
    let p = 4;
    if (p + npal * 2 > payload.length) return false;

    const palR = new Uint8Array(npal);
    const palG = new Uint8Array(npal);
    const palB = new Uint8Array(npal);
    const view = new DataView(payload.buffer, payload.byteOffset, payload.byteLength);
    for (let i = 0; i < npal; i++) {
      const c = view.getUint16(p, true);
      p += 2;
      const r5 = (c >>> 11) & 0x1F;
      const g6 = (c >>> 5) & 0x3F;
      const b5 = c & 0x1F;
      palR[i] = (r5 << 3) | (r5 >>> 2);
      palG[i] = (g6 << 2) | (g6 >>> 4);
      palB[i] = (b5 << 3) | (b5 >>> 2);
    }

    const fb = this.fb;
    const fbW = this.width;
    const fbH = this.height;
    let rowsApplied = 0;

    while (p < payload.length) {
      const row = payload[p++];
      let x = 0;
      while (x < width && p < payload.length) {
        let runLen;
        let idx;
        if (isWide) {
          if (p + 2 > payload.length) {
            p = payload.length;
            break;
          }
          runLen = payload[p++] + 1;
          idx = payload[p++];
        } else {
          const byte = payload[p++];
          idx = (byte >>> 4) & 0x0F;
          runLen = (byte & 0x0F) + 1;
        }
        const r = idx < npal ? palR[idx] : 0;
        const g = idx < npal ? palG[idx] : 0;
        const b = idx < npal ? palB[idx] : 0;

        if (row < fbH) {
          const xEnd = Math.min(x + runLen, width, fbW);
          let outOff = (row * fbW + x) * 4;
          for (let px = x; px < xEnd; px++) {
            fb[outOff] = r;
            fb[outOff + 1] = g;
            fb[outOff + 2] = b;
            fb[outOff + 3] = 255;
            outOff += 4;
          }
        }
        x += runLen;
      }
      rowsApplied++;
    }

    if (rowsApplied > 0) {
      this.framesRendered++;
      this.flush();
    }
    return rowsApplied > 0;
  }

  flush() {
    if (!this.ctx || !this.canvas) return;
    const cw = this.canvas.width;
    const ch = this.canvas.height;
    if (cw === this.width && ch === this.height) {
      if (!this._imageData) {
        this._imageData = this.ctx.createImageData(this.width, this.height);
      }
      this._imageData.data.set(this.fb);
      this.ctx.putImageData(this._imageData, 0, 0);
      return;
    }

    if (!this._offscreen && typeof document !== "undefined") {
      this._offscreen = document.createElement("canvas");
      this._offscreen.width = this.width;
      this._offscreen.height = this.height;
      this._offCtx = this._offscreen.getContext("2d");
      this._imageData = this._offCtx.createImageData(this.width, this.height);
    }
    if (!this._offCtx || !this._imageData) return;

    this._imageData.data.set(this.fb);
    this._offCtx.putImageData(this._imageData, 0, 0);
    this.ctx.imageSmoothingEnabled = false;
    this.ctx.drawImage(this._offscreen, 0, 0, cw, ch);
  }
}

// ============================================================================
// Web Audio API 8 kHz Scheduled Buffer Player
// ============================================================================

export class WebAudioPlayer {
  /**
   * @param {object} [options]
   * @param {number} [options.sampleRate=8000]
   * @param {number} [options.jitterSec=0.06]
   * @param {number} [options.maxLatencySec=0.35]
   * @param {number} [options.volume=0.8]
   * @param {boolean} [options.muted=false]
   */
  constructor(options = {}) {
    this.sampleRate = options.sampleRate ?? PCLINK_RATE;
    this.jitterSec = options.jitterSec ?? 0.06;
    this.maxLatencySec = options.maxLatencySec ?? 0.35;
    this._volume = options.volume ?? 0.8;
    this._muted = Boolean(options.muted);

    this.ctx = null;
    this.gainNode = null;
    this._nextTime = 0;
    this._activeSources = new Set();
  }

  get muted() {
    return this._muted;
  }

  get volume() {
    return this._volume;
  }

  _ensureContext() {
    if (this.ctx) return this.ctx;
    const AudioCtx = globalThis.AudioContext || globalThis.webkitAudioContext;
    if (!AudioCtx) return null;
    this.ctx = new AudioCtx();
    this.gainNode = this.ctx.createGain();
    this.gainNode.gain.value = this._muted ? 0 : this._volume;
    this.gainNode.connect(this.ctx.destination);
    return this.ctx;
  }

  async resume() {
    const ctx = this._ensureContext();
    if (ctx && ctx.state === "suspended") {
      await ctx.resume();
    }
  }

  setMuted(muted) {
    this._muted = Boolean(muted);
    if (this._muted) {
      this.reset();
    } else {
      this._nextTime = 0;
    }
    if (this.gainNode && this.ctx) {
      this.gainNode.gain.setTargetAtTime(this._muted ? 0 : this._volume, this.ctx.currentTime, 0.008);
    }
  }

  setVolume(vol) {
    const clamped = Math.max(0, Math.min(1, Number(vol) || 0));
    this._volume = clamped;
    if (this.gainNode && this.ctx && !this._muted) {
      this.gainNode.gain.setTargetAtTime(clamped, this.ctx.currentTime, 0.008);
    }
  }

  reset() {
    for (const src of this._activeSources) {
      src.onended = null;
      try {
        src.stop();
      } catch {
        // already stopped
      }
      try {
        src.disconnect();
      } catch {
        // already disconnected
      }
    }
    this._activeSources.clear();
    this._nextTime = 0;
  }

  /**
   * Queue decoded 8 kHz mono Float32 PCM samples.
   * Automatically resets the jitter buffer on PCLINK_AUDIO_RESTART or drift.
   * @param {Float32Array} pcmFloat32
   * @param {boolean} [restart=false]
   */
  pushPcm(pcmFloat32, restart = false) {
    if (this._muted || !pcmFloat32 || pcmFloat32.length === 0) return;
    const ctx = this._ensureContext();
    if (!ctx || !this.gainNode) return;
    if (ctx.state === "suspended") {
      ctx.resume().catch(() => {});
    }
    if (ctx.state !== "running") return;

    const now = ctx.currentTime;
    if (restart || this._nextTime > now + this.maxLatencySec) {
      this.reset();
    }
    if (
      this._nextTime === 0
      || this._nextTime < now - 0.04
    ) {
      this._nextTime = now + this.jitterSec;
    }

    const buf = ctx.createBuffer(1, pcmFloat32.length, this.sampleRate);
    buf.getChannelData(0).set(pcmFloat32);

    const src = ctx.createBufferSource();
    src.buffer = buf;
    src.connect(this.gainNode);
    this._activeSources.add(src);
    src.onended = () => {
      this._activeSources.delete(src);
      try {
        src.disconnect();
      } catch {
        // ignore
      }
    };

    const startAt = Math.max(now, this._nextTime);
    src.start(startAt);
    this._nextTime = startAt + buf.duration;
  }

  async close() {
    this.reset();
    if (this.ctx) {
      try {
        await this.ctx.close();
      } catch {
        // ignore
      }
      this.ctx = null;
      this.gainNode = null;
    }
  }
}

// ============================================================================
// Web Serial PC Link Client
// ============================================================================

/**
 * High-level Web Serial client for Ultra 62 / Super62 PC Link (115200 baud).
 */
export class PclinkClient {
  /**
   * @param {object} [options]
   * @param {number} [options.baudRate=115200]
   * @param {RadioScreenRenderer} [options.screenRenderer]
   * @param {WebAudioPlayer} [options.audioPlayer]
   * @param {(audio: { seq: number, count: number, restart: boolean, pcmFloat32: Float32Array }) => void} [options.onAudio]
   * @param {(status: Record<string, string>, raw: Uint8Array) => void} [options.onStatus]
   * @param {(info: Record<string, string>, raw: Uint8Array) => void} [options.onInfo]
   * @param {(settings: Record<string, string>, raw: Uint8Array) => void} [options.onSettings]
   * @param {(payload: Uint8Array) => void} [options.onScreen]
   * @param {(payload: Uint8Array) => void} [options.onDraw]
   * @param {(aprs: { seq: number, frame: Uint8Array }, raw: Uint8Array) => void} [options.onAprs]
   * @param {(pkt: { type: number, version: number, payload: Uint8Array }) => void} [options.onPacket]
   * @param {(line: string) => void} [options.onLogLine]
   * @param {(err: Error) => void} [options.onError]
   * @param {() => void} [options.onConnect]
   * @param {(err?: Error) => void} [options.onDisconnect]
   */
  constructor(options = {}) {
    this.baudRate = options.baudRate ?? 115200;
    this.screenRenderer = options.screenRenderer ?? null;
    this.audioPlayer = options.audioPlayer ?? null;

    this.onAudio = options.onAudio ?? null;
    this.onStatus = options.onStatus ?? null;
    this.onInfo = options.onInfo ?? null;
    this.onSettings = options.onSettings ?? null;
    this.onScreen = options.onScreen ?? null;
    this.onDraw = options.onDraw ?? null;
    this.onAprs = options.onAprs ?? null;
    this.onPacket = options.onPacket ?? null;
    this.onLogLine = options.onLogLine ?? null;
    this.onError = options.onError ?? null;
    this.onConnect = options.onConnect ?? null;
    this.onDisconnect = options.onDisconnect ?? null;

    this.port = null;
    this._reader = null;
    this._connected = false;
    this._connecting = false;
    this._closing = false;
    this._writeQueue = Promise.resolve();
    this._connectedAt = 0;
    this._lastReadAt = 0;
    this._lastPacketAt = 0;
    this._readErrors = 0;
    this._lastReadError = '';

    this.demux = new PclinkDemux({
      onPacket: (pkt) => this._dispatchPacket(pkt),
      onLogLine: (line) => this.onLogLine?.(line),
      onError: (err) => this.onError?.(err),
    });
  }

  get connected() {
    return this._connected;
  }

  get diagnostics() {
    const { bytesIn, packetsOk, crcErrors, headerErrors, logLineCount } = this.demux;
    return {
      bytesIn, packetsOk, crcErrors, headerErrors, logLineCount,
      connectedAt: this._connectedAt,
      lastReadAt: this._lastReadAt,
      lastPacketAt: this._lastPacketAt,
      readErrors: this._readErrors,
      lastReadError: this._lastReadError,
    };
  }

  /**
   * Open a Web Serial connection (prompts the user if no SerialPort is provided).
   * @param {SerialPort} [existingPort]
   */
  async connect(existingPort = null) {
    if (this._connected || this._connecting) return;
    if (!existingPort && (typeof navigator === 'undefined' || !navigator.serial)) {
      throw new Error("Web Serial API is not supported in this browser (use Chrome or Edge).");
    }

    this._connecting = true;
    try {
      const port = existingPort ?? await navigator.serial.requestPort();
      if (!port.readable || !port.writable) {
        // The settings/screen frames can span several kilobytes. Give the
        // serial receiver sufficient buffering while the renderer is busy.
        await port.open({ baudRate: this.baudRate, dataBits: 8, stopBits: 1,
                          parity: 'none', flowControl: 'none', bufferSize: 32768 });
      }
      this.port = port;
      this._closing = false;
      this._connected = true;
      this.demux.reset();
      this._connectedAt = Date.now();
      this._lastReadAt = 0;
      this._lastPacketAt = 0;
      this._readErrors = 0;
      this._lastReadError = '';
      this.onConnect?.(port);

      this._readLoopPromise = this._readLoop().catch((err) => {
        if (!this._closing) {
          this.onError?.(err);
        }
      });
    } finally {
      this._connecting = false;
    }
  }

  async _readLoop() {
    let disconnectErr = null;
    try {
      while (this._connected && this.port?.readable && !this._closing) {
        const stream = this.port.readable;
        const reader = stream.getReader();
        this._reader = reader;
        let streamDone = false;
        let readError = null;
        try {
          while (!this._closing) {
            let result;
            try {
              result = await reader.read();
            } catch (err) {
              readError = err;
              break;
            }
            const { value, done } = result;
            if (done) {
              streamDone = true;
              break;
            }
            if (value && value.length > 0) {
              this._lastReadAt = Date.now();
              this.demux.feed(value);
            }
          }
        } finally {
          reader.releaseLock();
          if (this._reader === reader) this._reader = null;
        }
        if (this._closing) break;
        if (readError) {
          this._readErrors++;
          this._lastReadError = String(readError.message || readError);
          // A non-fatal Web Serial framing/overrun error terminates the
          // current ReadableStream; Chromium provides a fresh stream.
          // Resynchronize at the next wire magic instead of closing the port.
          if (this.port?.readable && this.port.readable !== stream) {
            this.demux.reset(false);
            this.onError?.(readError);
            continue;
          }
          throw readError;
        }
        if (streamDone) {
          disconnectErr = new Error('The serial port stopped sending data.');
          break;
        }
      }
    } catch (err) {
      if (!this._closing) {
        disconnectErr = err;
      }
    } finally {
      const wasConnected = this._connected;
      this._connected = false;
      if (!this._closing) {
        try {
          await this._writeQueue;
        } catch {
          // ignore pending write errors
        }
        if (this.port) {
          const port = this.port;
          this.port = null;
          try {
            await port.close();
          } catch {
            // ignore close errors
          }
        }
        this.audioPlayer?.reset();
        if (wasConnected) {
          this.onDisconnect?.(disconnectErr);
        }
      }
    }
  }

  async disconnect() {
    this._closing = true;
    this._connected = false;
    try {
      if (this._reader) {
        await this._reader.cancel();
      }
    } catch {
      // ignore cancel errors
    }
    if (this._readLoopPromise) {
      try {
        await this._readLoopPromise;
      } catch {
        // ignore read loop errors
      }
      this._readLoopPromise = null;
    }
    try {
      await this._writeQueue;
    } catch {
      // ignore pending write errors
    }
    if (this.port) {
      const port = this.port;
      this.port = null;
      try {
        await port.close();
      } catch {
        // ignore close errors
      }
    }
    this.audioPlayer?.reset();
    this.onDisconnect?.(null);
  }

  _dispatchPacket(pkt) {
    this._lastPacketAt = Date.now();
    this.onPacket?.(pkt);
    switch (pkt.type) {
      case PCLINK_TYPE.AUDIO: {
        const decoded = decodeImaAdpcm(pkt.payload);
        if (this.audioPlayer && decoded.count > 0) {
          this.audioPlayer.pushPcm(decoded.pcmFloat32, decoded.restart);
        }
        this.onAudio?.(decoded);
        break;
      }
      case PCLINK_TYPE.STATUS:
        this.onStatus?.(parseKvPayload(pkt.payload), pkt.payload);
        break;
      case PCLINK_TYPE.INFO:
        this.onInfo?.(parseKvPayload(pkt.payload), pkt.payload);
        break;
      case PCLINK_TYPE.SETTINGS:
        this.onSettings?.(parseKvPayload(pkt.payload), pkt.payload);
        break;
      case PCLINK_TYPE.SCREEN:
        this.screenRenderer?.applyScreenRle(pkt.payload);
        this.onScreen?.(pkt.payload);
        break;
      case PCLINK_TYPE.DRAW:
        this.screenRenderer?.applyDrawChunk(pkt.payload);
        this.onDraw?.(pkt.payload);
        break;
      case PCLINK_TYPE.APRS:
        if (pkt.payload.length >= 4) {
          const view = new DataView(pkt.payload.buffer, pkt.payload.byteOffset, pkt.payload.byteLength);
          const seq = view.getUint32(0, true);
          const frame = pkt.payload.slice(4);
          this.onAprs?.({ seq, frame }, pkt.payload);
        }
        break;
      default:
        break;
    }
  }

  /**
   * Encode and send a single ASCII "@" command line over UART TX.
   * Strictly strips any 0x00 bytes (which the C62 PTT pad watcher interprets as PTT press)
   * and embedded CR/LF characters before appending a single LF (0x0A).
   * @param {string} line
   * @returns {Promise<Uint8Array>} the sanitized bytes written
   */
  sendCommand(line) {
    const raw = String(line ?? "");
    const prefixed = raw.startsWith("@") ? raw : `@${raw}`;
    // Prepend LF to flush any UART line noise, allow strictly printable ASCII (0x20..0x7E)
    // so 0x00 (which keys PTT) and control/high-bit bytes can never reach the radio.
    const bytes = [0x0A];
    for (let i = 0; i < prefixed.length; i++) {
      const code = prefixed.charCodeAt(i);
      if (code < 0x20 || code > 0x7E) continue;
      bytes.push(code);
    }
    bytes.push(0x0A); // LF
    const payload = new Uint8Array(bytes);

    if (!this._connected || !this.port?.writable) {
      return Promise.reject(new Error("Not connected to radio."));
    }

    const op = this._writeQueue.then(async () => {
      if (!this._connected || !this.port?.writable) {
        throw new Error("Not connected to radio.");
      }
      const writer = this.port.writable.getWriter();
      try {
        // Chunk writes to 16 bytes with a short pace delay so the CSK6 UART RX FIFO never overflows.
        const CHUNK = 16;
        for (let off = 0; off < payload.length; off += CHUNK) {
          await writer.write(payload.subarray(off, Math.min(off + CHUNK, payload.length)));
          if (off + CHUNK < payload.length) {
            await new Promise((r) => setTimeout(r, 2));
          }
        }
      } finally {
        writer.releaseLock();
      }
      return payload;
    });
    this._writeQueue = op.catch(() => {});
    return op;
  }

  /**
   * Press a radio key or key combo ("0"-"9", "star", "hash", "green", "red", "up", "down",
   * "side", "p1", "p2", or joined with "+", e.g. "side+0").
   * @param {string} key
   * @param {boolean} [longPress=false]
   */
  pressKey(key, longPress = false) {
    const clean = String(key ?? "").trim();
    if (!clean) return Promise.reject(new Error("Key name required"));
    return this.sendCommand(longPress ? `@k ${clean} l` : `@k ${clean}`);
  }

  /**
   * Switch radio mode: F (FM), M (M17), T (TETRA), D (DMR), N (NXDN), P (P25), Y (YSF), S (D-STAR).
   * @param {string} modeChar
   */
  setMode(modeChar) {
    const c = String(modeChar ?? "").trim().charAt(0).toUpperCase();
    if (!c || c === " ") return Promise.reject(new Error("Invalid mode character"));
    return this.sendCommand(`@m ${c}`);
  }

  /** Request a full screen refresh ("@v"). */
  requestScreen() {
    return this.sendCommand("@v");
  }

  /** Request the current settings snapshot ("@g"). */
  requestSettings() {
    return this.sendCommand("@g");
  }

  /**
   * Change a radio setting.  A transaction token uses the acknowledged
   * "@S <token> <key> <value>" form; omitting it keeps compatibility with
   * older firmware's "@s <key> <value>" command.
   * @param {string} key
   * @param {string|number|boolean} value
   * @param {number|null} [token=null] uint32 transaction token
   */
  setSetting(key, value, token = null) {
    const k = String(key ?? "").trim();
    if (!k) return Promise.reject(new Error("Setting key required"));
    const v = typeof value === "boolean" ? (value ? "1" : "0") : String(value ?? "");
    if (token !== null) {
      const t = Number(token);
      if (!Number.isInteger(t) || t < 1 || t > 0xFFFFFFFF) {
        return Promise.reject(new Error("Setting transaction token must be uint32 and non-zero"));
      }
      return this.sendCommand(`@S ${t >>> 0} ${k} ${v}`);
    }
    return this.sendCommand(`@s ${k} ${v}`);
  }

  /**
   * Control computer PTT ("@p 1" / "@p 0").
   * @param {boolean} on
   */
  setPtt(on) {
    return this.sendCommand(on ? "@p 1" : "@p 0");
  }

  /**
   * Queue a raw AX.25 frame (without FCS, 15..330 bytes) for APRS transmit ("@x <base64>").
   * @param {Uint8Array} ax25Bytes
   */
  sendAprsRaw(ax25Bytes) {
    const bytes = ax25Bytes instanceof Uint8Array ? ax25Bytes : new Uint8Array(ax25Bytes);
    if (bytes.length < 15 || bytes.length > 330) {
      return Promise.reject(new Error(`AX.25 frame length ${bytes.length} out of range (15..330)`));
    }
    return this.sendCommand(`@x ${base64EncodeBytes(bytes)}`);
  }
}
