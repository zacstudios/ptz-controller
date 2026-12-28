# MGC Studio – PTZ Controller (YCS-31DP / S3) add-ons

Add-ons for the Zowietek/SMTAV YCS-31DP ("S3") PTZ joystick controller, firmware v0.1.9_240722: on-screen badges and lens display,
auto-tracking on F1/F2, preset / patrol / pattern / scene modes, location profiles, Quick Align for cameras that were set up slightly turned, slow preset moves, live protection and an ON AIR tag with an OSEE GoStream vision mixer, and a web page for phones and laptops.
Unofficial: not made, supported or endorsed by the manufacturer. Use at your own risk and keep a backup of the controller first. Keep the
controller on a trusted network only.

**[Quick guide (PDF)](https://github.com/zacstudios/ptz-controller/blob/main/MGC%20Studio%20-%20PTZ%20Controller%20quick%20guide.pdf)** · **[Download the latest release](https://github.com/zacstudios/ptz-controller/releases/latest)**

## Install

**Before you start**
- Only for the YCS-31DP (S3) on firmware **v0.1.9_240722**. Both ways below stop on any other version.
- Export your settings on the controller's own web page, and have the manufacturer's official v0.1.9 firmware file at hand: it is the way back if something goes wrong.
- The controller restarts, so don't do this just before an event.
- You need a Mac with Python 3, on the same network as the controller.
- Download `ptz-controller-addons-v1.1.16.zip` from the [latest release](https://github.com/zacstudios/ptz-controller/releases/latest) and unzip it. If macOS blocks a `.command` file: System Settings > Privacy & Security > **Open Anyway**.

**Way A: install from the Mac**
1. Right-click **Check PTZ Controller.command** and choose **Open**.
2. Type the controller's address. It is on the controller under MENU, Network Set.
3. It lists what is missing. Answer `y` to install, and keep the power on until it says "All done."

**Way B: make a firmware file and load it yourself**
1. Right-click **Make Firmware File.command**, choose **Open** and type the address. It copies the original files from your controller, changes nothing on it, and makes `S3_v0.1.9_240722_MGC.csf`.
2. On the controller's web page (`http://<controller address>/`, or `/factory.html` if the add-ons are already on it) choose **Upgrade** and pick that file. Keep the file name exactly as it is: a space in it makes the upgrade fail.
3. Keep the power on while the controller restarts.

The file from way B holds the manufacturer's software, so keep it for your own controllers and don't share it. Unlike way A, it does not make a factory reset keep the controller's MAC address.

Afterwards, open `http://<controller address>/` on a phone or laptop for the web page.

**Undo:** the steps are in `START HERE.txt` inside the ZIP.

**Safety:** the web page has no password, and the controller's maintenance login may have none. Keep the controller on a trusted network, never on guest Wi-Fi or open to the internet.

`controller-backup/RESTORE.md` has the technical restore notes.

## What is in this repository

| Where | What |
|---|---|
| `ptzosd.c`, `camdb.h`, `jpgthumb.h` | overlay, camera list, patrols, patterns, profiles (the `ptzosd` program) |
| `ptzkeys.c` | button and joystick hook loaded by the controller's screen program |
| `webui/` | web page and its CGI script |
| `badges/`, `bootlogo/`, `guide/` | letters, boot screen, quick guide |
| `controller-backup/ptz-tracking-source/make_firmware.py` | makes the upgrade file from your own controller's original files |
| `firmware/build_csf.py` | the upgrade file format: packing and checking |
| `controller-backup/` | checker / installer (`Check PTZ Controller.command`) and restore notes |

**Not in this repository** (see `.gitignore`, an allow list): settings backups, camera databases and the restore ZIP, which hold the camera
passwords; and the manufacturer's files (screen program `qt`, firmware, flash images, manual). `build_csf.py` needs `qt-ptz`,
`reference/qt-original-v0.1.9.bin` and `firmware/files/` from the project folder or from a controller. The installer does not: it changes the
controller's own screen program in place. Ready-to-install package: see Releases. Never commit those here.

Build (Apple clang and rust-lld from a Rust toolchain; `$LLD` = path of rust-lld):

```sh
F="-target armv7a-linux-gnueabi -mfloat-abi=soft -marm -Os -fno-stack-protector -ffreestanding"
clang $F -fno-pic -fno-builtin -I. -c ptzosd.c -o ptzosd.o
$LLD -flavor gnu -static -e _start -o ptzosd ptzosd.o
clang $F -fPIC -c ptzkeys.c -o ptzkeys.o
$LLD -flavor gnu -shared -soname libptzkeys-qt.so.5 --hash-style=sysv -z norelro -o libptzkeys-qt.so.5 ptzkeys.o stubs/libQt5Network.so.5 stubs/libdl.so.0
```

# Development notes

Controller: reached over telnet (user root) on the local network.

| Button | Action |
|---|---|
| F1 | `http://<last connected camera>/cgi-bin/param.cgi?set_overlay&autotracking&on` |
| M1 | select camera 1 (types CAM, 1, ENTER into the button input) and shows a blue CAMERA 1 badge |
| M2 | select camera 2 (types CAM, 2, ENTER) and shows a blue CAMERA 2 badge |
| F2 | `http://<last connected camera>/cgi-bin/param.cgi?set_overlay&autotracking&off` |

Camera IP comes from `/mnt/mtd/param/config/LastConnectDev` (bytes 12–27).
Each press is logged to `/tmp/ptzkeys.log` on the controller (RAM, cleared at reboot).

On-screen badge (top-right, below the dot, 240×160): appears the moment a button is pressed — green TRACK ON / grey TRACK OFF —
and turns red with NO CAM if the camera does not answer within 3 s. Drawn by `/mnt/mtd/oem/bin/ptzosd`
(built from `ptzosd.c`) straight onto `/dev/fb0`; the pixels underneath are put back afterwards.
A newer press replaces the badge immediately. Test without pressing: `/mnt/mtd/oem/bin/ptzosd on ok 3000`.

Tracking dot (top-right, 24 px, green with white ring): shown while the selected camera's remembered
state is ON. The state is written to `/tmp/ptztrack.<camera ip>` (`1`/`0`) only when the camera answered
an ON/OFF request, so it reflects what this controller last sent, not changes made elsewhere; cleared at reboot.
Drawn by `ptzosd dot`, started automatically when the UI starts (one copy only; pid in `/tmp/ptzdot.pid`).
Test: `echo -n 1 > /tmp/ptztrack.<selected camera ip>` shows it, `echo -n 0 > ...` hides it.

## Installed on the controller
- `/mnt/mtd/oem/bin/qt` — original UI with one library name changed
  (`libQt5Network.so.5` → `libptzkeys-qt.so.5`, same length). md5 555b9c94c5b4a226b5dc8af3e00ba3d9
- `/mnt/mtd/oem/bin/qt.orig` — untouched original. md5 48d2fbdb25d7c0e104933115fd38b604
- `/mnt/mtd/oem/lib/libptzkeys-qt.so.5` — the hook (built from `ptzkeys.c`); it loads the real libQt5Network.
- `/mnt/mtd/oem/bin/ptzosd` — badge and tracking-dot helper; also sends the camera request.

Why not LD_PRELOAD: the controller's uClibc loader is built without LD_PRELOAD support.

## Undo
Over telnet on the controller:

    cd /mnt/mtd/oem/bin && cp qt.orig qt && rm /mnt/mtd/oem/lib/libptzkeys-qt.so.5 ptzosd && sync && reboot

## Rebuild (on the Mac)
    LLD=~/.rustup/toolchains/stable-aarch64-apple-darwin/lib/rustlib/aarch64-apple-darwin/bin/rust-lld
    clang -target armv7a-linux-gnueabi -mfloat-abi=soft -marm -Os -fPIC -fno-stack-protector -ffreestanding -c ptzkeys.c -o ptzkeys.o
    $LLD -flavor gnu -shared -soname libptzkeys-qt.so.5 --hash-style=sysv -z norelro -o libptzkeys-qt.so.5 ptzkeys.o stubs/libQt5Network.so.5 stubs/libdl.so.0
    clang -target armv7a-linux-gnueabi -mfloat-abi=soft -marm -Os -fno-pic -fno-stack-protector -ffreestanding -fno-builtin -c ptzosd.c -o ptzosd.o
    $LLD -flavor gnu -static -e _start -o ptzosd ptzosd.o

Debug: `touch /tmp/ptzkeys.debug` on the controller logs every button signal (hex) to `/tmp/ptzkeys.log`; remove the file to stop.

Boot screen: see `boot-screen/` in the backup folder (`make_bootlogo.py`).

Watchdog and crash log (part of `ptzosd dot`): every ~2 s it checks that `qt` and `keyboard` are running.
If `qt` has been gone ~6 s it logs the event plus any new kernel messages (the crash report) and restarts
it (up to 5 retries). If `keyboard` stops it only logs it (power-cycle the controller). One line is
logged per boot. Log: `/mnt/mtd/param/ptzcrash.log` (flash, survives reboots, 32 KB cap, one `.old`
copy); boot counter `/mnt/mtd/param/ptzboot.count`. The controller has no real clock, so entries
show boot number and seconds since boot. `Check PTZ Controller.command` shows the latest entries.

Status web page = home page http://<controller>/ (also /mgc/; factory home page kept as /factory.html
and index.html.orig; files `web/mgc/index.html`, `web/mgc/logo.png`, CGI
`web/mgc.cgi` -> /mnt/mtd/oem/web/html/cgi-bin/mgc.cgi). Shows selected camera, tracking state,
health, recent presses and the crash log; buttons for tracking on/off and camera 1/2 (they run the same
ptzosd commands as the hardware buttons). API: /cgi-bin/mgc.cgi?action=status|on|off|cam&n=1|crashlog.
No login, like the vendor pages: anyone on the network can use it. Remove: `cp index.html.orig index.html` in /mnt/mtd/oem/web/html, then delete mgc/ and cgi-bin/mgc.cgi.

Selected camera (used by F1/F2, the green dot and the web page) = `ptzosd ip`:
the camera last chosen with M1/M2, the keypad's CAM <n> ENTER or the web buttons (recorded in
`/tmp/ptzsel` as "<ip> <LastConnectDev mtime>", IP looked up by number in
`/mnt/mtd/param/config/devices.db`), until the controller rewrites `LastConnectDev` (it connected to
a camera); then, and after a restart, LastConnectDev's IP. The clock restarts at 0 each boot, so
times are compared only for equality. `ptzosd sel <n>` records a choice; `ptzosd on|off sel` sends to
the selected camera.

Camera list editor (web page, "Cameras" section): `ptzosd camlist | camsave <id|0> <ip> <port> <user> <pass|-> |
camdel <id> | camform` (web form on stdin). Code in `camdb.h`: rewrites the one SQLite page that holds the
DEVICES table of /mnt/mtd/param/config/devices.db, bumps the change counter, writes devices.db.new and renames
it over the original (previous copy kept as devices.db.bak). Refuses unknown layouts, a hot journal, a full
page, duplicate IPs and characters outside letters/digits/. _ - @ ! # % ^ * + = ~. Passwords are never sent
to the browser. `camdb-test/t.c` runs the same code on the Mac against a copy of the file (check results
with `sqlite3 file 'pragma integrity_check'`). Untouched list from 2026-12-21: devices.db.factory-2026-12-21
on the controller, devices.db.before-web-editor in the backup folder.

