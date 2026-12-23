#!/usr/bin/env python3
#
# SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later

"""The web tools of docs/ in one .html, to open from a folder without internet.

  flasher_html.py [--image FILE.bin] OUT.html

Everything in docs/firmware goes in. --image adds a firmware of your own, such
as ultra62_nr.bin of nr_image.py, and has it chosen when the page opens. That
one holds data of the radio's factory firmware: keep such a page to yourself.
"""

import argparse
import base64
import json
import re
from pathlib import Path

DOCS = Path(__file__).resolve().parents[2] / "docs"

# The page's requests for ./firmware/ get the files below; the image, if any,
# goes in as if picked by hand
SETUP = """
const files = JSON.parse(document.getElementById('built-in').textContent);
const bytes = (text) => Uint8Array.from(atob(text), (c) => c.charCodeAt(0));
const load = window.fetch.bind(window);
window.fetch = (url, options) => {
  const name = /^\\.\\/firmware\\/(.+)$/.exec(String(url))?.[1];
  const file = name && files.firmware[decodeURIComponent(name)];
  return file ? Promise.resolve(new Response(bytes(file))) : load(url, options);
};
await import('app.js');
if (files.image) {
  // After the list of the firmwares, which the page asked for just now
  await new Promise((done) => setTimeout(done, 300));
  const picked = new DataTransfer();
  picked.items.add(new File([bytes(files.image.data)], files.image.name));
  const variant = document.querySelector('input[name="fw-variant"][value="custom"]');
  variant.checked = true;
  variant.dispatchEvent(new Event('change', { bubbles: true }));
  const input = document.getElementById('custom-fw-input');
  input.files = picked.files;
  input.dispatchEvent(new Event('change', { bubbles: true }));
}
"""


def text64(path):
    return base64.b64encode(path.read_bytes()).decode()


def module(path):
    """A script as a data: address, its imports by name for the import map"""
    text = re.sub(r"""(from\s+|import\s+)(['"])\./([\w.]+)\2""", r"\1'\3'",
                  path.read_text(encoding="utf-8"))
    return ("data:text/javascript;base64,"
            + base64.b64encode(text.encode()).decode())


def replace(page, old, new):
    if page.count(old) != 1:
        raise SystemExit(f"docs/index.html: expected one {old}")
    return page.replace(old, new)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--image", type=Path)
    parser.add_argument("out", type=Path)
    args = parser.parse_args()

    files = {"firmware": {f.name: text64(f)
                          for f in sorted((DOCS / "firmware").iterdir())}}
    if args.image:
        files["image"] = {"name": args.image.name, "data": text64(args.image)}
    imports = {f.name: module(f) for f in sorted(DOCS.glob("*.js"))}

    page = (DOCS / "index.html").read_text(encoding="utf-8")
    page = replace(page, '<link rel="stylesheet" href="./styles.css">',
                   "<style>\n" + (DOCS / "styles.css").read_text(encoding="utf-8")
                   + "</style>\n  <script type=\"importmap\">"
                   + json.dumps({"imports": imports}) + "</script>")
    page = replace(page, '<script type="module" src="./app.js"></script>',
                   '<script type="application/json" id="built-in">'
                   + json.dumps(files) + "</script>\n"
                   + '  <script type="module">' + SETUP + "</script>")
    args.out.write_text(page, encoding="utf-8", newline="\n")
    print(f"{args.out}: {args.out.stat().st_size} bytes")


if __name__ == "__main__":
    main()
