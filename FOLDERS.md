# What is where

- **Check PTZ Controller.command** in `controller-backup/`: double-click to check the controller and
  reinstall anything missing (it uses `controller-backup/ptz-tracking-source/reinstall.py`).
- `controller-backup/`: full flash backup of the controller from 2026-12-21 (mtd0-5 .bin,
  files-oem-and-param.tar.gz), RESTORE.md, the boot screen, and `ptz-tracking-source/`
  (the files the checker installs).
- `firmware/`: the add-on upgrade file S3_v0.1.9_240722_MGC.csf and its builder (`build_csf.py`).
- `reference/`: vendor firmware v0.1.7 (.csf), the original v0.1.9 screen program, the manual.
- Project root: sources (ptzkeys.c, ptzosd.c, camdb.h, webui/) and the built files.

After changing and building anything in the root, copy the built files into
`controller-backup/ptz-tracking-source/` (ptzosd, libptzkeys-qt.so.5, web/mgc.cgi, web/mgc/index.html)
so the checker installs the new version, then rebuild the .csf with `python3 firmware/build_csf.py`.

`reference/early-investigation/`: first-day files (settings snapshot from 20 Dec, keyboard program dump).

- `PTZ Controller Restore 2026-12-22.zip`: everything for a restore, to keep on another PC. Private: holds the camera passwords.
- `old-working-copies-2026-12-22.zip`: earlier versions of the source files (.bak*) and the crash log from testing.
