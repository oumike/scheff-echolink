#!/usr/bin/env python3
"""Copy a board's images to dist/ under their release names.

- scheff-echolink-<env>-v<ver>.bin: the merged factory image (bootloader,
  partition table and app) that flashes at 0x0 with esptool.
- scheff-echolink-<env>-v<ver>-app.bin: the app alone. This is the one
  bmorcelli's Launcher (LauncherHub) installs beside itself.
- scheff-echolink-<env>-ota.bin: the same app image under the fixed name the
  firmware fetches for over-the-air updates (signed at release time).

All are checked: the bootloader and partition table must sit where the
board's sdkconfig says, the bootloader must end before the partition table,
the app must be an ESP image that is the one the factory image holds in ota_0
and fits both app slots, and the factory image must leave otadata blank, so a
USB flash always boots ota_0.

Usage: package-firmware.py <env> <pio build dir for env> <out dir>
"""

import re
import shutil
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def sdkconfig_hex(env, key):
    text = (ROOT / f"sdkconfig.{env}").read_text()
    match = re.search(rf"^CONFIG_{key}=(0x[0-9a-fA-F]+)$", text, re.M)
    if not match:
        sys.exit(f"CONFIG_{key} not found in sdkconfig.{env}")
    return int(match.group(1), 16)


def partition_table(data, offset):
    """{label: (type, subtype, offset, size)} from the table at `offset`."""
    parts = {}
    for at in range(offset, offset + 0xC00, 32):
        magic, ptype, subtype, start, size, label = struct.unpack_from("<HBBII16s", data, at)
        if magic != 0x50AA:
            break
        parts[label.rstrip(b"\0").decode()] = (ptype, subtype, start, size)
    return parts


def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    env, build_dir, out_dir = sys.argv[1], Path(sys.argv[2]), Path(sys.argv[3])
    version = (ROOT / "VERSION").read_text().split()[0]
    factory = build_dir / "firmware.factory.bin"
    app = build_dir / "firmware.bin"
    data = factory.read_bytes()
    app_data = app.read_bytes()

    bootloader = sdkconfig_hex(env, "BOOTLOADER_OFFSET_IN_FLASH")
    partitions = sdkconfig_hex(env, "PARTITION_TABLE_OFFSET")
    if data[bootloader:bootloader + 1] != b"\xe9":
        sys.exit(f"{factory}: no bootloader image at {bootloader:#x}")
    if data[partitions:partitions + 2] != b"\xaa\x50":
        sys.exit(f"{factory}: no partition table at {partitions:#x}")
    # The merge refuses overlaps but the build still "succeeds" without the
    # factory image, and an upload would silently clobber the table.
    loader_size = (build_dir / "bootloader.bin").stat().st_size
    if bootloader + loader_size > partitions:
        sys.exit(f"bootloader.bin ({loader_size} bytes at {bootloader:#x}) runs into the partition table "
                 f"at {partitions:#x}")

    parts = partition_table(data, partitions)
    for name in ("otadata", "ota_0", "ota_1"):
        if name not in parts:
            sys.exit(f"{factory}: partition table has no {name}")
    _, _, otadata, otadata_size = parts["otadata"]
    if data[otadata:otadata + otadata_size].strip(b"\xff"):
        sys.exit(f"{factory}: otadata at {otadata:#x} is not blank")
    _, _, ota_0, ota_0_size = parts["ota_0"]
    slot = min(ota_0_size, parts["ota_1"][3])
    if app_data[:1] != b"\xe9" or len(app_data) > slot:
        sys.exit(f"{app}: not an app image, or larger than the {slot // 1024} KB app slots")
    if data[ota_0:ota_0 + len(app_data)] != app_data:
        sys.exit(f"{factory}: the app at ota_0 ({ota_0:#x}) differs from {app}")

    out_dir.mkdir(parents=True, exist_ok=True)
    base = f"scheff-echolink-{env}-v{version}"
    for src, name in ((factory, f"{base}.bin"), (app, f"{base}-app.bin"), (app, f"scheff-echolink-{env}-ota.bin")):
        shutil.copyfile(src, out_dir / name)
        print(f"{out_dir / name} ({src.stat().st_size // 1024} KB)")
    print(f"bootloader.bin {loader_size} bytes at {bootloader:#x}, partition table at {partitions:#x}")


if __name__ == "__main__":
    main()