Factory functions of the four buttons (from the screen program, qt):
  F1  with a camera connected: sends function code 37, shown as "Auto Iris" (自动光圈).
      BLOCKED since 2026-12-21: the hook flips the checksum byte of every F1/F2 frame after reading it,
      so qt's serialport::handleInput rejects the frame (same no-op path as an unknown key) and the
      stream stays aligned (qt reads 6-byte frames). Only our tracking ON/OFF runs.
  F2  hides that Auto Iris label; sends nothing. Also blocked (see F1).
  M1/M2  type "7"/"8" in number boxes (device list, add/search camera, network settings, preset/function
      number entry). No effect on the live screen otherwise.

Settings from the web page (Network / General / Restart), added 2026-12-21:
  The touchscreen's System and Network pages talk to the controller program (keyboard) over the unix
  socket /tmp/Server.sock. Request = 84-byte header (u32 cmd, u32 total length, rest 0) + body.
  Reply = 84-byte header + body; reply word at byte 12 == 1 means accepted.
    6  get system   -> body 48: u32 language (0 中文, 1 English, 2 Русский), u32 sound (0 on, 1 off), u32, u32, char version[32]
    7  set system   <- same 48-byte body (we read it first and change only language/sound)
    8  get network  -> body 148: u32 type (0 DHCP, 1 static), ip[16], mask[32], gateway[32], dns[32], mac[32]
    9  set network  <- same 148-byte body (MAC always kept as read)
    10 factory reset  NOT exposed: copies /mnt/mtd/param/default (empty camera list, MAC 00:84:12:23:34:45)
    11 restart        controller back in ~15 s
  Network changes apply at once; language and key sound are read by the touchscreen at start, so they
  apply after a restart. Helper: ptzosd settings (JSON) | ptzosd setform (urlencoded POST on stdin) |
  ptzosd srvraw <cmd> [hex body] (debug). Web: mgc.cgi?action=settings, ?action=setedit (POST only).
    4  search         ONVIF discovery, ~8 s. Reply records 280 bytes: u32 ?, char addr[16], u32 port, char name[256]
                      (addr can be a hostname for non-camera devices). Helper: ptzosd search (JSON). Web: ?action=search

