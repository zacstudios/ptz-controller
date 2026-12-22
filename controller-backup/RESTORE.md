# MGC Studio – PTZ Controller (YCS-31DP / S3) — flash backup (2026-12-21)

Taken over telnet from the controller at <controller>, firmware v0.1.9_240722,
with the F1/F2 tracking mod and on-screen badge installed. (Since 2026-12-21 F1/F2 no longer also trigger the factory Auto Iris; see ptz-tracking-source/README.md.)
Each image's checksum was compared with one computed on the controller: all match.

| File | Partition | Flash offset | Size | md5 |
|---|---|---|---|---|
| mtd0-uboot.bin  | bootloader | 0x0000000 | 0x0100000 | c5069ad88e13260ff2212d5d0d657d00 |
| mtd1-kernel.bin | kernel     | 0x0100000 | 0x0280000 | 1af91cefd565c3ac549f76b4e5b3fb13 |
| mtd2-rootfs.bin | system (squashfs, read-only) | 0x0380000 | 0x0200000 | 8811643f3cb700a97cdc684fabf4b15a |
| mtd3-param.bin  | settings, camera list (jffs2) | 0x0580000 | 0x0100000 | 1586bc161f92b9fd4ea10805199bc626 |
| mtd4-oem.bin    | apps: keyboard, qt, web, Qt libs (jffs2) | 0x0680000 | 0x1930000 | 592630f85e3aa3cf189a729600a08120 |
| mtd5-other.bin  | other      | 0x1FB0000 | 0x0050000 | f91152fab791d4dc0677a289d90478a5 |

32 MB SPI NOR flash, 64 KB erase blocks. Kernel cmdline:
`mtdparts=hi_sfc:1M(uboot),2560k(kernel),2M(rootfs),1M(param),25792k(oem),320k(other)`

Also here:
- `files-oem-and-param.tar.gz` — every file from /mnt/mtd/oem and /mnt/mtd/param (411 entries).
- `ptz-tracking-source/` — source and builds of the tracking mod (see its README.md).

## 1. Undo just the tracking mod (controller boots normally)

    telnet <controller>      (user root)
    cd /mnt/mtd/oem/bin && cp qt.orig qt && rm ptzosd /mnt/mtd/oem/lib/libptzkeys-qt.so.5 && sync && reboot

## 2. Restore individual files (controller boots, telnet works)

Extract the file you need from `files-oem-and-param.tar.gz` on the Mac, send it to the controller and copy it in place. From the Mac:

    nc -l 19092 < somefile          # on the Mac (or any one-shot sender)
    nc <mac ip> 19092 > /tmp/somefile    # on the controller, then cp to its place, sync

Never overwrite a file a running program is using in place: copy to `name.new`, then `mv name.new name`, then reboot.

## 3. Restore a whole partition (controller does not boot)

This controller's Linux has no flashcp/flash_erase, so whole-partition restores are done from the
U-Boot bootloader. That needs a USB-to-serial (3.3 V TTL) adapter on the board's debug UART
(console ttyAMA0, 115200 baud) and a TFTP server on the Mac serving these .bin files.
Typical HiSilicon U-Boot commands, e.g. for the apps partition:

    setenv serverip <mac ip>; setenv ipaddr <controller>
    sf probe 0
    mw.b 0x82000000 0xff 0x1930000
    tftp 0x82000000 mtd4-oem.bin
    sf erase 0x680000 0x1930000
    sf write 0x82000000 0x680000 0x1930000

Use the offset and size from the table for other partitions. Do not rewrite mtd0 (bootloader)
unless it is actually damaged: a failed bootloader write needs a hardware programmer to recover.

## Boot screen
Installed 2026-12-21: `boot-screen/bootLogo.jpg` (MGC Studio / PTZ CONTROLLER; the earlier "PTZ Controller" one is `bootLogo-ptzcontroller.jpg`), built by
`boot-screen/make_bootlogo.py`. It is drawn at 16:9 and squeezed to 800×600 because the bootloader
stretches its 800×600 picture across the widescreen display.
The factory picture is `original-boot-logo.jpg`.

To change it (either file): copy it to the controller as `/mnt/mtd/oem/bootLogo.jpg`, run `sync`, then `reboot`.
The startup script runs the vendor's `write_jpg`, which stores it at flash offset 0xC0000 (max 128 KB,
baseline JPEG), deletes the file and reboots once more.

