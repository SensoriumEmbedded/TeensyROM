# Settings catalog

Every user setting is described once, in the `SettingDefs[]` table in `Source/Teensy/Settings/SettingsCatalog.h`: its key, menu name, values, default, and where it is stored. The main image's thread-mode code reads and writes settings through `SettingGet()` and `SettingSet()` in `Settings.h`.

- **Storage.** The catalog describes the EEPROM map in `Common_Defs.h`; it does not change it. Several settings share a byte, and `SettingSet()` changes only its own bits.
- **IO1 registers.** Settings the C64 menu edits also have an IO1 register holding the same byte as EEPROM. The C64 reads and writes that register. The PHI2 interrupt only notes which register was written, and `SettingsSaveMirror()` stores it from the main loop. The interrupt reads the registers it needs and never calls the catalog, which is `FLASHMEM` code over a `PROGMEM` table.
- **Services.** `special_io` switches Special IO Off or On, and each service of the Multi IO set has its own key ([Special_IO_Services.md](/docs/Special_IO_Services.md)). `SettingSet()` changes one row of the set, as its key on the settings page does, so it refuses a service that can't run beside the others, one the board lacks, and an untested set while `untested_io` is off. To swap two services that can't run together, turn the first off before turning the second on. Turning `untested_io` off while the set is an untested one clears the set. Services keep their settings while `special_io` is off.
- **Text.** Keys and names are `char` arrays inside the table, not pointers: a string literal behind a pointer is placed in RAM1 even when the table is in flash.
- **Boards.** Both boards have the same settings at the same addresses. One whose hardware a TeensyROM lacks is marked `sfAbsent` there.
- **MinimalBoot and extensions** do not carry the catalog. They read the few EEPROM bytes they need directly.

## Adding a setting

1. Place it in EEPROM: free bits of a `eepAdPwrUpDefaults` byte, or new bytes from the unused area in `InternalEEPROMmap`. Both hold zero on boards already in use, so zero has to mean the default, with `sfZeroIsDefault` if the default is not zero; otherwise the EEPROM version must change (see the version comment in `Common_Defs.h`).
2. Add its id to `SettingId` and its entry to `SettingDefs[]`, in the same position. A text default goes in `SettingTextDefaults[]`.
3. A Multi IO service needs no address of its own: use `ServiceSetting` with its row, and the row's settings as the choices, in the same order.
4. If the C64 edits it through a new register, add that register to the group in `IO1Hndlr_TeensyROM()` that requests `rsWriteEEPROM`.
5. Run `UPDATE_SETTINGS_CATALOG=1 node --test Source/Teensy/tests/settings.test.js` to update the list below, then `npm test`.

## Keys

"Per launch" settings are ones that make sense for a single program; nothing sets them that way yet. Key names become permanent once a host can use them. `timezone` counts half hours from UTC. The address, MAC, background SID and download folder defaults are written by `SetEthEEPDefaults()` and `SetEEPDefaults()`.

<!-- key list: start -->
### General

| Key | Menu name | Values | Default | Notes |
|---|---|---|---|---|
| `special_io` | Special IO | `off`, `on` | `off` | per launch |
| `midi` | MIDI | `off`, `datel`, `sequential`, `passport`, `namesoft` | `off` | per launch |
| `swiftlink` | SwiftLink | `off`, `on`, `web` | `off` | per launch |
| `reu` | REU | `off`, `on` | `off` | TR+ only, per launch |
| `georam` | GeoRAM | `off`, `on` | `off` | per launch |
| `usb_mouse` | USB Mouse In | `off`, `on` | `off` | per launch |
| `kernal_replace` | Kernal Repl | `off`, `on` | `off` | TR+ only, per launch |
| `usb_keyboard` | USB Keyboard Out | `off`, `on` | `off` | per launch |
| `debug` | Debug | `off`, `on` | `off` | per launch |
| `untested_io` | Untested IO combos | `off`, `on` | `off` |  |
| `kernal_file` | Kernal replace file | file path |  | TR+ only, per launch |
| `reu_file` | REU Pre-load/save file | file path | `SD:/reu.reu` | TR+ only, per launch |
| `reu_size` | REU Size | `auto`, `ram_128k`, `ram_256k`, `ram_512k`, `sd_1m`, `sd_2m`, `sd_4m`, `sd_8m`, `sd_16m` | `auto` | TR+ only, per launch |
| `host_serial` | USB Host Serial Dev | `none`, `nfc`, `tr_control` | `none` | applied by a restart |
| `alt_button` | Alt Btn Action | `autolaunch`, `pause`, `tr_menu`, `reboot`, `none` | `autolaunch` | TR+ only, per launch |
| `joystick2_speed` | Joystick2 Speed | 0 to 15 | 9 |  |
| `show_extensions` | Show File Extensions | off, on | off |  |
| `reset_detect` | Ext Reset Detect | off, on | on | TR+ only, per launch |
| `freezer_reu` | RR/FC3-101/SS REU | off, on | on | TR+ only, per launch |
| `usb_mouse_divider` | USB Mouse Divider | 1 to 31 | 4 | per launch |

