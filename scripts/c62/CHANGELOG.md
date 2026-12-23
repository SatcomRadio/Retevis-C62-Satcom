<!--
 - SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 -
 - SPDX-License-Identifier: GPL-3.0-or-later
-->

# Ultra 62 Changelog

All notable releases of **Ultra 62** firmware and Web Tools for the Retevis C62.

---

## Unreleased

- **DSP changed?** No (`dsp_firmware.bin` unchanged).
- **Channel-list format changed?** Yes, `OCHL` version 3 (a transmit power per
  channel). Older lists are still read, at 5 W; older firmware does not read
  the new ones.
- **Tested on the radio?** TETRA only. The rest: unit tests, builds and a
  simulated PC link. Before transmitting into an antenna, check the power on a 50 ohm dummy
  load.

The changes follow the GPL-3.0-or-later firmware "Ultra62 Adaptive 291 AM-DNS"
and its CPS, which came without firmware source. The noise reduction, its
trained weights, the calibration records and the squelch table were worked out
from the binary; the web tools' part comes from the CPS.

### Firmware Highlights
- **Airband AM:** FM mode receives 117.975-137 MHz as AM. Receive only, no
  tones; the main screen shows `AM`.
- **Noise reduction** for received FM and AM, 0-10 each (**Settings > FM >
  DNS RX** and **AM DNS RX**). Off by default. Adds 17 ms of delay. In FM a
  small neural network helps tell speech from noise.
- **"Factory" noise reduction** (past 10 in **DNS RX** and **AM DNS RX**): the
  factory firmware's own network, on the DSP. Only in images you make from a
  4 MB dump of your own radio (see `README.md`); not in the releases, and such
  an image is not to be shared. About 0.1 s of delay. Not tested on a radio.
- **Transmit power 5 to 10 W** in steps of 1 W, from the factory's own
  calibration of the radio at `0x3B0000` (never written). 1 and 2.5 W are
  gone: channels saved with them become 5 W. So does the low battery limit.
  Without a valid factory calibration, 5 W only.
- **Squelch 0-9**, for VHF and UHF apart, on signal, noise and glitches; the
  airband goes by signal alone. The old level becomes the nearest new one.
  Levels 1 to 6 are for faint signals, such as satellites': level 1 is at
  -135 dBm and lets nearly all the noise through, 7 (-95 dBm) is the default.
- **Calibration from the PC:** the power at 10 frequencies and the squelch at
  10 frequencies and 9 levels, kept on the radio and tied to its factory
  calibration.
- **Wider bands:** 100-180 and 200-600 MHz, receive and transmit, with no
  transmission in the airband. The radio is made for 137-174 and 400-480 MHz:
  past them the power and the harmonics are not known. APRS keeps to its own
  amateur bands.
- **TETRA no longer drags without a signal:** the demodulators take about 40 %
  less time, with the same output. Until it locks, the radio runs the trunked
  and the direct mode receivers together, which left little for the screen and
  the keys.
- **TETRA stays on a VFO or direct mode frequency:** only a search asked for
  (long `0`) leaves it. Memory channels still look for another cell. Also a
  steadier frequency correction, and calls whose setup was missed.

### PC Tools
- **Firmware and DSP in one file** (up to 2 MB) can be picked as custom
  firmware; **Factory** is in the noise reduction settings.
- **Web Tools in one `.html`**, offline: `scripts/c62/flasher_html.py`.
- **Desktop app for Windows 7 and 8:** `Ultra62Tools-<version>-win7.exe`.
- **Live Monitor:** power and squelch calibration, live RSSI, noise and glitch
  readings, noise reduction statistics, settings confirmed by the radio
  (`@S <token> <key> <value>`), and better diagnostics when nothing arrives.
- **Channels & Zones:** 5-10 W per channel, and by band for all at once. The
  power is in `channels.bin` and in zones, not in `channels.h`.
- **Flash Radio:** *Verify Only* reads back and compares, writing nothing. A
  4 MB image is refused unless it is the release's own.
- PC Link settings `sqlv`, `sqlu`, `aidns` and `amdns` replace `sql`.

