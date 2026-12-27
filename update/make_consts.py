#!/usr/bin/env python3
"""Writes update/consts.h: the number tables of SHA-512 and Ed25519 (computed here, not typed), the public half of the update
key, and one signed test message. Needed again only for a new key: then install once from the Mac."""
import os, subprocess, sys, tempfile
KEY = os.path.expanduser(os.environ.get("PTZ_UPDATE_KEY", "~/.ptz-controller/update-key.pem"))
def icbrt(n):
    x = 1 << ((n.bit_length() + 2) // 3)
    while True:
        y = (2 * x + n // (x * x)) // 3
        if y >= x: return x
        x = y
def isqrt(n):
    import math; return math.isqrt(n)
pr = [p for p in range(2, 500) if all(p % q for q in range(2, int(p ** .5) + 1))][:80]
K = [icbrt(p << 192) & (2**64 - 1) for p in pr]
H = [isqrt(p << 128) & (2**64 - 1) for p in pr[:8]]
P = 2**255 - 19
inv = lambda a: pow(a, P - 2, P)
D = -121665 * inv(121666) % P
I = pow(2, (P - 1) // 4, P)
Y = 4 * inv(5) % P
xx = (Y * Y - 1) * inv(D * Y * Y + 1) % P
X = pow(xx, (P + 3) // 8, P)
if (X * X - xx) % P: X = X * I % P
if X & 1: X = P - X
L = 2**252 + 27742317777372353535851937790883648493
gf = lambda v: "{" + ",".join(hex(v >> (16 * i) & 0xffff) for i in range(16)) + "}"
by = lambda b: "{" + ",".join(str(x) for x in b) + "}"
pub = subprocess.run(["openssl", "pkey", "-in", KEY, "-pubout", "-outform", "DER"], check=True, capture_output=True).stdout[-32:]
msg = b"PTZ controller update self test"
with tempfile.TemporaryDirectory() as t:
    open(t + "/m", "wb").write(msg)
    sig = subprocess.run(["openssl", "pkeyutl", "-sign", "-rawin", "-inkey", KEY, "-in", t + "/m"], check=True, capture_output=True).stdout
assert len(pub) == 32 and len(sig) == 64
o = "/* made by update/make_consts.py */\n"
o += "static const u64 sha_k[80] = {" + ",".join("0x%016xULL" % k for k in K) + "};\n"
o += "static const u64 sha_h[8] = {" + ",".join("0x%016xULL" % k for k in H) + "};\n"
for n, v in (("ed_d", D), ("ed_d2", 2 * D % P), ("ed_x", X), ("ed_y", Y), ("ed_i", I)): o += "static const gf %s = %s;\n" % (n, gf(v))
o += "static const long long ed_l[32] = %s;\n" % by(L.to_bytes(32, "little"))
o += "static const unsigned char upd_key[32] = %s;   /* public: only checks, cannot sign */\n" % by(pub)
o += 'static const char upd_tmsg[] = "%s";\nstatic const unsigned char upd_tsig[64] = %s;\n' % (msg.decode(), by(sig))
open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "consts.h"), "w").write(o)
