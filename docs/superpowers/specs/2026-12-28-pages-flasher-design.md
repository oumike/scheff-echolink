# GitHub Pages site with a browser flasher

**Intent:** a one-page install site at oumike.github.io/scheff-echolink, so
users can flash the latest release without PlatformIO or Launcher. Mirrors
scheff-zello's site.

**Approaches:** (1) copy scheff-zello's `site/` + `pages.yml` +
`scripts/build-site.py` and adapt (picked: proven, shared look); (2) a
hand-maintained static manifest pointing at release URLs (rejected: GitHub
release assets lack CORS headers, so esp-web-tools can't fetch them);
(3) a Jekyll/README-driven page (rejected: no flasher).

**Design:**
- `site/`: page, style and logo (the CardputerZero icon), `devices.json`
  listing the five ESP32 boards, a hold-to-talk demo (green transmitting,
  red while *ECHOTEST* plays back). CardputerZero is pointed at its app store.
- `pages.yml` downloads only the full images (`scheff-echolink-<env>-vX.Y.Z.bin`)
  of the latest release; `build-site.py` splits each into parts that skip the
  data partitions (nvs, storage, coredump) but flash blank otadata, so
  reinstalling keeps Wi-Fi, account and server lists unless the user erases.
- `release.yml` calls `pages.yml` after publishing; it also runs on pushes
  touching `site/`.