---

## v2.5.0 (2026-12-16)

- **DSP changed?** No (`dsp_firmware.bin` unchanged).
- **Channel-list format changed?** No.

### Updated UI (Ultra 62 Design System)
- **Unified dark theme across every screen:** deep obsidian background, slate surface bars and cards, 1 px hairline dividers, rounded corners, and a single cyan focus accent with tinted semantic badges (`RX` green, `TX` red, `WARN` amber, `BRAND` gold). Monochrome displays automatically fall back to clean black-and-white contrast.
- **New startup splash screen:** anti-aliased gold beacon emblem with fading radio waves, letter-spaced two-tone `ULTRA 62` wordmark, accent rule, and version footer.
- **Refreshed main and mode screens:** redesigned top bar with vector battery, signal-bar and padlock icons plus right-aligned context badges (zone, NAC, DG-ID, etc.), segmented signal/RSSI/quality meters with squelch tick across FM, DMR, P25, YSF, D-STAR, TETRA, NXDN, M17, APRS, Pager, and Band Scope.
- **Redesigned menus, lists, and dialogs:** rounded selected-row highlights with left cyan accent rail (amber outline while editing), automatic label truncation so labels and values never overlap, thin scrollbars, bottom key-hint bars, and dimmed modal dialogs.

### Firmware & Web Suite Audit Fixes
- **Pager & TETRA:** fixed inverted protocol check in `Menu > Pager > Speed` and prevented an infinite loop / `NaN` demodulator poison in `TetraDemod` on low-variance audio; fixed 8-byte `flex_t` alignment and 1-word FLEX long-address pages.
- **RF, Audio & Core:** clamped TX power safely to 5000 mW with 64-bit PWM math and clamped out-of-range zone fields on load; refined VHF LNA/PA band routing and railed RSSI filtering; hardened voice codec locking (`mbe_openrtxLock`), audio codec/stream waits, FM VOX latch on TX disable, M17 brief-PTT RX recovery, APRS CSMA/abort handling, and `LOW_BAT` tool teardown.
- **PC Link & Web Suite:** added a 1500 ms passive PC-Link pre-sync refusal in `docs/cskburn.js` (prevents keying PTT when flashing a normal-mode radio) and protected `0x3B0000` calibration against accidental overwrites; fixed multi-packet settings merge, NXDN Auto-RAN (`-1`) channel list encoding in both `chlist.js` and `chlist.py`, `0x2C0000` 64 KiB padding, and PC Link APRS/Pager mode reporting.

---

## v2.4.0 (2026-12-15)

- **DSP changed?** No (`dsp_firmware.bin` unchanged).
- **Channel-list format changed?** No. The saved memory channels move to a new
  flash area (below).
- **Tested on the radio?** Not yet. Zones and Pager are checked with unit
  tests and the emulator; the Pager decoders also on recorded signals (below).

### Firmware Highlights
- **Channel zones:** the radio's memory channels are now **20 named zones of
  100 channels** (2000 in all), kept at `0x380000` (192 KiB) and read and
  written by the PC Programmer and the website in burn mode. At the first
  start, `M1–M100` become **Zone 1** and `M101–M200` **Zone 2** (the old store
  is left as it was). Memory mode shows the channel list's channels, then the
  current zone's.
- **Menu > Zone** (second in the menu: `Menu`, `2`) picks the current zone and
  opens memory mode on its first channel. **Menu > Channel edit** first lists
  the zones: open one's 100 slots, rename it, or make it current. Slots show
  as `Z2-15`; Fast Copy `#` saves to the current zone. Memory mode shows the
  zone's name on the top bar (FM, M17, DMR, D-STAR).
- **Zone scan:** **P2** now scans the current zone in memory mode (the band in
  VFO mode; at least 2 used channels, else a message); **long P2** plays the
  Instant Replay. Both stay reassignable in **Settings > Radio**.
