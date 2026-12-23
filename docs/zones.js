// Channel Zones codec: 20 zones x 100 channels at flash 0x380000 (192 KiB).
// Byte layout: zones_design.md. Record encoder / decoder mirrors
// memch_read() / memch_save() in platform/drivers/NVM/nvmem_c62.c.
// Zero-dependency vanilla ES module (shares tables and CRC with chlist.js).

import {
  OPMODE, CTCSS_TONES, DCS_CODES, crc32, isC62Frequency,
} from './chlist.js';

export const ZONE_ADDR = 0x380000;
export const ZONE_REGION_SIZE = 0x30000;
export const ZONE_COUNT = 20;
export const ZONE_SLOTS = 100;
export const ZONE_NAME_MAX = 15;
export const CH_NAME_MAX = 15;

const SECTOR = 0x1000;
const REC_SIZE = 32;
const REC_BYTES = ZONE_SLOTS * REC_SIZE; // 3200
const ZONE_MAGIC = 0x48435A4F; // "OZCH"
const NAMES_MAGIC = 0x4D4E5A4F; // "OZNM"
const NAMES_OFF = 0x28000;
const NAMES_BODY = 336; // current zone + pad + 20 x 16 B names

const F_USED = 0x01;
const F_WIDE = 0x02;
const F_RX_TONE = 0x04;
const F_TX_TONE = 0x08;
const F_RX_DCS = 0x10;
const F_TX_DCS = 0x20;
const F_RX_INV = 0x40;
const F_TX_INV = 0x80;
const M_RX_ONLY = 0x80;

const VALID_MODES = new Set(Object.values(OPMODE));
const VALID_POWERS = new Set([50, 60, 70, 80, 90, 100]);

/** Power read from the radio: older firmware's 1 and 2.5 W are now 5 W. */
function radioPower(value) {
  return VALID_POWERS.has(value) ? value : 50;
}

function requirePower(value, ctx) {
  const power = Number(value);
  if (!VALID_POWERS.has(power)) {
    throw new Error(`${ctx}: power must be 50, 60, 70, 80, 90 or 100 (5-10 W)`);
  }
  return power;
}

// channel_t stores NXDN RAN, P25 NAC and YSF TX DG-ID as 0 = Any/Auto, else value + 1.
const minus1 = (raw) => (raw ? raw - 1 : null);
const plus1 = (v) => (v === null || v === undefined || v === '' ? 0 : Number(v) + 1);

export function zoneLabel(region, z) {
  return region.zones[z].name || `Zone ${z + 1}`;
}

export function makeZoneChannel(over = {}) {
  return {
    name: '', mode: OPMODE.FM, rxHz: 146520000, txHz: 146520000,
    wide: true, power: 50, rxOnly: false,
    rxTone: '', txTone: '', // FM: '' | '67.0' | 'D023N' | 'D023I'
    dmrRxCc: 1, dmrTxCc: 1, dmrCcSet: false, dmrTs: 0, dmrTg: 0, dmrPrivate: false,
    // User values; null = Any / Auto. Stored +1 as in channel_t (core/cps.h).
    nxdnRan: null, nxdnTg: 0, nxdnLcn: 0, // RAN 0..63
    p25Nac: null, p25TxTg: 0, p25Flags: 0, // NAC 0..0xFFF
    ysfRxDg: 0, ysfTxDg: null, // RX raw (0 = Any); TX DG-ID 0..99, null = DG-ID 00 (Settings)
    m17RxCan: 0, m17TxCan: 0,
    ...over,
  };
}

export function makeEmptyRegion() {
  return {
    current: 0,
    zones: Array.from({ length: ZONE_COUNT }, () => ({ name: '', slots: new Array(ZONE_SLOTS).fill(null) })),
  };
}

function ascii(bytes, start, len) {
  let s = '';
  for (let i = start; i < start + len && bytes[i]; i++) s += String.fromCharCode(bytes[i]);
  return s;
}

function putAscii(bytes, start, str, max) {
  const clean = String(str ?? '').replace(/[^\x20-\x7E]/g, '').slice(0, max);
  for (let i = 0; i < clean.length; i++) bytes[start + i] = clean.charCodeAt(i);
}

