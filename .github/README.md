<!--
 - SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 -
 - SPDX-License-Identifier: GPL-3.0-or-later
-->

<!--
 - Made by scripts/c62/sync_readme.py from scripts/c62/README.md: edit that
 - file, then run the script.
-->

> **Ultra 62** — multi-mode firmware for the Retevis C62, forked from
> [Super62](https://github.com/jkzh0u/Super62) / [OpenRTX](https://github.com/OpenRTX/OpenRTX).
> **[One-Click Web Flasher](https://ralfstingervip.github.io/Retevis-C62-Ultra62/)** ·
> **[GitHub Repo](https://github.com/ralfstingervip/Retevis-C62-Ultra62)** ·
> OpenRTX README: [README.md](../README.md) · Source: [scripts/c62/README.md](../scripts/c62/README.md)

# Ultra 62 v2.6.1 for the Retevis C62

Open-source firmware that turns the Retevis C62 into an 8-mode analog and
digital radio and scanner. Based on [Super62](https://github.com/jkzh0u/Super62)
and [OpenRTX](https://github.com/OpenRTX/OpenRTX).

## ⚡ [Open the Web Flasher](https://ralfstingervip.github.io/Retevis-C62-Ultra62/)

Flash, back up, edit channels and watch the radio live, all in Chrome or Edge.
Nothing to install.

- **Latest release:** [GitHub Releases](https://github.com/ralfstingervip/Retevis-C62-Ultra62/releases)
- **Desktop app (Windows):** [C62 Programmer](https://github.com/ralfstingervip/Retevis-C62-Programmer)
- **Docs:** [Flashing guide](../scripts/c62/FLASHING.md) · [First-flash checklist](../scripts/c62/FIRST_FLASH.md) · [Changelog](../scripts/c62/CHANGELOG.md) · [TETRA manual](../scripts/c62/TETRA.md)

---

## Features

### Radio

- Redesigned dark UI across all screens: rounded cards, cyan focus accent,
  tinted status badges, vector battery/signal/lock icons, segmented meters,
  and a new animated-style beacon splash screen.
- AM airband receive, 108 to 137 MHz (see [Airband](#airband)).
- FM receive and transmit, CTCSS / DCS tones, repeater shift, 12.5 / 25 kHz.
- Airband AM receive, 108-137 MHz, tuned in FM mode.
- Noise reduction for received FM and AM, 10 levels each, and the factory
  firmware's own if you have a dump of it (see "Factory noise reduction").
- Squelch 0-9 on signal, noise and glitches, set for VHF and UHF apart.
- 5 to 10 W, from the radio's own factory calibration, adjustable from the PC.
- Monitor (open squelch) and Reverse (listen on the repeater input).
- Time-out timer (60 / 120 / 180 s), busy channel lockout (carrier or tone).
- VOX, DTMF and 1750 Hz tone burst.
- Talk Permit and Roger beeps, signal meter with squelch marker.
- Fast Copy: copy a nearby radio's frequency and tone (long `*`).
- 20 zones of 100 channels (2000 in all), named and edited on the radio.
- A channel list for all 8 modes, made on the PC (separate from the zones).
- Mode picker and two programmable keys (P1 / P2, short and long).
- Instant Replay: play back the last 15 s of received audio, in any mode.
- Call history (`0`) in every mode.
- Torch (the top LED), even with the screen asleep.
- Broadcast FM radio, 87.5–108 MHz, with seek and 9 presets.
- Digital RX boost, mic gain, key beep and startup sound settings.
- Settings, frequency and mode are saved by themselves after 5 s.

### Digital modes

| Mode | Key | Receive | Transmit |
|---|---|---|---|
| M17 | `M17` | Yes (Codec2 voice) | Yes |
| DMR | `D` | Yes | Simplex / hotspot (DMO) |
| D-STAR DV | `S` | Yes | Yes, incl. repeaters and hotspots |
| P25 Phase 1 | `P` | Conventional and trunked | Conventional only |
| Yaesu System Fusion | `Y` | DN and VW | DN |
| NXDN48 | `N` | Conventional and NEXEDGE trunked | Conventional |
| TETRA | `T` | TMO and DMO, clear speech | No (receive only) |

- DMR: Talker Alias, timeslot filter, colour code lock, talkgroup lockouts.
- P25: follows trunked control channels, hunts other control channels, shows
  encrypted calls and mutes them, talkgroup lockouts.
- YSF: DG-ID filter and lock, callsigns on screen.
- D-STAR: late entry, header and 20-character text, reflector quick-link.
- TETRA: follows calls across carriers, roams between cells, saves calls to
  flash, talkgroup filters, last SDS on screen.

### Full or No-Voice

There are two firmware files. They differ only in the voice codecs (vocoders)
for DMR, NXDN, P25, YSF and D-STAR.

| | `ultra62-full.bin` | `ultra62-novoice.bin` |
|---|---|---|
| FM, APRS, Pager, scanning, zones | Yes | Yes |
| M17 voice (Codec2) | Yes | Yes |
| TETRA voice (OpenACELP) | Yes | Yes |
| DMR, NXDN, P25, YSF, D-STAR **voice** | Yes (AMBE / IMBE) | No, data and call info only |
| DMR, NXDN, P25, YSF, D-STAR **transmit** | Yes | No |
| Patent-free | No | Yes |

### Scanning

- Band scope: live spectrum and waterfall, from any mode (`Side key + 0`).
- Range scan: scan any span with your own step, shows the CTCSS / DCS tone.
- Zone scan: scan the channels of the current zone (`P2`).
- Band scan in VFO mode (`P2`).
- Dual watch: check a priority frequency while idle on FM.

### APRS and Pager

- APRS: decode 1200 baud packets, heard list, message inbox.
- APRS transmit: position and status beacons, message replies, no PC needed.
- Pager (receive only): POCSAG (512 / 1200 / 2400) and FLEX (1600 / 3200 /
  6400).

### PC tools

- [Web Flasher](https://ralfstingervip.github.io/Retevis-C62-Ultra62/):
  flash, back up, Channel Editor, Zones editor, Live Monitor (screen with PNG
  screenshot, audio with WAV recording, keypad, settings, call and APRS log).
- [C62 Programmer](https://github.com/ralfstingervip/Retevis-C62-Programmer):
  Windows app for flashing, backup, settings, APRS to aprs.fi and APRS sent
  from the PC, and a live remote view.
- `scripts/c62_kiss.py`: APRS KISS-over-TCP bridge for YAAC, Xastir,
  APRSIS32 or PinPoint.
- `scripts/chlist.py`: build a channel list (`channels.bin`) from a text file.
- `scripts/c62_log.py`: save the radio's live receive log.
- On the radio, **Menu > Self test** checks the BK4819 and BK1080 chips,
  PSRAM, DSP, audio, battery and channel list, and shows live RSSI / mic,
  the keypad and BK4819 registers. It changes nothing.

---

## Getting started

1. Get a 2-pin Kenwood USB programming cable (the usual Baofeng / Retevis one).
2. Open the [Web Flasher](https://ralfstingervip.github.io/Retevis-C62-Ultra62/#flash)
   in Chrome or Edge.
3. Put the radio in **burn mode**: radio off, cable in, hold the lower side
   key (below PTT), switch on, wait 1 s, let go. The screen stays dark.
4. Click **Back Up Radio (4 MB)** and keep the file safe. It holds your
   radio's own calibration and is the only way back to the stock firmware.
5. Enter burn mode again, pick **Full** or **No-Voice**, add
   `dsp_firmware.bin` the first time, and flash. Never press PTT while
   flashing.
6. Switch on as normal and open **Menu > Self test**.
7. Set your callsign and IDs in **Menu > Settings**, then load channels with
   the [Channel Editor](https://ralfstingervip.github.io/Retevis-C62-Ultra62/#channels).

More detail:

- [FLASHING.md](../scripts/c62/FLASHING.md): cables and drivers, `cskburn` on the command
  line, what an update keeps, going back to stock, troubleshooting.
- [FIRST_FLASH.md](../scripts/c62/FIRST_FLASH.md): a checklist to test each mode after the
  first flash.
- [CHANGELOG.md](../scripts/c62/CHANGELOG.md): what changed in each release.
- [TETRA.md](../scripts/c62/TETRA.md): the full TETRA manual.

---

## Safe and legal use

- You need a licence to transmit. Check your local band plan first.
- TETRA and trunked P25 sites are receive only in the firmware.
- Pager messages can be private by law. Only receive what you may.
- The C62 is made for 137–174 MHz and 400–480 MHz. It receives and
  transmits on 100–180 and 200–600 MHz (not in the airband): outside those
  the output power and harmonics are not known, so check them and your licence
  first.
- Keep an antenna or dummy load on before pressing PTT.

---

## Keys

| On the radio | Name here |
|---|---|
| Green key (top left) | **Green** / Enter (opens the menu) |
| Red key (top right) | **Red** / ESC (back, cancel, VFO / memory) |
| Round rocker | **Up** / **Down** |
| P1 / P2 | Torch / Zone scan (long P2: Instant Replay) |
| Side button below PTT | **Side key** |

### Main screen

| Key | Action |
|---|---|
| **Green** | Open the menu |
| **Red** | FM: VFO / memory (long **Red** in TETRA). Digital: skip the call |
| **Up** / **Down** | VFO: step the frequency. Memory: next channel in this mode |
| **1–9** | VFO: type a frequency (7 digits, or **Green** early). Memory: type a channel number |
| Long **1–9** | Same as **Side key + number** (long **9** also unlocks the keypad) |
| **0** | Call history or recent calls (TETRA: calls list) |
| Long **0** | Scan, as **P2** (TETRA: best-signal cell search) |
| Long **\*** | FM: Fast Copy |
| **P1** | Torch on / off |
| **P2** | Memory: scan the current zone. VFO: scan the band. Again to stop |
| Long **P2** | Instant Replay (again for older; **Red** stops) |

P1 and P2 (short and long) can be changed in **Menu > Settings > Radio**:
Torch, Monitor, Replay, Scan, Power, Mode, Scope, Lock, Dual watch, None or
Zones. **Zones** opens the zone list of **Menu > Zone** from the main screen:
**Green** picks a zone, **Red** or the same key closes it.

### Side key shortcuts

Hold **Side key** and press a key. A long press on **Side key** alone latches
it; press it again to unlatch.

| Side key + | Action |
|---|---|
| **5** | Mode picker: FM, M17, T, D, N, P, Y, S (press 1–8, or Up / Down and Green) |
| **1 / 2 / 3** | FM: tone mode / tone down / tone up |
| **4** | FM: 12.5 / 25 kHz. DMR: timeslot |
| **6** | Power (5 to 10 W) |
| **7 / 8** | Brightness down / up |
| **9** | Lock / unlock the keypad |
| **0** | Band scope (from any mode) |
| **\*** | Monitor (open squelch) on / off |
| **#** | FM split channel: Reverse on / off |

### Digital mode keys

| Mode | `#` | `*` | **Red** | `0` |
|---|---|---|---|---|
| P25 (`P`) | Hold / release the talkgroup | Lock / unlock the NAC | Skip call | Recent calls |
| YSF (`Y`) | — | Lock / unlock the DG-ID | Skip call | Recent calls |
| D-STAR (`S`) | — | — | Skip call | Recent calls |
| DMR (`D`) | Timeslot filter (both / TS1 / TS2) | Lock / unlock the colour code | Skip call | Call history |
| NXDN (`N`) | — | — | Skip call | Call history |
| TETRA (`T`) | Next TG filter (long: hold TG) | Previous TG filter (long: signal figures) | Skip call (long: VFO / memory) | Calls list (long: cell search) |

---

## Menu

The menu, in order: **Channels, Zone, Channel edit, Dual watch, Band scope,
Range scan, APRS, Pager, Settings, FM radio, Self test, Info, About**. In the
menu, a number key jumps to that entry (`Menu`, `2` is Zone).

### Zone and Channel edit

- 20 zones of 100 channels. A zone name has up to 15 characters (`Zone 1` …
  `Zone 20` until named).
- Memory mode shows the channel list first, then the used channels of the
  current zone. The zone name shows on the top bar (FM, M17, DMR, D-STAR).
- **Menu > Zone** lists the zones with their channel count (`*` marks the
  current one). **Green** makes a zone current and opens its first channel.
- **Menu > Channel edit**: pick a zone, then **Channels** (its 100 slots),
  **Rename** or **Use this zone**. **Edit VFO** edits the VFO's own settings.
- In the slots: type `1–100` to jump, `#` for the next empty slot, `*` for the
  next used one. **Green** on a slot: **Edit fields**, **Save VFO here**,
  **Go to channel**, **Delete slot**. Slots show as `Z2-15` (zone 2, slot 15).
- Fields: Name, Mode, RX / TX frequency, Bandwidth, Power, RX only, CTCSS /
  DCS, DMR CC / Slot / TG / Call, P25 NAC / TX TG, YSF DG-ID, NXDN RAN / TG,
  M17 CAN.
- Fast Copy `#` saves to the first free slot of the current zone.
- **Zone scan (P2)** needs at least 2 used channels. Up / Down turn it,
  **Green** while paused stays there, any other key stops it back where it
  started. **Menu > Settings > Scan**: **Resume** (Carrier, Time 2 / 5 / 10 /
  15 / 30 s, Stop), **Speed** (Fast, Normal, Slow) and **Modes** (this mode or
  all).
- Zones are stored at `0x380000` (192 KiB). The PC Programmer and the website
  read and write them in burn mode. On the first start of v2.4, the old
  `M1–M100` become Zone 1 and `M101–M200` Zone 2.

### Settings or channel?

Your identity (callsign, Radio / Unit ID) and radio-wide behaviour live in
**Settings**. Routing (talkgroup, colour code, timeslot, RAN, NAC, DG-ID, M17
CAN) belongs to the channel. In VFO mode the VFO is its own channel: change it
with the main-screen keys or **Menu > Channel edit > Edit VFO**. An empty
channel field means the built-in default (TG default; CC, RAN, NAC, DG-ID
Any), never a value from Settings.

### Airband

In FM mode, any receive frequency from 108 MHz up to 137 MHz is demodulated as
AM, and the badge says `AM` instead of `FM`. There is nothing to set: type
118.1 in the VFO, or save a channel there. Scans, dual watch and the band
scope work in it too.

- Receive only. PTT, VOX and the PC never transmit there, in any mode.
- CTCSS / DCS tones are ignored, the carrier squelch works as usual.
- **Step** has 8.33 kHz, on the airband's 25 / 3 kHz raster. The display shows
  the true frequency: channel name 118.010 is 118.00833 MHz.
- There is no gain control made for AM: expect distortion on very strong
  signals. The radio is rated from 137 MHz up, so it may hear less well here.

### Dual watch

Set a priority frequency and switch it on in **Menu > Dual watch**. While idle
on FM, the radio checks it now and then and stays on it when it is busy
(`DW` / `DW RX` on screen).

### Range scan

Set **Lower freq**, **Upper freq** and **Step**, then **Start**. It shows the
CTCSS / DCS tone of what it finds. Up / Down skip, **Green** tunes the VFO to
the signal.

### Band scope

- Works from any mode: it switches to FM for the sweep and goes back to your
  mode on exit.
- Set **Center**, **Bandwidth** (200 kHz to 20 MHz) and **Step** (1 to
  100 kHz), then **Start**.
- 80-bar spectrum and a 16-colour waterfall. Up / Down move the listen
  cursor, `*` / `#` zoom, **Green** tunes the VFO to the cursor, **Red** exits.
- Cursor audio follows squelch (green `RX`), and is silent at squelch 0
  (`SQx MUTE`). In the airband, which goes by signal alone, also at 1–6: the
  C62 noise floor is about -101 to -104 dBm.

### APRS

- 1200 baud AFSK / AX.25, receive and transmit (TX at ±3.0 kHz deviation).
- Pick a **Preset** or type a **Custom** frequency, then **Start**. Presets:
  Australia 145.175, N. America 144.390, Europe 144.800, New Zealand 144.575,
  China 144.640, Japan 144.660, Brazil 145.570, Argentina 144.930, Philippines
  144.740, ISS 145.825, UHF R1 432.500.
- Beacons without a PC: set **SSID**, **Position** (lat / lon), **Symbol**,
  **Path** (`WIDE1-1`, `WIDE1-1,WIDE2-1`, `WIDE2-1`, `ARISS`, Direct),
  **Comment**, **Message** (6 canned) and **Auto Bcn** (Off / 1 / 5 / 10 /
  15 min). Press `#` on the APRS screen to send a beacon now. These can also
  be set from the Live Monitor.
- The screen shows the heard list (callsign, age, type), the AF level and an
  **Inbox** for messages to you. **Green** on a station shows its position,
  Mic-E, status or message. Telemetry frames are not decoded on the radio.
- PC bridge for YAAC, Xastir, APRSIS32 or PinPoint. It starts APRS on the
  radio by itself (`--no-autostart` to stop that):

  ```bash
  pip install -r Retevis-C62-Ultra62/scripts/requirements.txt
  python3 Retevis-C62-Ultra62/scripts/c62_kiss.py --port /dev/ttyUSB0            # KISS-TCP on localhost:8001
  python3 Retevis-C62-Ultra62/scripts/c62_kiss.py --port /dev/ttyUSB0 --monitor  # live TNC2 monitor
  python3 Retevis-C62-Ultra62/scripts/c62_kiss.py --port /dev/ttyUSB0 --send-test N0CALL "C62 test"  # send one test frame
  ```

- TX waits for a clear channel (100 ms slots) and only works on 144–148 MHz
  and 420–450 MHz.

### Pager

- Receive only. PTT does nothing while the pager runs.
- **Protocol** (FLEX / POCSAG), **Speed** (Auto or a fixed rate, kept per
  protocol) and **Freq** (any frequency the radio receives; default
  148.8125 MHz) are saved. **Start** opens the log.
- The log shows protocol, speed, frequency, message count and AF peak, then
  the messages newest first: age, RIC / capcode, type (`T` tone, `N` numeric,
  `A` alphanumeric, `B` binary), bit rate and text. Up / Down scroll, **Red**
  stops. The last 32 messages stay until power off.
- Tested on the radio on the bench (2026-12-24) with generated POCSAG and FLEX
  signals at all speeds. The decoders also match multimon-ng on generated
  signals, and FLEX 1600 on an off-air HackRF recording.

---

## Digital mode notes

### D-STAR (`S`)

- 4800 baud GMSK. Late entry: header and 20-character text are recovered when
  you tune in mid-call. AMBE voice in the Full build.
- Transmit (Full build): set **UR**, **RPT1**, **RPT2**, **Reflector**
  (`REF` / `XRF` / `DCS` + number + module) and **Power** in
  **Menu > Settings > D-STAR**, then press PTT on the VFO or a D-STAR channel
  that is not RX only.
- Simplex: leave RPT1 and RPT2 empty, UR = `CQCQCQ`.
- Pi-Star / MMDVM hotspot (70 cm): RPT1 = hotspot callsign padded to 7
  characters + `B` (e.g. `N0CALL B`), RPT2 = callsign + `G` (`N0CALL G`),
  UR = `CQCQCQ` (or `REF001CL` to link, `       U` to unlink).
- RPT1 / RPT2 in Settings apply to the VFO only. A memory channel takes RPT1
  from its name (e.g. `DG1 B`) or goes direct.

### P25 Phase 1 (`P`)

- 4800 baud C4FM, IMBE voice in the Full build. Encrypted calls are detected
  and muted.
- Trunked: tune a control channel, or a `P25_SITE` entry with several. Shows
  WACN / SYS / RFSS / SITE and control-channel quality, follows clear voice
  grants, skips encrypted ones, hunts other control channels if the main one
  fades. 16 talkgroup lockouts in RAM, Monitor-All, patch supergroups, and
  talkgroup names per system (`SYS(sysId)`).
- Transmit, conventional only (Full build): set **NAC** (hex; empty sends
  `293`) and **TX TG** per channel; **Radio ID** in **Menu > Settings > P25**.
  Repeater split: `P25_CHANNEL("Rpt", rx_hz, TX(tx_hz), nac, TG(tg), TX)`.
  Trunked sites stay receive only.

### Yaesu System Fusion (`Y`)

- Decodes DN (AMBE+2) and VW (IMBE) frames. Shows callsigns and DG-ID. Filter
  by DG-ID with `*` or per channel.
- Transmit DN (Full build): **TX DG-ID** (00–99) per channel, **Callsign** and
  **Radio ID** in **Menu > Settings > YSF**. For Pi-Star DGIdGateway, set TX
  DG-ID to the room's DG-ID (or `00` for a static room) and mark the channel
  `TX`. Simplex and repeater splits both work.

### DMR (`D`)

- Repeaters and simplex, AMBE+2 voice in the Full build. Contact names with
  `DMR_ID` (optional `DMR_PRIVATE`, `DMR_BLOCK`, `DMR_PRIO(n)`).
- Transmit is simplex DMO only (Full build): direct QSOs and simplex hotspots
  (Pi-Star / MMDVM). Repeater (two-slot TDMA) timing is not done. Set **TX
  TG**, **Call** (group / private), **CC** and **Slot** per channel; **Radio
  ID** and **Admit** in **Menu > Settings > DMR**.

### NXDN48 (`N`)

- Conventional and NEXEDGE Type-C trunked, RAN filter, talkgroup names
  (`NXDN_ID`).
- Transmit, conventional (Full build): RAN and TX TG per channel, Unit ID and
  Admit in **Settings > NXDN**.

### TETRA (`T`)

- TMO downlink and DMO on 400–480 MHz, OpenACELP clear speech in every build.
- Saved calls (`0`), Ignore / Save talkgroups on the radio, last SDS on the
  main screen, 64 KB receive log.
- See [TETRA.md](../scripts/c62/TETRA.md) for everything else.

---

## Custom channel lists

The channel list has its own flash area (`0x2C0000`, up to 64 KB), so you can
change channels and talkgroup names without reflashing the firmware.

> **Super62 and Ultra 62 channel lists are not interchangeable.** A list made
> for Super62 (with its `chlist.py` or the jkzhou.ca editor) loads here without
> an error, and the other way round, but channels can show the wrong mode or
> talkgroup, or be skipped. The mode numbers differ (P25 is 6 and D-STAR 7 in
> Super62, 7 and 9 here) and the DMR fields are packed differently. Make the
> list again with the tools of the firmware you run.
>
> **Going from Ultra 62 to Super62 0.8.0 or newer can overwrite your zones:**
> its channel editor and log use the same flash, from `0x380000`. Back up the
> radio first, and after the switch use **Default Settings** in the Settings menu,
> because the two firmwares store their settings differently.

- **Easiest:** the [Channel Editor](https://ralfstingervip.github.io/Retevis-C62-Ultra62/#channels)
  edits all 8 modes and talkgroup names, imports `.h`, `.bin`, CHIRP CSV or
  RadioID CSV, and flashes `channels.bin` in one click.
- **Text file:** start from [`channels/example.h`](../scripts/c62/channels/example.h),
  [`channels/gmrs_example.h`](../scripts/c62/channels/gmrs_example.h) or
  [`channels/ttc_tetra.h`](../scripts/c62/channels/ttc_tetra.h) (a full TETRA example):

```c
// FM (name, rx_hz, tx_hz [0 = RX only], bw_hz [12500/25000], rx_tone, tx_tone)
FM_CHANNEL("2m Calling", 146520000, 146520000, 25000, 0, 0)
FM_CHANNEL("70cm Rptr",  443150000, 448150000, 12500, 1035, 1035)

// P25 Phase 1 conventional (optional TX split, NAC & TX TG) & trunked site + aliases
P25_CHANNEL("P25 Conv",  439125000, 0x293, TX)
P25_CHANNEL("P25 Rptr",  443150000, TX(448150000), 0x293, TG(1024), TX)
P25_SITE("Metro P25",    439125000, 439137500)
P25_TG(1024, "Dispatch", P25_ALLOW | P25_PRIORITY(5), SYS(0x100))
P25_RID(123456, "Unit 1")

// Yaesu System Fusion (name, rx_hz [, tx_hz | +/-shift][, rx_dgid [, tx_dgid]][, TX|RX_ONLY])
YSF_CHANNEL("YSF Local", 439125000, 0, TX)

// D-STAR DV (name, rx_hz [, tx_hz | +/-shift][, TX | RX_ONLY])
DSTAR_CHANNEL("DSTAR Simp", 433612500, TX)
DSTAR_CHANNEL("DSTAR Rptr", 443250000, +5000000, TX)

// DMR simplex DMO & contacts (optional TG, CC, TS, PRIVATE, TX/RX_ONLY)
DMR_CHANNEL("DMR Simp",  441000000, "", 99, 1, 1)
DMR_CHANNEL("DMR Rptr",  443850000, "", RX_ONLY)
DMR_ID(3020, "Regional", DMR_PRIO(5))

// TETRA carriers (400-480 MHz C62 UHF band), filters & talkgroups
CPS_CHANNEL("TETRA 1",   421012500, OPMODE_TETRA)
TETRA_FILTER(OPS, "Operations")
TETRA_ID(1001, "Dispatch", TF(OPS) | TF_PRIORITY(5))

// NXDN48 (optional TX split, RAN, TG, LCN(n), TX/RX_ONLY)
NXDN_CHANNEL("NXDN Ch1", 160830000)
NXDN_CHANNEL("NXDN TX",  433500000, 1, 100, TX)
NXDN_ID(100, "Dispatch")
```

Build and check it with Python 3 (no extra packages):

```bash
python3 Retevis-C62-Ultra62/scripts/chlist.py my_channels.h -o channels.bin
python3 Retevis-C62-Ultra62/scripts/chlist.py --show channels.bin
```

Then flash `channels.bin` at `0x2C0000` with the Web Flasher or `cskburn`
([FLASHING.md](../scripts/c62/FLASHING.md)).

---

## Build with Docker

You need Docker and git (on Windows, inside WSL2). The image holds Zephyr SDK
0.16.8, `west`, CMake, Ninja and Meson.

```bash
mkdir c62-ws && cd c62-ws
git clone https://github.com/ralfstingervip/Retevis-C62-Ultra62.git

# Build the toolchain image once (~2 GB)
docker build -t openrtx-c62 Retevis-C62-Ultra62/scripts/c62

# Default patent-free build (downloads ListenAI Zephyr fork on first run)
docker run --rm -it --user "$(id -u):$(id -g)" \
    -v "$PWD":/work openrtx-c62

# Full Voice + Digital TX build (DMR + NXDN + P25 + YSF + D-STAR voice & TX)
docker run --rm -it --user "$(id -u):$(id -g)" \
    -v "$PWD":/work openrtx-c62 c62-build \
    -DC62_DMR_VOICE=ON -DC62_DMR_TX=ON \
    -DC62_NXDN_TX=ON \
    -DC62_P25_VOICE=ON -DC62_P25_TX=ON \
    -DC62_YSF_VOICE=ON -DC62_YSF_TX=ON \
    -DC62_DSTAR_VOICE=ON -DC62_DSTAR_TX=ON
```

The files land in `Retevis-C62-Ultra62/build_c62/zephyr/`:

| File | Flash at |
|---|---|
| `zephyr.bin` | `0x000000` |
| `dsp_firmware.bin` | `0x100000` |
| `channels.bin` (when `-DC62_CHANNELS=` is set) | `0x2c0000` |

Every push to GitHub also runs the **Build C62** workflow, which makes both
variants and the Windows app ([`desktop/`](../desktop)) with them built in.
They are on the run's page, under *Artifacts* (you have to be signed in). A
`v*` or `ultra62-v*` tag also makes a draft release with the files.

### Factory noise reduction

The network of the factory firmware's noise reduction is the maker's and is not
in this repository. Put a 4 MB dump of your own radio, made before the first
flash, at `factory/factory_radio_2.bin` (git ignores `factory/`) and the build
also makes, in `build_c62/zephyr/`:

- `ultra62_nr.bin`: firmware and DSP in one file. In the Web Tools pick it as
  **Custom Firmware (.bin)**.
- `dsp_firmware_nr.bin`: the DSP's part alone, for `0x100000`.

Then choose **Factory**, past 10, in **DNS RX** or **AM DNS RX**. The Self test
shows its state. Such files are for that radio only: do not share them.

`python3 scripts/c62/flasher_html.py [--image FILE.bin] OUT.html` puts the Web
Tools and the firmware in one `.html` that works offline; the same applies to it
with such an image inside. `nr_addon.py` compiles the DSP's part (`nr_dsp.c`).

### CMake options

CMake keeps options in `build_c62`. Pass an option again to change it, or
delete `Retevis-C62-Ultra62/build_c62` for a clean build.

| Option | Default | Effect |
|---|---|---|
| `C62_DSTAR` | `ON` | D-STAR DV 4800 baud GMSK receive mode (`S`) |
| `C62_DSTAR_VOICE` | `OFF` | D-STAR AMBE 3600×2400 voice decode/encode (`mbelib-neo`) |
| `C62_DSTAR_TX` | `OFF` | D-STAR DV transmit (add `C62_DSTAR_VOICE=ON` for voice) |
| `C62_P25` | `ON` | P25 Phase 1 receive mode (`P`) |
| `C62_P25_TRUNK` | `ON` | P25 Phase 1 trunked control-channel following & multi-CC hunting |
| `C62_P25_VOICE` | `OFF` | P25 IMBE 7200×4400 voice decode/encode (`mbelib-neo`) |
| `C62_P25_TX` | `OFF` | P25 Phase 1 conventional transmit (add `C62_P25_VOICE=ON` for voice) |
| `C62_YSF` | `ON` | Yaesu System Fusion receive mode (`Y`) |
| `C62_YSF_VOICE` | `OFF` | YSF AMBE+2 (DN) & IMBE (VW) voice decode/encode (`mbelib-neo`) |
| `C62_YSF_TX` | `OFF` | YSF DN transmit (add `C62_YSF_VOICE=ON` for voice) |
| `C62_DMR` | `ON` | DMR receive mode (`D`) |
| `C62_DMR_VOICE` | `OFF` | DMR & NXDN AMBE+2 voice decode/encode (`mbelib-neo`) |
| `C62_DMR_TX` | `OFF` | DMR simplex DMO transmit (add `C62_DMR_VOICE=ON` for voice) |
| `C62_DMR_TX_SRC` | `37271` | Default DMR TX Radio ID until set in `Settings > DMR` |
| `C62_DMR_TX_TG` | `9` | Default DMR TX Talkgroup when the channel sets none |
| `C62_NXDN` | `ON` | NXDN48 conventional & NEXEDGE Type-C trunked receive mode (`N`; needs `C62_DMR`) |
| `C62_NXDN_TX` | `OFF` | NXDN48 conventional transmit (`ON` in `ultra62-full.bin`; needs `C62_NXDN` & `C62_DMR_TX`) |
| `C62_TETRA` | `ON` | TETRA TMO downlink & DMO receive mode (`T`, `libtetra`) |
| `C62_TETRA_SPEECH` | `ON` | Clear TETRA speech (`OpenACELP`) and flash-saved calls |
| `C62_TETRA_FOLLOW` | `ON` | Follow TETRA calls across cell traffic carriers |
| `C62_TETRA_ROAM` | `ON` | Automatic TETRA cell tracking & roaming |
| `C62_TETRA_LOG` | `ON` | Serial receive log (115200 baud) + PSRAM log ring (`Side key + 0`) |
| `C62_TETRA_LOG_HISTORY` | `65536` | Bytes of receive log retained in PSRAM (64 KB) |
| `C62_PCLINK` | `ON` | PC link over programming cable (Live Monitor audio/screen/keypad, APRS KISS bridge; needs `C62_TETRA_LOG`) |
| `C62_WIDE_RX` | `ON` | Widest documented BK4819 RX channel filter (`REG_43 = 0x7e28`) |
| `C62_CHANNELS` | empty | Build `channels.bin` alongside the firmware from the given header path |
| `C62_BASEBAND_DUMP` | `OFF` | Stream/burst raw 48 kHz RX baseband over UART (needs `C62_TETRA_LOG=OFF`) |
| `C62_BASEBAND_DUMP_BAUD` | `115200` | UART baud rate for baseband dump |
| `C62_BASEBAND_DUMP_BURST` | `ON` | Record 1 MiB bursts to PSRAM (gapless at 115200 baud) |
| `C62_BASEBAND_DUMP_FORMAT` | `1` | `1` = 16-bit PCM, `2` = 12-bit packed |
| `C62_REMOTE` | `OFF` | Automated test remote control over cable (disables PTT; needs `C62_BASEBAND_DUMP=ON`) |
| `C62_REG43_SWEEP` | `OFF` | Cycle BK4819 `REG_43` test values in M17 RX |
| `C62_REG43_SWEEP_MS` | `1400` | Dwell time per `REG_43` sweep step (ms) |

---

## Credits and licence

Ultra 62 is licensed under **GPL-3.0-or-later**.

- **RSV ([ralfstingervip](https://github.com/ralfstingervip/Retevis-C62-Ultra62))**:
  Ultra 62, D-STAR RX / TX, P25 conventional and trunked RX and TX, YSF RX and
  DN TX, APRS with beacons and the KISS bridge, Band scope upgrades, Dual
  watch, Range scan, zones and the on-radio channel editor, Pager, and the
  browser suite.
- **Jackson Zhou ([jkzh0u / Super62](https://github.com/jkzh0u/Super62))**:
  Super62 firmware, TETRA receive / following / roaming, DMR and NXDN, FM
  features, Instant Replay, channel lists and the browser console.
- **Wojciech Kaczmarski ([SP5WWP](https://github.com/sp5wwp))**: the Retevis
  C62 port, M17, [libtetra](https://github.com/sp5wwp/libtetra) and
  [OpenACELP](https://github.com/sp5wwp/OpenACELP).
- **[OpenRTX contributors](https://github.com/OpenRTX/OpenRTX)**: the
  open-source radio firmware this is built on.
- **[mbelib-neo](https://github.com/arancormonk/mbelib-neo)**: the AMBE+2 and
  IMBE vocoders in the Full build.