- **Menu > Settings > Scan:** **Resume** gains Time 2, 10, 15 and 30 s
  (Carrier, Time 5 s and Stop as before) and the new **Speed** sets how long
  each channel is listened to (Fast 90 ms as before, Normal 250 ms, Slow
  500 ms); **Modes** moves here from Settings > Radio. PC link: `scanr` takes
  0..6 and `scansp` (0..2) is new.
- **Saved TETRA calls:** the call store shrinks from 896 kB to 704 kB to make
  room for the zones. A call saved before that runs past the new end is no
  longer listed. Flash this firmware before writing zones from the PC: on
  older firmware `0x380000` is still saved-call space, and writing zones there
  erases those calls (nothing else).
- **Pager receive (Menu > Pager, right after APRS):** decodes **POCSAG**
  (512 / 1200 / 2400) and **FLEX** (1600 / 3200 / 6400) pages. **Protocol**,
  **Speed** (Auto or a fixed rate, kept per protocol) and **Freq** (any
  receivable frequency; default 148.8125 MHz) are saved; **Start** opens the
  log: the newest first in the small font, with age, RIC / capcode, type and
  bit rate per message, Up / Down scroll, **Red** stops. The last 32 messages
  are kept until power off. **Receive only:** PTT does nothing while the pager
  runs. Not yet tested on the radio: the decoders agree with multimon-ng on
  generated POCSAG (all 3 speeds) and FLEX (1600 / 3200 / 6400) signals, and
  FLEX 1600 also on an off-air recording made with a HackRF.
- **New menu order:** Channels, Zone, Channel edit, Dual watch, Band scope,
  Range scan, APRS, Pager, Settings, FM radio, Self test, Info, About. The
  number shortcuts in the menu move with it (`Menu`, `2` is now Zone).

---

## v2.3.1 (2026-12-14)

- **DSP changed?** No (`dsp_firmware.bin` unchanged).
- **Channel-list format changed?** No.

### Fixes
- **Band scope Center:** Enter on **Center** opens frequency entry again. Before, it switched **Dual watch** on or off instead, so the Center could not be changed. If Dual watch got switched on this way, turn it off in **Menu > Dual watch**.

---

## v2.3.0 (2026-12-14)

- **DSP changed?** No (`dsp_firmware.bin` unchanged).
- **Channel-list format changed?** No.

### Firmware Highlights
- **Menu cleanup:** **Field test**, **Activity**, **Messages** and **Contacts** are gone from the main menu, with their screens and code (frees flash). To call a DMR talkgroup or radio, set it in **Channel edit** (TG and Call type) or call back from the call history (`0`). The last TETRA SDS still shows on the main screen and goes to the PC link; cell, neighbour and signal figures still go to the PC link.
- **New menu order:** Channels, Channel edit, Dual watch, Band scope, Range scan, APRS, Settings, FM radio, Self test, Info, About.
- **More free flash:** the voice codec lookup tables were stored twice (decoder and encoder); each is now stored once. With the menu cleanup the Full build drops from 90.1% to 83.1% of the 1 MB flash (about 72 KB freed). Decoded and encoded audio is unchanged.

---

## v2.2.1 (2026-12-14)

- **DSP changed?** No (`dsp_firmware.bin` unchanged).
- **Channel-list format changed?** Backward-compatible extension. Old lists load unchanged. A list that sets a P25 TX TG needs v2.2.1 firmware; older firmware ignores the TG.

### Highlights
- **P25 TX TG in channel lists:** Conventional P25 channels take `TG(tg)` (`P25_CHANNEL("Rptr", rx, TX(tx), 0x293, TG(1024), TX)`). The **Browser Channel Editor** has a new **TX TG** field next to NAC, and `chlist.py` and `chlist.js` read and write it (byte-identical output). Empty = TG 10.

---

## v2.2.0 (2026-12-14)

- **DSP changed?** No (`dsp_firmware.bin` unchanged).
- **Channel-list format changed?** No. Saved settings and M1–M200 load unchanged; P25 memory channels gain an optional TX talkgroup (unset = TG 10, as before).

