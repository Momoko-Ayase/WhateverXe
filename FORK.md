# Changes in this fork

English | [日本語](FORK_ja.md) | [简体中文](FORK_zh.md)

This repository is a fork of [b00t0x/WhateverXe](https://github.com/b00t0x/WhateverXe). It tracks upstream releases and carries fixes that are not part of upstream. Everything else, including setup and compatibility, follows the upstream [README](README.md) and [CHANGELOG](CHANGELOG.md).

This fork publishes no releases. To use these fixes, build `WhateverXe.kext` from this repository as described in [Build and test](README.md#build-and-test) and use it in place of the upstream release. Use the WhateverXe Graphics release that the upstream CHANGELOG lists for the same version.

Current base: upstream WhateverXe 0.9.0.

## Fixed

### Display

Applies to Alder Lake-N / Twin Lake, Alder Lake-H/P/U and Raptor Lake-H/P/U.

- Fix a startup hang when macOS uses a scaled (HiDPI) resolution on the internal display. The display bandwidth setup now accounts for the scaled source size and the two-pixels-per-clock display clock rule.
- Spread internal-panel brightness over the full usable range. The panel's minimum brightness level from the firmware tables is respected, so low brightness steps no longer collapse into the same level.

Tested on Raptor Lake-P with a HiDPI internal display.

### Graphics acceleration

Applies to all supported GPUs with the required `-disablegfxfirmware` boot argument, under which WhateverXe schedules GPU work itself.

- Fix a kernel panic when the GPU switched between two pieces of work from the same application context. Tested on Raptor Lake-P.
- Fix GPU work that could never complete when the GPU contexts of two applications happened to share the same internal number. The affected application froze while waiting for the GPU, and WindowServer eventually stopped responding and the system restarted. Tested on Raptor Lake-P.

## Known issues

These are in addition to the upstream [known issues and limits](README.md#known-issues-and-limits).

- With `-disablegfxfirmware`, if GPU work stops completing while the GPU itself keeps running, macOS skips its usual GPU reset. The application waiting for that work freezes, and WindowServer can eventually stop responding and restart the system. A GPU that actually hangs is still reset normally.