## After a firmware update (or if the buttons stop working)
Double-click **Check PTZ Controller.command** in this folder (or run
`python3 ptz-tracking-source/reinstall.py`). It reports each part; if anything is missing it
offers to reinstall: copies the hook and badge helper, saves the new firmware's screen program
as `qt.orig` and patches it, re-applies the boot screen, reboots and checks again.
Controller at another address: `PTZ_HOST=1.2.3.4` before the command, or `--host`.
If you set a root password on the controller: `PTZ_PASSWORD=...` in the environment.

## Crash log
`/mnt/mtd/param/ptzcrash.log` on the controller (shown by Check PTZ Controller.command). The
watchdog restarts the screen program automatically if it crashes. To clear the log:
`rm /mnt/mtd/param/ptzcrash.log` over telnet.

## Status web page
http://<controller>/ (also /mgc/) — tracking on/off, camera 1/2, health and crash log. The factory
home page (firmware upgrade, settings import/export) is at http://<controller>/factory.html, linked
from the header; the original is also kept as `index.html.orig`. Files: `/mnt/mtd/oem/web/html/index.html`,
`/mnt/mtd/oem/web/html/mgc/` and `/mnt/mtd/oem/web/html/cgi-bin/mgc.cgi` (copies in
`ptz-tracking-source/web/`). Reinstalled by Check PTZ Controller.command if missing.

## Camera list editor
The web page's Cameras section edits /mnt/mtd/param/config/devices.db. Before each change the previous
file is kept as devices.db.bak; the list as it was on 2026-12-21 is devices.db.factory-2026-12-21 (on the
controller) and devices.db.before-web-editor (this folder). To put a copy back over telnet:
`cp /mnt/mtd/param/config/devices.db.factory-2026-12-21 /mnt/mtd/param/config/devices.db; sync`

## After a factory reset on the touchscreen (2026-12-21)
A factory reset only resets settings; the tracking add-ons stay installed and the MAC address stays the same.
Open the controller's web page and tap **Restore Point → Restore Settings** to get your cameras, network,
language and key sounds back (the controller restarts once). Save a new restore point whenever you change cameras.
A *firmware upgrade* removes the add-ons: double-click "Check PTZ Controller.command" to put them back.

## Upgrade file with all the changes (2026-12-21)

firmware/S3_v0.1.9_240722_MGC.csf installs the changes through the controller's own Upgrade page
(http://<controller>/factory.html). Only for firmware v0.1.9_240722. See firmware/README.md.
After installing it, still run "Check PTZ Controller.command" once (real MAC on factory reset,
restore point).

## Backups made on 2026-12-22
- `settings-backup-2026-12-22-2320.tgz`: **the newest, use this one.** Like the next one, plus the vision mixer address and live protection.
- `settings-backup-2026-12-22-2254.tgz`: 20 learnt presets (10 per camera), the re-recorded Audience Camera Pattern 1 and
  its new Patrol 1. No location profiles. The same content is on the controller (Settings > Backup > Save on Controller).
- `settings-backup-2026-12-22-1347-production.tgz`: production state after the test leftovers were cleared: 20 learnt presets
  (10 per camera), Pattern 1 and Patrol 1 per camera. No location profiles (none were saved at the time).
- `settings-backup-2026-12-22-1346-before-cleanup.tgz`: the same, just before the clean-up.
- `settings-backup-2026-12-22-1230.tgz`: only 3 learnt presets, but has the old Profile 1 and 2. As below, plus location profiles 1 and 2 and the
  Slower Pan When Zoomed switch. Needs the web page of 2026-12-22 12:01 or later (the upgrade file in `firmware/` has it).
- `settings-backup-2026-12-22.tgz` (08:12, before the profiles): camera list, settings, patrols, patterns, preset positions and pictures, grid
  switch. Load it on the web page: Settings > Backup > restore from a file.
- `controller-full-2026-12-22.tgz`: every file in `/mnt/mtd/oem` and `/mnt/mtd/param` with the current modified
  software. A reference copy; the usual way back is the upgrade file in `firmware/`.
- All of them contain the camera passwords. Keep them private.
- `files-oem-and-param.tar.gz` and the `mtd*.bin` files are still the original factory state.

Tested on the controller on 2026-12-22: factory reset on the touchscreen (camera list emptied; add-ons, patterns and profiles
stayed; same address), then `settings-backup-2026-12-22-1230.tgz` restored through the web page's own restore step. One restart, about
20 s; all 51 files identical to 12:30, both cameras answering, picture running.

## Cleared for production (2026-12-22)
On the controller: 8 old program copies (.bak-*, .prev), the crash log (starts again from 0) and one stray pattern of a camera no longer used.
On the Mac: the old working copies (.bak*) and the cleared crash log are in `old-working-copies-2026-12-22.zip` in the project folder.
