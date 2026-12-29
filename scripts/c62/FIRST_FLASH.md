<!--
 - SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 -
 - SPDX-License-Identifier: GPL-3.0-or-later
-->

# Ultra 62 v2.6.1 First-Flash Checklist

A practical walk-through to verify your Retevis C62 after flashing **Ultra 62
v2.6.1** for the first time.

## First 10 Minutes (Quickstart)

Just finished flashing? Do these 5 quick checks first:

1. **Power on & Self test:** Turn the radio on normally — confirm the Ultra 62
   splash screen, then open **Menu > Self test** and verify BK4819, `1080`,
   PSRAM, DSP, Audio, and Battery are all **green**.
2. **Set your callsign & IDs:** Open **Menu > Settings** (or connect the
   **[Live Monitor](https://ralfstingervip.github.io/Retevis-C62-Ultra62/#monitor)** tab and
   expand **Radio Settings**) to enter your callsign, DMR/P25/NXDN Radio ID,
   and APRS SSID / Position.
3. **Test FM & Band Scope:** Tune a known local FM repeater or NOAA/weather
   frequency, then press **Side key + 0** from any mode to verify the live Band
   Scope waterfall.
4. **Cycle modes:** Hold **Side key + 5** (or use the Mode Picker) to verify
   `FM → M17 → T → D → N → P → Y → S`.
5. **Load your channels:** Open the
   **[Channel Editor (`#channels`)](https://ralfstingervip.github.io/Retevis-C62-Ultra62/#channels)**
   tab, build or import a CHIRP CSV / `.h` channel list, and flash `0x2C0000`
   in ~2 seconds.

---

Flash with either the **[Ultra 62 Browser Suite](https://ralfstingervip.github.io/Retevis-C62-Ultra62/)**
(Chrome/Edge: `#flash`, `#channels`, `#monitor`) or `cskburn`
([FLASHING.md](FLASHING.md)). For `cskburn` commands below, replace
`/dev/ttyUSB0` with your port (`/dev/cu.…` on macOS, `COMx` with
`.\cskburn.exe` on Windows).

Keys in this checklist use OpenRTX names: **Green** = Enter / Menu, **Red** =
ESC / Back, **Up / Down** = round rocker, **Side key** = lower side button
below PTT, **P1** = Torch, **P2** = Zone Scan (hold: Instant Replay).

## 0. Backup & Flash

- [ ] **Back up the radio's 4 MB flash first** (**Flash Radio** tab → **Back Up
      Radio (4 MB)**, or
      `cskburn -s /dev/ttyUSB0 -C 6 -b 115200 -v --read 0x0:0x400000:c62-backup-YYYY-MM-DD.bin`).
- [ ] Confirm `c62-backup-YYYY-MM-DD.bin` is exactly `4,194,304` bytes and save
      a copy off your computer.
- [ ] Flash `dsp_firmware.bin` at `0x100000` and `ultra62-full.bin` (or
      `ultra62-novoice.bin`) at `0x000000` via **Flash Radio (`#flash`)** →
      **Connect & Flash Radio** or `cskburn`.
- [ ] *(Optional)* Build and flash your multi-mode channel list at `0x2C0000`
      using the **[Channel Editor (`#channels`)](https://ralfstingervip.github.io/Retevis-C62-Ultra62/#channels)**
      tab in one click, or via CLI:

      python3 Ultra62/scripts/chlist.py my_channels.h -o channels.bin
      python3 Ultra62/scripts/chlist.py --show channels.bin
      cskburn -s /dev/ttyUSB0 -C 6 -b 115200 -v --verify-all 0x2c0000 channels.bin

- [ ] *(Optional)* Open **[Live Monitor (`#monitor`)](https://ralfstingervip.github.io/Retevis-C62-Ultra62/#monitor)**
      in normal power-on mode for live 160×128 screen mirror, speaker audio,
      Radio Settings editor, virtual keypad, and call/APRS log — or capture the
      serial log via CLI:

      python3 Ultra62/scripts/c62_log.py -p /dev/ttyUSB0 -o first_flash.log

To return to stock firmware at any time, enter burn mode and click **Restore
Stock Backup** (or flash `c62-backup-YYYY-MM-DD.bin` at `0x000000` with
`cskburn`). Never press PTT while flashing.

## 1. Boot, Self Test & Basics

- [ ] Powers on cleanly to the Ultra 62 splash screen and startup tone, then
      reaches the main screen.
- [ ] Volume knob, keypad, and backlight work; **P1** toggles the top white
      torch LED on/off from any screen.
- [ ] **Menu > Self test**:
  - **Parts**: Radio chip (BK4819), FM chip (`1080`), PSRAM, DSP, Audio, and
    Battery all show **green** (`Ch list` shows counts or `none` if none
    flashed).
  - **Live**: RSSI (dBm), battery voltage, and microphone bar move when you
    speak.
  - **Keys**: Every key lights up green when pressed (including PTT and side
    key); hold **#** / **\*** to change pages, hold **Red** to exit.
- [ ] **Settings persistence**: change brightness (**Side key + 7 / 8**), wait
      5+ seconds, power off and back on — the brightness and mode/frequency are
      restored.
- [ ] **Mode cycle**: hold **Side key + 5** (or long-press **5**) cycles
      through `FM → M17 → T (TETRA) → D (DMR) → N (NXDN) → P (P25) → Y (YSF) → S (D-STAR)`.

## 2. FM, Dual-Watch, Range Scan, Channel Editor, Replay & Band Scope

- [ ] **FM RX**: tune a local FM channel or repeater; squelch opens cleanly
      (green frequency / `Receiving S…`), signal meter moves with yellow
      squelch tick.
- [ ] **FM TX** *(licensed frequencies only)*: PTT turns the screen red, MIC
      meter moves, and a second radio receives your audio (with CTCSS/DCS if
      configured in **Settings > FM**).
- [ ] **Fast Copy**: long-press **\*** in FM while keying a nearby radio —
      frequency and CTCSS/DCS tone appear; **Green** copies to VFO.
- [ ] **Dual-Watch**: open **Menu > Dual watch**, set a priority frequency, and
      toggle **On** — verify the `DW` badge on FM and `DW RX` hold when the
      priority frequency becomes active.
- [ ] **Custom Range Scanner**: open **Menu > Range scan**, set **Lower**,
      **Upper**, and **Step**, then pick **Start** — verify scanning with live
      **CTCSS / DCS tone readout**, **Up / Down** skip, and **Green** (`Enter`)
      to tune the VFO.
- [ ] **Channel Zones**: coming from older firmware, your old `M1–M100` are
      now **Zone 1** and `M101–M200` **Zone 2**. **Menu > Zone** picks the
      current zone; the top bar shows its name in memory mode.
- [ ] **On-Radio Channel Editor**: open **Menu > Channel edit**, pick a zone —
      create, edit, jump to, or delete a channel in its 100 slots (supports all
      8 modes, RX/TX freq, bandwidth, power, tones, DMR CC/Slot, P25 NAC, YSF
      DG-ID, M17 CAN), or rename the zone.
- [ ] **Zone scan**: with squelch above Off, press **P2** in memory mode to
      scan the current zone (VFO mode: the band); press again to stop.
      **Menu > Settings > Scan** sets Resume and Speed.
- [ ] **Instant Replay**: after receiving any transmission, hold **P2** — the
      last 15 s of audio replays (`Replay 1/N` at the top).
- [ ] *(PC zones)* Write zones from the PC Programmer or the website only
      after this firmware is on the radio: older firmware keeps saved TETRA
      calls at `0x380000`.
- [ ] **Broadcast FM Radio**: **Menu > FM radio** tunes 87.5–108 MHz (hold
      **Up/Down** to seek).
- [ ] **Band Scope (works from any mode)**:
  - Press **Side key + 0** from any mode (FM, P25, YSF, D-STAR, DMR, TETRA,
    NXDN, or M17), or open **Menu > Band scope**, set **Center**, **Bandwidth**,
    and **Step**, then select **Start** (automatically restores your previous
    mode on exit).
  - Bars and 16-color waterfall sweep across the span; **Up / Down** move the
    listen cursor; **\*** / **#** zoom in/out; **Green** tunes the VFO to the
    cursor.
  - At squelch `0–6` the top line shows `SQx MUTE` (silent sweep); at squelch
    `7+` a signal at the cursor opens live audio with a green `RX` indicator.

## 3. APRS (1200 baud AFSK / AX.25 + Standalone Beacons) & Pager

- [ ] Open **Menu > APRS**, choose a regional **Preset** (or **Custom**
      frequency), configure **SSID**, **Message** (6 canned messages), and
      **Auto Bcn** (`Off / 1 / 5 / 10 / 15 min`), then select **Start**.
- [ ] Verify the live AF level (`AF rms% pk peak%`) shows while listening and
      does not change with the volume knob.
- [ ] On an active APRS frequency, decoded packets populate the heard list
      (callsign, age, packet type); press **Green** to inspect decoded position,
      Mic-E, status, or message details (or check the on-radio **Inbox**).
- [ ] **On-radio beacon** *(licensed amateur VHF/UHF frequencies only)*: press
      **#** on the APRS monitor screen to fire an immediate beacon without a PC.
- [ ] *(Optional PC KISS bridge)* Connect the programming cable and run:

      python3 Ultra62/scripts/c62_kiss.py --port /dev/ttyUSB0 --monitor

      or connect YAAC / Xastir / PinPoint / APRSIS32 to `localhost:8001` as a
      KISS-over-TCP TNC (TX allowed on 144–148 MHz and 420–450 MHz with CSMA).
- [ ] **Pager (receive only)**: open **Menu > Pager**, set **Protocol**
      (FLEX / POCSAG), **Speed** (Auto) and **Freq** of a local paging
      channel, then **Start** — pages appear newest first; **Red** stops.

## 4. P25 Phase 1 (`P` mode)

- [ ] Switch to **P** mode (**Side key + 5**).
- [ ] **Conventional RX**: tune a P25 Phase 1 frequency — verify NAC, Talkgroup
      (`TG`), Radio ID (`ID`), and clear IMBE voice (`ultra62-full.bin`).
      Encrypted calls show as encrypted and stay muted.
- [ ] **Trunked RX**: tune a P25 control channel (or `P25_SITE` memory channel)
      — verify CC lock, CC quality `%`, automatic voice-grant follow to the
      voice channel, and return to CC after the call ends.
- [ ] **P25 keys**: **\*** locks NAC, **#** holds active Talkgroup, **Red**
      skips current call, **0** opens recent calls.
- [ ] **P25 Conventional TX** *(in `ultra62-full.bin` / `C62_P25_TX=ON`,
      licensed frequencies only)*: configure TX NAC, Talkgroup, Radio ID, and
      Power in **Settings > P25** and key PTT on a conventional VFO/channel
      (trunked sites stay RX-only).

## 5. Yaesu System Fusion / YSF (`Y` mode)

- [ ] Switch to **Y** mode (**Side key + 5**).
- [ ] **YSF RX**: tune a YSF repeater or hotspot — verify DN (AMBE+2) and/or VW
      (IMBE) decode, source/destination callsigns, and DG-ID display.
- [ ] **YSF keys**: **\*** locks/unlocks DG-ID filter, **Red** skips current
      call, **0** opens recent calls.
- [ ] **YSF DN TX** *(in `ultra62-full.bin` / `C62_YSF_TX=ON`, licensed
      frequencies only)*: configure TX DG-ID, Callsign, Radio ID, and Power in
      **Settings > YSF** and key PTT.

## 6. D-STAR DV (`S` mode)

- [ ] Switch to **S** mode (**Side key + 5**).
- [ ] **D-STAR RX**: tune a D-STAR repeater or hotspot — verify 4800 baud GMSK
      sync, AMBE 3600×2400 voice (`ultra62-full.bin`), callsign display, and
      late-entry Data Sync + slow-data header / 20-char text recovery.
- [ ] **D-STAR keys**: **0** opens recent calls, **Red** skips current call.
- [ ] **D-STAR TX** *(in `ultra62-full.bin` / `C62_DSTAR_TX=ON`, licensed
      frequencies only)*: configure **UR**, **RPT1**, **RPT2**, and **Power**
      in **Settings > D-STAR** and key PTT.

## 7. DMR (`D` mode), TETRA (`T` mode) & NXDN48 (`N` mode)

- [ ] **DMR (`D`)**: tune a DMR repeater output or hotspot — verify colour code,
      timeslot, talkgroup/radio ID, and voice (`ultra62-full.bin`). **#**
      cycles timeslot filter, **\*** locks colour code, **0** opens call
      history. For simplex DMO TX (`ultra62-full.bin` / `C62_DMR_TX=ON`), set
      Radio ID, Talkgroup, TX colour code, and Power in **Settings > DMR**.
- [ ] **TETRA (`T`)**: tune a TETRA downlink carrier — verify cell lock,
      OpenACELP clear speech, **# / \*** talkgroup
      filter / hold, and **0** calls list (plus call following & cell tracking
      in **Settings > TETRA**).
- [ ] **NXDN48 (`N`)**: tune a conventional or NEXEDGE Type-C trunked channel —
      verify RAN, talkgroup/unit ID, call following, and voice
      (`ultra62-full.bin`). For conventional NXDN48 TX (`ultra62-full.bin` /
      `C62_NXDN_TX=ON`, licensed frequencies only), configure RAN, Talkgroup,
      Unit ID, and Power in **Settings > NXDN** and key PTT.

## If Something Goes Wrong

- **Red item in Self test:** note the exact value (`Radio chip no answer`,
  `FM chip ID`, `DSP error`, `PSRAM bad`).
- **`Channel list: none flashed` or `damaged`:** rebuild `channels.bin` in the
  Browser Channel Editor (`#channels`) or with `scripts/chlist.py` and flash at
  `0x2C0000`.
- **No voice on DMR / P25 / YSF / D-STAR / NXDN:** make sure you flashed
  `ultra62-full.bin` (or built with `C62_DMR_VOICE=ON`, `C62_P25_VOICE=ON`,
  `C62_YSF_VOICE=ON`, `C62_DSTAR_VOICE=ON`). `ultra62-novoice.bin` omits
  AMBE/IMBE voice codecs by design.
- **Need help:** capture a serial log with `scripts/c62_log.py` and open an
  issue at [github.com/ralfstingervip/Retevis-C62-Ultra62/issues](https://github.com/ralfstingervip/Retevis-C62-Ultra62/issues).
