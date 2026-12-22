#!/usr/bin/env python3
"""
Check the PTZ controller (YCS-31DP / S3) and put back the MGC Studio – PTZ Controller
add-ons if a firmware update (or anything else) removed them:

  - qt patched to load libptzkeys-qt.so.5   (F1/F2 tracking, M1/M2 camera select)
  - /mnt/mtd/oem/lib/libptzkeys-qt.so.5     (the button hook)
  - /mnt/mtd/oem/bin/ptzosd                 (badges, tracking dot, camera select, watchdog)
  - /mnt/mtd/oem/web/html/mgc/ + cgi-bin/mgc.cgi  (status web page = home page http://<controller>/,
    the firmware's own home page kept as /factory.html)
  - boot screen                             (../boot-screen/bootLogo.jpg)
  - factory defaults use this controller's real MAC, so a touchscreen factory reset keeps the MAC
    (and the IP the router gives it); original kept as /mnt/mtd/param/mgc-backup/default-config.xml.orig

Usage (from this folder):
  python3 reinstall.py                 check only, changes nothing
  python3 reinstall.py --install       fix whatever is missing, reboot, verify
  python3 reinstall.py --host 1.2.3.4  controller address (default: ../controller-address.txt)
  python3 reinstall.py --no-logo       leave the boot screen alone
  python3 reinstall.py --any-version   install even if the firmware is not the tested v0.1.9_240722 (risky)

Needs: the controller's telnet (root) and this Mac on the same network.
"""
import argparse, hashlib, os, socket, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
FILES = {
    "lib": (os.path.join(HERE, "libptzkeys-qt.so.5"), "/mnt/mtd/oem/lib/libptzkeys-qt.so.5"),
    "osd": (os.path.join(HERE, "ptzosd"), "/mnt/mtd/oem/bin/ptzosd"),
    "web_cgi": (os.path.join(HERE, "web", "mgc.cgi"), "/mnt/mtd/oem/web/html/cgi-bin/mgc.cgi"),
    "web_page": (os.path.join(HERE, "web", "mgc", "index.html"), "/mnt/mtd/oem/web/html/mgc/index.html"),
    "web_logo": (os.path.join(HERE, "web", "mgc", "logo.png"), "/mnt/mtd/oem/web/html/mgc/logo.png"),
    "web_home": (os.path.join(HERE, "web", "mgc", "index.html"), "/mnt/mtd/oem/web/html/index.html"),
}
LOGO = os.path.join(HERE, "..", "boot-screen", "bootLogo.jpg")
QT = "/mnt/mtd/oem/bin/qt"
OLD_NEEDED = b"\x00libQt5Network.so.5\x00"
NEW_NEEDED = b"\x00libptzkeys-qt.so.5\x00"
PORT = 19095
TESTED_VERSION = "v0.1.9_240722"   # the button hook was made for this version's screen program
PASSWORD = os.environ.get("PTZ_PASSWORD", "")   # set if you give the controller a root password


def md5(data):
    return hashlib.md5(data).hexdigest()


class Telnet:
    IAC, DO, DONT, WILL, WONT = 255, 253, 254, 251, 252

    def __init__(self, host):
        self.s = socket.create_connection((host, 23), 5)
        self.s.settimeout(0.3)
        self.read_until([b"login:"], 8)
        self.s.sendall(b"root\r\n")
        got = self.read_until([b"assword:", b"# "], 5)
        if b"assword:" in got:
            self.s.sendall(PASSWORD.encode() + b"\r\n")
            got = self.read_until([b"# ", b"incorrect"], 5)
            if b"# " not in got:
                sys.exit("Telnet login failed (set PTZ_PASSWORD if the controller has a root password).")
        self.run("export PS1='# '")

    def _recv(self):
        try:
            d = self.s.recv(65536)
        except socket.timeout:
            return b""
        out, i = bytearray(), 0
        while i < len(d):
            if d[i] == self.IAC and i + 2 < len(d):
                cmd, opt = d[i + 1], d[i + 2]
                if cmd in (self.DO, self.WILL):
                    self.s.sendall(bytes([self.IAC, self.WONT if cmd == self.DO else self.DO, opt]))
                i += 3
            else:
                out.append(d[i]); i += 1
        return bytes(out)

    def read_until(self, marks, timeout):
        buf, end = b"", time.time() + timeout
        while time.time() < end:
            buf += self._recv()
            if any(m in buf for m in marks):
                break
        return buf

    def run(self, cmd, timeout=30):
        # Output is framed by two markers; the quotes keep the echoed command from matching them.
        n = int(time.time() * 1000)
        start, end = "__S%d__" % n, "__E%d__" % n
        q = lambda t: t[:3] + "''" + t[3:]
        self.s.sendall(("echo %s; %s; echo %s\r\n" % (q(start), cmd, q(end))).encode())
        buf = self.read_until([end.encode() + b"\r\n", end.encode() + b"\n"], timeout)
        text = buf.decode("utf-8", "replace").replace("\r", "")
        if start in text and end in text:
            return text.split(start, 1)[1].split(end, 1)[0].strip()
        return ""

    def close(self):
        try:
            self.s.sendall(b"exit\r\n"); self.s.close()
        except OSError:
            pass