function decodeTone(idx, en, dcs, inv) {
  if (!en) return '';
  if (dcs) return idx < DCS_CODES.length ? `D${DCS_CODES[idx]}${inv ? 'I' : 'N'}` : '';
  if (idx >= CTCSS_TONES.length) return '';
  const c = CTCSS_TONES[idx];
  return `${Math.floor(c / 10)}.${c % 10}`;
}

// -> { idx, en, dcs, inv }; throws on an unknown tone
function encodeTone(str, ctx) {
  const s = String(str ?? '').trim();
  if (!s) return { idx: 0, en: false, dcs: false, inv: false };
  const dm = /^D([0-7]{3})([NI]?)$/i.exec(s);
  if (dm) {
    const idx = DCS_CODES.indexOf(dm[1]);
    if (idx < 0) throw new Error(`${ctx}: ${s} is not a standard DCS code`);
    return { idx, en: true, dcs: true, inv: dm[2].toUpperCase() === 'I' };
  }
  const idx = CTCSS_TONES.indexOf(Math.round(parseFloat(s) * 10));
  if (idx < 0) throw new Error(`${ctx}: ${s} is not a CTCSS tone`);
  return { idx, en: true, dcs: false, inv: false };
}

// One used 32-byte record -> channel object (memch_read()).
export function decodeRecord(b, o) {
  const dv = new DataView(b.buffer, b.byteOffset);
  const flags = b[o + 24];
  const rxTone = b[o + 25];
  const txTone = b[o + 26];
  const m0 = b[o + 28];
  const m1 = b[o + 29];
  const m2 = b[o + 30];
  const m3 = b[o + 31];
  let mode = m0 & 0x7F;
  if (!VALID_MODES.has(mode)) mode = OPMODE.FM;

  const ch = makeZoneChannel({
    name: ascii(b, o, 16),
    mode,
    rxHz: dv.getUint32(o + 16, true),
    txHz: dv.getUint32(o + 20, true),
    wide: Boolean(flags & F_WIDE),
    power: radioPower(b[o + 27]),
    rxOnly: Boolean(m0 & M_RX_ONLY),
  });

  switch (mode) {
    case OPMODE.FM:
      ch.rxTone = decodeTone(rxTone & 0x7F, flags & F_RX_TONE, flags & F_RX_DCS, flags & F_RX_INV);
      ch.txTone = decodeTone(txTone & 0x7F, flags & F_TX_TONE, flags & F_TX_DCS, flags & F_TX_INV);
      break;
    case OPMODE.DMR: {
      const legacy = (flags & (F_RX_TONE | F_TX_TONE | F_RX_DCS)) === 0 && m2 !== 0;
      ch.dmrRxCc = m1 & 0x0F;
      ch.dmrTxCc = m1 >> 4;
      ch.dmrCcSet = legacy || Boolean(flags & F_RX_TONE);
      const rawTs = legacy || (flags & F_RX_DCS) ? m2 : 0;
      ch.dmrTs = rawTs <= 2 ? rawTs : 0;
      ch.dmrPrivate = Boolean(flags & F_TX_TONE);
      ch.dmrTg = rxTone | (txTone << 8) | (m3 << 16);
      break;
    }
    case OPMODE.NXDN:
      ch.nxdnRan = m1 <= 64 ? minus1(m1) : null;
      ch.nxdnTg = m2 | (m3 << 8);
      ch.nxdnLcn = rxTone | (txTone << 8);
      break;
    case OPMODE.P25: {
      const rawNac = m1 | (m2 << 8);
      ch.p25Nac = rawNac <= 4096 ? minus1(rawNac) : null;
      ch.p25Flags = m3;
      ch.p25TxTg = rxTone | (txTone << 8);
      break;
    }
    case OPMODE.YSF:
      ch.ysfRxDg = m1 <= 99 ? m1 : 0;
      ch.ysfTxDg = m2 <= 100 ? minus1(m2) : null;
      break;
    case OPMODE.M17:
      ch.m17RxCan = m1 & 0x0F;
      ch.m17TxCan = m1 >> 4;
      break;
    default:
      break;
  }
  return ch;
}

const u8 = (v) => Number(v) & 0xFF;

