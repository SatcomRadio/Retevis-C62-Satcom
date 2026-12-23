#!/usr/bin/env python3
# SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""Put built C62 firmware in docs/firmware, for the web tools and the desktop
app to flash, and bring the manifest's version, sizes and MD5s up to date.

    stage_firmware.py --full full.bin --novoice novoice.bin \\
        --dsp dsp_firmware.bin --version ultra62-v2.6.0
"""

import argparse
import datetime
import hashlib
import json
import pathlib
import re
import shutil
import sys

FIRMWARE = pathlib.Path(__file__).resolve().parents[2] / "docs" / "firmware"
SLOT = 0x100000  # Both flash partitions: 1 MB


def put(src, entry, folder):
    """Copy an image over the entry's file and note its size and MD5."""
    data = src.read_bytes()
    if not 0 < len(data) <= SLOT:
        sys.exit(f"{src}: {len(data)} bytes, not 1 to {SLOT}")
    shutil.copyfile(src, folder / entry["file"])
    entry["size"] = len(data)
    entry["md5"] = hashlib.md5(data).hexdigest()


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawTextHelpFormatter)
    ap.add_argument("--full", type=pathlib.Path, required=True)
    ap.add_argument("--novoice", type=pathlib.Path, required=True)
    ap.add_argument("--dsp", type=pathlib.Path, required=True)
    ap.add_argument("--version", required=True, help="as git describe has it")
    ap.add_argument("--folder", type=pathlib.Path, default=FIRMWARE)
    args = ap.parse_args()

    path = args.folder / "manifest.json"
    manifest = json.loads(path.read_text(encoding="utf-8"))
    version = re.sub(r"^ultra62-", "", args.version)

    put(args.dsp, manifest["dsp"], args.folder)
    for variant in manifest["variants"]:
        put(getattr(args, variant["id"]), variant, args.folder)
        variant["tagline"] = re.sub(r"\(v\d[^)]*\)", f"({version})",
                                    variant["tagline"])
    manifest["version"] = f"Ultra 62 {version}"
    manifest["updated"] = datetime.date.today().isoformat()

    path.write_text(json.dumps(manifest, indent=2, ensure_ascii=False) + "\n",
                    encoding="utf-8")
    print(f"{path}: {manifest['version']}")


if __name__ == "__main__":
    main()