### Startup

| Key | Menu name | Values | Default | Notes |
|---|---|---|---|---|
| `background_sid` | Play selected SID | off, on | on |  |
| `background_sid_file` | SID file | SID file path |  |  |
| `tcp_listen` | Enable TCP Listener | off, on | off | applied by a restart |
| `net_time` | Synch RTC via net | off, on | off |  |
| `autolaunch` | Auto-Launch Enable | off, on | off |  |
| `autolaunch_file` | Auto-Launch file | file path | `TR:/Test+Diags/DesTestMAX:  Desmond's RAM Test` |  |

### Hot keys

| Key | Menu name | Values | Default | Notes |
|---|---|---|---|---|
| `hot_key_1` | Hot Key #1 | file path | `TR:/MIDI + ASID/Cynthcart 2.0.1       +Datel MIDI` |  |
| `hot_key_2` | Hot Key #2 | file path | `TR:/Test+Diags/REU-Checker v1.0            +REU` (TR: `TR:/MIDI + ASID/Station64 2.6      +Passport MIDI`) |  |
| `hot_key_3` | Hot Key #3 | file path | `TR:/Utilities/CCGMS 2021 Term       +SwiftLink` |  |
| `hot_key_4` | Hot Key #4 | file path | `TR:/MIDI + ASID/TeensyROM ASID Player    +TR ASID` |  |
| `hot_key_5` | Hot Key #5 | file path | `TR:/Games/Jupiter Lander` |  |

### Colors

A color is one of `black`, `white`, `red`, `cyan`, `purple`, `green`, `blue`, `yellow`, `orange`, `brown`, `light_red`, `dark_gray`, `medium_gray`, `light_green`, `light_blue`, `light_gray`.

| Key | Menu name | Values | Default | Notes |
|---|---|---|---|---|
| `color_background` | Screen Background | color | `black` |  |
| `color_border` | Screen Border | color | `purple` |  |
| `color_banner` | Top of screen banner color | color | `purple` |  |
| `color_time` | Time Display & Headings | color | `light_red` |  |
| `color_option` | Input key option indicator | color | `yellow` |  |
| `color_text` | General text/descriptions | color | `light_blue` |  |
| `color_name` | File names & Values | color | `light_green` |  |

### MIDI

| Key | Menu name | Values | Default | Notes |
|---|---|---|---|---|
| `midi_note_on_off` | Note Off/On | off, on | on | per launch |
| `midi_poly_aftertouch` | AfterTouch Poly | off, on | on | per launch |
| `midi_control_change` | Control Change | off, on | on | per launch |
| `midi_program_change` | Program Change | off, on | on | per launch |
| `midi_aftertouch` | AfterTouch | off, on | on | per launch |
| `midi_pitch_bend` | Pitch Change | off, on | on | per launch |
| `midi_sysex` | System Exclusive | off, on | on | per launch |
| `midi_time_code` | TimeCode QuarterFrame | off, on | on | per launch |
| `midi_song_position` | Song Position | off, on | on | per launch |
| `midi_song_select` | Song Select | off, on | on | per launch |
| `midi_tune_request` | Tune Request | off, on | on | per launch |
| `midi_real_time` | Real Time System | off, on | on | per launch |

### Time

| Key | Menu name | Values | Default | Notes |
|---|---|---|---|---|
| `clock_24h` | 24 hour clock | off, on | off |  |
| `timezone` | Local Time Zone | -24 to 28 | 0 |  |

### Network

| Key | Menu name | Values | Default | Notes |
|---|---|---|---|---|
| `dhcp` | DHCP | off, on | on | applied by a restart |
| `mac` | MAC Address | MAC address |  | applied by a restart |
| `ip` | Static IP | IPv4 address |  | applied by a restart |
| `dns_ip` | DNS IP | IPv4 address |  | applied by a restart |
| `gateway_ip` | Gateway IP | IPv4 address |  | applied by a restart |
| `subnet_mask` | Subnet Mask | IPv4 address |  | applied by a restart |
| `dhcp_timeout` | Init Timeout | 1 to 65535 ms | 15000 | applied by a restart |
| `dhcp_response_timeout` | DHCP Resp Timeout | 1 to 65535 ms | 4000 | applied by a restart |
| `download_path` | Browser download folder | folder path |  |  |
<!-- key list: end -->
