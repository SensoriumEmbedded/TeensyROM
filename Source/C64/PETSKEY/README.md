# PETSKEY

The C64 or C128 keyboard as a USB keyboard for whatever the TeensyROM's micro-USB port is
plugged into, through the USB Keyboard Out Special IO ([docs/USB_Keyboard.md](../../../docs/USB_Keyboard.md)).
It is in the TR menu under Utilities, and the menu starts the Special IO for it.

`source/PETSKEY.asm` is a USB-only build of
[PETSKEY Remote](https://github.com/wesbiggs/petskey-remote), which can also connect as a virtual keyboard over a SwiftLink
modem to a Linux host. The network half (the SwiftLink, the settings screen and
`PETSKEY.CFG`) and the keymap files are left out, so it reads nothing from disk and uses
the built-in keymaps; the keyboard scan, the on-screen keyboard and the translator
from key codes to HID usages are the same code.

`source/gen/` is generated in petskey-remote by `tools/petskey_build.py gen` (the
on-screen layouts, the font, the built-in keymaps, the HID usage table and the version
string). Regenerate it there and copy it here; nothing in this repository writes it.

PETSKEY Remote is Apache-2.0, and so is this program.
