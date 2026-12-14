# uefi-beyond0lte

Mu-Silicium board overlay for the Samsung Galaxy S10e (SM-G970F,
`beyond0lte`, Exynos 9820). This is the firmware checkout consumed by the
[UniXNU-beyond0lte](https://github.com/UniXNU/UniXNU-beyond0lte) device port
(`scripts/package.sh --os ios-26.5-23F77 --uefi ../uefi-beyond0lte`).

SPDX-License-Identifier: `BSD-2-Clause-Patent` (see [LICENSE](LICENSE)).
`Resources/Scripts/mkbootimg.py` is AOSP code under Apache-2.0; its header
is retained. `DeviceBuild.py` derives from Microsoft's Mu template; its
header is retained.

## Layout

| Path | Contents |
| --- | --- |
| `Platforms/Samsung/beyond0ltePkg/` | Board package: DSC/FDF/DEC, `DeviceBuild.py`, B2L DXE drivers (touch, EL2, GIC suspend, reset/SEH hooks), keypad/memory-map libraries, BootShim config |
| `Silicon/Samsung/S5E9820Pkg/` | Exynos 9820 silicon package (UFS, HSI2C libraries) |
| `BootShim/` | Android boot-image shim source (`BootShim.S`) |
| `Resources/DTBs/beyond0lte.dts` | Board device-tree source (EUR OPEN reference). The compiled `.dtb` is a build artifact and is not committed; regenerate with `dtc -I dts -O dtb -o beyond0lte.dtb beyond0lte.dts` (warnings only are expected) |
| `Resources/Configs/beyond0lte.toml` | BootShim/FD/boot-image geometry |
| `Resources/Scripts/mkbootimg.py` | Android boot-image packer (AOSP, Apache-2.0) |

## Prerequisites (not in this repository)

- The Mu-Silicium core checkouts `DeviceBuild.py` expects on `PackagesPath`
  (`Mu_Basecore`, `Common/Mu`, `Silicon/Silicium`, …) plus an AARCH64 GCC/Clang
  toolchain and `edk2toolext`.
- The proprietary firmware inputs in [proprietary-files.txt](proprietary-files.txt),
  extracted from the owner's phone. They are never committed.

## Build

Follow the firmware build in UniXNU-beyond0lte's `FIRMWARE-VM-STEPS.md`, then
point the device packaging at this checkout (see above). The full 4 MiB FD is
`Build/beyond0ltePkg/RELEASE_CLANGPDB/FV/SILICIUM_UEFI.fd`.
