#!/usr/bin/env python3
"""
Build an add-on upgrade file (.csf) for the YCS-31DP / S3 controller, firmware v0.1.9_240722,
that installs the MGC Studio – PTZ Controller changes through the controller's own
"Upgrade" page (http://<controller>/factory.html -> Upgrade).

How the controller installs a .csf (worked out from the `keyboard` program and bin/start.sh):
  1. Upload goes to /tmp/upload/<name>.csf (RAM).
  2. keyboard checks: bytes 0-3 "updf", 4-7 "upda", a file  model\\model  containing "S3",
     and file\\version\\version.xml with <version>vX.Y.Z_...</version> no older than v0.1.6.
     There is no checksum.
  3. Every file is written to /mnt/mtd/oem/update/<dir>/<name>, chmod 755 -R, then
     update/upgradeStatus = "success", and the controller reboots.
  4. At boot, start.sh copies  update/file/* -> /mnt/mtd/oem/,  update/param/* -> /mnt/mtd/param/,
     update/html -> /mnt/mtd/oem/web/html, then deletes update/.  Files are only added or
     overwritten, never removed.  Kernel, root filesystem and boot loader are never touched.

File layout (little-endian):
  0x000  "updfupdac00000000" + zero padding         (copied from the vendor file)
  0x028  u32 number of folders (max 20)
  0x02c  20 x 32-byte folder names, e.g. "file\\bin\\"   (folder 0 is "", as in the vendor file)
  0x2ac  u32 number of files (max 512)
  0x2b0  512 x 44-byte records: u32 folder index, name[32], u32 offset, u32 size
  0x5ab0 file data, back to back; offsets are from the start of the file

This script needs the manufacturer's files from the project folder. Without them, use
controller-backup/ptz-tracking-source/make_firmware.py, which reads them from your own controller.

Usage:  python3 build_csf.py            -> writes S3_v0.1.9_240722_MGC.csf next to this script
        python3 build_csf.py --check X  -> lists and checks any .csf (also the vendor one)
"""
import hashlib
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
PROJ = os.path.dirname(HERE)
BACKUP = os.path.join(PROJ, "controller-backup")
SRC = os.path.join(BACKUP, "ptz-tracking-source")

HEADER = b"updfupdac00000000"
DIR_MAX, FILE_MAX, DATA_START = 20, 512, 0x5AB0
MIN_VERSION = (0, 1, 6)

# (folder in the package, name, source path).  Folder "file\\" lands in /mnt/mtd/oem/,
# "html\\" in /mnt/mtd/oem/web/html/.
FILES = [
    ("file\\bin\\", "qt", os.path.join(SRC, "qt-ptz")),                         # screen program, loads the button hook
    ("file\\bin\\", "qt.orig", os.path.join(PROJ, "reference", "qt-original-v0.1.9.bin")),  # untouched original, for undo
    ("file\\bin\\", "ptzosd", os.path.join(PROJ, "ptzosd")),                    # badges, dot, cameras, settings
    ("file\\lib\\", "libptzkeys-qt.so.5", os.path.join(PROJ, "libptzkeys-qt.so.5")),  # F1/F2/M1/M2 hook
    ("file\\version\\", "version.xml", os.path.join(HERE, "files", "version.xml")),
    ("file\\", "bootLogo.jpg", os.path.join(BACKUP, "boot-screen", "bootLogo.jpg")),   # written by write_jpg at boot
    ("html\\", "index.html", os.path.join(PROJ, "webui", "mgc", "index.html")),     # home page = status page
    ("html\\", "factory.html", os.path.join(HERE, "files", "factory.html")),        # vendor home page, kept
    ("html\\cgi-bin\\", "mgc.cgi", os.path.join(PROJ, "webui", "mgc.cgi")),
    ("html\\mgc\\", "index.html", os.path.join(PROJ, "webui", "mgc", "index.html")),
    ("html\\mgc\\", "logo.png", os.path.join(SRC, "web", "mgc", "logo.png")),
    ("model\\", "model", None),                                                     # "S3"
]
# The qt in this package is v0.1.9's (with one library name changed); only install on v0.1.9_240722.
QT_ORIG_MD5 = "48d2fbdb25d7c0e104933115fd38b604"
QT_PTZ_MD5 = "555b9c94c5b4a226b5dc8af3e00ba3d9"


def md5(b):
    return hashlib.md5(b).hexdigest()