// Channel object -> 32-byte record at b[o] (memch_save()). Throws with ctx on bad input.
export function encodeRecord(ch, b, o, ctx = 'channel') {
  if (!VALID_MODES.has(ch.mode)) throw new Error(`${ctx}: unknown mode ${ch.mode}`);
  for (const k of ['rxHz', 'txHz']) {
    if (!isC62Frequency(ch[k])) {
      throw new Error(`${ctx}: frequency ${k === 'rxHz' ? 'RX' : 'TX'} is outside the bands 100-180 / 200-600 MHz`);
    }
  }
  b.fill(0, o, o + REC_SIZE);
  const dv = new DataView(b.buffer, b.byteOffset);
  // As memch_save(): an empty name (also one with no ASCII left) becomes the RX frequency
  const clean = String(ch.name ?? '').replace(/[^\x20-\x7E]/g, '');
  const name = clean || `${Math.floor(ch.rxHz / 1e6)}.${String(Math.floor((ch.rxHz % 1e6) / 10)).padStart(5, '0')}`;
  putAscii(b, o, name, CH_NAME_MAX);
  dv.setUint32(o + 16, ch.rxHz, true);
  dv.setUint32(o + 20, ch.txHz, true);
  let flags = F_USED | (ch.wide ? F_WIDE : 0);
  let rxTone = 0;
  let txTone = 0;
  let m1 = 0;
  let m2 = 0;
  let m3 = 0;

  switch (ch.mode) {
    case OPMODE.FM: {
      const r = encodeTone(ch.rxTone, `${ctx} RX tone`);
      const t = encodeTone(ch.txTone, `${ctx} TX tone`);
      if (r.en) flags |= F_RX_TONE | (r.dcs ? F_RX_DCS : 0) | (r.inv ? F_RX_INV : 0);
      if (t.en) flags |= F_TX_TONE | (t.dcs ? F_TX_DCS : 0) | (t.inv ? F_TX_INV : 0);
      rxTone = r.idx;
      txTone = t.idx;
      break;
    }
    case OPMODE.DMR: {
      m1 = (ch.dmrRxCc & 0x0F) | ((ch.dmrTxCc & 0x0F) << 4);
      const ts = Number(ch.dmrTs) || 0;
      if (ts === 1 || ts === 2) { m2 = ts; flags |= F_RX_DCS; }
      if (ch.dmrCcSet) flags |= F_RX_TONE;
      if (ch.dmrPrivate) flags |= F_TX_TONE;
      rxTone = u8(ch.dmrTg);
      txTone = u8(ch.dmrTg >> 8);
      m3 = u8(ch.dmrTg >> 16);
      break;
    }
    case OPMODE.NXDN: {
      const ran = ch.nxdnRan === null || ch.nxdnRan === undefined || ch.nxdnRan === ''
        ? null : Math.max(0, Math.min(63, Number(ch.nxdnRan) || 0));
      m1 = u8(plus1(ran));
      m2 = u8(ch.nxdnTg);
      m3 = u8(ch.nxdnTg >> 8);
      rxTone = u8(ch.nxdnLcn);
      txTone = u8(ch.nxdnLcn >> 8);
      break;
    }
    case OPMODE.P25: {
      const nac = ch.p25Nac === null || ch.p25Nac === undefined || ch.p25Nac === ''
        ? null : Math.max(0, Math.min(0xFFF, Number(ch.p25Nac) || 0));
      m1 = u8(plus1(nac));
      m2 = u8(plus1(nac) >> 8);
      m3 = u8(ch.p25Flags);
      rxTone = u8(ch.p25TxTg);
      txTone = u8(ch.p25TxTg >> 8);
      break;
    }
    case OPMODE.YSF: {
      const rxDg = Math.max(0, Math.min(99, Number(ch.ysfRxDg) || 0));
      const txDg = ch.ysfTxDg === null || ch.ysfTxDg === undefined || ch.ysfTxDg === ''
        ? null : Math.max(0, Math.min(99, Number(ch.ysfTxDg) || 0));
      m1 = u8(rxDg);
      m2 = u8(plus1(txDg));
      break;
    }
    case OPMODE.M17:
      m1 = (ch.m17RxCan & 0x0F) | ((ch.m17TxCan & 0x0F) << 4);
      break;
    default:
      break;
  }

  b[o + 24] = flags;
  b[o + 25] = rxTone;
  b[o + 26] = txTone;
  b[o + 27] = requirePower(ch.power, ctx);
  b[o + 28] = (ch.mode & 0x7F) | (ch.rxOnly ? M_RX_ONLY : 0);
  b[o + 29] = m1;
  b[o + 30] = m2;
  b[o + 31] = m3;
}