### Firmware Highlights
- **VFO = channel:** Routing values (DMR TG/CC/TS/call type, NXDN RAN, P25 NAC & TX TG, YSF DG-IDs, M17 CAN) now come only from the active channel. Before, TX used the channel while the screens, quick keys and call hold used Settings, and the two could disagree. Unset values fall back to the built-in default, never to Settings.
- **Edit VFO:** The VFO is now a channel of its own, editable with **Menu > Channel edit > Edit VFO**. On first boot it is seeded from your old Settings values. The routing items are gone from **Settings**; identity and behaviour (Radio IDs, callsign, admit, hide-encrypted, follow, trunking options) stay there.
- **DMR:** Channels get a **Call** field (group/private).
- **P25:** Channels get their own **TX TG**, editable in the channel editor after NAC.
- **YSF:** The RX DG-ID filter, TX and every screen use the channel's DG-IDs; `*` and the recent-calls Enter write the channel.
- **M17:** RX/TX use the channel's CAN; Settings CAN and PC Link `can` write the M17 channel.
- **D-STAR:** One shared RPT1/RPT2 resolver for TX and screens. Settings RPT1/RPT2 and the Hotspot preset apply in VFO mode only, so memory channels keep their own repeater; `*` no longer overwrites a custom UR.
- **APRS:** An out-of-band saved APRS frequency is cleared on load; PC Link gets a range-checked `af` setter.
- **Fixes:** DMR CC/TS memory-channel marker, chlist RAN clamp, stale digital fields cleared on mode change, and the loaded channel reloads when you save over it.

### Known Limits
- The Browser Channel Editor and `chlist.py` do not edit the P25 TX TG yet; set it on the radio.
- PC Link reads of `can`/`ydgid` still return the Settings seed.

---

## v2.1.0 (2026-12-12)

- **DSP changed?** No (`dsp_firmware.bin` unchanged — skip DSP when updating from v1.0.0–v2.0.1; the Web Flasher now skips identical regions automatically via MD5).
- **Channel-list format changed?** Backward-compatible extension (existing `OCHL` v2 / `DMRC` v2 / `P25X` v1 images continue to load unchanged; new optional fields add per-channel DMR TG/CC/TS/Private, DMR contact flags, NXDN split/RAN/TG/LCN, P25/YSF/D-STAR TX splits, YSF TX DG-ID, and P25_TG `SYS(sysId)`).

### Firmware Highlights
- **FM & General:** Transmit Timeout Timer (**TOT**: 60/120/180 s/Off), FM Busy Channel Lockout (**BCL**: Off/Carrier/Diff tone), **Monitor** & **Reverse** repeater-input check, quick **Mode Picker**, programmable **P1/P2** short/long keys, Digital RX boost & TX mic gain, Key beep & startup sound mute, crash diagnostics reported over PC Link (`crash=`), and `Side key + 0` Band Scope launch from any mode.
- **APRS:** On-radio **Position** beacon (`lat`/`lon`, symbol & path presets, custom comment), on-radio **Message Inbox** & reply, `APZ062` tocall, plus `c62_kiss.py` auto-start (`@A 1`, `--no-autostart`).
- **DMR:** Per-channel TX TG/CC/TS/Private in channel lists, DMR contact flags (`DMR_PRIVATE`, `DMR_BLOCK`, `DMR_PRIO`), Talker Alias decode, on-radio TG filter/lockout, and TX admit control.
- **P25 Phase 1:** Per-channel TX split frequency & effective TX NAC, multi-system `P25_TG(..., SYS(sysId))`, 16-entry RAM talkgroup lockouts, Monitor-All toggle, trunking hang time / emergency bypass / unit-to-unit tuning, patch supergroup/member matching, and unfollowed grant miss diagnostics.
- **YSF, D-STAR & NXDN:** Repeater TX split frequencies for YSF/D-STAR/NXDN, per-channel YSF TX DG-ID, D-STAR reflector quick-link (`REF`/`XRF`/`DCS`), and per-channel NXDN RAN/TG/LCN + TX admit control.
- **TETRA:** On-radio talkgroup Ignore/Save, `Red` (ESC) skips active call, and expanded Field Test screen.

