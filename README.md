# hi3861-reboot

`hi3861-reboot` is a tiny one-shot tool for the ANRAN C2 (Ingenic T31ZL + Hi3861L Wi-Fi MCU) on the stock `3.10.14-Archon` kernel. It asks the Hi3861L to reset the T31, so that a reboot keeps Wi-Fi working.

It does one thing and is separate from `hi3861d`/`hi3861ctl` on purpose. The daemon keeps the link alive and the control tool talks to the daemon; neither of them should grow into a do-everything replacement for `ppsapp`.

## Why it is needed

A plain T31 reboot (BusyBox `reboot`, i.e. `reboot(2)`) breaks the SDIO link to the Hi3861L every time:

- On the next boot the SDIO card enumerates and `hcc_host_init` reports success.
- The Hi3861L never answers anything: no hello ack, no heartbeat replies, no poll replies.
- The SDIO IRQ count stays frozen, and `wifi_gpio_intr` fires once.
- It stays like that until the Hi3861L's **180 s rule** (it resets the T31 when heartbeats and polls stop) resets the T31. That boot is normal.

This was seen on 4 of 4 soft reboots (2026-12-19). It also happens when the SDIO driver is unbound before rebooting. So it is not caused by the kernel driver's `.shutdown` hook, which writes 1 ("allow sleep") to F0 register 0xF0, sends host message 4 (`PM_WLAN_OFF`), and disables function 1. The Hi3861L side simply does not survive the T31 rebooting under it.

The stock firmware never reboots the T31 by itself. Stock `/usr/bin/reboot` sends SIGTERM to `ppsapp`. Its signal handler runs the "device reboot" path, which ends by sending the Hi3861L a **reboot request**, and the Hi3861L then resets the T31. Both sides restart together.

Sending that request by hand was tested on 2026-12-19 (n = 2). Each time the T31 was reset at once, and the next boot was CONNECTED with an IP within about a minute.

## What it does

1. `sync()`.
2. Opens a netlink socket, protocol 28. This is the Hichannel driver's user-message pass-through: the kernel forwards the payload unchanged to the Hi3861L as an HCC user message. The socket uses a kernel-assigned port id, so it never clashes with `hi3861d` (port 1100).
3. Sends the disconnect (command 0x09), then waits 300 ms:

   ```
   55 01 a7 00 00 00 08 00   outer: magic, type 1 = command, request id, 0, seq 0, length 8
   55 11 09 00 00 00 08 00   inner: magic, checksum, command 0x09 = disconnect, 0, 0, 0, length 8
   ```

   While the chip runs its softAP (Thingino's setup portal), it ignores the reboot request. The disconnect stops the AP and leaves the chip in station mode, where the reboot request works. Both were tested on the camera on 2026-12-23. In station mode the disconnect only drops the link a moment before the reset.
4. Sends the reboot request, 16 bytes:

   ```
   55 01 a6 00 00 00 08 00   outer: magic, type 1 = command, request id, 0, seq 0, length 8
   55 08 00 00 00 00 08 00   inner: magic, checksum, command 0x00 = reboot, 0, 0, 0, length 8
   ```

   The inner checksum is the low byte of the sum of inner bytes 2..len-1 (here 0x00 + 0x08). The Hi3861L computes it and reports it in its ack, but does not reject a wrong one (tested 2026-12-19). The tool computes it anyway to match the stock bytes exactly.
5. Waits (default 5 s, `-t N`). When it works, the T31 is reset during this wait and the tool never returns.
6. If no reset came, it prints a warning and exits 1.

`-T` checks both built messages against the stock bytes. It runs on the build host (`make test`).

Never extend this tool to send command 0x68 (shutdown) or 0x03 (standby). Those ask the Hi3861L to cut the T31's power.

## How it is wired in

It runs as the last shutdown action in `/etc/inittab`:

```
::shutdown:/bin/umount -a -r
::shutdown:/usr/sbin/hi3861-reboot
```

BusyBox init runs `::shutdown` actions **before** it sends SIGTERM/SIGKILL to all processes and calls `reboot(2)`. So when the request goes out, filesystems are already read-only and everything else is still intact. If the Hi3861L does not reset the T31, the tool exits and init finishes the normal reboot. That is the old behaviour: Wi-Fi is dead until the 180 s reset.

Shutdown actions run for `reboot`, `halt` and `poweroff` alike, so all three now end in an immediate T31 reset. The T31 cannot power itself off on this board; without the hook, `halt`/`poweroff` would hang until the 180 s reset anyway.

## Evidence (Ghidra, stock firmware)

- `ppsapp` registers one handler (`0x43fd58`) for signals 2, 3, 9, 15 and 16. For 15 it logs "signo: %d, to reboot..." and queues event 1.
- Event 1 runs "device reboot..." (`0x42bafc`). It waits for upgrades and SD formatting, syncs, sleeps 1 s, then calls the syslink reboot (`0x434a38` → `0x441d18`, "send reboot cmd success"). That builds the inner header with command byte 0x00 and length 8. The framer (`0x44161c`) adds the checksum and the type 1 outer header.
- The siblings use other command bytes: shutdown `0x441dfc` uses 0x68, standby `0x441ee8` uses 0x03.
- Stock kernel: the `oal_sdio` driver struct (`0x804d9bf0`) has `.drv.shutdown = oal_sdio_dev_shutdown` (`0x802ab234`). The driver has no reboot notifier and calls no `sdio_reset`.

## Build

```
make CROSS_COMPILE=<toolchain>/bin/mipsel-linux-
make test        # host self-test of the message bytes
```

On Thingino, the `hi3861-reboot` package installs it as `/usr/sbin/hi3861-reboot`, and the `wifi-hi3861l` package adds the `inittab` line.

## License

MIT; see `LICENSE`.
