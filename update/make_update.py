#!/usr/bin/env python3
"""Make the signed update file that the controller's web page installs (Settings > Software Update).

  python3 update/make_update.py "What is new" "Another line"     -> update/ptz-update-<version>.upd and update/latest.json

Raise BUILD and VERSION in ptzosd.c and build everything first. The page looks at latest.json on the main branch on GitHub, so
an update is offered to the controller only after both files are pushed. Signs with ~/.ptz-controller/update-key.pem: keep a
copy of that key somewhere safe and never put it in this folder."""
import glob, gzip, hashlib, io, json, os, re, subprocess, sys, tarfile, tempfile
HERE = os.path.dirname(os.path.abspath(__file__)); PROJ = os.path.dirname(HERE)
KEY = os.path.expanduser(os.environ.get("PTZ_UPDATE_KEY", "~/.ptz-controller/update-key.pem"))
FIRMWARE = "v0.1.9_240722"
SRC = os.path.join(PROJ, "controller-backup", "ptz-tracking-source")
FILES = [("ptzosd", "ptzosd", "ptzosd"), ("libptzkeys-qt.so.5", "libptzkeys-qt.so.5", "libptzkeys-qt.so.5"),
         ("mgc.cgi", "webui/mgc.cgi", "web/mgc.cgi"), ("index.html", "webui/mgc/index.html", "web/mgc/index.html"),
         ("logo.png", "webui/mgc/logo.png", "web/mgc/logo.png")]


def main():
    out = os.environ.get("PTZ_UPDATE_OUT", HERE)
    src = open(os.path.join(PROJ, "ptzosd.c")).read()
    build, version = (re.search(r'^#define %s "([0-9.]+)"' % n, src, re.M).group(1) for n in ("BUILD", "VERSION"))
    data = {}
    for name, a, b in FILES:
        data[name] = open(os.path.join(PROJ, a), "rb").read()
        if data[name] != open(os.path.join(SRC, b), "rb").read():
            sys.exit("%s and the installer's copy differ: copy it first." % a)
    if ("%s %s\n" % (build, version)).encode() not in data["ptzosd"]:
        sys.exit("ptzosd is not built from this ptzosd.c (version %s)." % version)
    subprocess.run(["dash", "-n", os.path.join(PROJ, "webui", "mgc.cgi")], check=True)
    data["sums"] = "".join("%s  %s\n" % (hashlib.md5(data[n]).hexdigest(), n) for n, _, _ in FILES).encode()
    data["info"] = ("%s %s %s\n" % (build, version, FIRMWARE)).encode()
    raw = io.BytesIO()
    with tarfile.open(fileobj=raw, mode="w", format=tarfile.USTAR_FORMAT) as t:
        for n in ["info", "sums"] + [f[0] for f in FILES]:
            i = tarfile.TarInfo(n); i.size = len(data[n]); i.mode = 0o755
            t.addfile(i, io.BytesIO(data[n]))
    tgz = gzip.compress(raw.getvalue(), 9, mtime=0)
    with tempfile.TemporaryDirectory() as d:
        open(d + "/m", "wb").write(tgz)
        sig = subprocess.run(["openssl", "pkeyutl", "-sign", "-rawin", "-inkey", KEY, "-in", d + "/m"], check=True, capture_output=True).stdout
    assert len(sig) == 64
    upd = b"PTZUPD1\n" + sig + tgz
    name = "ptz-update-%s.upd" % version
    for old in glob.glob(os.path.join(out, "ptz-update-*.upd")):
        os.remove(old)   # only the newest is offered; older ones stay in the git history
    open(os.path.join(out, name), "wb").write(upd)
    json.dump({"build": int(build), "version": version, "file": name, "size": len(upd), "notes": sys.argv[1:]}, open(os.path.join(out, "latest.json"), "w"), indent=1)
    print("%s: %d bytes, build %s" % (os.path.join(out, name), len(upd), build))


if __name__ == "__main__":
    main()