def my_ip_towards(host):
    u = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    u.connect((host, 9)); ip = u.getsockname()[0]; u.close()
    return ip


def _listen():
    srv = socket.socket(); srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("0.0.0.0", PORT)); srv.listen(1); srv.settimeout(30)
    return srv


def send_file(tn, mac_ip, data, remote):
    """Controller pulls `data` from this Mac with nc (retried; checked by md5)."""
    for attempt in range(4):
        srv = _listen()
        tn.s.sendall(("nc %s %d > %s\r\n" % (mac_ip, PORT, remote)).encode())
        try:
            c, _ = srv.accept(); c.sendall(data); c.close()
        except OSError:
            pass
        srv.close(); time.sleep(1.5); tn.read_until([b"# "], 5)
        got = tn.run("md5sum %s" % remote).split()
        if got and got[0] == md5(data):
            return
        time.sleep(2)
    sys.exit("Transfer of %s failed (checksum mismatch)." % remote)


def fetch_file(tn, mac_ip, remote):
    """Controller pushes `remote` to this Mac with nc (retried; checked by md5)."""
    want = (tn.run("md5sum %s" % remote).split() or [""])[0]
    for attempt in range(4):
        srv = _listen()
        tn.s.sendall(("cat %s | nc %s %d\r\n" % (remote, mac_ip, PORT)).encode())
        data = b""
        try:
            c, _ = srv.accept()
            while True:
                d = c.recv(65536)
                if not d:
                    break
                data += d
            c.close()
        except OSError:
            pass   # busybox nc sometimes resets at the end; the md5 decides
        srv.close(); time.sleep(1.5); tn.read_until([b"# "], 5)
        if want and md5(data) == want:
            return data
        time.sleep(2)
    sys.exit("Copy of %s from the controller failed." % remote)


def patch_qt(data):
    if data.count(NEW_NEEDED) == 1 and data.count(OLD_NEEDED) == 0:
        return None   # already patched
    if data[:4] != b"\x7fELF" or data.count(OLD_NEEDED) != 1:
        sys.exit("This qt does not look like the expected program; not patching it.")
    return data.replace(OLD_NEEDED, NEW_NEEDED)


def check(tn, use_logo):
    st = {}
    st["version"] = tn.run("sed -n 's:.*<version>\\(.*\\)</version>.*:\\1:p' /mnt/mtd/oem/version/version.xml")
    for key, (local, remote) in FILES.items():
        want = md5(open(local, "rb").read())
        have = (tn.run("md5sum %s 2>/dev/null" % remote).split() or [""])[0]
        st[key] = have == want
    st["qt_patched"] = tn.run("grep -c libptzkeys-qt %s" % QT).strip() not in ("", "0")
    st["web_factory"] = "yes" in tn.run("[ -s /mnt/mtd/oem/web/html/factory.html ] && echo yes")
    mac = lambda f: tn.run("sed -n 's#.*<mac>\\(.*\\)</mac>.*#\\1#p' %s 2>/dev/null" % f).strip()
    real, dflt = mac("/mnt/mtd/param/config/config.xml"), mac("/mnt/mtd/param/default/config.xml")
    st["real_mac"] = real
    st["keepmac"] = bool(real) and real == dflt
    st["restore_point"] = "yes" in tn.run("[ -s /mnt/mtd/param/mgc-backup/devices.db ] && echo yes")
    st["qt_orig"] = "yes" in tn.run("[ -f %s.orig ] && echo yes" % QT)
    pid = tn.run("pidof qt").split()
    maps = tn.run("grep ptzkeys /proc/%s/maps" % pid[0]) if pid else ""
    # "(deleted)" = the screen still runs an older copy that was replaced on disk: needs a restart
    st["hook_loaded"] = "ptzkeys" in maps and "(deleted)" not in maps
    st["dot_running"] = bool(tn.run("pidof ptzosd"))
    if use_logo:
        logo = open(LOGO, "rb").read()
        have = tn.run("dd if=/dev/mtd0ro bs=4096 skip=192 count=32 2>/dev/null | head -c %d | md5sum" % len(logo)).split()
        st["logo"] = bool(have) and have[0] == md5(logo)
    return st


