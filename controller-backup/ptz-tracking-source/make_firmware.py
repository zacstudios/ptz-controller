#!/usr/bin/env python3
"""
Make a firmware upgrade file (.csf) with the add-ons, for the controller's own Upgrade page.

The manufacturer's files are not supplied: this reads them from YOUR controller (it only reads,
nothing on the controller is changed), adds the add-ons and writes the .csf on this computer.

Usage (from this folder):
  python3 make_firmware.py --host 1.2.3.4            (default: ../controller-address.txt)
  python3 make_firmware.py --out FOLDER              where to write it (default: the folder above)
  python3 make_firmware.py --boot-screen my.jpg      also replace the start-up picture
                                                     (800x600 baseline JPEG, under 128 KB)

Only for the YCS-31DP (S3) on firmware v0.1.9_240722. Every file read is checked against the known
v0.1.9_240722 one; anything different stops the tool.
The .csf holds the manufacturer's software: keep it for your own controllers, don't share it.
Needs: Python 3 and the controller's telnet (root), on the same network.
"""
import argparse, os, struct, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(HERE, "..", "..", "firmware")]   # release package / project folder
sys.dont_write_bytecode = True
import build_csf, reinstall
from reinstall import md5

NAME = "S3_v0.1.9_240722_MGC.csf"   # no spaces: the Upgrade page fails on them
OEM = "/mnt/mtd/oem/"
FACTORY_MD5 = "6e56e2148c6d53c918101ca0e3601cd5"
VERSION_MD5 = "629e9a4678c2aa10567ce18453682f49"
# what is needed: (md5, places to look). The second place is where the add-ons keep the original.
WANTED = {
    "qt": (build_csf.QT_ORIG_MD5, [OEM + "bin/qt", OEM + "bin/qt.orig"]),
    "factory": (FACTORY_MD5, [OEM + "web/html/index.html", OEM + "web/html/factory.html", OEM + "web/html/index.html.orig"]),
    "version": (VERSION_MD5, [OEM + "version/version.xml"]),
}
LABEL = {"qt": "original screen program", "factory": "original web page", "version": "version file"}


def boot_picture(path):
    """The boot loader shows only a baseline JPEG that fits its 128 KB area."""
    d = open(path, "rb").read()
    size, i = None, 2
    while d[:2] == b"\xff\xd8" and i + 9 < len(d) and d[i] == 0xFF:
        kind, n = d[i + 1], struct.unpack(">H", d[i + 2:i + 4])[0]
        if 0xC0 <= kind <= 0xCF and kind not in (0xC4, 0xC8, 0xCC):
            h, w = struct.unpack(">HH", d[i + 5:i + 9])
            size = (w, h) if kind == 0xC0 else None
            break
        i += 2 + n
    if size != (800, 600) or len(d) >= 128 * 1024:
        sys.exit("The start-up picture must be an 800x600 baseline JPEG under 128 KB.")
    return d


def main():
    ap = argparse.ArgumentParser()
    addr = os.path.join(HERE, "..", "controller-address.txt")
    known = open(addr).read().strip() if os.path.exists(addr) else ""
    ap.add_argument("--host", default=known or None, required=not known)
    ap.add_argument("--out", default=os.path.join(HERE, ".."))
    ap.add_argument("--boot-screen")
    a = ap.parse_args()
    picture = boot_picture(a.boot_screen) if a.boot_screen else None

    print("Reading the original files from the controller (nothing on it is changed) ...")
    try:
        tn = reinstall.Telnet(a.host)
    except OSError as e:
        sys.exit("Could not reach the controller at %s (%s). Check the address and the network." % (a.host, e))
    version = tn.run("sed -n 's:.*<version>\\(.*\\)</version>.*:\\1:p' %sversion/version.xml" % OEM)
    if version != reinstall.TESTED_VERSION:
        tn.close()
        sys.exit("This controller runs firmware %s; the add-ons are only for %s. No file was made."
                 % (version or "(unknown)", reinstall.TESTED_VERSION))
    got, found = {}, {}
    for key, (want, places) in WANTED.items():
        for remote in places:
            if (tn.run("md5sum %s 2>/dev/null" % remote).split() or [""])[0] == want:
                got[key] = reinstall.fetch_file(tn, reinstall.my_ip_towards(a.host), remote)
                found[key] = remote
                break
        if key not in got or md5(got[key]) != want:
            tn.close()
            sys.exit("The %s on this controller is not the known v0.1.9_240722 one. No file was made." % LABEL[key])
        print("  %-26s ok" % LABEL[key])
    tn.close()

    ours = lambda *p: open(os.path.join(HERE, *p), "rb").read()
    page = ours("web", "mgc", "index.html")
    items = [("file\\bin\\", "qt", reinstall.patch_qt(got["qt"])),
             ("file\\bin\\", "qt.orig", got["qt"]),
             ("file\\bin\\", "ptzosd", ours("ptzosd")),
             ("file\\lib\\", "libptzkeys-qt.so.5", ours("libptzkeys-qt.so.5")),
             ("file\\version\\", "version.xml", got["version"])]
    if picture:
        items.append(("file\\", "bootLogo.jpg", picture))
    items += [("html\\", "index.html", page),
              ("html\\", "factory.html", got["factory"]),
              ("html\\cgi-bin\\", "mgc.cgi", ours("web", "mgc.cgi")),
              ("html\\mgc\\", "index.html", page),
              ("html\\mgc\\", "logo.png", ours("web", "mgc", "logo.png")),
              ("model\\", "model", b"S3")]
    out = os.path.abspath(os.path.join(a.out, NAME))
    with open(out + ".part", "wb") as f:
        f.write(build_csf.pack(items))
    print("\nChecking the file the way the controller does ...")
    if not build_csf.check(out + ".part"):
        os.remove(out + ".part")
        sys.exit("The file did not pass the check and was removed.")
    os.replace(out + ".part", out)
    print("\nMade: %s\n" % out)
    upgrade = "" if found["factory"].endswith("/index.html") else "factory.html"   # where the original page is now
    print("To load it: open http://%s/%s, choose Upgrade and pick this file." % (a.host, upgrade))
    print("Keep its name exactly as it is, and keep the power on while the controller restarts (1-2 minutes).")
    print("It holds the manufacturer's software: keep it for your own controllers, don't share it.")


if __name__ == "__main__":
    main()
