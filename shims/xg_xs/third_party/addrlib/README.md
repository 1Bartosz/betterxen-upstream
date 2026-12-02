# Vendored AMD addrlib

Unmodified copy of Mesa `src/amd/addrlib` at tag `mesa-25.2.0`, commit `0b97dcdd9424fce130054e1972a610b765644003` (`VERSION: bump for 25.2.0`).

Source: <https://gitlab.freedesktop.org/mesa/mesa/-/tree/0b97dcdd9424fce130054e1972a610b765644003/src/amd/addrlib>

42 of the 44 source files carry `SPDX-License-Identifier: MIT` (Advanced Micro Devices, or Intel on `meson.build`). `src/core/addrswizzler.cpp` and `src/core/addrswizzler.h` carry the same AMD copyright block dated 2024 and the words "All rights reserved", and they do not carry an SPDX line. They are compiled because gfx10, gfx11 and gfx12 include them. `meson.build`, which lists them, is SPDX MIT. No file in this directory was edited.

**Licence of `src/core/addrswizzler.cpp` and `src/core/addrswizzler.h`:** AMD added
`SPDX-License-Identifier: MIT` to both files upstream in Mesa commit `d778ede72`
("amd: import gfx11.7 addrlib", 2026-04-17, merge request 40958), the licence of the rest of addrlib.
The copies here predate that line and are otherwise as vendored.