// Pick the valid bank with the higher seq (serial compare); -1 = none valid.
function pickBank(bytes, offs, check, bodyLen) {
  const dv = new DataView(bytes.buffer, bytes.byteOffset);
  let best = -1;
  let bestSeq = 0;
  for (const off of offs) {
    if (!check(dv, off)) continue;
    if (dv.getUint32(off + 12, true) !== crc32(bytes, off + 16, bodyLen)) continue;
    const seq = dv.getUint32(off + 8, true);
    if (best < 0 || ((seq - bestSeq) | 0) > 0) { best = off; bestSeq = seq; }
  }
  return best;
}

/**
 * Parse the 192 KiB zone region (or a longer buffer starting at 0x380000).
 * @param {Uint8Array} bytes
 */
export function parseZoneRegion(bytes) {
  if (!bytes || bytes.length < ZONE_REGION_SIZE) {
    throw new Error(`Zone region must be ${ZONE_REGION_SIZE} bytes (got ${bytes ? bytes.length : 0}).`);
  }
  const region = makeEmptyRegion();
  for (let z = 0; z < ZONE_COUNT; z++) {
    const base = z * 2 * SECTOR;
    const off = pickBank(bytes, [base, base + SECTOR], (dv, o) =>
      dv.getUint32(o, true) === ZONE_MAGIC && bytes[o + 4] === 1 && bytes[o + 5] === z
      && dv.getUint16(o + 6, true) === ZONE_SLOTS, REC_BYTES);
    if (off < 0) continue;
    for (let s = 0; s < ZONE_SLOTS; s++) {
      const ro = off + 16 + s * REC_SIZE;
      if (bytes[ro + 24] & F_USED) {
        region.zones[z].slots[s] = decodeRecord(bytes, ro, `Zone ${z + 1}, slot ${s + 1}`);
      }
    }
  }
  const off = pickBank(bytes, [NAMES_OFF, NAMES_OFF + SECTOR], (dv, o) =>
    dv.getUint32(o, true) === NAMES_MAGIC && bytes[o + 4] === 1 && bytes[o + 5] === ZONE_COUNT
    && dv.getUint16(o + 6, true) === 0, NAMES_BODY);
  if (off >= 0) {
    region.current = bytes[off + 16] < ZONE_COUNT ? bytes[off + 16] : 0;
    for (let z = 0; z < ZONE_COUNT; z++) region.zones[z].name = ascii(bytes, off + 32 + z * 16, ZONE_NAME_MAX); // byte 15 is NUL, as memch_init()
  }
  return region;
}

/**
 * Build the full 192 KiB region for a PC write: bank 0 seq 1, bank 1 erased.
 * @returns {Uint8Array}
 */
export function buildZoneRegion(region) {
  const out = new Uint8Array(ZONE_REGION_SIZE).fill(0xFF);
  const dv = new DataView(out.buffer);
  const header = (o, magic, b5, b6, bodyLen) => {
    dv.setUint32(o, magic, true);
    out[o + 4] = 1;
    out[o + 5] = b5;
    dv.setUint16(o + 6, b6, true);
    dv.setUint32(o + 8, 1, true);
    dv.setUint32(o + 12, crc32(out, o + 16, bodyLen), true);
  };

  for (let z = 0; z < ZONE_COUNT; z++) {
    const o = z * 2 * SECTOR;
    out.fill(0, o + 16, o + 16 + REC_BYTES);
    region.zones[z].slots.forEach((ch, s) => {
      if (ch) encodeRecord(ch, out, o + 16 + s * REC_SIZE, `Zone ${z + 1} slot ${s + 1}`);
    });
    header(o, ZONE_MAGIC, z, ZONE_SLOTS, REC_BYTES);
  }

  const o = NAMES_OFF;
  out.fill(0, o + 16, o + 16 + NAMES_BODY);
  out[o + 16] = region.current >= 0 && region.current < ZONE_COUNT ? region.current : 0;
  region.zones.forEach((zn, z) => putAscii(out, o + 32 + z * 16, zn.name, ZONE_NAME_MAX));
  header(o, NAMES_MAGIC, ZONE_COUNT, 0, NAMES_BODY);
  return out;
}
