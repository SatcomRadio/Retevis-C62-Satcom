<!--
 - SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 -
 - SPDX-License-Identifier: GPL-3.0-or-later
-->

# Flashing Ultra 62 v2.6.1 on the Retevis C62

You can flash **Ultra 62** straight from your browser with the **Ultra 62
Browser Suite** (no software to install), or from the command line with
`cskburn` on macOS, Linux, or Windows. Either method takes just a few minutes.

> **Always back up your radio's flash first.** The 4 MB flash holds per-unit
> calibration at `0x3b0000` and is the only way back to the stock Retevis
> firmware. See **[CHANGELOG.md](CHANGELOG.md)** to check whether a new release
> updates `dsp_firmware.bin` or the channel-list format.

## USB Cable & Driver Links

Standard 2-pin Kenwood K1 USB programming cables (Baofeng / Retevis) use one of
these USB-UART bridge chips:

- **WCH CH340 / CH341:** [WCH CH341SER Driver](https://www.wch-ic.com/downloads/CH341SER_EXE.html)
- **Silicon Labs CP210x:** [CP210x VCP Drivers](https://www.silabs.com/developers/usb-to-uart-bridge-vcp-drivers)
- **FTDI FT232:** [FTDI VCP Drivers](https://ftdichip.com/drivers/vcp-drivers/)
- **Ubuntu / Debian Linux note:** If `/dev/ttyUSB0` disappears immediately after
  plugging in a CH340 cable, remove the braille daemon (`sudo apt remove brltty`)
  and add your user to `dialout` (`sudo usermod -aG dialout "$USER"`, then log
  out and back in).

## What an Update Keeps

When you update Ultra 62 firmware (`0x000000`) later:
- **Kept:** Saved settings (`0x2B0000`), the channel zones (`0x380000`), your
  custom channel list (`0x2C0000`, unless you flash a new `channels.bin`), and
  per-unit factory RF calibration (`0x3B0000`).
- **Updating to v2.4 from older firmware:** at the first start the old
  on-radio channels `M1–M100` become **Zone 1** and `M101–M200` **Zone 2**
  (the old copy at `0x2B0000` stays as it was). Flash v2.4 **before** you
  write zones from the PC Programmer or the website: on older firmware
  `0x380000` holds saved TETRA calls, and writing zones there erases them.
- **Auto-skipped in Browser Suite:** The Web Flasher checks the hardware MD5 of
  each region before writing, so `dsp_firmware.bin` (`0x100000`) is
  automatically skipped when already up to date (saving ~40 s).

## Option A: Ultra 62 Browser Suite (Recommended)

Open **[ralfstingervip.github.io/Retevis-C62-Ultra62](https://ralfstingervip.github.io/Retevis-C62-Ultra62/)**
in **Chrome** or **Edge** (Web Serial API required). The site has **3 simple tabs**:

- **[Flash Radio (`#flash`)](https://ralfstingervip.github.io/Retevis-C62-Ultra62/#flash)** — Burn Mode guide, 4 MB stock & 64 KB settings/calibration backup/restore, and 1-click flash (`ultra62-full.bin`, `ultra62-novoice.bin`, or custom `.bin`).
- **[Channel Editor (`#channels`)](https://ralfstingervip.github.io/Retevis-C62-Ultra62/#channels)** — Visual table editor for FM, DMR, P25 (Conv & Trunked Sites), YSF, D-STAR, TETRA, NXDN, and M17 + talkgroup aliases; read from radio, import/export `.h`, `.bin`, CHIRP CSV, or RadioID CSV, and flash `channels.bin` (`0x2C0000`) in one click.
- **[Live Monitor (`#monitor`)](https://ralfstingervip.github.io/Retevis-C62-Ultra62/#monitor)** — Connect after booting normally for live 160×128 screen mirror, live speaker audio, Radio Settings editor, quick mode buttons, virtual keypad, and call/APRS log.

### Steps to Flash in the Browser

1. Plug a 2-pin Kenwood USB programming cable into your computer.
2. On the **Flash Radio** tab, put the C62 into **burn mode**: turn the radio
   **off**, plug the cable all the way in, **hold the lower side key**, turn the
   radio **on**, hold for a second, then let go. The screen stays **dark**.
   *(Never press the main PTT while flashing — it shares the boot ROM's UART RX line.)*
3. Click **Back Up Radio (4 MB)**, select your cable's serial port, and save the
   4 MB `c62-backup-YYYY-MM-DD.bin` somewhere safe (cloud storage, USB stick).
   *(For a quick ~10 s protection of calibration alone, you can also use
   **Quick Calibration Backup (64 KB)** or **Back Up Settings & M1–M200 (64 KB)**.)*
4. Re-enter burn mode, pick your firmware build (`ultra62-full.bin`,
   `ultra62-novoice.bin`, or a custom `.bin` — plus `dsp_firmware.bin` on your
   first flash), and click **Connect & Flash Radio**.
5. *(Optional)* Open the **Channel Editor** tab to build or import your channel
   list and flash `channels.bin` at `0x2C0000` in one click.
6. Power the radio off and back on normally. You can then switch to the **Live
   Monitor** tab to mirror the screen and test audio right in your browser!

---

## Option B: Command-Line Flashing with `cskburn`

Use `cskburn` if you prefer the command line, are flashing a custom local
build, or don't have a Web Serial browser handy.

### What you need

- **A USB programming cable with a 2-pin Kenwood plug** (the standard Baofeng /
  Retevis K1 cable — CH340, FTDI, CP210x, or Prolific).
- **The firmware files.** Download them from
  [GitHub Releases](https://github.com/ralfstingervip/Retevis-C62-Ultra62/releases), or
  build them locally with Docker (`README.md`, Build with Docker), which puts
  outputs in `Ultra62/build_c62/zephyr/`:

  | File | What it is | Flash at |
  |---|---|---|
  | `ultra62-full.bin` or `ultra62-novoice.bin` (`zephyr.bin` when built locally) | Ultra 62 firmware | `0x000000` |
  | `dsp_firmware.bin` | DSP core firmware (required on first flash) | `0x100000` |
  | `channels.bin` | Optional channel list (built in the Browser Channel Editor or `scripts/chlist.py`) | `0x2c0000` |

- **`cskburn`**, ListenAI's flashing tool for the CSK6011B chip (step 1).
- About **5 MB of space** for your stock backup.

### 1. Install `cskburn`

#### macOS

With [Homebrew](https://brew.sh):

```bash
brew install listenai/tap/cskburn
cskburn --version
```

Without Homebrew: download `cskburn-darwin-arm64.tar.xz` (Apple silicon) or
`cskburn-darwin-x64.tar.xz` (Intel) from the
[cskburn releases](https://github.com/LISTENAI/cskburn/releases), then:

```bash
cd ~/Downloads
tar -xf cskburn-darwin-arm64.tar.xz
xattr -d com.apple.quarantine cskburn   # else macOS refuses to run it
sudo mv cskburn /usr/local/bin/
cskburn --version
```

#### Linux

Download `cskburn-linux-x64.tar.xz` from the
[cskburn releases](https://github.com/LISTENAI/cskburn/releases)
(`cskburn-linux-arm64.tar.xz` on 64-bit ARM), then:

```bash
cd ~/Downloads
tar -xf cskburn-linux-x64.tar.xz
sudo install cskburn /usr/local/bin/
cskburn --version
```

Allow your user to open serial ports, then **log out and back in**:

```bash
sudo usermod -aG dialout "$USER"   # Debian, Ubuntu, Fedora
sudo usermod -aG uucp "$USER"      # Arch
```

#### Windows

1. Download `cskburn-win32-x64.zip` from the
   [cskburn releases](https://github.com/LISTENAI/cskburn/releases).
2. Create a folder `C:\c62` and unzip `cskburn.exe` into it.
3. Open **PowerShell**, then:

   ```powershell
   cd C:\c62
   .\cskburn.exe --version
   ```

Run the Windows commands below from `C:\c62`, with the firmware files copied
there (step 3).

### 2. Find the cable's port

Plug the cable into your computer, **not into the radio yet**.

- **macOS:** run `ls /dev/cu.*` before and after plugging in. Use the new
  `/dev/cu.*` device (not `/dev/tty.*`), e.g. `/dev/cu.usbserial-A10KXYZ`.
- **Linux:** run `ls /dev/ttyUSB* /dev/ttyACM*` (usually `/dev/ttyUSB0`). On
  Ubuntu, if the port disappears right after plugging in, remove `brltty`:
  `sudo apt remove brltty`.
- **Windows:** open **Device Manager** → **Ports (COM & LPT)** and note the
  `COM` number (e.g. `COM3`). If it appears under **Other devices**, install
  the driver for your cable's chip (WCH CH340, FTDI, Silicon Labs CP210x, or
  Prolific).

Replace `PORT` in the commands below with your port name.

### 3. Put the files in one place

- **macOS and Linux:** run from the folder containing your downloaded `.bin`
  files, or from the workspace folder holding `Ultra62` (for local builds).
- **Windows:** copy the `.bin` files into `C:\c62`. If you built locally inside
  WSL:

  ```bash
  cp Ultra62/build_c62/zephyr/{zephyr,dsp_firmware,channels}.bin /mnt/c/c62/
  ```

  (omit `channels` if you did not build a channel list).

### 4. Enter burn mode

Every `cskburn` command requires the radio to be in burn mode, and the radio
exits burn mode after each command completes:

1. Turn the radio **off** with the power/volume knob.
2. Plug the Kenwood cable firmly all the way into the radio.
3. **Hold the lower side key** (below PTT).
4. Turn the radio **on**, hold for one second, then release.
5. The screen stays **dark** — the radio is now in burn mode.

Never press **PTT** while flashing: it shares the boot ROM's UART RX line and
interrupts the transfer.

### 5. Back up the radio

Do this once before flashing anything. Reading the full 4 MB takes a few
minutes.

macOS / Linux:

```bash
cskburn -s PORT -C 6 -b 115200 -v --read 0x0:0x400000:backup.bin
```

Windows:

```powershell
.\cskburn.exe -s PORT -C 6 -b 115200 -v --read 0x0:0x400000:backup.bin
```

Verify `backup.bin` is exactly **4,194,304 bytes** (`ls -l backup.bin` on
macOS/Linux, `(Get-Item backup.bin).Length` in PowerShell) and copy it to a
safe location outside your laptop.

### 6. Flash Ultra 62

Enter burn mode again (step 4), then flash the firmware, DSP image, and
optional channel list (substitute `ultra62-full.bin`, `ultra62-novoice.bin`, or
`Ultra62/build_c62/zephyr/zephyr.bin` as appropriate):

macOS / Linux:

```bash
cskburn -s PORT -C 6 -b 115200 -v --verify-all \
    0x100000 dsp_firmware.bin \
    0x2c0000 channels.bin \
    0x000000 ultra62-full.bin
```

Windows:

```powershell
.\cskburn.exe -s PORT -C 6 -b 115200 -v --verify-all `
    0x100000 dsp_firmware.bin `
    0x2c0000 channels.bin `
    0x000000 ultra62-full.bin
```

Leave out the `0x2c0000` line if you are not flashing a channel list yet.
`--verify-all` reads back and checks every written block, then reboots the
radio into Ultra 62.

**Later updates:**
- Firmware update only: flash just `0x000000 ultra62-full.bin`.
- Channel list update only: flash just `0x2c0000 channels.bin`.
- `dsp_firmware.bin` at `0x100000` only needs to be flashed once (unless a
  release explicitly updates it).

### 7. Verify it runs

Turn the radio on normally (without holding the side key). You should see the
Ultra 62 splash screen and hear the startup tone, then land on the main screen.
Open **Menu > Self test** to verify every hardware subsystem, connect to the
**[Live Monitor](https://ralfstingervip.github.io/Retevis-C62-Ultra62/#monitor)** tab in
Chrome/Edge for screen mirror + live audio, or watch the live serial log over
the same cable at 115200 baud:

```bash
pip install pyserial
python3 Retevis-C62-Ultra62/scripts/c62_log.py -p PORT -o first.log
```

Then run through the checks in [FIRST_FLASH.md](FIRST_FLASH.md).

---

## Going back to the stock firmware

Enter burn mode, then flash your 4 MB `c62-backup-YYYY-MM-DD.bin` (or
`backup.bin`) back at `0x000000` using the Web Flasher's **Restore Stock
Backup** button (under *Need to restore a 4 MB stock backup?*, which also checks
calibration MD5 at `0x3B0000`) or `cskburn`:

```bash
cskburn -s PORT -C 6 -b 115200 -v --verify-all 0x000000 c62-backup-YYYY-MM-DD.bin
```

(`.\cskburn.exe` on Windows). This restores the exact stock firmware and clears
the Ultra 62 channel list and saved settings.

## Troubleshooting

| Symptom | What to try |
|---|---|
| `cskburn` or Web Flasher times out waiting to connect | Radio is not in burn mode, or the 2-pin plug isn't seated all the way in. Power off, push the plug firmly past the first click, and repeat step 4 |
| Permission denied on serial port (Linux) | Run `sudo usermod -aG dialout "$USER"` (or `uucp` on Arch), then log out and back in |
| Port is busy | Close `c62_log.py`, `c62_kiss.py`, browser tabs using Web Serial, or other serial terminals |
| macOS says `cskburn` cannot be opened | Run `xattr -d com.apple.quarantine /usr/local/bin/cskburn`, or install via Homebrew |
| No COM port on Windows | Install the USB-UART driver for your cable (CH340 / FTDI / CP210x / Prolific) or try another USB port |
| `--verify-all` reports a mismatch | Re-enter burn mode and flash again; try a shorter cable or different USB port |
| Radio does not start after flashing | Make sure `dsp_firmware.bin` was flashed at `0x100000`. If needed, flash `backup.bin` at `0x000000` to recover stock firmware |

Save the full output of any failed command (`2>&1 | tee flash.log` on
macOS/Linux, or `*> flash.log` in PowerShell) if you need to report an issue at
[github.com/ralfstingervip/Retevis-C62-Ultra62/issues](https://github.com/ralfstingervip/Retevis-C62-Ultra62/issues).
