# S3_v0.1.9_240722_MGC.csf: the changes as an upgrade file

Install it like any firmware update: open http://<controller>/factory.html, choose Upgrade, pick this
file. The controller unpacks it, restarts, puts the files in place, writes the boot screen, and
restarts once more (about 1-2 minutes in all).

**Only for controllers already on firmware v0.1.9_240722.** The screen program inside (`qt`) is v0.1.9's,
with one library name changed so it loads the button hook. Installing on another firmware version
would mix versions: install that version's official firmware v0.1.9 first.

What it contains (12 files, 1.7 MB): the patched `qt` and the untouched `qt.orig`, `ptzosd`,
`libptzkeys-qt.so.5`, the status web page as the home page (vendor page kept as `factory.html`),
`mgc.cgi`, the logo, the boot screen, `version.xml` (unchanged: v0.1.9_240722) and the model marker `S3`.

What it does not do (per-controller, run "Check PTZ Controller.command" for these):
  - make factory reset keep the controller's real MAC address
  - save a restore point

Why not a full firmware: an upgrade is first unpacked into the controller's flash, which has only
about 6 MB free; the full vendor firmware is about 10 MB. An add-on of 1.7 MB stays well inside that.

Undo: install the official firmware .csf (it overwrites qt and the home page), or on the controller
`cp /mnt/mtd/oem/bin/qt.orig /mnt/mtd/oem/bin/qt && reboot`.

Rebuild after changing anything: `python3 build_csf.py` (it also checks the result the way the
controller does). Check any .csf: `python3 build_csf.py --check file.csf`.

Format and install process: see the comment at the top of build_csf.py.

Tested 2026-12-21 on the controller (v0.1.9_240722): uploaded through the Upgrade page's own
CGI steps, controller reported Updating then Finish, restarted twice (boot screen written), all files
in place with the expected checksums, hook loaded, tracking dot and watchdog running, no crashes.

**Keep the file name free of spaces.** upgrade.cgi takes the name from the address without decoding it, so a name with spaces
(sent as %20) is not found after the upload and the page says "Failed: Failed"; nothing is installed. Seen on 2026-12-22 with a
copy renamed "1 - Firmware S3_v0.1.9_240722_MGC.csf". The upload itself was complete (same md5). The same file under
its original name then installed normally the same day, which confirms the file name was the problem.

Tested again 2026-12-22 (build md5 7afbc2c7852ffe5b188e7f54a1187600), installed by the user through the Upgrade page: all program and web
files in place with the expected checksums, hook and badges running, camera list, patterns, presets and profiles unchanged (51 files).

Rebuilt 2026-12-22 (md5 1f7fd024fb3256d06377753090f7cc55) with live protection, the "Tracking is on" message and no video reload when the camera on screen is selected again, faster camera changes and smoother badges. It passes `--check` and holds the files now
running on the controller; this exact build has not been installed through the Upgrade page.