def report(st, use_logo):
    rows = [("Firmware version", st["version"] or "?", True),
            ("Button hook library", "ok" if st["lib"] else "MISSING / OLD", st["lib"]),
            ("Badge helper (ptzosd)", "ok" if st["osd"] else "MISSING / OLD", st["osd"]),
            ("Screen program patched", "ok" if st["qt_patched"] else "NOT PATCHED", st["qt_patched"]),
            ("Original saved (qt.orig)", "ok" if st["qt_orig"] else "missing", st["qt_orig"]),
            ("Hook running now", "yes" if st["hook_loaded"] else "no", st["hook_loaded"]),
            ("Tracking dot running", "yes" if st["dot_running"] else "no", st["dot_running"])]
    web = st["web_cgi"] and st["web_page"] and st["web_logo"] and st["web_home"] and st["web_factory"]
    rows.append(("Web home page", "ok" if web else "MISSING / OLD", web))
    rows.append(("Factory reset keeps MAC", "yes" if st["keepmac"] else "NO", st["keepmac"]))
    rows.append(("Restore point saved", "yes" if st["restore_point"] else "none yet (save one on the web page)", True))
    if use_logo:
        rows.append(("Boot screen", "ok" if st["logo"] else "DIFFERENT", st["logo"]))
    for name, val, ok in rows:
        print("  %-26s %s" % (name, val))
    keys = ["lib", "osd", "qt_patched", "hook_loaded", "web_cgi", "web_page", "web_logo", "web_home", "web_factory", "keepmac"] + (["logo"] if use_logo else [])
    return all(st[k] for k in keys)


def show_crash_log(tn, lines=12):
    """Last entries of the watchdog's log (kept in flash across reboots)."""
    out = tn.run("tail -n 400 /mnt/mtd/param/ptzcrash.log 2>/dev/null | grep '^boot' | tail -n %d" % lines)
    total = tn.run("grep -c 'stopped' /mnt/mtd/param/ptzcrash.log 2>/dev/null").strip() or "0"
    print("\n  Crash log (/mnt/mtd/param/ptzcrash.log): %s crash/stop event(s) recorded" % total)
    for line in out.splitlines():
        print("    " + line)
    if total not in ("", "0"):
        print("    full details incl. kernel messages: cat /mnt/mtd/param/ptzcrash.log  (on the controller)")


def uptime(tn):
    try:
        return float(tn.run("cut -d' ' -f1 /proc/uptime").split()[0])
    except (ValueError, IndexError):
        return 0.0


def reboot_and_wait(tn, host):
    """Reboot and make sure it really happened (uptime must drop)."""
    before = uptime(tn)
    tn.run("sync")
    tn.s.sendall(b"reboot\r\n")   # direct, like typing it; a background job dies with the session
    time.sleep(5)
    tn.close()
    wait_back(host)
    t = Telnet(host)
    after = uptime(t)
    t.close()
    if after >= before:
        sys.exit("The controller did not restart (uptime %ds). Power-cycle it, then run this again." % after)


def wait_back(host, tries=40):
    time.sleep(60)
    for _ in range(tries):
        try:
            socket.create_connection((host, 23), 2).close()
            time.sleep(20)
            return
        except OSError:
            time.sleep(5)
    sys.exit("Controller did not come back after reboot.")


