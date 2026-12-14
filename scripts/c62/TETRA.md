<!--
 - SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 -
 - SPDX-License-Identifier: GPL-3.0-or-later
-->

# Ultra 62 TETRA Mode Manual (`T` Mode)

This manual covers TETRA reception, call following, cell tracking/roaming,
talkgroup filters, saved calls, SDS messages, demodulator figures, and
serial receive logging in **Ultra 62** on the Retevis C62.

Return to the main guide: **[README.md](README.md)** · **[FLASHING.md](FLASHING.md)** · **[CHANGELOG.md](CHANGELOG.md)**

---

## Overview & Frequency Range

Hold the **Side key** and press **5** (or long-press **5**) to cycle through
Ultra 62's 8 modes:
**FM → M17 → T (TETRA) → D (DMR) → N (NXDN) → P (P25) → Y (YSF) → S (D-STAR)**,
or select a TETRA channel from your channel list (`OPMODE_TETRA`), which starts
**T** mode directly.

In **T** mode the radio receives a TETRA TMO downlink (base station,
$\pi/4$-DQPSK) and decodes it on-device using
[libtetra](https://github.com/sp5wwp/libtetra) and patent-free
[OpenACELP](https://github.com/sp5wwp/OpenACELP) speech (included in **both**
`ultra62-full.bin` and `ultra62-novoice.bin`). TETRA is **receive-only**: PTT
does nothing.

> **Hardware frequency range:** The Retevis C62 RF front-end covers **400–480 MHz**
> on UHF (and 137–174 MHz on VHF). Use UHF TETRA downlinks in the **400–480 MHz**
> band (e.g., `410–430 MHz` commercial/transit networks such as `421.0125 MHz`).
> European 380–395 MHz emergency TETRA bands fall outside the C62's rated
> front-end filter passband and will have heavily degraded sensitivity.

TETRA direct mode (**DMO**) is also received and detected automatically: both
TMO and DMO demodulators run until one decodes, and the radio switches over
within about two seconds when the signal changes. Direct calls and calls via a
type-1 repeater or gateway display the repeater/gateway address.

---

## Main Screen & Controls

### Keys in TETRA (`T`) Mode

| Button | Action |
|---|---|
| **Red** (`ESC`) | **Short press during a call:** skip current call (moves on to another active call or returns to main carrier) · **Long press:** switch VFO / Memory mode |
| **#** | **Short press:** next talkgroup filter · **Long press:** hold / release the current talkgroup |
| **\*** | **Short press:** previous talkgroup filter · **Long press:** toggle demodulator figures on Line 1 |
| **0** | **Short press:** open Calls list (recent + flash-saved calls) · **Long press:** best-signal cell search across neighbours and channel list |
| **Up / Down** | VFO: step frequency · Memory: previous / next TETRA channel |
| **P2** | **Instant Replay** of the last **15 seconds** of received audio (press again for older clips; hold to stop) |
| **Green** (`Enter`) | Open Menu (`Channels`, `Band scope`, `Settings > TETRA`, …) |

### Idle & Active Call Screen

| State | Line 1 | Large | Small, grey |
|---|---|---|---|
| No signal | Last call heard, or demodulator figures | `T searching`, or `T scanning` while looking for another cell | The channel being tried, else the frequency |
| Locked to a cell | Last SDS for 30 s (sender in white, text scrolling in yellow); else last call heard, or demodulator figures | `T <location>` | Frequency received (after `Ch <n>` in memory mode); `enc` on right if cell encrypts |

During a call the screen shows, from top to bottom:
1. Called talkgroup or radio (large, sky blue).
2. Talking party, or `unknown` in grey (when the network has not sent the source identity since tuning in).
3. Cell location (white beside a green radio mast) — plus the traffic carrier in grey if following a call on another carrier (e.g. `Malvern 423.5875`).
4. Loudspeaker icon + call duration (e.g. `0:12`), `Idle`, or lock icon + `Encrypted`.

For 5 s after moving to another cell, an arrow points to the new location in
bright green (e.g. `→ Z7 StClair W`) with the previous cell underneath
(`from Z6 Downsview`). The green LED illuminates while locked to a cell.

One call plays at a time: when several calls are active on the cell, the radio
plays the first clear speech call through short pauses until 2 s of silence (or
until you press **Red** to skip it, or a higher-priority / alarm call takes
over). Alarm talkgroups (`TF_ALARM`) turn the screen red and sound three beeps
once.

The bottom meter displays two bars:
- **`SIG`** — Signal strength (S0 to S9+20; green ≥ S7, yellow ≥ S4, red below).
- **`DEC`** — Decoding quality (full at ≤ 10% phase error, empty at 45% where decoding fails; green ≤ 21%, yellow ≤ 32%, red above).

The top bar shows the active filter (`TG All` in white, a named filter in
yellow, or `Hold <name>` in yellow while a talkgroup is held).

### On-Radio Talkgroup Ignore & Save

From the **Calls list** (`0`), you can manage talkgroups directly on the
radio without rebuilding `channels.bin`:
- **Ignore (runtime lockout):** temporarily mute/skip a noisy talkgroup so its
  calls are ignored in both main-carrier playback and call following.
- **Save (mark for recording):** mark a talkgroup so its calls are saved to
  flash when **Settings > TETRA > Save calls** is set to **Marked**.

### Demodulator Figures

Long-pressing **\*** toggles compact demodulator figures on Line 1, e.g.
`e11% -234Hz o0 r1`:
- **`e`**: RMS phase error in % of $\pi/4$ (typically 13–17% on a strong signal once AFC settles; decoding fails above ~45%).
- **Carrier offset** in Hz.
- **`o`**: Sample overruns (should stay `0`; rising values indicate CPU starvation).
- **`r`**: Burst synchronizer restarts (at start, after overrun, or timing jump).

The PC link status packet also reports cell load, neighbour list, roaming state
and recent carrier RSSI measurements.

---

## Call Following

A TETRA cell often uses a main control carrier plus one or more traffic
carriers. With **Follow calls** enabled (`Settings > TETRA > Follow calls`,
on by default):

- When a clear speech call is granted on another carrier, the radio retunes to
  that carrier, decodes its traffic timeslot(s), and returns to the main
  carrier when the call releases, goes silent for 10 s, turns out encrypted,
  loses lock, or you press **Red** (`ESC`) to skip it.
- All carriers of a cell share TDMA timing, so the radio preserves slot timing
  across the retune (secondary carriers may not carry sync bursts).
- **Late join:** When returning to the main carrier while idle, if another
  filtered speech call is still active on a traffic carrier, the radio joins it
  late (`follow: join call` in the log). Disable via **Settings > TETRA > Late join**.
- **Priorities (`TF_PRIORITY(n)`, 1–15):**
  - Alarm talkgroups (`TF_ALARM`) and network emergency calls default to
    priority 15. A call's priority is the higher of its talkgroup and talker.
  - On the main carrier, a higher-priority call takes over immediately.
  - After a priority-$n$ call ends, the radio stays on the main carrier for 10 s
    before following a lower-priority call elsewhere so multi-turn
    conversations aren't missed.
  - Late join always picks the highest-priority active call.
- Encrypted calls, data calls, and ignored/filtered-out talkgroups are not followed.

---

## Cell Tracking (Automatic Roaming)

Each TETRA cell broadcasts neighbouring carrier frequencies. With **Cell
tracking** enabled (`Settings > TETRA > Cell tracking`, on by default):

- **Weak cell (`< -88 dBm` avg over ~2 s, idle):** measures each neighbour
  every 3 s (~5 ms retune per carrier) and moves to a neighbour that is at
  least 6 dB stronger twice in a row.
- **Fading/lost cell (`< -91 dBm` or nothing decoded for 1 s):** measures every
  second (even during a call) and moves immediately to a stronger neighbour.
- **Secondary carrier recovery:** if locked onto a secondary traffic carrier,
  automatically moves to the cell's main control carrier.
- **Signal lost for 2.5 s:** measures neighbours plus every `OPMODE_TETRA`
  channel in your channel list, then tries the strongest carriers in turn
  (2.5 s each, showing `T scanning`) until one locks.
- **Manual best-signal search (long `0`):** measures neighbours, all TETRA
  channels in your channel list, and the current cell, then moves to the
  strongest carrier (unless the current cell is within 3 dB). Your talkgroup
  filter and hold stay intact across cell moves.

---

## TETRA Settings (`Menu > Settings > TETRA`)

All settings auto-save to flash 5 seconds after changes (all except *Save calls*
start **On** by default):

| Setting | On | Off |
|---|---|---|
| **Follow calls** | Follow speech calls to secondary traffic carriers | Stay on main carrier (secondary-carrier calls shown but not heard) |
| **Late join** | Join ongoing calls on other carriers after returning to main carrier | Only follow calls whose setup is seen while free |
| **Cell tracking** | Roam automatically between cells | Stay on selected channel (long **0** still searches on demand) |
| **Alarm beep** | Alarm calls beep three times and turn the screen red | Red screen only |
| **Keep filter** | Remember your selected talkgroup filter across power cycles | Always start on `TG All` |
| **Last call** | Show last call heard and age on Line 1 | Leave Line 1 blank (SDS & long **\*** figures still work) |
| **Save calls** | **All**, **Marked** (`TF_SAVE` or radio-marked TGs), or **Filter** (filtered TGs); alarms saved in all three | **Off** (15 s Instant Replay via **P2** still works) |
| **Freq. correct** | Automatic frequency correction (AFC): learns and remembers C62 crystal/IF offset (~1.6 kHz) across channels and power cycles | Tune nominal channel frequency without AFC offset |

---

## Saved Calls, Instant Replay & Messages

### Saved Calls & 15 s Instant Replay
- **Instant Replay (`P2`):** Replays the last **15 seconds** of received audio
  from RAM in any mode, even with *Save calls* off.
- **Flash-Saved Calls (`0`, Calls list):** When *Save calls* is
  enabled, clear speech calls (1 s to 3 min) are stored compressed (~38 KB/min)
  in a 512 KB flash ring after the channel list (~13 minutes of audio, oldest
  evicted automatically). Press **Green** to inspect, **Green** again to play,
  or hold **Green** twice to delete. Incoming alarm calls preempt playback.

### Messages (SDS)
The last TETRA short data message (**SDS**, text or status) shows on the main
screen for 30 seconds. The PC link gets its full text (up to 127
characters) and sender.

---

## Receive Log (64 KB PSRAM Ring & Serial Stream)

Ultra 62 writes live TETRA decode, call-control, retune, roaming, and signal
lines over the programming cable at **115200 baud** (`C62_TETRA_LOG=ON`), and
retains the most recent **64 KB** of log history in PSRAM
(`C62_TETRA_LOG_HISTORY=65536`) so you can monitor on the move and dump the
log later:

```bash
pip install -r Retevis-C62-Ultra62/scripts/requirements.txt
python3 Retevis-C62-Ultra62/scripts/c62_log.py -p /dev/ttyUSB0 -o ride.log
```

You can also view and export the live log in Chrome/Edge via the
**[Live Monitor](https://ralfstingervip.github.io/Retevis-C62-Ultra62/#monitor)** tab.
Stored log lines are cleared on power off.

---

## Channel Lists, Talkgroup Filters & TTC Example

Add TETRA carriers, filters, talkgroup aliases, numbering-plan ranges, and
location areas in the **[Channel Editor](https://ralfstingervip.github.io/Retevis-C62-Ultra62/#channels)**
or a `.h` channel list compiled with `scripts/chlist.py`:

```c
CPS_CHANNEL("Site 1 Ch1", 421012500, OPMODE_TETRA)
TETRA_FILTER(OPS, "Operations")
TETRA_FILTER(MAINT, "Maintenance")

TETRA_ID(1001, "Dispatch", TF(OPS) | TF_PRIORITY(5) | TF_SAVE)
TETRA_ID(2001, "Maint Crew", TF(MAINT))
TETRA_ID(9999, "Emergency", TF_EVERY | TF_ALARM)

// Name a numbering-plan range (exact one %u receives SSI - base)
TETRA_ID_RANGE(500001, 500999, "Unit %u", 500000, TF(OPS))

// Name a Location Area (replaces "LA <n>" on screen)
TETRA_LA(1, "Downtown")
```

- Up to **30** `TETRA_FILTER` groups (in the order **#** / **\*** step through
  them after `TG All`).
- Flags on `TETRA_ID` / `TETRA_ID_RANGE`: `TF(id)`, `TF_EVERY`, `TF_ALARM`
  (red screen + beep, priority 15), `TF_PRIORITY(1..15)`, and `TF_SAVE`.

### Example: Toronto Transit Commission (`channels/ttc_tetra.h`)

[`channels/ttc_tetra.h`](channels/ttc_tetra.h) is a complete ready-to-compile
example for the TTC TETRA network (MCC 302, MNC 2013): 10 surface sites (3
carriers each), 13 underground subway zones (`Z1 Kipling` to `Z13 VMC`), 137
named talkgroups/radios, train run numbering ranges (`Run %u`), and 13 filters
(`Riding`, `Subway`, `Line 1`–`6`, `Control`, `Surface`, `Streetcar`, `Bus`,
`Maintenance`, `Security`). `Red Alarm` and `911 Announce` pass through every
filter as alarms.
