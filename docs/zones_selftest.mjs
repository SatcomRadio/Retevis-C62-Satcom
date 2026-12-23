// Self-check for zones.js: node docs/zones_selftest.mjs [path/to/zones_test.bin]
// The Programmer's fixture is checked when found (argument or the default path below).
import assert from 'node:assert/strict';
import fs from 'node:fs';
import { OPMODE, crc32, compileChannelList, parseChannelListBin } from './chlist.js';
import {
  ZONE_REGION_SIZE, makeEmptyRegion, makeZoneChannel, parseZoneRegion, buildZoneRegion,
} from './zones.js';

const r = makeEmptyRegion();
r.current = 3;
r.zones[0].name = 'Local';
r.zones[3].name = 'Digital';
r.zones[0].slots[0] = makeZoneChannel({ name: 'FM CTCSS', rxHz: 145175000, txHz: 144575000, rxTone: '123.0', txTone: '67.0', power: 60 });
r.zones[0].slots[5] = makeZoneChannel({ name: 'FM DCS', wide: false, rxTone: 'D023N', txTone: 'D754I', rxOnly: true, power: 100 });
r.zones[3].slots[0] = makeZoneChannel({ name: 'DMR', mode: OPMODE.DMR, dmrRxCc: 1, dmrTxCc: 7, dmrCcSet: true, dmrTs: 2, dmrTg: 0xABCDEF, dmrPrivate: true });
r.zones[3].slots[1] = makeZoneChannel({ name: 'NXDN', mode: OPMODE.NXDN, nxdnRan: 63, nxdnTg: 65000, nxdnLcn: 1234 });
r.zones[3].slots[2] = makeZoneChannel({ name: 'P25', mode: OPMODE.P25, p25Nac: 0x293, p25TxTg: 4321, p25Flags: 1 });
r.zones[3].slots[3] = makeZoneChannel({ name: 'YSF', mode: OPMODE.YSF, ysfRxDg: 10, ysfTxDg: 99 });
r.zones[3].slots[4] = makeZoneChannel({ name: 'Any', mode: OPMODE.NXDN }); // RAN / NAC / TX DG null = Any
r.zones[3].slots[5] = makeZoneChannel({ name: 'NAC 0', mode: OPMODE.P25, p25Nac: 0 });
r.zones[3].slots[6] = makeZoneChannel({ name: 'DG 0', mode: OPMODE.YSF, ysfTxDg: 0 });
r.zones[19].slots[99] = makeZoneChannel({ name: 'M17', mode: OPMODE.M17, m17RxCan: 3, m17TxCan: 15 });
r.zones[19].slots[98] = makeZoneChannel({ name: 'TETRA', mode: OPMODE.TETRA });
r.zones[19].slots[97] = makeZoneChannel({ name: 'DSTAR', mode: OPMODE.DSTAR });

// 1. round trip: build -> parse gives the same model, build again gives the same bytes
const bin = buildZoneRegion(r);
assert.equal(bin.length, ZONE_REGION_SIZE);
const back = parseZoneRegion(bin);
assert.deepEqual(back, r);
assert.deepEqual(buildZoneRegion(back), bin);
assert.equal(bin[0x1000], 0xFF, 'bank 1 left erased');

// a name with no ASCII left gets the RX frequency, as memch_save()
const r3 = makeEmptyRegion();
r3.zones[0].slots[0] = makeZoneChannel({ name: '日本' });
assert.equal(parseZoneRegion(buildZoneRegion(r3)).zones[0].slots[0].name, '146.52000');

// legacy DMR record (no flags, m2 != 0) reads as CC + TS set
const legacy = new Uint8Array(bin);
const rec = 3 * 0x2000 + 16; // zone 3 slot 0
legacy[rec + 24] = 0x01; // USED only
new DataView(legacy.buffer).setUint32(3 * 0x2000 + 12, crc32(legacy, 3 * 0x2000 + 16, 3200), true);
const lz = parseZoneRegion(legacy).zones[3].slots[0];
assert.equal(lz.dmrCcSet, true);
assert.equal(lz.dmrTs, 2);
assert.equal(lz.dmrPrivate, false);

// 2. the higher-seq bank wins (also across the u32 wrap)
const r2 = structuredClone(r);
r2.zones[0].name = 'Newer';
r2.zones[0].slots[0].name = 'Bank 1';
r2.current = 7;
const bin2 = buildZoneRegion(r2);
const mixed = new Uint8Array(bin);
const dv = new DataView(mixed.buffer);
mixed.set(bin2.subarray(0, 0x1000), 0x1000); // zone 0 bank 1
mixed.set(bin2.subarray(0x28000, 0x29000), 0x29000); // names bank 1
dv.setUint32(0x1000 + 8, 2, true);
dv.setUint32(0x29000 + 8, 2, true);
let p = parseZoneRegion(mixed);
assert.equal(p.zones[0].slots[0].name, 'Bank 1');
assert.equal(p.zones[0].name, 'Newer');
assert.equal(p.current, 7);
dv.setUint32(0x0000 + 8, 0xFFFFFFFF, true); // bank 0 seq -1: bank 1 (seq 2) is still newer
dv.setUint32(0x0000 + 12, crc32(mixed, 16, 3200), true);
assert.equal(parseZoneRegion(mixed).zones[0].slots[0].name, 'Bank 1');
dv.setUint32(0x0000 + 8, 3, true); // now bank 0 is newer
assert.equal(parseZoneRegion(mixed).zones[0].slots[0].name, 'FM CTCSS');
dv.setUint32(0x0000 + 8, 1, true);