def main():
    ap = argparse.ArgumentParser()
    addr = os.path.join(HERE, "..", "controller-address.txt")
    known = open(addr).read().strip() if os.path.exists(addr) else ""
    ap.add_argument("--host", default=known or None, required=not known)
    ap.add_argument("--install", action="store_true")
    ap.add_argument("--no-logo", action="store_true")
    ap.add_argument("--any-version", action="store_true")
    a = ap.parse_args()
    use_logo = not a.no_logo and os.path.exists(LOGO)

    print("Controller %s" % a.host)
    tn = Telnet(a.host)
    st = check(tn, use_logo)
    good = report(st, use_logo)
    show_crash_log(tn)
    if good:
        print("\nEverything is in place.")
        tn.close(); return 0
    if not a.install:
        print("\nSomething is missing. Run again with --install to put it back.")
        tn.close(); return 1

    if st["version"] != TESTED_VERSION and not a.any_version:
        print("\nNothing was changed: this controller runs firmware %s, but the add-ons are made for %s.\n"
              "Installing on another version could stop its screen from working."
              % (st["version"] or "(unknown)", TESTED_VERSION))
        tn.close(); return 1

    mac_ip = my_ip_towards(a.host)
    print("\nReinstalling (this Mac: %s) ..." % mac_ip)
    if not st["web_home"] or not st["web_factory"]:
        # keep the firmware's own home page reachable as /factory.html before ours replaces it
        print("  saving the firmware's home page as /factory.html")
        tn.run("cd /mnt/mtd/oem/web/html && if ! grep -q -e 'mgc.cgi' index.html; then "
               "cp index.html index.html.orig; cp index.html factory.html; "
               "elif [ ! -s factory.html ] && [ -s index.html.orig ]; then cp index.html.orig factory.html; fi; cd /")
    for key, (local, remote) in FILES.items():
        if not st[key]:
            print("  copying", os.path.basename(remote))
            tn.run("mkdir -p %s" % os.path.dirname(remote))
            send_file(tn, mac_ip, open(local, "rb").read(), remote + ".new")
            tn.run("chmod 755 %s.new && mv %s.new %s" % (remote, remote, remote))
    if not st["qt_patched"]:
        print("  patching the screen program (current one saved as qt.orig)")
        stock = fetch_file(tn, mac_ip, QT)
        patched = patch_qt(stock)
        if patched:
            tn.run("cp %s %s.orig" % (QT, QT))
            send_file(tn, mac_ip, patched, QT + ".new")
            tn.run("chmod 755 %s.new && mv %s.new %s" % (QT, QT, QT))
    if use_logo and not st["logo"]:
        print("  queueing the boot screen (an extra automatic restart)")
        send_file(tn, mac_ip, open(LOGO, "rb").read(), "/mnt/mtd/oem/bootLogo.jpg")
    if not st["keepmac"] and st["real_mac"].count(":") == 5:
        print("  making factory reset keep this controller's MAC (%s)" % st["real_mac"])
        tn.run("B=/mnt/mtd/param/mgc-backup; D=/mnt/mtd/param/default; mkdir -p $B; "
               "[ -f $B/default-config.xml.orig ] || cp $D/config.xml $B/default-config.xml.orig; "
               "sed 's#<mac>[^<]*</mac>#<mac>%s</mac>#' $D/config.xml > /tmp/dc.new && grep -q '<mac>%s</mac>' /tmp/dc.new && "
               "cp /tmp/dc.new $D/config.xml.new && mv $D/config.xml.new $D/config.xml; rm -f /tmp/dc.new" % (st["real_mac"], st["real_mac"]))
    tn.run("sync")
    if all(st[k] for k in ("lib", "osd", "qt_patched", "hook_loaded")) and not (use_logo and not st["logo"]):
        print("  only the web page changed - no restart needed")
        tn.close()
    else:
        print("  rebooting the controller ...")
        reboot_and_wait(tn, a.host)
    if use_logo and not st["logo"]:
        print("  waiting for the boot-screen restart ...")
        wait_back(a.host)

    tn = Telnet(a.host)
    st = check(tn, use_logo)
    print("\nAfter reinstall:")
    good = report(st, use_logo)
    tn.close()
    print("\nAll done." if good else "\nSomething is still not right; see above.")
    return 0 if good else 1


if __name__ == "__main__":
    sys.exit(main())