def pack(items):
    """items: (folder, name, bytes) in order -> the .csf as bytes. Also used by make_firmware.py."""
    dirs = [""]
    entries = []
    for folder, name, data in items:
        assert len(name) < 32 and len(folder) < 32, name
        if folder not in dirs:
            dirs.append(folder)
        entries.append((dirs.index(folder), name, data))
    assert len(dirs) <= DIR_MAX and len(entries) <= FILE_MAX

    data_by = {(dirs[d], n): b for d, n, b in entries}
    assert md5(data_by[("file\\bin\\", "qt")]) == QT_PTZ_MD5, "qt is not the patched v0.1.9 qt"
    assert md5(data_by[("file\\bin\\", "qt.orig")]) == QT_ORIG_MD5, "qt.orig is not the original v0.1.9 qt"

    hdr = bytearray(DATA_START)
    hdr[0:len(HEADER)] = HEADER
    struct.pack_into("<I", hdr, 0x28, len(dirs))
    for i, d in enumerate(dirs):
        hdr[0x2C + 32 * i:0x2C + 32 * i + len(d)] = d.encode()
    struct.pack_into("<I", hdr, 0x2AC, len(entries))
    off = DATA_START
    body = bytearray()
    for i, (d, n, b) in enumerate(entries):
        o = 0x2B0 + 44 * i
        struct.pack_into("<I", hdr, o, d)
        hdr[o + 4:o + 4 + len(n)] = n.encode()
        struct.pack_into("<II", hdr, o + 36, off, len(b))
        body += b
        off += len(b)
    return bytes(hdr) + bytes(body)


def build(out):
    blob = pack([(folder, name, b"S3" if path is None else open(path, "rb").read()) for folder, name, path in FILES])
    open(out, "wb").write(blob)
    return blob


def check(path):
    """Parse a .csf the way the controller does and list it. Returns True if the controller would accept it."""
    d = open(path, "rb").read()
    ok = True
    def bad(msg):
        nonlocal ok
        ok = False
        print("  PROBLEM:", msg)
    if d[0:4] != b"updf": bad("file flag is not 'updf'")
    if d[4:8] != b"upda": bad("sub flag is not 'upda'")
    nd = struct.unpack_from("<I", d, 0x28)[0]
    nf = struct.unpack_from("<I", d, 0x2AC)[0]
    if nd > DIR_MAX: bad("too many folders: %d" % nd)
    if nf > FILE_MAX: bad("too many files: %d" % nf)
    dirs = [d[0x2C + 32 * i:0x2C + 32 * i + 32].split(b"\0")[0].decode() for i in range(min(nd, DIR_MAX))]
    files = {}
    end = DATA_START
    print("  %-22s %-24s %9s  %s" % ("folder", "name", "bytes", "md5"))
    for i in range(min(nf, FILE_MAX)):
        o = 0x2B0 + 44 * i
        di = struct.unpack_from("<I", d, o)[0]
        name = d[o + 4:o + 36].split(b"\0")[0].decode()
        off, size = struct.unpack_from("<II", d, o + 36)
        if di >= len(dirs): bad("%s: folder index %d out of range" % (name, di)); continue
        if off < DATA_START or off + size > len(d): bad("%s: data outside the file" % name); continue
        b = d[off:off + size]
        files[(dirs[di], name)] = b
        end = max(end, off + size)
        print("  %-22s %-24s %9d  %s" % (dirs[di], name, size, md5(b)))
    if end != len(d): bad("%d stray bytes at the end" % (len(d) - end))
    m = files.get(("model\\", "model"))
    if m is None: bad("no model\\model file")
    elif m.split(b"\0")[0] != b"S3": bad("model is %r, not S3" % m)
    v = files.get(("file\\version\\", "version.xml"))
    if v is None: bad("no file\\version\\version.xml")
    else:
        t = v.decode("utf8", "replace")
        try:
            s = t.split("<version>")[1].split("</version>")[0]
            x, y, z = (int(p) for p in s[1:].split("_")[0].split("."))
            if (x, y, z) < MIN_VERSION: bad("version %s older than v0.1.6" % s)
            print("  version", s)
        except Exception:
            bad("version.xml has no <version>vX.Y.Z_...</version>")
    print("  %d folders, %d files, %d bytes -> %s" % (nd, nf, len(d), "controller would accept it" if ok else "would be REFUSED"))
    return ok


if __name__ == "__main__":
    if len(sys.argv) > 2 and sys.argv[1] == "--check":
        sys.exit(0 if check(sys.argv[2]) else 1)
    out = os.path.join(HERE, "S3_v0.1.9_240722_MGC.csf")
    blob = build(out)
    print("wrote", out, len(blob), "bytes, md5", md5(blob))
    sys.exit(0 if check(out) else 1)