// 3. a bad CRC falls back to the other bank
mixed[0x1000 + 16] ^= 0x55; // corrupt bank 1 record bytes
mixed[0x29000 + 40] ^= 0x55;
p = parseZoneRegion(mixed);
assert.equal(p.zones[0].slots[0].name, 'FM CTCSS');
assert.equal(p.zones[0].name, 'Local');
assert.equal(p.current, 3);

// 4. erased flash = empty zones, default names, current zone 0
const empty = parseZoneRegion(new Uint8Array(ZONE_REGION_SIZE).fill(0xFF));
assert.deepEqual(empty, makeEmptyRegion());

// 5. stored value + 1 (channel_t): RAN 63 -> 64, NAC 0x293 -> 0x294, TX DG 99 -> 100, null -> 0
const rec4 = (slot) => 3 * 0x2000 + 16 + slot * 32;
assert.equal(bin[rec4(1) + 29], 64);
assert.equal(bin[rec4(2) + 29] | (bin[rec4(2) + 30] << 8), 0x294);
assert.equal(bin[rec4(3) + 30], 100);
assert.equal(bin[rec4(4) + 29], 0);
assert.equal(bin[rec4(5) + 29], 1);
assert.equal(bin[rec4(6) + 30], 1);

// 5b. edge clamping & OZNM header validation
const rClamp = makeEmptyRegion();
rClamp.zones[0].slots[0] = makeZoneChannel({ name: 'HI PWR', power: 100, mode: OPMODE.DMR, dmrTs: 9 });
const binClamp = buildZoneRegion(rClamp);
const pClamp = parseZoneRegion(binClamp);
assert.equal(pClamp.zones[0].slots[0].power, 100);
rClamp.zones[0].slots[0].power = 99;
assert.throws(() => buildZoneRegion(rClamp), /power/, 'only whole watts, 5 to 10');
// 1 W of an older firmware is read as 5 W
binClamp[16 + 27] = 10;
new DataView(binClamp.buffer).setUint32(12, crc32(binClamp, 16, 3200), true);
assert.equal(parseZoneRegion(binClamp).zones[0].slots[0].power, 50, '1 W is now 5 W');
assert.equal(pClamp.zones[0].slots[0].dmrTs, 0, 'invalid dmrTs clamped to Auto');
// Non-zero count field in OZNM header must be rejected
const badNames = new Uint8Array(bin);
new DataView(badNames.buffer).setUint16(0x28000 + 6, 1, true);
assert.equal(parseZoneRegion(badNames).zones[0].name, '', 'OZNM non-zero count ignored');

// 6. the C62 Programmer's fixture: decoded values and a byte-identical rebuild
const fixture = process.argv[2] || 'G:/Retevis C62/20261212 Retevis C62 Programmer/assets/zones_test.bin';
if (fs.existsSync(fixture)) {
  const fb = new Uint8Array(fs.readFileSync(fixture));
  const f = parseZoneRegion(fb);
  assert.equal(f.current, 1);
  assert.equal(f.zones[0].slots[0].txTone, '88.5');
  assert.equal(f.zones[1].slots[2].nxdnRan, 1);
  assert.equal(f.zones[1].slots[3].p25Nac, 0x293);
  assert.equal(f.zones[1].slots[4].p25Nac, null);
  assert.equal(f.zones[1].slots[5].ysfTxDg, 20);
  assert.equal(f.zones[1].slots[5].ysfRxDg, 10);
  assert.deepEqual(buildZoneRegion(f), fb);
  console.log('fixture OK:', fixture);
} else {
  console.log('fixture not found, skipped:', fixture);
}

// 7. Super62 lists are flagged, ours (with contacts and P25X) are not
const ours = compileChannelList({
  channels: Object.values(OPMODE).map((mode) => ({ name: `M${mode}`, mode, rxHz: 145000000, txHz: 145000000 })),
  dmrContacts: [{ id: 505, name: 'TG' }],
  p25Tgs: [{ tgid: 1, alias: 'A', allow: true }],
});
const oursBin = ours.bytes ?? ours;
assert.equal(parseChannelListBin(oursBin).super62, false);
const theirs = new Uint8Array(oursBin);
theirs[32 + 12] = 6; // first channel's mode
new DataView(theirs.buffer).setUint32(12, crc32(theirs, 32, new DataView(theirs.buffer).getUint32(8, true) - 32), true);
assert.equal(parseChannelListBin(theirs).super62, true);

console.log('zones.js self-check OK');
