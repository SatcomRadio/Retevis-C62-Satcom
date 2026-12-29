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
- **Airband AM:** FM mode receives 108-137 MHz as AM. Receive only, no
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

## v2.6.1 (2026-12-29)

- **DSP changed?** No (`dsp_firmware.bin` unchanged).
- **Channel-list format changed?** No. Settings, zones and channels are kept.
- **Tested on the radio?** The channel/zone routing fixes (`channels_fix`) passed
  a full hardware and RF bench test on 439.125 MHz / 1 W (0 crashes/reboots
  across all menus, 14 Settings submenus, zones, Channel Edit, FM, Band Scope,
  Airband RX UI, all 7 digital modes, APRS and Pager). The 8 audit and bench
  fixes below pass 44/44 unit tests and emulator checks, and the final Full Voice
  v2.6.1 image was flashed and readback-MD5 verified on COM17 (2026-12-29);
  on-radio bench retest of the 8 fixes is pending. The No-Voice build was not
  flashed.

### Channels, zones and routing
- **Mixed-protocol zones:** Up/Down and direct keypad jumps step through every
  valid channel in the active zone regardless of protocol, showing the 1-based
  zone slot number (including `Ch<N>` prefixes on digital screens). Pressing
  **Red** from VFO enters digital-only zones cleanly, and switching to a mode
  not present in the active zone returns cleanly to VFO without keeping a stale
  channel name.
- **Stable boot channel persistence:** saved zone channels are persisted by
  zone slot (`MEMCH_PERSIST_FLAG`) so external channel-list or zone edits never
  shift the active channel onto the wrong slot or mode on reboot.
- **Same-frequency digital channel changes:** DMR, NXDN, P25, YSF and D-STAR
  reset their decoders cleanly on channel or routing changes even on the same
  frequency, and DMR Enhanced Privacy key lookups only apply to read-only
  channel-list entries (never zone channels or VFO).
- **Channel-list safety:** incompatible Super62 channel lists (mode 6 or `TGFM`
  extension) are rejected safely on boot, and invalid channels are hidden from
  **Menu > Channels**.
- **Held-key repeat:** `event_t.payload` widened to 31 bits so `kbd_msg_t.repeat`
  (bit 30) is preserved and blocked cleanly on non-repeat screens.

### Fixes from audit and hardware bench (2026-12-29)
- **Settings > FM and Tone Picker on digital channels:** channel-specific FM
  settings (`Width`, `TX tone`, `RX tone`, `TSQ`) now display `FM only` and
  refuse edits whenever a digital mode is active, preventing corruption of the
  shared digital `channel_t` union and accidental flash writes. Global items
  (`Squelch`, `TX #`, `Save calls`) remain editable.
- **Settings > P25 > Private calls:** fixed inverted `On` / `Skip` label so it
  matches the receiver (`p25FollowUu`: `0` = follow / `On`, `1` = `Skip`).
- **Settings > Reset to defaults:** now resets VFO/memory state, bank, reverse,
  step index, mode caches, backlight, NXDN/APRS runtime filters, requests a
  quick save, and syncs RTX so leaving menus lands cleanly in VFO mode.
- **Receive-only (`rx_only`) consistency:** airband (108–137 MHz), out-of-TX-band,
  TETRA, P25 site, and receive-only D-STAR VFO channels keep `rx_only` set
  across mode switches, keypad/step tuning, `Edit VFO`, Band Scope, and Range
  Scan, and clear it when tuning back into a transmit band.
- **Settings > Repeater > Offset:** syncs RTX when a valid offset is applied,
  and exits edit mode with a warning toast (`Airband RX only` / `Offset out of
  band`) when rejected.
- **Channel edit save:** saving into a later slot preserves the remembered
  active slot (`lastMemoryIndex`) across VFO/memory toggles.
- **Settings > Radio:** `P1`/`P2` short and long key rows show their action
  names on builds without `CONFIG_TORCH` or `CONFIG_REPLAY` instead of `0Hz`.
- **M17 VFO/memory toggle:** short **Red** (`ESC`) while idle in M17 now
  toggles VFO ↔ memory mode instead of always triggering `Skipped`; active
  decoded calls (`lsfOk`) still skip.

---

## v2.6.0 (2026-12-24)

