# Bundled USB Bluetooth firmware

`rtl_bt/rtl8761bu_fw.bin` and `rtl_bt/rtl8761bu_config.bin` are the Realtek
RTL8761BU firmware used by the TP-Link UB500 adapter on this head unit.

They are copied from Debian's `firmware-realtek` 20230210-5 (identical bytes to
upstream linux-firmware). They are bundled here on purpose:

- Armbian's `armbian-firmware` does not ship them, and
- installing Debian's `firmware-realtek` replaces `armbian-firmware` (the
  Armbian package provides and conflicts with it), which deletes the Broadcom
  `BCM4330B1.hcd` blob this board's WiFi/Bluetooth combo chip needs.

`packaging/initramfs/rtl8761bu-initramfs-firmware` copies them into the initrd
because `btusb` is built into this kernel and probes before `/` is mounted.

Licensing: see `LICENSE.firmware-realtek`, extracted from the same package.
The Realtek firmware licence permits redistribution.
