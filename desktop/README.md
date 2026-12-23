# Ultra 62 Tools, desktop

The web tools in [`docs/`](../docs) as a Windows program that works without a
browser or internet. Nothing is copied: it shows `docs/` as it is, with the
firmware in `docs/firmware`.

```
cd desktop
npm install
npm start        # run it
npm run dist     # dist/Ultra62Tools-<version>.exe, nothing to install
npm run dist:win7  # ...-win7.exe, for Windows 7 and 8, 32 or 64 bits
```

The Windows 7 version is the same program on Electron 22, the last that runs
there. It gets no more security updates: on Windows 10 and 11 use the other.