- **DSP changed?** No (`dsp_firmware.bin` unchanged).
- **Channel-list format changed?** No. Settings, zones and channels are kept.
- **Tested on the radio?** Yes, on the bench with a HackRF on 439.125 MHz: FM,
  DMR, NXDN, P25, YSF, D-STAR, APRS, receive in M17, TETRA and the pager, the
  menus, zones and scans. **Not tested on the radio:** airband audio (there
  was no signal to hear), M17 transmit and the microphone noise gate (both need
  the radio's own microphone), the time-out timer and the low battery screen.
  The No-Voice build was not flashed.

**Update from v2.5.0 if you use memory mode:** v2.5.0 can overwrite saved
channels (see below).

### New
- **AM airband receive, 108 to 137 MHz:** in FM mode, a receive frequency in
  the airband is demodulated as AM by itself, in the VFO, saved channels,
  scans, dual watch and the band scope. **Receive only:** transmit is refused
  there in every mode. **Step** gains 8.33 kHz.
- **Zones for P1 / P2:** a new action in **Menu > Settings > Radio** opens the
  zone list from the main screen. **Red** or the same key closes it. The key
  choices already saved stay as they are.

### Fixes found on the bench
- **Saved channels overwritten (also in v2.5.0):** in memory mode, changing to a
  mode the zone has no channel for wrote the new mode over the saved channel
  a few seconds later. Range scan and Band scope could do it too, when they
  passed the channel's frequency. Now only your own edit of a channel is saved.
  A channel already overwritten does not come back: check your zones, and
  restore them from a backup.
- **CTCSS above 208 Hz (wrong since v2.0.1):** tones from 210.7 to 254.1 Hz were
  sent and received as another tone.
- **PTT in a menu:** transmits at once, as intended. Before, it often showed
  **RX only**. Receive-only channels stay refused.
- **Low battery screen:** PTT is refused there, as intended, and the screen goes
  away by itself once the battery is charged. Any key still skips it.
- **Tone picker:** all digits of a tone can be typed, such as 2541 for 254.1.
- **TETRA keypad:** keys work again on a channel without a signal. Before,
  almost every press was lost.
- **DMR talkgroup hold:** calls to other talkgroups and private calls are now
  silent too, not only hidden on the screen.
- **DMR private reply:** the 10 seconds to answer with PTT run from the end of
  the call, not from its start, and the screen shows the station you call.
- **YSF:**
  - **Red** during a call also stops its sound.
  - A transmit DG-ID that differs from the receive one shows as a yellow **DG**
    badge.
  - Transmit deviation raised from 1965 Hz to 2550 Hz (standard: 2700 Hz).
- **Self test:** holding `#` or `*` moves one page, not two.
- **Info:** **Used heap** shows the real value, not always 0.
- **TETRA log:** the `signal` line is no longer cut before the `cpu` time, which
  is now the longest of the last 10 seconds, not since power on.

### Other fixes
- **FM receive after a short PTT:** the radio no longer stays deaf.
- **Channel changes within a mode:** M17 and P25 take over the new channel's CAN
  or NAC at once, also on the same frequency. DMR, NXDN and YSF try again when
  receiving does not start the first time.
- **Zones:**
  - The channel in use stays right when a slot is saved, overwritten or deleted.
  - Up / Down no longer stick on receive-only or out-of-band channels.
  - An empty zone goes back to the VFO with a message.
  - Zone scan also starts from a mode it cannot scan, and shows **SCAN** while
    it holds on a signal.
  - Lists of more than 255 channels work in **Menu > Channels**.
- **Saving:** a channel edit still waiting is written when the radio is turned
  off, and a zone change only counts once it is in the flash.
- **M17 microphone:** the audio now goes through a low-pass filter before the
  voice codec. Before, sound above 4 kHz folded into the speech. Loud peaks
  are rounded off instead of cut.
- **Microphone noise gate (Full build):** with the digital mic gain on
  **Auto**, DMR, NXDN, P25, YSF and D-STAR send silence while nobody speaks,
  not amplified microphone noise.
- **NXDN:** transmit and receive use the pulse shape of the NXDN standard.
  Receive also follows the DC offset within a frame, and keeps the signal
  polarity once a message has decoded.
- **DMR:** the default talkgroup is 9, not 37270, when the channel sets none.
- **TETRA:**
  - A call whose setup was missed no longer shows the talkgroup and talker of
    the call before.
  - Direct mode (DMO) speech is no longer dropped.
  - The radio stays on a VFO frequency with no known neighbour cell, and on a
    direct mode channel, unless you ask for a search.
  - Automatic frequency correction is steadier on weak signals.
- **Repeater offset:** a new offset keeps the direction in use. Before, it
  always went up.
- **PC Link:** sends silence, not noise, while the broadcast FM radio plays.
- **Channel lists:** a channel with a mode this firmware does not know is never
  selected.
- **Memory:** about 290 kB of PSRAM freed. The Full build now uses 65.6%
  (81.8% before).

### Known Limits
- **TETRA without a signal:** the screen refreshes slowly while the radio looks
  for one.
- **Range scan** does not show a CTCSS tone of 254.1 Hz. Tone squelch on 254.1 Hz
  works.

### Credits
- From or based on [Super62](https://github.com/jkzh0u/Super62) by jkzh0u: the
  M17 microphone filter, the noise gate, the NXDN changes, the PSRAM saving, the
  quiet PC Link, and the TETRA fixes for missed call setups, staying on the
  frequency and frequency correction. The idea of AM receive too.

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
