# USB bench control

Bench control lets a host PC drive Nyx over USB while Nyx sits in its menu. Touch keeps working.

## Security

There is **no authentication**. Anyone with a cable can boot entries, expose the SD card, or power the
console off. It is therefore **off by default**.

## Enabling

In `bootloader/hekate_ipl.ini`:

```
[config]
bench_control=1
```

Nyx brings the gadget up when its menu shows. It is stopped before UMS, HID emulation, payload launch,
hekate reload and boot, and restarted afterwards.

## USB identity

| Field | Value |
|---|---|
| VID | `0x11EC` (shared with hekate's other gadgets) |
| PID | `0xA7E3` (UMS `A7E0`, HID gamepad `A7E1`, HID touch `A7E2`) |
| Interface | one, class/subclass/protocol `0xFF` (vendor specific) |
| Bulk OUT | `0x01` (host to Nyx) |
| Bulk IN | `0x81` (Nyx to host) |

## Protocol

One ASCII line per command, sent as one bulk OUT transfer (max 127 bytes, newline optional).
The reply comes as one bulk IN transfer (max 4095 bytes) made of lines. The last line is `OK` (optionally
followed by text) or `ERR <reason>`.

| Command | Reply |
|---|---|
| `PING` | `OK hekate <version>` |
| `LIST` | `ENTRY <id> <title>` per entry of `bootloader/hekate_ipl.ini` and `bootloader/ini/*.ini` (`-` if no `id=`), then `OK` |
| `BOOT <id>` | `OK`, then Nyx boots the entry through hekate's boot-by-id path |
| `UMS SD` | `OK`, then the SD card is exposed like Tools > USB Tools > SD Card. Bench control resumes after eject |
| `MENU` | `OK` |
| `REBOOT RCM` | `OK`, then reboot to RCM (plain reboot on patched units) |
| `POWEROFF` | `OK`, then power off |
| `INFO` | `version <v>`, `battery <n>%` (if readable), `OK` |

The reply is sent before the action runs.

## Errors

- `ERR unknown command`
- `ERR bad id`: `BOOT` without an id, or an id longer than 7 characters (the `boot_cfg_t.id` limit).
- `ERR unknown id`: no entry has this `id=`.
- `ERR sd`: the SD card could not be mounted.
- `ERR unsupported target`: `UMS` other than `SD`, `REBOOT` other than `RCM`.

## Limits

- One command at a time; a reply not read within 3 s drops the session and the gadget restarts.
- `LIST` replies are cut at 4095 bytes.
- No authentication or encryption.
- While UMS, HID emulation or a launch owns the controller, bench control is down.

## Client

`tools/benchctl.py` (Python 3, pyusb): `benchctl.py ping|list|boot ID|ums|info|rcm|poweroff`.