Factory reset and restore point (2026-12-21):
  Touchscreen factory reset (socket cmd 10) = cp /mnt/mtd/param/default/* /mnt/mtd/param/config/ and
  rm LastConnectDev. It does NOT touch /mnt/mtd/oem, so all add-ons stay. It empties the camera list,
  resets language/sound and network to DHCP, and (originally) set the MAC to 00:84:12:23:34:45.
  - default/config.xml now carries this unit's real MAC (<the MAC of this unit>); original kept as
    /mnt/mtd/param/mgc-backup/default-config.xml.orig. reinstall.py checks/repairs this ("Factory reset keeps MAC").
  - Restore point = /mnt/mtd/param/mgc-backup/{config.xml,devices.db,LastConnectDev,info}, saved from the web page
    (?action=snapshot, POST). ?action=restore (POST) copies them back into /mnt/mtd/param/config and restarts
    (socket cmd 11) so the controller program reads them at start. Tested: extra camera + sound on -> restore ->
    back to 2 cameras, sound off.
  - Since 2026-12-22 the restore point also keeps the lens display and grid switches (`lens.off`, `grid.on`, marked
    by `disp='1'` in info; a restore point without the mark leaves both switches as they are). Tested on a mock copy of
    the folders (all four on/off combinations); the save also on the controller, the restore not.
  - A firmware upgrade is what removes the add-ons: run "Check PTZ Controller.command" (reinstall.py --install).

Long press F1/F2 = all cameras (2026-12-21):
  The hook records when F1/F2 go down; the press itself still switches the selected camera at once
  (ptzosd on|off sel). If the key is released 0.8 s or more later, it also runs ptzosd on|off all, which
  sends the tracking URL to every camera in devices.db in parallel (wget, 3 s timeout) and shows
  "TRACK ON / ALL n", then "ALL n OK" (green) or "k OF n OK" (red). Web: ?action=allon | alloff.
  A newer badge takes the screen at once; the older process keeps waiting off screen so every
  result is still logged ("ok|FAIL <ip> (on|off)").

Hold F1/F2 with a progress bar (2026-12-21, replaces "long press on release"):
  On press the hook creates /tmp/ptzhold and runs `ptzosd on|off key`; on release it deletes the file.
  ptzosd switches the selected camera at once. While /tmp/ptzhold exists it shows "HOLD ALL" and a
  bar that fills from 0.15 s to 0.8 s; when full it starts `ptzosd on|off all` (which takes over the
  badge). Released earlier: the bar disappears and only the selected camera was switched.

Preset mode (2026-12-21):
  CALL PRESET (key 0x02) toggles preset mode: /tmp/ptzpreset exists, the dot daemon draws a purple
  "PRESET MODE" banner top left. In the mode a number key (hidden from the screen program) runs
  `ptzosd preset <n> <callkey> [zerokey]`, which types CALL PRESET, n, ENTER and shows "PRESET n".
  0 = preset 10. Zoom/focus/iris/auto focus/auto iris/previous/next, M1/M2, F1/F2 keep the mode;
  any other key leaves it and does its normal job. Defaults are built in; /mnt/mtd/oem/etc/ptzkeys.map
  can override them (callpreset XX / zero XX / stay XX XX ...).
  Keys typed by ptzosd carry 0x5a in frame byte 4 (the panel sends 0); the hook passes tagged frames
  through untouched, and the screen program accepts them (checked on 2026-12-21: same screen states).
  Typing is serialised with /tmp/ptztype.lock so fast presses queue up.
  `ptzosd key <hex> [plain]` types one key (plain = untagged, acts like a real press) for testing.

Panel key codes (row by row, 8 per row):
  01 SET PRESET  02 CALL PRESET  03 EXIT  04 SEARCH  05 LIST  06 MENU  07 ZOOM+  08 ZOOM-
  09 SET PATROL  0a CALL PATROL  0b 1  0c 2  0d 3  0e PREVIOUS  0f FOCUS+  10 FOCUS-
  11 SET PATTERN 12 CALL PATTERN 13 4  14 5  15 6  16 NEXT  17 IRIS+  18 IRIS-
  19 SET HOME    1a CALL HOME    1b 7  1c 8  1d 9  1e CLEAR  1f AUTO FOCUS  20 AUTO IRIS
  21 M1          22 M2           23 CAM  24 0  25 .  26 ENTER  27 F1  28 F2
  (Before this, keypad CAM 4..9 ENTER was decoded wrongly; fixed.)

Framing grid (2026-12-21):
  Hold the . key (0x25) 0.6 s: the hook creates /tmp/ptzhold.dot and runs `ptzosd gridhold`, which
  toggles /mnt/mtd/oem/etc/ptzgrid.on (was /tmp/ptzgrid) if the key is still down (a tap still types "." for IP addresses in menus).
  The dot daemon draws rule-of-thirds lines and a centre cross (0xa0ffffff, 2 px) while /mnt/mtd/oem/etc/ptzgrid.on
  exists, redrawing over anything the UI paints and restoring the pixels when switched off.
  `ptzosd grid on|off` switches it directly. "." keeps preset mode on. Grid is off after a restart.

Badge overlap fix: a badge that does not get the screen (lock) within 3 s does its work without
drawing; before, two badges could save each other's pixels and leave pieces behind.

Smooth badges (2026-12-21):
  Badges and the PRESET MODE banner use anti-aliased Roboto (Apache 2.0) letters rendered on the Mac by
  badges/make_glyphs.py into badges/glyphs.h (included by ptzosd.c), drawn premultiplied (like the
  screen layer) with rounded corners, a light rim and slightly see-through colours. drawn[] = 0 means
  "leave that screen pixel alone" (outside the rounded corners). make_glyphs.py also writes
  badges/preview.png with every badge, using the same integer maths as ptzosd.
  To change sizes/colours: edit make_glyphs.py (fonts) and paint() in ptzosd.c, regenerate, rebuild.
  Grid update: draws only on see-through screen pixels (the screen program's text always wins) and
  the vertical lines stop 72 px above the bottom, leaving the ID / IP status strip clear.

Patrol and pattern modes (2026-12-21):
  CALL PATROL and CALL PATTERN now work like CALL PRESET: press once and a "PATROL MODE" (teal) or
  "PATTERN MODE" (amber, dark text) banner stays up; each number key 1-9, 0 (=10) then runs that patrol/pattern
  (ptzosd types CALL PATROL|PATTERN, n, ENTER as the manual describes) with a PATROL n / PATTERN n
  badge. The same CALL key again turns the mode off; another CALL key switches mode; any other key
  (except zoom/focus/iris/auto/prev/next/./M1/M2/F1/F2) leaves the mode and does its normal job.
  Files: /tmp/ptzpreset, /tmp/ptzpatrol, /tmp/ptzpattern (the active mode's file exists).
  Log lines: "CALL MODE patrol|pattern|preset|off", "PATROL n", "PATTERN n", "PRESET n".
  Whether a camera actually runs them depends on the camera: patrol = ONVIF preset tour set up on the
  camera; pattern = Hikvision-style pattern command (most other cameras ignore it).

Controller-side patterns, for any camera (2026-12-21):
  ONVIF has no "pattern" command (it is a Hikvision extension), so the controller records and replays
  the moves itself. The joystick arrives on the same serial line as the buttons:
    FF 02 01 <dir> <speed> <sum>   pan/tilt: dir 1 right, 2 left (speed 10..80), 3 up, 4 down (1..8), 0 stop
    FF 03 01 <dir> <speed> <sum>   zoom twist: dir 1/2, speed 1..8, 0 stop
  frames are sent only on change, so a recording is small and replays exactly.
  Record: SET PATTERN -> red "SET PATTERN #" banner -> number n -> the start point is saved as preset
    90+n (pattern 10 -> preset 90) on the selected camera, "RECORDING" banner; move the joystick /
    ZOOM / FOCUS keys; ENTER (or SET PATTERN) saves -> "SAVED n" badge; EXIT cancels. Other keys are
    ignored while recording. Up to 3000 moves.
  Play: CALL PATTERN (pattern mode) -> number n: if the selected camera has a recording for n, the
    camera goes to preset 90+n, waits 3 s, replays the moves with their timing and loops, with an
    orange "PLAYING" banner. Any key stops it (stop signals are sent so the camera never keeps moving).
    Without a recording the old behaviour applies (CALL PATTERN n ENTER, the camera's own pattern).
  Files: /mnt/mtd/oem/etc/ptzpat/<camera ip>_<n>.rec ("PTZPAT1\n" + 10-byte records: u32 ms LE +
    6-byte frame). Recordings are per camera (by IP) and are not in the upgrade file.
  Keep presets 90-99 free on the cameras for this.
  Test helpers: ptzosd raw <12 hex> injects one frame; ptzosd patstart|patsave|pattern <n>.
  Update: tap a number = play once and stay on the last frame; hold it 0.8 s (bar fills on the
  PATTERN badge) = loop until any key ("Looping" on the badge). When playback ends a PATTERN n badge
  says "Finished" or "Stopped" (no badge when another pattern took over). Files: /tmp/ptzhold.pat
  (number key down), /tmp/ptzpatloop (loop chosen). Log: "    loop", "PATTERN n finished|stopped".
  Update: while a pattern plays the PATTERN n badge stays up with a progress bar ("Starting" while
  the camera goes to the start preset, then "Playing"/"Looping" with the bar filling over the pattern's
  length; player -> badge via /tmp/ptzplay.prog). Pattern colour is bright amber with dark text
  (orange looked red on the panel). Blending fix: see-through bars now lie over the badge colour.

Controller-run patrols, for any camera (2026-12-21):
  Set up: SET PATROL -> teal "SET PATROL" banner -> patrol number (1-9, 0 = 10) -> type a preset number,
  ENTER; repeat (up to 16 steps); SET PATROL (or ENTER with nothing typed) saves. CLEAR deletes the last
  digit or step, EXIT cancels. A SET PATROL n badge shows the number being typed and the steps so far.
  Play: CALL PATROL (patrol mode) -> tap a number = once (stays on the last preset), hold 0.8 s = loop;
  any key stops. Teal PLAYING banner; PATROL n badge with "Step 2 of 3" and a progress bar; then
  Finished / Stopped. Each step = CALL PRESET p, then the time per step (web page: Patrols > Time per
  Step, 2-60 s, default 6; file PAT_DIR/steptime) before the next.
  Without a controller patrol for that number on the selected camera, the camera's own tour is called.
  The factory SET PATROL (camera tours) is no longer reachable from the keypad.
  Files: /mnt/mtd/oem/etc/ptzpat/<camera ip>_patrol<n>.txt ("1 2 1"), /tmp/ptzpatrolset, /tmp/ptzplay.patrol.
  Web: mgc.cgi?action=steptime[&s=N]. Hold timer now uses real time (redraws slowed it before).

Camera changes from the web page apply at once (2026-12-21):
  Problem: cameras added or changed on the web page only showed video after a reboot. The video is run by
  the controller program (keyboard), which reads devices.db only at start; the web page wrote the file directly.
  Fix: the web editor now sends the change over /tmp/Server.sock like the touchscreen does:
    1 list cameras -> n x 92-byte records    2 change camera    3 delete camera    5 add camera
    record: u32 id, u32 type (0), char domain[16], u32 port, char username[32], char password[32]
  keyboard updates its list and saves devices.db itself. Changing a camera switches the live view to it
  (same as the touchscreen). If keyboard does not answer, the helper writes devices.db as before and the
  page offers a restart ("live":false in the reply). Tested: add / edit (password kept) / delete.
  keyboard reconnects on its own if a known camera drops off the network and comes back (tested by
  blocking the camera for 20 s).

Wait for the camera to arrive (2026-12-21, tested on the real cameras):
  The cameras (VX630A, SOC v2.0.40) answer ONVIF GetStatus on their ONVIF port (81, /onvif/PTZ, profile
  mainStream_Profile_Token) without a login, with live pan/tilt/zoom. MoveStatus is always IDLE, so
  "arrived" = the position has not changed for 0.5 s (or never moved in 1.5 s = already there).
  - Pattern: after CALL PRESET 9n the replay starts as soon as the camera arrives (max 12 s) instead of
    a fixed 3 s.
  - Patrol: each step = CALL PRESET p, wait until it arrives (max 15 s), then stay "Time per Step".
  - Camera does not answer: falls back to the old fixed 3 s wait.
  Debug: ptzosd campos (selected camera's position). Moves measured: about 1.5-2 s between presets.
  Tracking state: no readable setting found (all param.cgi get_*_conf identical with tracking on/off;
  get_image_conf autotrack="3" never changes). The tracking dot shows the last F1/F2 sent.
  Camera API notes: param.cgi needs no login (get_system_conf even shows the camera's own login);
  port 80 web UI uses digest login; port 81 = ONVIF (gSOAP).

TRACKING ON label (2026-12-21): the green dot at the top right is replaced by a green "TRACKING ON" pill
(236x34, white live-dot, Roboto Medium), at yoff+8 right-aligned with the badges (which start at +48).
Same rule as the dot: shown while the selected camera's last F1/F2 (or All On/Off) was ON
(/tmp/ptztrack.<ip>); the cameras do not report their tracking state. Banner process restart needed.

Real tracking state from the camera (2026-12-21):
  Found from the camera's own Tracking page (js/build.min.js, WRAP_HTTP.getPath): POST
  http://<cam>/cgi-bin/param.cgi?get_path with body path=/data/track.conf -> text file with
  common.track="1" (on) / "0" (off). No login needed (same as set_overlay&autotracking).
  The banner process forks "ptzosd trackpoll" every ~2 s: it reads the selected camera's state and
  writes /tmp/ptztrack.<ip>, so the TRACKING ON label (and the web status) follow the camera, also when
  tracking is changed on the camera's web page or from other software. For 4 s after an F1/F2 press the
  poll leaves the file alone (the press already set it). Cameras without this file: last F1/F2 as before.
  Debug: ptzosd trackread. Note: no time() syscall on this ARM EABI build - use gettimeofday.
  Tested: tracking switched off/on directly on the camera -> controller followed within ~2 s.
  Other files the camera page reads the same way: /data/net.conf, /data/ftp.conf, ... (get_path).

Camera name instead of ID / IP, and full-height grid (2026-12-21):
  The poll (ptzosd trackpoll, every ~2 s) also GETs param.cgi?get_device_conf (no login) and writes the
  camera's own name (devname, e.g. "Stage Camera") to /tmp/ptzname.<ip>; no answer -> file removed.
  The banner process draws a dark rounded name label at the bottom left (strip y 650..706, x 0..420) and
  makes the screen program's "ID:1  IP:..." text under it see-through (restored when the label goes).
  So when the camera stops answering, the label disappears and the screen program's own
  "IP:Connect failed!" text shows as before. Names: printable ASCII, up to 31 chars (set on the camera's
  web page, System/Information).
  Grid: vertical lines now run the full height; in the bottom 72 rows a grid pixel is skipped when any
  non-see-through pixel is within 6 px (so lines never cut through text or the name label).
  http_req() now does GET as well as POST (get_device_conf answers 404 to POST).

Name pill with connection status; tracking only from a fresh camera answer (2026-12-21):
  Pill (bottom left) shows: camera name (connected) / "<name or IP>  -  Connecting" (grey text, first 6 s
  after a switch or start-up) / "<name>  -  No connection" (red, no answer for 6 s). The screen program's
  whole status line (x 0..899, the ID / IP / "Connect succeeded/failed" texts) is hidden while the pill
  shows and put back if the pill goes. Names are kept in /tmp/ptzname.<ip> (no longer deleted on a miss);
  /tmp/ptzok.<ip> is rewritten on every answer, its time = last answer.
  On a camera switch (and at start-up) the banner process asks the new camera at once instead of waiting
  for the 2 s poll; the TRACKING ON label shows only when that camera answered within 6 s, so it never
  shows the previous camera's (or an old) state. Tested: M2 -> "Audience Camera" within 0.4 s; camera
  blocked 9 s -> red "Stage Camera - No connection"; back within 2 s after unblocking.
  The banner process now also wipes leftover grid pixels at start (a restart while the grid showed left lines).

## Clean camera switch (no firmware messages)
- Tried and withdrawn: M1/M2 switching through the controller program's socket (command 59). The program
  never replies to that request, and after a few switches its request handler stopped answering, so the
  screen and web page froze until a power-cycle. M1/M2 type CAM n ENTER again, so the firmware's
  "CAMERA n" entry box still shows briefly during a switch.
- The hook (`ptzkeys.c`) keeps the live screen's own status labels ("ID:n", "IP:", and the value label
  that shows "Connect succeeded!" / the IP) empty while the banner process runs; the name pill shows
  the camera and its connection state instead. qt loads libQt5Widgets before the hook, so qt's jump slot
  for QLabel::setText (0xbd408 in qt v0.1.9) is pointed at the hook's function at start-up, only if the
  slot still holds its unresolved value. `/tmp/ptzlabel.state` says `on` when this is active.
  Debug: `touch /tmp/ptzlabel.debug` logs every label text to `/tmp/ptzlabel.log`.
- Left: for about 0.2 s, about 0.7 s into a switch, qt repaints the bottom strip by itself and the pill
  blinks once.

## Camera number always on screen
- The name pill starts with the camera's number in a blue circle ("(1) Stage Camera", "(2) Audience Camera"),
  also in the Connecting / No connection states. The number is the camera's place in the camera list
  (the same number M1/M2 and CAM n use), found by matching the live camera's IP; it is looked up again on
  every camera change and every ~2 s, so edits on the web page show up.

## Lens keys checked against the cameras (VX630A)
Tested on the Stage Camera with camera readback (ONVIF + `param.cgi?get_advance_image_conf`) and snapshot sharpness.
- ZOOM+/-: firmware (ONVIF) zoom works; unchanged.
- FOCUS+/-: the camera accepts ONVIF focus moves but the lens never moves. Now the hook hides the keys and
  `ptzosd focusfar|focusnear` sends the camera's own `ptzctrl.cgi?ptzcmd&focusin|focusout&5` while the key
  is held (`/tmp/ptzfocus.hold`), then `focusstop`. FOCUS+ = far (`focusout`), FOCUS- = near (`focusin`),
  checked against the VISCA focus position. The camera switches to manual focus by itself.
  A FOCUS badge (+ / - / AUTO) shows while the key is held, then "Manual focus".
- AUTO FOCUS: the firmware's ONVIF auto-focus did not undo that manual focus. Now `ptzosd focusauto` sends
  `ptzcmd&afocus`.
- IRIS+/-: the firmware put the camera in full Manual exposure (shutter and gain fixed at the camera's stored
  manual values: picture nearly black) and ran backwards (the camera's ONVIF iris scale is inverted).
  Now `ptzosd irisopen|irisclose` keep the camera in Auto exposure and step exposure compensation
  (`post_image_value&expcomp_mode&2`, `expcomp_level` 0..14 = -7..+7), with an EXPOSURE badge (+n / -n).
  The camera reports a new level seconds late, so the last level set is kept in `/tmp/ptzexp.<ip>` for 60 s.
- AUTO IRIS: `ptzosd irisauto` = Auto exposure, compensation 0 and off.
- Test helper: `ptzosd keyhold <hex> <ms>` holds a key.
- Big badge font now also has + and - (badges/make_glyphs.py).

## Always-on lens display (viewfinder style)
- The cameras answer standard VISCA inquiries on UDP 1259 (no login). Every ~1 s `lens_poll` asks focus mode,
  focus position, AE mode, exposure compensation on/level and writes "fm fp ae eo el" to `/tmp/ptzlens.<ip>`.
- Right edge: AF/MF tag, focus scale (+ far at the top, - near at the bottom; range 1398..7356 measured at
  the current zoom) with a marker; in MF the focus value is shown under it.
- Bottom centre: AE / M / SHUT / IRIS / BRT tag and the exposure compensation scale -7..+7 with a pointer.
- White when automatic, amber when manual or shifted. Shown only while the camera answers.
- The banner process clears these areas at start (left-overs from an earlier copy).
- Big words on badges use a 56 px font (F_WORD); the big "-" is a real minus sign.

## Overlays stay off the menu screens
The banner process samples 20 points in the middle of the screen every 0.1 s. The live view is see-through
(video below), a menu of the screen program (LIST, MENU, ...) is solid: when 14+ points are solid, the
name pill, lens display, tracking label and mode banner are taken away (and the text masking under the
pill stops), and they come back when the menu closes. The grid only ever draws on see-through pixels.

## Lens display v2 (bolder, clear of the grid)
- Each scale sits on a rounded dark see-through plate (alpha 0x99): readable over any picture, and the
  grid (which only draws on fully see-through pixels) stops at the plate instead of crossing it.
- 3 px lines and ticks, 24 px bold labels, filled tags (white = auto, amber = manual/shifted) with dark letters.
- Exposure plate 400 x 72 at bottom centre (x 440..840), between the vertical grid lines.
- Focus plate 84 x 380 at the right (y 228..608); the focus value is always shown under the scale.

## Smooth lens display and zoom bar
- Hook: ZOOM+/- (still handled by the screen program) create `/tmp/ptzzoom.hold` while held.
- `lens_poll` also reads the zoom position (VISCA 81 09 04 47 FF; 0 wide .. 16384 tele, measured) and writes
  "fm fp ae eo el zp", via a temp file + rename so the reader never sees half a file.
- Poll every 0.2 s while FOCUS/ZOOM is held or the lens moved in the last 1.5 s, otherwise every 1 s.
- Focus and zoom markers glide half the remaining distance every 0.1 s; redraws change only differing
  pixels (no flicker). Measured: marker starts within ~0.4 s and moves 2-4 px every 0.1 s while held.
- Zoom bar at top centre (x 440..840, y 16..68) on a darker plate: W / T tags, scale, marker, "Z 0..99".
- Exposure pointer: right after an IRIS key (6 s) the display uses the level ptzosd just sent
  (`/tmp/ptzexp.<ip>`), since the camera reports it seconds late; the pointer glides to each step.
  Measured: moves within 0.2 s of the press, settles in ~0.5 s.

## Patrol editor on the web page (2026-12-21)
- Patrols section: choose Camera 1 / 2, list Patrol 1-10 with their presets; tap one to open a sheet:
  tap preset keys 1-16 (or "Other number…" for 17-255) in order, tap a stop to remove it, Remove Last,
  Save; Delete Patrol removes it. Same files the keypad uses (PAT_DIR/<ip>_patrol<n>.txt).
- CGI: ?action=patrols&ip=IP (JSON), ?action=patrolsave (POST ip=&n=&steps=1-2-3; empty = delete).
- The page is installed twice on the controller: web/html/mgc/index.html and web/html/index.html (home page).
- Tested: save 1 -> 2 -> 3 for Camera 1, file "1 2 3", then delete from the page.

## Pattern start point = exact position (2026-12-21)
- Found: the cameras (VX630A) list preset slots 0-127, but recalling preset 91 never moved the camera,
  so the old "SET PRESET 90+n" start point was never usable; patterns started wherever the camera was.
- Now: SET PATTERN n stores the camera's ONVIF position ("pan,tilt,zoom,") in /tmp/ptzpat.sta; saving
  the recording keeps it as PAT_DIR/<ip>_<n>.sta. Replay sends the camera there with ONVIF AbsoluteMove
  (accepted, accurate to ~0.002), waits until it arrives, then replays. Recordings without a .sta fall
  back to CALL PRESET 90+n. Presets 90-99 are no longer written.
- Tested: recorded pattern 3 at preset 1, moved to preset 2, played: camera returned to the start in ~3 s
  and replayed. Test files removed.

## Hold time per patrol stop (2026-12-21)
- Patrol files may now hold "preset:seconds" per stop, e.g. "1:15 2:25 3" (2-300 s); a plain number (keypad
  patrols) uses Time per Step. patrol_read_t() parses both; the player waits each stop's own time after
  the camera arrives, and the progress bar spans the summed times.
- Web editor: each stop is a row with a hold-time picker ("Standard" = Time per Step) and a remove button;
  the header shows the total. CGI: patrols -> [[preset,seconds or 0],...]; patrolsave steps=1.15-2.25-3.
- Note: SET PATROL on the keypad rewrites a patrol without times.
- Tested: 1 (5 s) -> 2 (10 s): held 5 s and 10 s after arrival, bar 15 s; test patrol removed.

## Move speed per patrol stop (2026-12-21)
- Measured: the cameras accept a Speed on ONVIF GotoPreset but ignore it (every preset move ~2.7 s);
  ONVIF AbsoluteMove honours Speed (same pan: 0.3 -> 7.6 s, 0.1 -> 30 s, 0.05 -> 40 s). The camera's
  preset list holds only rough positions (some 0,0,0), so the controller learns exact ones:
  - SET PRESET n ENTER on the keypad (hook follows it like CAM n ENTER) -> `ptzosd presetlearn n` notes
    the camera's position 0.7 s later (not tested on the keypad: it would overwrite a camera preset);
  - a patrol stop reached with CALL PRESET learns it, only if the camera really travelled and stopped.
  Kept as PAT_DIR/<ip>_pos<p>.txt ("pan,tilt,zoom,").
- Patrol file token: preset[:hold[:speed]], speed 1..5 = very slow 0.05, slow 0.1, medium 0.2, quick 0.4,
  fast 0.7; 0 / none = Normal (CALL PRESET). A stop with a speed and a learnt position glides there with
  AbsoluteMove (wait up to 120 s), otherwise it uses CALL PRESET (and learns).
- Web editor: each stop has "Move" (Normal .. Very slow) and "Stay" pickers. CGI: [preset,hold,speed];
  patrolsave steps=1.15.3-2.25 (preset.hold.speed).
- Tested: 1 (Normal) -> 2 (Medium): preset 1 learnt, glide into preset 2 took ~12 s (normal ~1.5 s).
- http_req request buffer raised to 1600 bytes (body up to 1300) for the AbsoluteMove with speed.

## Web page: everything the controller does, backup file, third camera (2026-12-21)
- New page sections: Select Camera lists every camera in the list (not just 1/2); Camera Control (go to
  preset 1-255, Auto Focus, Auto Iris, framing grid switch, lens display switch, now-playing bar + Stop);
  Patrols get a play button (Play Once / Loop; selects that camera first if needed); Patterns list per
  camera (length, moves, exact start or old recording; play, delete); Preset Positions (learnt list,
  Learn Presets 1..N with progress and Stop, Write Positions Back to Camera).
- CGI actions: grid, lensdisp, goto, focusauto, irisauto, play, stopplay, patterns, patterndel, presets,
  learnpresets, learnstop, learnstate, presetrestore, backup, restorebackup; status adds camno, playing
  (only while /tmp/ptzplay exists), looping, grid, lensdisp. cam&n= takes 1-9.
- ptzosd: goto n (3-digit presets now typed right: type_key_num handles hundreds), playstop,
  presetlearnall a b (poscall each, learn only after a real move, second pass for ones that did not move),
  presetrestore (AbsoluteMove to each learnt spot, then posset: overwrites camera presets, user-confirmed;
  NOT tested), lens display off flag /mnt/mtd/oem/etc/ptzlens.off. wait_arrive_free for web jobs.
- Backup file (.tgz, ~2 KB): info, config/{config.xml,devices.db,LastConnectDev}, ptzpat/* (patrols,
  patterns, start points, preset positions, steptime), lens.off. Restore checks names against an allow
  list (no paths/..), the info header, SQLite + config.xml signatures; then restarts. Tested: bad files
  refused; restoring the controller's own backup restarted it with identical files.
  NOTE: devices.db holds the camera passwords: the backup file must be kept private.
- Restore point (on the controller) now also keeps ptzpat/ and puts it back.
- Third camera: works through CAM 3 ENTER and the web page; M1/M2 stay cameras 1/2; F1/F2 act on the
  selected camera, held = every camera in the list; patrols/patterns/positions are per IP. Lens display,
  name and tracking label need the same camera make (VISCA 1259 / param.cgi), otherwise they stay hidden.

## SET HOME needs a 1 s hold (2026-12-21)
- Hook: key 0x19 (SET HOME) is hidden from the screen program; press creates /tmp/ptzhold.home and runs
  `ptzosd homehold`, release removes it. CALL HOME (0x1a) is unchanged.
- ptzosd homehold: amber badge "SET HOME / HOLD" with a bar filling over 1 s (HOME_MS). Still held at 1 s:
  types SET HOME (tagged frame, passes the hook) -> green "SAVED / Home position set"; let go earlier:
  grey "HOME / Hold longer to set", nothing sent. The decision runs even if another badge takes the screen.
- Tested: 0.15 s, 0.2 s, 0.7 s, 0.8 s holds -> not changed, screen program never saw the key. A full hold
  was not tested (it would move the camera's home position).

## Web page as an app with tabs; CLEAR shortcut (2026-12-21)
- Page rebuilt as four tabs with a bottom bar (hash routes #live, #moves, #cams, #settings[/net|gen|bk|st]):
  Live (camera picker, tracking, preset keypad, Quick Play of the selected camera's patrols/patterns, AF/AE,
  grid and lens switches, all-cameras tracking); Moves (pinned camera picker + Patrols/Patterns/Presets
  sub-tabs, note showing which camera); Cameras; Settings (Network, General, Backup & Restore, Status &
  Logs as sub-pages, Restart). Same colours and ids as before. Patterns list clears while it loads the
  other camera's list.
- The controller's web server sends no cache headers (clock is 1970): reload the page once on phones.
- Hook: CLEAR (0x1e) held 0.6 s -> `ptzosd lenshold` toggles /mnt/mtd/oem/etc/ptzlens.off (lens display);
  a tap still goes to the screen program. Tested: tap no change, two holds off/on.
- Settings > Backup: one page. "Save a Backup": Save on Controller (restore point, survives a factory
  reset) and Download to This Phone or Computer (.tgz file). "Restore": from Controller Copy / from a File.

## Fewer screen-memory reads; camera names on the web page (2026-12-21)
- Measured with /proc/<pid>/stat over 10 s: overlay daemon 12.9% CPU (8% without the lens display) ->
  6.1% (2.2% without). Cause: every 0.1 s it re-read ~150k framebuffer pixels (uncached) to repair
  overlays. Now fb_differs() checks about 1 in 15 pixels of an unchanged overlay (lens plates via ov_show,
  tracking label, mode banner, name pill + the hidden status-line band) and repairs fully only if that
  sample changed, plus a full pass once a second (ov_full). Screenshot after: all overlays correct.
- Whole controller ~55% busy, mostly kernel time from the manufacturer's video handling (not ours).
- `ptzosd camname <ip>` reads a camera's own name into /tmp/ptzname.<ip>; CGI cams JSON adds "name"
  (fetched in the background if missing). The page shows names in the pickers, Live header (IP small
  below), Cameras list and messages; names are escaped. Page polling pauses while hidden.

## Slower pan when zoomed in

The joystick's pan and tilt speeds are scaled down as the camera zooms in: full speed at wide, down to
30% at full zoom. The overlay daemon reads the zoom over VISCA and writes the percentage to
`/tmp/ptzspeed`. The key hook rewrites the speed byte of each joystick frame (`FF 02 01 dir speed sum`)
and fixes the checksum. Switch: Live tab › "Slower Pan When Zoomed" (flag file
`/mnt/mtd/oem/etc/ptzzoomspeed.off`). If the camera does not answer, speed stays at 100%.

## Preset pictures

Each time the controller notes where a preset is (SET PRESET n ENTER, Learn Presets, or a patrol arriving),
it also saves the camera's small snapshot (`snapshot.jpg?stream=1`, 640×360, about 10 KB) as
`ptzpat/<ip>_pic<n>.jpg`. The web page shows these on the Live preset buttons and on Moves › Presets
(tap a picture to go there). CGI: `action=pic&ip=&p=`; `action=presets` lists them under `"pics"`.
Pictures are part of the backup.

## Live preview

The Live tab shows a still from the selected camera, refreshed about every second. The browser loads it
straight from the camera; if the browser blocks that, it asks the controller instead
(`action=snap`, every 2 s). The ❚❚ button pauses it (remembered on that phone). It stops while the page is
hidden or on another tab.

## Scenes

A scene sends every camera to its own preset with one tap, e.g. "Sermon" = Stage Camera preset 3 +
Audience Camera preset 1. Up to 12, made and edited on the Live tab (＋ New Scene, Edit Scenes).
Stored in `ptzpat/scenes.txt` as `n|name|ip:preset ip:preset`, so they are in the backup.
CGI: `scenes`, `scenesave` (POST n, name, steps `ip:p-ip:p`; empty steps deletes), `scenego&n=`.
Running a scene stops any patrol or pattern first.

## Clock

The controller has no clock battery and starts in 1970. The overlay daemon runs BusyBox
`ntpd -n -q -p pool.ntp.org` 30 s after it starts, every 5 min until the time is right, then every 6 h.
The time is UTC (no time zone is set on the controller); the web page shows it in the phone's time zone
under Settings › Status & Logs › Clock. No internet: nothing changes, it keeps trying.

## Lighter status updates

The page polls `action=status&lite=1` every 2 s: only camera, tracking, play state and switches, read with
shell built-ins (about 0.06 s). The full status (health, firmware, activity and crash logs, about 0.2 s)
is fetched only on Settings or every 30 s.

## Scene mode on the controller (hold CALL PRESET)

Tap CALL PRESET = Preset mode, as before. Hold it 0.7 s = Scene mode: the hook toggles preset mode on the
press, touches `/tmp/ptzhold.cp` and runs `ptzosd scenehold`; if the key is still down at 0.7 s, ptzosd
creates `/tmp/ptzscene.arm`, swaps the banner to a blue SCENE MODE (`/tmp/ptzscene`), and the hook
switches `call_mode` to 4 on release. In Scene mode a number key 1-9, 0 (=10) runs `ptzosd scene n`:
it reads `ptzpat/scenes.txt`, sends `ptzctrl.cgi?ptzcmd&poscall&p` to every camera of that scene at
once (one wget each) and shows a blue SCENE n badge with the scene's name ("No such scene" if empty).
A tap on CALL PRESET leaves Scene mode; other keys leave it like any call mode. Scenes 11-12 are web only.
Log lines: "CALL MODE scene", "SCENE n Name: k cameras".

## Faster live preview

The Live preview asks for the next picture as soon as the last one arrives: about 4 a second straight
from the camera, about 1.3 a second through the controller (each costs 0.2-0.6 s there; the preview
adds about 4% controller load). A request stuck for 5 s is dropped. After falling back to the
controller it tries the camera itself again every minute.

## Scene list on screen

While Scene mode is on (`/tmp/ptzscene`), the overlay daemon shows a dark panel at the left under the
SCENE MODE banner (x 24, y 72, 500 px wide): "SCENES - press a number", then one row per scene 1-10 with
its key in a blue circle (0 for scene 10), its name (shortened with "..." if needed) and each camera's
preset ("Stage 3 - Audience 1": first word of the camera's name from /tmp/ptzname.<ip>, else "Cam n").
No scenes: "None yet: make them on the web page". It re-reads scenes.txt every 2 s, so edits on the web
page show up while it is open; it hides over menus and puts back what was under it. Drawn in 240x160
tiles into spbuf (sp_render), blitted like the mode banner.

## Name: MGC Studio – PTZ Controller (2026-12-21)
The boot screen now reads "MGC Studio" with "PTZ CONTROLLER" under it (built by `bootlogo/make_bootlogo.py`;
the old "PTZ CONTROLLER" picture is kept as `bootLogo-ptzcontroller.jpg`). The web page's tab title,
home-screen name, the quick guide and the PDF use the name too. The file name
"Check PTZ Controller.command" was left as it is.

## Scene buttons with preset pictures (web page)
Each scene button on the Live tab shows the preset picture of every camera in it (up to three),
labelled with the camera's first name word; a preset with no picture yet shows a grey "Preset N" box.
The picture lists are loaded with `presets&ip=` and refreshed every minute. The controller's own
on-screen scene list stays text only (picture cards were tried and were too small to see).

## F1/F2 tracking over VISCA (2026-12-22)
F1/F2 (and hold = all cameras, and the web page's Tracking buttons) now send VISCA over UDP 1259:
`81 0A 11 54 02 FF` on, `81 0A 11 54 03 FF` off (`visca_track` in ptzosd.c, run in the request child).
Measured on both VX630A cameras: it switches the same setting as param.cgi (common.track in
/data/track.conf). Status inquiry `81 09 7E 11 54 FF` answers `90 50 02 FF` on / `90 50 03 FF` off.
The `81 0A 11 A3 0x FF` set is acknowledged but does nothing. If a camera gives no VISCA completion
within 1 s the child logs "VISCA no answer, trying HTTP" and runs the old wget request instead.
Timing (6 runs, until the setting changed): on 0.14 s HTTP / 0.15 s VISCA, off 0.20 s / 0.27 s.
The log line still shows the HTTP address (it names the camera); no fallback line = VISCA did it.

## Tracking label over VISCA, grid kept across restarts (2026-12-22)
- The Tracking On label (track_read) asks `81 09 7E 11 54 FF` over VISCA first (about 10 ms); the HTTP
  read of /data/track.conf is only used if the camera gives no VISCA answer within 0.4 s.
- The framing grid switch moved from /tmp/ptzgrid (cleared at every start) to
  /mnt/mtd/oem/etc/ptzgrid.on, with a sync after each change, so it stays as set after a restart.
  The web page status reads the new file; the downloaded backup carries it as grid.on and restore puts it back.
  The lens display switch (/mnt/mtd/oem/etc/ptzlens.off) was already kept.
- Name pill guard: between the overlay's 100 ms checks, `pill_guard` looks at the pill and its text line
  every 20 ms and puts the pill back at once (`pill_fix`), so a rewrite of the screen program's status line
  shows for at most ~20 ms instead of up to 100 ms. It skips while a menu is open (`menu_open`, the same
  20-point test the main loop uses). Some short flashes remain while the screen program keeps rewriting
  its line; left as is (not a deal breaker). The overlay daemon uses about 4% CPU.

## Location profiles (2026-12-22)
- Web page: Settings > Location Profiles. Up to 8, in `/mnt/mtd/oem/etc/ptzprof/<n>/` (`name`, `cams`, `pat/` = a copy of
  ptzpat, `lens.off`, `grid.on`); `active` = the one in use, `0` = the state before the last switch (Go Back).
- Holds patrols, patterns, scenes, learnt preset positions and pictures, grid and lens display. Not the camera list or
  network. Switching saves the profile being left first.
- Files are named by camera address. `cams` (id|ip|name) says which camera each address was, so a profile follows the
  cameras to new or swapped addresses (match by camera name, else address, else number).
- Presets themselves live in the cameras. `ptzosd presetwrite <ip> [p q]` turns tracking off, moves to each learnt
  position, checks it is really there (`pos_near`) and only then saves the preset; `presetrestore` uses the same code now.
  Tested on the Stage Camera with the user's OK: position 2 written as preset 50 (was empty), recalled within about 0.25
  degrees (tilt); presets 1 and 2 unchanged. "Set Up Cameras" with both cameras has only run on the mock.
- The downloaded backup includes the profiles; Save on Controller does not.
- Tested: mock folders (new addresses, swapped addresses, back home: identical files); on the controller save, load, delete.

## Profile list on the controller: hold MENU (2026-12-22)
- Hook: MENU (0x06) is hidden on the press, touches `/tmp/ptzhold.menu`, runs `ptzosd profhold`. Down for 0.7 s: ptzosd
  creates `/tmp/ptzprofmode` (list open). Released before that: the hook types MENU through (`ptzosd key 06`), so the
  factory menu now opens on the release. After 0.2 s a blue PROFILES / HOLD badge with a filling bar shows (as SET HOME).
  While a menu is on the screen, holding MENU does nothing but MENU.
- Holding a number or ENTER in the list fills its dividing line in amber (`/tmp/ptzprofbar` = ms needed, `prof_bar`).
- While the list is open, 0-9, ENTER, EXIT, CLEAR run `ptzosd profkey <code>`; zoom, focus, iris, joystick work as usual;
  MENU closes it; any other key closes it and does its job. It closes by itself after 30 s.
- Tap 1-8 = switch (ENTER = controller only, ENTER held 1.2 s = also set up the cameras). Hold 1-8 for 0.8 s = save there
  (new ones are named "Profile n", rename on the web page; a used number asks first).
- "Presets" = what Set Up Cameras would overwrite, amber "Not learnt here" = presets with no copy of the present position
  (`mgc.cgi?action=profplan&n=N`). Results and progress: `/tmp/ptzprofmsg`.
- Saving and switching run the web page's own `mgc.cgi` (`PROF_SRC=controller` in the log).
- Undo: `.bak-profmenu` files (ptzosd, ptzkeys.c, libptzkeys-qt.so.5, mgc.cgi).

## Automatic video reconnect (2026-12-22)
- `vid_tick` (overlay daemon, once a second) reads the decoder's picture count (`FmNewPic` in `/proc/umap/vdec`). When the
  selected camera answers but the count stands still for 10 s, it types CAM n ENTER for the same camera, which closes
  and reopens the RTSP stream (picture back after about 2 s). The name pill says "Reconnecting video" for 5 s.
- Retries after 20 s, 20 s, then every minute, 6 tries in all; starts over when pictures return or another camera is
  selected. Not while a menu is open, or while a patrol/pattern is playing, recorded or being set. If the `vdec` layout
  is unknown it does nothing.
- Logged in the crash log ("no video from camera n, selecting it again" / "video is back"); not counted as a crash.
- Test: copy `/proc/umap/vdec` to `/tmp/ptzvdec.test`; the overlay then sees a frozen count. Remove it afterwards. Tested
  this way; a real black picture has not been reproduced.

## Grid shows through the focus panel (2026-12-22)
- With the grid on, its two horizontal lines run full width and show dimly through the see-through focus panel
  (`focus_grid`: drawn into the panel's picture over its backing, under the tag, scale and marker; the screen has only one
  layer). Panel redrawn when the grid is switched.
- Tried and replaced: a shorter panel between the lines (looked worse), and lines ending before the panel.

## Tracking state of every camera (2026-12-22)
- The 2 s poll (`ptzosd trackpoll`) now also asks every other camera in the list (first 5) for its tracking
  state over VISCA only (`81 09 7E 11 54 FF`, 0.4 s timeout each), keeps `/tmp/ptztrack.<ip>` for each
  (same 4 s rule after F1/F2), and writes `/tmp/ptztrackall`: `t <seconds>` then `<id> <ip> <1|0|->` per camera
  (`-` = no answer).
- Screen (one panel since 2026-12-22, replaces the "TRACK" pill and the separate TRACKING ON label): a see-through
  panel at the top right, same top (y 16) and height (52) as the zoom panel. The word TRACKING is on a green tag while
  the camera on the screen is tracking. One tile per camera: green = tracking, plain grey number = off, red = no answer
  for 6 s, white outline = the camera on the screen. All off = no panel. Hidden on menus and when the file is older
  than 8 s. Redrawn only when a state changes (`trk_key`/`trk_render`). Pop-up badges start at y 76 to make room. Undo: `ptzosd.bak-trackpanel`.
- Screen and web page prefer `/tmp/ptztrack.<ip>`, which F1/F2 write at once, so chips do not wait for the
  next poll. One lost reply keeps the last state (6 s) instead of showing "no answer".
- Tested on both cameras: on and off, selected and not selected. Not tested on real hardware: the red
  "no answer" tile, and 3 or more cameras (drawn on the controller with a made-up list of 5: fits).
- Web page: `status` (and `lite=1`) gives `"tracks":[{"id","ip","t":"on|off|none"}]`; the Live tab's All Cameras
  card lists every camera with its tracking state above the All On / All Off buttons.

## Menu opens cleanly (2026-12-22)
- Measured: after MENU is let go, the screen program needs about 0.45 s to draw its menu. The overlays used to stay up
  until the menu was solid, and repaired themselves over it; on closing the grid came back in pieces.
- `ptzosd key 06` (typed by the hook on the release) now creates `/tmp/ptzmenu.go`. The overlay daemon looks for it every
  20 ms and takes everything away about 0.1 s after the release. No menu within 1.5 s: everything comes back.
- After a menu closes the overlays wait 0.3 s for the screen program to finish, then return in one go (the name pill does not wait).
- LIST (05) and SEARCH (04) open on the press: the hook (ptzkeys.c) creates the same file when they go down.
- Undo: `ptzosd.bak-menufast` (project folder and /mnt/mtd/oem/bin), then restart the overlay;
  `libptzkeys-qt.so.5.bak-menufast` (project folder and /mnt/mtd/oem/lib), then restart qt.

## Slower Pan When Zoomed in profiles and backups (2026-12-22)
- Profiles, the downloaded backup and the restore point each hold a file `zoomspeed` (1 = on, 0 = off; `zs_save`, `zs_get`,
  `zs_set` in mgc.cgi). Saved before this change = no such file: loading or restoring leaves the switch as it is.
- An older mgc.cgi refuses a backup file that contains `zoomspeed` ("not a PTZ controller backup"): remove that file from it first.
- Tested on a mock copy of the folders (profiles, go back, backup file, restore point, old saves of each kind); on the
  controller only the backup download. Undo: `.bak-zs` files.

## CAM n for a camera that is not in the list (2026-12-22)
- The screen program closes the video when CAM n ENTER names a missing camera and says nothing; about 10 s later the video
  reconnect selected the old camera again, which looked as if CAM 4 had picked camera 1.
- `ptzosd sel n` / `cam n`: number not in devices.db (`cam_missing`) -> red badge CAMERA n "Not in the list". `sel` (hook lets
  the keys through) also selects the previous camera again: picture back in under 2 s. `cam` types nothing. `cam` takes 1-99.
- Hook: CAM, the digits and ENTER are now hidden from the screen program; on ENTER it runs `ptzosd cam n`, which types CAM n
  ENTER only if the camera exists. So a missing number leaves the picture alone. An entry is forgotten 10 s after its last key.
- Undo: `ptzosd.bak-nocam` and `libptzkeys-qt.so.5.bak-nocam`, then restart qt.

## Selecting the camera that is already on screen (2026-12-22)
- M1/M2, CAM n ENTER and the web buttons all run `ptzosd cam n`, which used to type CAM n ENTER every time; for the camera already
  showing that closed and reopened its video. Now `on_screen` checks first: n is selected, LastConnectDev names it, no menu is open and
  the decoder's picture count is rising -> only the CAMERA n badge, nothing typed (log: "already selected, not reloaded").
- Pressed again within 4 s of choosing it: nothing typed either, so quick repeats do not restart the switch.
- Black or frozen picture: typed as before, so pressing the camera again still reloads the video.
- Undo: `ptzosd.bak-samecam` (project folder and /mnt/mtd/oem/bin). No restart needed.

## Faster camera change (2026-12-22)
- `keyboard` prints about 9.3 KB of debug text to the service port (console, /dev/ttyAMA0) at every camera change and waits for it:
  0.8 s at 115200 baud. The overlay daemon now sets the port to 921600 when it starts (`fast_console`; `keyboard` itself is not
  changed). Typical change, press to new picture: 1.2 s -> 0.9 s. A serial terminal needs 921600 once the overlay runs; the boot
  loader and start-up are still 115200.
- About one change in four takes 1 s longer, before and after this: `keyboard` misses the camera's first keyframe and waits for the next
  (GOP 60 at 60 fps = 1 s). A GOP of 30 in the cameras should halve that wait; not tried.
- Tried, no gain: shorter key timing for CAM n ENTER. The old picture closes about 0.5 s after the press either way.
- Two cameras open at once: `keyboard` opens one stream only, and one 1080p camera already uses 100 of 126 MB video memory.
- Undo: `ptzosd.bak-switchspeed` (project folder and /mnt/mtd/oem/bin), then restart the controller.

## Smoother badges (2026-12-22)
- A badge is drawn in memory before it asks for the screen. The one showing hands over what is under it (`/tmp/ptzosd.under`) and
  stays up until the new one covers it: no empty gap (was 10-40 ms). `/tmp/ptzosd.next` now holds the pid of the newest badge; older
  ones still waiting give up (before, a third quick press could wait 1.5 s because its request was deleted).
- Fade in (about 20 ms) and out (about 40 ms). Hold bars move every 20 ms (was 70). Only changed pixels are written (`blit`, `cur[]`).
- CAMERA n badge: the "already on screen" check now runs in the child, so the badge does not wait for it (18 ms, was 69).
- Mode banners (PRESET MODE ...): the overlay loop wakes when a mode file changes (`mode_bits`), 50-100 ms after the press.
- Measured by sampling the screen memory; no pixels left behind after quick presses, the large message and camera changes.
- Undo: `ptzosd.bak-smooth` (project folder and /mnt/mtd/oem/bin), then restart the overlay.

## Gliding scales, "not set" and "no start position" badges (2026-12-22)
- Zoom, focus and exposure markers move at an even speed from one camera reading to the next (`glide`), redrawn every 30-40 ms
  instead of once per reading (about 5 a second). Glide steps write only changed pixels (`ov_quick`); the fixed parts of the scales
  are drawn once. Overlay load: 6 % idle (as before), 24 % while a scale moves (was 17 %).
- CALL PATTERN / CALL PATROL with a number that does not exist on the selected camera: "Not set yet" badge, and nothing is
  sent (before, the maker's own pattern / patrol call was typed; it did nothing on these cameras).
- CALL PRESET: these cameras list all 128 presets as set, so an empty one cannot be asked for. When the controller has no noted
  position for it and the camera does not move within 1.5 s, the badge says "Did not move". The camera may also have been
  there already.
- A pattern saved or started without a start position (camera did not answer) shows "No start position"; the web page says so too.
- Camera change, where the half second before the old picture closes goes: typing CAM n ENTER about 0.24 s, the screen program about
  0.2 s (no fixed timer found that could be shortened), closing itself about 0.07 s. Left as it is.
- Tests only: while /tmp/ptzlens.test exists the overlay does not poll the lens, so made-up readings can be written.
- Undo: `ptzosd.bak-glide` (project folder and /mnt/mtd/oem/bin), then restart the overlay; web page `index.html.bak-nostart`.

## Black and nearly black are invisible on this display (2026-12-22)
- The framebuffer has a colour key of 0x0 (`cat /proc/umap/hifb0`: Colorkey Enable ON). It hides pure black and also nearly black:
  on a test chart RGB 5,6,7 was hidden and 40,40,48 was shown. Alpha itself blends normally.
- The lens backdrops were pure black, so they never showed. `ob_*` store colour x alpha, so a dark colour with low alpha falls into
  the hidden range too. Now `PLATE` 0x99434350 for all three scales: 60 %, stored as 40,40,48.
- /dev/fb0 captures look right even when the glass is not: when viewing one, treat RGB values all below 8 as transparent.
- Undo: `ptzosd.bak-plate` (project folder and /mnt/mtd/oem/bin), then restart the overlay.

## "Tracking is on" message (2026-12-22)
While the selected camera is tracking it ignores moves and presets. A large see-through panel in the centre
(640x250, dark glass, amber edge and title) says "TRACKING IS ON / Manual controls and presets won't work / Press F2 to turn tracking
off" (3.5 s; not over an open menu; moved right, x 528, while the scene or profile list is open). Badge size is now the variables W, H
(240x160 for all other badges); font F_LRG (31 px) added in badges/make_glyphs.py.
- Joystick, ZOOM+/- and CALL HOME: the hook starts `ptzosd trackwarn` (only if /tmp/ptztrackall shows a tracking camera or F1 was pressed
  in the last 4 s; at most every 3 s). `trackwarn` checks the selected camera's /tmp/ptztrack.<ip> and does nothing if it is not tracking.
- Preset number: still sent to the camera, this message instead of the PRESET n badge. Patrol / pattern number: not started.
- Scene: the badge note says "1 camera tracking" for cameras of the scene that are tracking.
- Web page: goto answers "tracking":true, play is refused, scenego counts tracking cameras; the page shows a 5 s message.
- The hook part (joystick, zoom, CALL HOME) needs a restart of the screen program.

## Camera name panel (2026-12-22)
- The camera name (bottom left) uses the same see-through panel as the lens scales: x 24, y 652..704 (height 52,
  16 px from the bottom like the top row), camera number on a white tile, then the name. "Connecting" and
  "Reconnecting" follow in grey, "No connection" on a red tag. A very long name is cut to fit (`name_render`).
- The screen program's own ID / IP text stays hidden: the panel's pixels replace it, they do not lie over it.
- The text buffer was 48 bytes, too small for a 31-letter name plus "No connection": now 64.
- Undo: `ptzosd.bak-namepanel`.

## One layout for everything on the live view (2026-12-22)
- Margins 24 px left / right, 16 px top / bottom. Top row y 16..68: mode label, zoom, tracking. Pop-up badges
  y 76..236. Focus y 264..644 and exposure y 592..644 end on the same line. Camera name y 652..704.
- Keep the exposure and focus panels above y 650. The screen program writes and wipes its own ID / IP / prompt text on
  the camera name's row; exposure on that row lost pieces for a moment at every camera change (tried, moved back).
- Mode labels: colour tag on a see-through panel, as wide as the word. Scenes and Profiles lists: number tiles, row
  height 44 (`SPR`), denser backing (`SPP`), green "In use" tag. 10 scenes or 8 profiles fit (`SPMAXH` 560;
  the old 480 was too small for 8 profiles with a note).
- Undo: `ptzosd.bak-layout`.

## Button notifications in the panel style (2026-12-22)
- Routine notifications: see-through panel (240x160, corner radius 12), the colour only on the title tag, white text.
- Problems keep a solid colour over the whole notification: amber for "Did not move", "Not set yet", "No start
  position"; red for "Not in the list", "No camera", "NOT SAVED". So a solid block always means a problem (`paint`).
- Undo: `ptzosd.bak-notify`.

## Speeds and typed numbers (bottom right), 2026-12-22

- The screen program showed its own caption and number at the bottom right ("PT SPEED 5", "CAMERA 2", "ZOOM +" ...). The hook
  (`ptzkeys.c`, "corner text") moves those two fields out of the window and writes what they say to `/tmp/ptzcorner`
  (`<label>\t<number>`). They must stay alive: typed digits are inserted into the number field. Without ptzosd's banner process,
  or with another language than English, the program's own text stays where it was.
- ptzosd draws a panel there (`corner_tick`): SET PRESET n, CAMERA n (while typing, from the hook) and CALL HOME. Captions already
  shown in another way (zoom, focus, iris, PREVIOUS / NEXT, numbers typed by M1/M2 and preset mode) are dropped.
- Otherwise the panel shows PAN and ZOOM speed all the time, together with the lens scales (hold CLEAR hides both). The controller
  starts at 4 and 4 and keeps the speeds until it is switched off, also when the camera changes; ptzosd keeps them in `/tmp/ptzspeeds`.
- Speeds arrive from the panel as frames `FF 07 <1 pan, 2 zoom> <1 up, 2 down> 00 <sum>`.
- Only pixels that change are written, so nothing flickers. The cleaner for old text on the camera name's line stops at x 864
  (`TBX`), where this panel starts.
- The ID / IP labels under the camera name also stand outside the window now: empty labels still wiped their strip at a camera switch
  (checked: 30 captures during a switch, the camera name never blinks). The speed panel leaves and returns with the lens scales then.
- SET PRESET stays open until ENTER or another function key, as in the original program; EXIT does not cancel it.
- Focus panel: y 256 to 620 (was 264 to 644).
- A pattern or patrol that is not set: large message in the centre, like the tracking message.
- Undo: `.bak-corner` files (ptzosd in bin, libptzkeys-qt.so.5 in lib), then restart qt.
- No connection: the camera name panel also shows the camera's IP on the red tag ("No connection  10.0.0.12"); otherwise the IP stays
  hidden. Test build: `-DTEST_NOCON` pretends that no camera answers. Undo: `ptzosd.bak-ip`.

## Live protection with a vision mixer (2026-12-22)
- For an OSEE GoStream (tested with a Duet 8 ISO, firmware 2.1.0) that receives the cameras over NDI. Set its address on the web page:
  Live tab, Vision Mixer (`/mnt/mtd/oem/etc/ptzswitch`). Without that file everything here is off.
- `tally_run`, a child of ptzosd's banner process, keeps one connection to TCP port 19010 and sends only `get` requests, once a second:
  `pgmTally`, `pvwTally`, `multiSourceWindowSource`, and every 10 s `ndiSource` 0..3. Changes also arrive by themselves. NDI input n is
  source 4001 + n and names the camera's IP, so cameras are matched by address. Result: `/tmp/ptztally` (`t <uptime>`, `<ip> <L|P|S>`);
  older than 5 s counts as no answer.
- If the mixer does not answer for about 20 s, port 19010 is looked for on the camera's /24 network, then every 5 min. A new
  address is saved. Tested with a wrong saved address: found
  after about 20 s. Fades, the multi-source layout (source 5001)
  and a picture-in-picture key are tested too.
- Camera name panel: LIVE, PREVIEW, STANDBY or NO TALLY (the mixer answers but does not have this camera) tag. Mixer silent: no tag,
  after 10 s a small grey MIXER OFFLINE; nothing is held back or slowed then. Red 8 px frame while the selected camera is live (`frame_tick`), drawn only
  over see-through and grid pixels.
- Live camera: preset, patrol, pattern, scene (any camera in it) and CALL HOME are held back until the same key comes again within 3 s
  (`live_gate`). CALL HOME is caught in the hook (`ptzkeys.c`) and typed by `ptzosd homelive`. The joystick runs at 60 % (`/tmp/ptzlive`),
  not while a pattern plays or is recorded.
  Zoom too: the controller program keeps one zoom speed (1-8) for the twist and the ZOOM keys (socket command 56 / 57, 4-byte value,
  no answer). `zoom_slow_tick` sends about 60 % of the panel's value while the camera is live and the panel's own value afterwards
  (`/tmp/ptzzslow` holds the lower one). Not while a pattern plays or is recorded.
  A stick or ZOOM key held still sends no new frames, so after a change `ptzosd` puts single 0xFE bytes into the panel's input; the
  hook replaces each by one held movement at the new speed (`js_again`), or by a frame the screen program ignores.
  The hook never returns more than one frame per read: the screen program handles 6 bytes per read, so an extra one would make every
  later frame, also "stop", one step late.
- Ignored speeds (screen program v0.1.9): in the same direction it ignores a frame whose pan speed equals the direction's number (left 2,
  right 1) if the tilt speed is unchanged. The hook changes the unused tilt speed so the frame counts (`js_out`). Patterns recorded
  with this are `PTZPAT2` files; older `PTZPAT1` ones play without it, as they were recorded.
- Undo of these three: `.bak-zoomlive` (pan only) or `.bak-steady` files, then restart qt.
- An amber SLOW tag in the speed panel shows it (`speeds_render`; undo: `ptzosd.bak-slow`).
- Web page: same tag; the server answers `"live":true` until the request comes with `&live=1`. "Live Protection" off
  (`/mnt/mtd/oem/etc/ptzlive.off`) keeps the tag and frame and holds nothing back.
- Tally switch on the web page (`action=tally&on=0|1`): off moves `/mnt/mtd/oem/etc/ptzswitch` to `ptzswitch.off`, so everything acts as if
  no mixer were set up, and the address is kept. Status: `tallyon`, `mixerok`. Undo: `ptzosd.bak-tallysw`, web files in `etc/bak-tallysw`.
- These settings are in the backup file and the restore point (`mixer`: address, live protection, tally), not in location profiles.
- Undo: `.bak-live` files (ptzosd in bin, libptzkeys-qt.so.5 in lib, web files in `/mnt/mtd/oem/etc/bak-live`), then restart qt.

## ON AIR tag and slow preset moves

- **ON AIR tag:** above the camera name (bottom left), shows what the mixer has on air when it is not just the selected camera.
  Names: the camera's own name for PTZ cameras known to the controller, else the name set in the mixer (`shortName`, as its
  multiview shows it), else the NDI name. Mixer names are only read, never changed. State: `/tmp/ptzair`.
- **Slow preset move:** in PRESET MODE tap a number for the normal move, hold it (0.6 s) for a slow one with a progress bar.
  Any key or the joystick stops it; the camera then stays where it is. On long moves the zoom can finish first.
- Time: web page, Live tab, "Slow Preset Move" (off, 3, 5, 10 or 15 seconds; 10 at first), kept in `/mnt/mtd/oem/etc/ptzslow`
  and in backups. When it is off, a preset starts as soon as the number is pressed.
- The slow move needs the preset's exact position to be known; otherwise the camera makes the normal move.
- A patrol's slow move now also stops the camera when the patrol is stopped partway (not yet tested in a patrol).
- Undo: `.bak-move` files (ptzosd in bin, libptzkeys-qt.so.5 in lib, web files in `/mnt/mtd/oem/etc/bak-move`), then restart qt.

## Quick Align on the web page; grid on the web pictures (2026-12-23)

For cameras that are packed away and set up again slightly turned. Live tab > **Quick Align**.

- Once per camera, with the presets right: point it at something fixed, **Save Reference…** (`ptzpat/<ip>_ref.txt|jpg|nm`: position, picture, name; part of profiles and backups).
- Each time: **Start Quick Align** (goes to the reference), match the pictures (Overlay / Side by Side / Blink) by hand and with the arrows or joystick, **Apply Correction**. The difference is always measured from the reference, never added to the last one. **Undo** goes one step back, **Reset All Cameras** clears it.
- `etc/ptzalign/<ip>` = `<pan> <tilt> <time>` in 1/100000; `<ip>.prev` for undo. Survives a restart; cleared when a location profile is loaded; not in backups.
- Used for preset keys, slow moves, scenes, patrols and the start of patterns, always from the noted position (`_posN.txt`). A preset without a noted position goes to the camera's own preset, uncorrected. The camera's presets are never changed. CALL HOME: see "home and the camera's limits" below.
- SET PRESET while a correction is on: the camera stores its own (shifted) position, the noted one is shifted back and marked `a`, so the noted position is used from then on.
- Measured on a VX630A: more pan = right, more tilt = up; 1.0 is about 175 degrees of pan, 28 of tilt (tilt scale about 15 % different above and below level). Largest correction about 17 degrees sideways, 11 up or down. It corrects a turn, not a camera that stands in another place.
- `ptzosd align pos|go|set|ref <ip>`, `align move <ip> <dpan> <dtilt>`, `corrscene <ip> <preset>`.
- A live camera asks first; a camera with tracking on is refused.

The live preview shows the controller's grid while Grid Lines is on; the Quick Align pictures always show it.

Fixed: saving a scene on the web page failed with "bad preset" (the browser sends `:` as `%3A`).

Undo: `bin/ptzosd.bak-align`, `etc/bak-align/`.

## Quick Align: home and the camera's limits (2026-12-23)

- **CALL HOME** is corrected too. SET HOME (held 1 s) notes the position as `ptzpat/<ip>_home.txt`. While it is needed (`/tmp/ptzhomefix`, made by the overlay) the button hook hides CALL HOME from the screen program and `ptzosd homelive` sends the camera there. Without a noted home: the camera's own home, as before.
- **Limits:** measured on a VX630A, pan and tilt end at 0.994 of the range; the camera stops there by itself, holds still and reverses at once, by position command and by joystick. A preset past the limit stops at it. A pattern loses the part past the limit, so the rest of it is shifted.
- A pattern played to its end notes how far it swings (`ptzpat/<ip>_<n>.ext`). The Quick Align page names the presets, home and patterns that a correction would push past the limit: while aligning, before applying, and in the list. A pattern that was never played to its end cannot be checked; the page says so.

Undo: `libptzkeys-qt.so.5` and `ptzosd` from before are in `etc/bak-home/`.

## Tally light on the cameras: red on air, green in preview (2026-12-23)

The cameras' own tally light stayed off with the GoStream (`get_tally_status` said Off while the camera was on air; its `tallymode` reads `redclosegreenclose`, meaning not confirmed). So the overlay sends it: `light_run`, a process of its own, follows `/tmp/ptztally` and sends VISCA `81 01 7E 01 0A 00 02 FF` (red, on air), `.. 01 FF` (green, preview) or `.. 03 FF` (off) to the cameras in the controller's list, on a change and every 10 s while lit. The light goes off when the mixer does not answer. Switch: web page, Live Protection group, "Camera Lights" (`etc/ptzlight.off`, in backups as the fourth value of `mixer`). If the controller loses power, a lit camera stays lit until the controller is back.

Undo: `etc/bak-light/` (ptzosd, mgc.cgi, index.html).

## Tally for cameras on HDMI or SDI (2026-12-23)

The mixer names the camera's address only for NDI inputs. Its wired inputs (HDMI or SDI) are sources 1 to 4, so the user says which camera is there: web page, Live tab, "HDMI and SDI Cameras" (`action=wired&n=1..4&ip=`, empty = none; a camera is on one input only). Stored in `/mnt/mtd/oem/etc/ptzwired` ("<ip or -> x4"), read by `tally_run` every second (`wired_read`); those cameras then get the same lines in `/tmp/ptztally` as NDI ones, so tags, red frame, Live Protection, ON AIR and Camera Lights all follow. In backups as the fifth value of `mixer` (older versions ignore it). Not in location profiles. If a camera's address changes, choose it again. Tested against a fake mixer (cut, preview, multi-source, two sources on air); not with a real HDMI or SDI camera.

Since v1.1.12 the row is hidden while no input is set. To set the first one, open `http://<controller address>/?wired`; once a camera is chosen the row stays on the page. Only the page changed.

Undo: `etc/bak-wired/` (ptzosd, mgc.cgi, index.html).

## Cameras and mixer that come back with another address (2026-12-24)

For another router or network, or a new DHCP lease. `find_run`, a process of its own started by the overlay, asks every camera in the list for its name (every 20 s; every 3 s while one is missing).

- Known by: `/mnt/mtd/oem/etc/ptzfind`, one line per camera, "<id> <ip> <mac or -> <name>", learned while it answers. At first the names come from `ptzprof/cams`. The MAC address decides when it is unique; a router may answer for other devices with its own MAC address, so one that shows up at two addresses is ignored. Otherwise the name decides, if only one camera has it. **Give every camera its own name.**
- Search: port 80 on the controller's own network (up to 4 x 256 addresses), then the addresses in `/tmp/ptztally` on other networks. Every 15 s for the first 12 searches, then every 5 min; at once when the controller itself gets another address.
- Found: files `ptzpat/<ip>_*`, `ptzalign/<ip>`, scenes, `ptzwired` and `ptzprof/cams` follow, the controller program gets the new address (socket cmd 2, live), then the camera that was selected is selected again. Files of an earlier camera at that address go to `etc/ptzpat-old/`. Swapped addresses: one camera waits at 192.0.2.<id>. `ptzfind.move` lets a move cut short by a power loss resume. Not while a pattern or patrol plays or is recorded, or a profile is written. Logged in the crash log ("camera 1 moved from ... to ...").
- An address edited by the user is left alone and learned afresh. Another camera at the old address is taken as a replacement after 12 searches without a result, never when it is one of the others in the list.
- Mixer: searched on the controller's own network first, then on the camera's. After two failed tries when its saved address belongs to another network, else after about 20 s; again every 20 s ten times, then every 5 min.
- Limits: a device with a fixed address of the old network cannot be found. The mixer's NDI inputs may have to be chosen again on the mixer.
- Off: `touch /mnt/mtd/oem/etc/ptzfind.off`, then restart.
- Tests: `-DFIND_TEST -DFIND_FAKE '-DFINDSEL="sel"' '-DARPF="arp"'` builds a `ptzosd findtest <seconds>` that works only in the current folder (`devices.db`, `etc/`, `net/<ip>` = "<mac> <name>"). Tested so: move, both moved, swap, shared MAC, stranger at the address, same names, address taken, power cut. With a real camera (2026-12-24): its address was changed and changed back; both times the list followed by itself, the first time in 13 s, with the picture back after 35 s.

Undo: `ptzosd.bak-find` (project folder and /mnt/mtd/oem/bin), then restart the overlay.

## Lens display stays up during a camera change (2026-12-24, installed)
- Before: the zoom, focus and exposure panels vanished when another camera was chosen and came back with its values about a
  second later. Now they stay (`lens_waiting`; hidden after 3 s without an answer) and at once show the new camera's last known
  values in grey, from /tmp/ptzlens.<ip>. When it answers they get their colours and glide to the real values. A camera not
  seen since the controller started shows "--" and no markers instead. Never a glide from the old camera's values.
- The new camera's lens values are asked for at once, then every 0.3 s until they arrive. The grid is untouched.
- Measured on the controller screen before this change: at a camera change the three panels were gone for 0.3 to 0.9 s; at a
  live / preview change the name panel was wiped about 0.1 s before the new one was drawn, and the grid's ends under the red
  frame came back a step late.
- Name panel, ON AIR tag and tracking panel now change without a wipe: the new picture is made first, then only the pixels that
  differ are written (`swap_show`). The grid's ends come back in the same step as the red frame goes (`grid_put`).
- Undo: `ptzosd.c.bak-lens`, `ptzosd.bak-lens`. Also on the controller: /mnt/mtd/oem/bin/ptzosd.bak-lens.

## No blink when the clock is set after a start (2026-12-24, installed)
- The controller has no clock battery. About 56 s after a start its clock jumps from 1970 to the real time. Seen on the controller:
  the zoom panel was gone and the name panel changed for about 2 s, and the mixer connection was dropped for about 1 s, because
  all recent readings looked years old.
- `now_ms` now counts from the start of the controller (CLOCK_MONOTONIC). Ages of files go through `age_of`, which corrects times
  from before the jump. Not covered: the button hook (`ptzkeys.c`) still uses the clock while a pattern is recorded.
- Checked with a restart: panels, name panel and mixer connection stay through the clock change. The camera's video connection is still
  reopened about 6 s after it (about 0.3 s; seen at two starts, not by ptzosd's own video check, which logs it).
- Undo: `ptzosd.c.bak-clock`, `ptzosd.bak-clock` (also /mnt/mtd/oem/bin/ptzosd.bak-clock on the controller).

## A pattern keeps its own dial speeds (2026-12-24, tried and WITHDRAWN)
- DO NOT INSTALL as it is. Installed 17:28, withdrawn 17:36: about three minutes later the controller program (`keyboard`) had stopped answering
  /tmp/Server.sock (its thread sat in select() on a connection that was closed, 11 more waiting). `ptzosd dot` then hung in connect(), with it the
  watchdog, so a stopped `qt` was not started again. Only a restart of the controller clears it. Suspected: command 53, first used here; not
  proven (Patrol 1 and test frames ran at the same time). Command 56 alone has been in use before without this.
- Before another try: connect() in `srv_call` must not be able to block (non-blocking or from a child), and the cause must be known.
- Code kept as `ptzosd.c.try-patspeed` / `ptzosd.try-patspeed`; `ptzosd.c` and `ptzosd` are the version before. The web page's delete of `.spd` stays.
- The controller program multiplies every stick frame by the PAN dial (1-8) and uses the ZOOM dial for the twist and ZOOM keys (read in its
  code: value / 8). The recording holds only the frames, so with other dials a pattern ended elsewhere.
- Recording now also keeps `<ip>_<n>.spd` beside the `.rec`: "<ms> <pan><zoom>", the first line at the start, one more for every dial change.
  Backups, profiles and address changes take it along (whole folder / every `<ip>_` file); the web page's delete removes it.
- Playing: the player writes the speeds it needs to `/tmp/ptzplay.spd` (with its pid); `speed_tick` (was `zoom_slow_tick`) in the dot daemon
  sends them (socket command 53 pan, 56 zoom) and the panel's own again when the pattern ends or is stopped. Same on a live camera.
- A dial turned while a pattern plays counts afterwards; the pattern's speed is set again after about 0.15 s. A movement that starts in that gap
  keeps the wrong speed until the next one.
- Older recordings have no `.spd`: they play with the dials as before. Record them again. Patrols are not affected by the dials.
- Tested on the Mac with a simulated controller program and camera (10 cases; old code ended 25-75 % off in five). The recording on the real camera kept its speeds; playback was
  not proven there.
- Undo: `ptzosd.c.bak-patspeed`, `ptzosd.bak-patspeed`, `webui/mgc.cgi.bak-patspeed`. `controller-backup` still holds the installed version.

## Save confirmations (2026-12-26, v1.1.14, not installed yet)
- SET PRESET n ENTER showed nothing: the corner text just closed. Now `presetlearn` shows a badge "PRESET n": SAVING, then SAVED when the
  camera answers the position request that follows, or a red "Not saved" (no answer, no camera, number above 255). The camera's reply to
  the save itself goes to the controller program and is not seen, so SAVED means "the camera was there and answered".
- SET HOME said SAVED without asking: same badge now. CALL HOME with a Quick Align correction shows "CALL HOME" (it showed nothing).
- SET PRESET, ENTER without a number: "Type a number first" (`presetnone`). SET PATTERN left with EXIT: "Cancelled" (`patcancel n`).
  A recording that could not be written now says NOT SAVED (before: nothing). These need the new button hook, so a restart.
- Not changed: FOCUS +/- and AUTO FOCUS show their badge without checking the camera's answer (needs a real camera to test).

## Software update from the web page (2026-12-26, v1.1.14, not installed yet)
- Settings > Software Update. The browser gets `update/latest.json` and the `.upd` file from the main branch on GitHub and posts it to
  the controller, which needs no internet. It looks by itself once a day when the page is opened; it never installs by itself.
  "Install from a File" does the same with a downloaded `.upd`.
- `.upd` = "PTZUPD1\n", 64 bytes Ed25519 signature, signed .tgz (info, sums, ptzosd, hook, page, script, logo). `ptzosd updcheck` checks
  the signature before anything else is read (`update/verify.h`). Refused: not signed with our key, same or older BUILD, another
  controller firmware, a camera on air, too little space, a program that does not run or fails `updtest`.
- Everything is written beside the old files and compared, then renamed. The files replaced are kept in `/mnt/mtd/oem/etc/ptzundo` for
  Go Back (one step). A new ptzosd or hook works fully after a restart, which the page offers and does not force.
- If the screen does not come back after an update, the web page still answers: Go Back there, or Check PTZ Controller.command.
- Release: raise BUILD and VERSION in `ptzosd.c`, build, copy to the installer folder, `python3 update/make_update.py "What is new"`,
  push. The key is `~/.ptz-controller/update-key.pem` on the Mac, never in this folder. Lost key: `update/make_consts.py` with a new one,
  build, and install once from the Mac.
- The first version with this page has to be installed from the Mac.
- Tested on a mock controller (host build of the check, the real script and page). The ARM build of the check has not run yet:
  `ptzosd updtest` must say ok on the controller. If it were wrong it would refuse every update, not accept a bad one.
- Undo: `.bak-saved` and `.bak-update` files.

## Patterns and patrols go on when the camera is switched (2026-12-26, v1.1.15, simulated only)

- **Before:** the player typed stick frames and presets into the button panel's input, so they went to whichever camera was selected; any key stopped it.
- **Now:** the player sends to its own camera: ONVIF ContinuousMove / Stop on port 81 (no login), presets by `ptzctrl.cgi?ptzcmd&poscall&<n>`. Nothing is typed.
  Speeds as the controller program works them out (read in its code): stick / 8 x pan dial / 8, zoom dial / 8, at most 1. dir 1 = pan -, 2 = pan +, 3 = tilt +, 4 = tilt -.
- **One per camera at the same time** (any mix of patterns and patrols). Camera n's files (n = its number, 0 if not in the list): `/tmp/ptzrun.n` = `<pid> <camera> <1 patrol, 2 pattern> <number>`,
  `.prog` progress, `.loop` keeps repeating, `.busy` until the camera is let go of, `.by` CALL HOME took over. `/tmp/ptzrun` only says there has been one since the start.
  `/tmp/ptzplay` is left to slow preset moves and the old way.
- **Stops:** a key while its own camera is selected (`ptzosd runkey`, from the button hook). Not M1, M2, CAM n ENTER, PREVIOUS, NEXT, nor keys within 0.8 s of them.
  FOCUS, IRIS, AUTO FOCUS and the joystick never stopped one and still do not. A new one on the same camera replaces it; a scene ends those on its own cameras; the web page lists all, each with Stop (`ptzosd playstop [camera ip]`, without one: all).
- While another camera is selected: tag "CAM 1: PATTERN 3" top left. Back on its camera the badge with progress returns (`ptzosd patresume`), also after "Finished on CAM n" of another one covered it. More than one elsewhere: "+1" on the tag.
- Recordings note the dial speeds (`ptzpat/<ip>_<n>.spd`), and dial turns during them. Older ones use the dials as they are at the start. Socket command 53 is not used.
- Stick frames that are overdue because the camera answers slowly are skipped, so the end position holds.
- A camera that refuses ContinuousMove: played the old way (stops at a camera change).
- **To check on a real camera:** ContinuousMove without login, direction and full speed, a time limit of the camera on a long move, whether switching sends a stop to the old camera, two at once (smooth, end positions).

## The ZOOM SPEED dial is a focus ring (2026-12-28, v1.1.16, simulated only)

- The dial sends one frame per click: `FF 07 02 01` up, `02` down (`FF 07 01` is the PAN/TILT speed dial, untouched). The button hook keeps them from the
  screen program, notes a letter per click in `/tmp/ptzring` (steps 12, 30, 80, 200 by how fast it is turned) and starts `ptzosd focusring`, which ends 2.5 s after the last click.
- Up = far, as FOCUS+. Selected camera only. It switches to manual focus (`81 01 04 38 03 FF`) and sends the newest target position (`81 01 04 48 0p 0q 0r 0s FF`), so nothing queues up.
  A camera that refuses that or does not answer: short pulses of `ptzcmd&focusin|focusout`.
- Zoom speed (ZOOM keys and twist): hold ZOOM+ or ZOOM- and turn the dial.
- Not recorded in patterns; does not stop one. `/mnt/mtd/oem/etc/ptzring.off` (empty file) brings the old dial back.
- **To check on the controller and a camera:** that the real dial keeps clicking past the old 1 to 8 range, its direction, step sizes, that the camera takes the direct position and how smooth it is.