### Web Suite & Tooling Highlights
- **Flash Radio (`#flash`):** Manifest version/date badge + Changelog link, automatic pre-write MD5 skip (saves ~40 s on DSP), one-time backup guard + **Quick Calibration Backup (64 KB)**, **Back Up / Restore Settings & M1–M200 (64 KB)** (`0x2B0000`), calibration mismatch protection on 4 MB restore, USB VID port filtering + *Show all ports* toggle, and USB cable driver links.
- **Channel Editor (`#channels`):** Auto-save to `localStorage` + 1-level **Undo** + confirmation prompts, **Read from Radio** (`0x2C0000`) & 4 MB backup slicing, RFC-4180 **CHIRP CSV & RadioID/OpenGD77 CSV import** + **Export CHIRP CSV**, row reorder/duplicate/sort controls, TX toggles & per-channel digital fields for P25/YSF/DMR/NXDN/D-STAR, and non-blocking amber warnings.
- **Live Monitor (`#monitor`):** Collapsible **Radio Settings** panel (`@s`), firmware version & update-available banner, 5 s connection watchdog, **Side** latch & touch long-press (`>= 600 ms`), **Save PNG** (4× nearest-neighbor), **Record WAV** (8 kHz 16-bit mono PCM), incremental sticky-scroll feed, ISO timestamps, CSV log export, and clickable `aprs.fi` callsign links.
- **Docs:** Restored full **[TETRA.md](TETRA.md)** manual, added `scripts/requirements.txt`, and added **Legal & Responsible Use** guidance.

---

## v2.0.1 (2026-12-11)

- **DSP changed?** No (`dsp_firmware.bin` unchanged).
- **Channel-list format changed?** No.

### Highlights
- Hardware-verified audit hardening across all digital voice codecs, FEC decoders, OpModes, audio codec, NVM, and PCLink.
- SRAM/PSRAM optimization and stability fixes for `ultra62-full.bin` and `ultra62-novoice.bin`.
- Hardened Web Serial flasher, Channel Editor, and Live Monitor in `docs/`.

---

## v2.0.0 (2026-12-11)

- **DSP changed?** No (`dsp_firmware.bin` unchanged from v1.0.0).
- **Channel-list format changed?** Yes (added `DSTAR_CHANNEL` / `OPMODE_DSTAR` and TX flags for `P25_CHANNEL`/`YSF_CHANNEL`).

### Highlights
- **D-STAR DV RX & TX (`S` mode)** with AMBE 3600×2400 voice (`ultra62-full.bin`), late-entry Data Sync, and slow-data header/20-char text recovery.
- **NXDN48 conventional TX** enabled in `ultra62-full.bin`.
- **Standalone on-radio APRS beacons** & canned messages (`#` immediate beacon, auto-beacon timer).
- **On-Radio Channel Editor (`M1–M200`)**, **Dual-Watch / Priority Channel**, and **Custom Range Scanner** with live CTCSS/DCS readout.
- **3-Tab Browser Suite:** added visual **Channel Editor (`#channels`)** and **Live Monitor (`#monitor`)** alongside **Flash Radio (`#flash`)**.
- PSRAM reclamation (15 s Instant Replay + 64 KB TETRA log ring) so all 8 modes + voice + TX fit comfortably together.

---

## v1.0.0 (2026-12-11)

- **DSP changed?** Yes (initial `dsp_firmware.bin` required at `0x100000`).
- **Channel-list format changed?** Initial Ultra 62 `OCHL` v2 + `DMRC` v2 + `P25X` v1 format.

### Highlights
- Initial **Ultra 62** release forked from Super62 / OpenRTX.
- Added **P25 Phase 1** (conventional + trunked control-channel following + conventional TX), **Yaesu System Fusion (YSF)** DN/VW RX & DN TX, **APRS** 1200-baud AFSK/AX.25 RX/TX + KISS-over-TCP bridge (`c62_kiss.py`), **DMR** simplex DMO TX, **Band Scope** waterfall, and the zero-install Web Serial **Flash Radio** tool.
