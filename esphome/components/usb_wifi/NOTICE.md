# usb_wifi: third-party notice

The register, AGC and radio init tables and the register names in `rtl8188e.cpp`, `rtl8188f.cpp`, `rtl8192c.cpp`,
`rtl8192e.cpp`, `rtl8723b.cpp` and `rtl_regs.h` follow the Linux driver rtl8xxxu
(`drivers/net/wireless/realtek/rtl8xxxu` in <https://github.com/torvalds/linux>), changed for this component.

That driver is licensed `GPL-2.0-only`. Its notices:

- `core.c`, `8192c.c`, `8192e.c`, `8723b.c`:
  Copyright (c) 2014 - 2017 Jes Sorensen <Jes.Sorensen@gmail.com>;
  Copyright(c) 2007 - 2011 Realtek Corporation. All rights reserved.
- `8188e.c`:
  Copyright (c) 2014 - 2016 Jes Sorensen <Jes.Sorensen@gmail.com>;
  Copyright(c) 2007 - 2011 Realtek Corporation. All rights reserved.
- `8188f.c`:
  Copyright (c) 2022 Bitterblue Smith <rtl8821cerfe2@gmail.com>;
  Copyright (c) 2014 - 2017 Jes Sorensen <Jes.Sorensen@gmail.com>;
  Copyright(c) 2007 - 2011 Realtek Corporation. All rights reserved.
- `regs.h`:
  Copyright (c) 2014 - 2017 Jes Sorensen <Jes.Sorensen@gmail.com>;
  Register definitions taken from original Realtek rtl8723au driver

Licence text: <https://www.gnu.org/licenses/old-licenses/gpl-2.0.html>
