/* Signature check of an update file: Ed25519 (RFC 8032) with SHA-512, after the public domain TweetNaCl. Check only; the
 * signing key never leaves the Mac (~/.ptz-controller/update-key.pem). The file is read twice in pieces, never kept whole. */
typedef unsigned long long u64;
typedef long long i64;
typedef i64 gf[16];
#include "consts.h"

typedef struct { u64 h[8]; unsigned char b[128]; u32 n, total; } sha5;
#define RR(x, c) (((x) >> (c)) | ((x) << (64 - (c))))
static void sha_block(u64 *h, const unsigned char *p)
{
    u64 w[80], a[8], t1, t2; int i, j;
    for (i = 0; i < 16; i++) { u32 hi = 0, lo = 0; for (j = 0; j < 4; j++) { hi = hi << 8 | p[i * 8 + j]; lo = lo << 8 | p[i * 8 + 4 + j]; } w[i] = (u64)hi << 32 | lo; }
    for (; i < 80; i++) w[i] = (RR(w[i - 2], 19) ^ RR(w[i - 2], 61) ^ (w[i - 2] >> 6)) + w[i - 7] + (RR(w[i - 15], 1) ^ RR(w[i - 15], 8) ^ (w[i - 15] >> 7)) + w[i - 16];
    for (i = 0; i < 8; i++) a[i] = h[i];
    for (i = 0; i < 80; i++) {
        t1 = a[7] + (RR(a[4], 14) ^ RR(a[4], 18) ^ RR(a[4], 41)) + ((a[4] & a[5]) ^ (~a[4] & a[6])) + sha_k[i] + w[i];
        t2 = (RR(a[0], 28) ^ RR(a[0], 34) ^ RR(a[0], 39)) + ((a[0] & a[1]) ^ (a[0] & a[2]) ^ (a[1] & a[2]));
        for (j = 7; j; j--) a[j] = a[j - 1];
        a[4] += t1; a[0] = t1 + t2;
    }
    for (i = 0; i < 8; i++) h[i] += a[i];
}
static void sha_start(sha5 *s) { int i; for (i = 0; i < 8; i++) s->h[i] = sha_h[i]; s->n = s->total = 0; }
static void sha_add(sha5 *s, const unsigned char *p, u32 n)
{
    s->total += n;
    while (n--) { s->b[s->n++] = *p++; if (s->n == 128) { sha_block(s->h, s->b); s->n = 0; } }
}
static void sha_end(sha5 *s, unsigned char *o)
{
    u64 bits = (u64)s->total << 3; int i, j;
    s->b[s->n++] = 0x80;
    if (s->n > 112) { while (s->n < 128) s->b[s->n++] = 0; sha_block(s->h, s->b); s->n = 0; }
    while (s->n < 120) s->b[s->n++] = 0;
    for (i = 7; i >= 0; i--) { s->b[120 + i] = (unsigned char)bits; bits >>= 8; }
    sha_block(s->h, s->b);
    for (i = 0; i < 8; i++) for (j = 7; j >= 0; j--) { o[i * 8 + j] = (unsigned char)s->h[i]; s->h[i] >>= 8; }
}

static void gset(gf r, const gf a) { int i; for (i = 0; i < 16; i++) r[i] = a[i]; }
static void gnum(gf r, int v) { int i; for (i = 1; i < 16; i++) r[i] = 0; r[0] = v; }
static void gcar(gf o) { int i; i64 c; for (i = 0; i < 16; i++) { o[i] += 1LL << 16; c = o[i] >> 16; o[i < 15 ? i + 1 : 0] += c - 1 + (i == 15 ? 37 * (c - 1) : 0); o[i] -= c * 65536; } }
static void gsel(gf p, gf q, int b) { i64 t, c = ~((i64)b - 1); int i; for (i = 0; i < 16; i++) { t = c & (p[i] ^ q[i]); p[i] ^= t; q[i] ^= t; } }
static void gpack(unsigned char *o, const gf n)
{
    int i, j, b; gf m, t;
    gset(t, n); gcar(t); gcar(t); gcar(t);
    for (j = 0; j < 2; j++) {
        m[0] = t[0] - 0xffed;
        for (i = 1; i < 15; i++) { m[i] = t[i] - 0xffff - ((m[i - 1] >> 16) & 1); m[i - 1] &= 0xffff; }
        m[15] = t[15] - 0x7fff - ((m[14] >> 16) & 1);
        b = (int)((m[15] >> 16) & 1); m[14] &= 0xffff;
        gsel(t, m, 1 - b);
    }
    for (i = 0; i < 16; i++) { o[2 * i] = (unsigned char)t[i]; o[2 * i + 1] = (unsigned char)(t[i] >> 8); }
}
static int gdiff(const gf a, const gf b) { unsigned char c[32], d[32]; int i, x = 0; gpack(c, a); gpack(d, b); for (i = 0; i < 32; i++) x |= c[i] ^ d[i]; return x; }
static void gplus(gf o, const gf a, const gf b) { int i; for (i = 0; i < 16; i++) o[i] = a[i] + b[i]; }
static void gsub(gf o, const gf a, const gf b) { int i; for (i = 0; i < 16; i++) o[i] = a[i] - b[i]; }
static void gmul(gf o, const gf a, const gf b)
{
    i64 t[31]; int i, j;
    for (i = 0; i < 31; i++) t[i] = 0;
    for (i = 0; i < 16; i++) for (j = 0; j < 16; j++) t[i + j] += a[i] * b[j];
    for (i = 0; i < 15; i++) t[i] += 38 * t[i + 16];
    for (i = 0; i < 16; i++) o[i] = t[i];
    gcar(o); gcar(o);
}
static void gpow(gf o, const gf i, int inv)   /* inv: i^(p-2), else i^((p-5)/8) */
{
    gf c; int a; gset(c, i);
    for (a = inv ? 253 : 250; a >= 0; a--) { gmul(c, c, c); if (inv ? (a != 2 && a != 4) : a != 1) gmul(c, c, i); }
    gset(o, c);
}
static void ed_add(gf *p, gf *q)
{
    gf a, b, c, d, t, e, f, g, h;
    gsub(a, p[1], p[0]); gsub(t, q[1], q[0]); gmul(a, a, t);
    gplus(b, p[0], p[1]); gplus(t, q[0], q[1]); gmul(b, b, t);
    gmul(c, p[3], q[3]); gmul(c, c, ed_d2);
    gmul(d, p[2], q[2]); gplus(d, d, d);
    gsub(e, b, a); gsub(f, d, c); gplus(g, d, c); gplus(h, b, a);
    gmul(p[0], e, f); gmul(p[1], h, g); gmul(p[2], g, f); gmul(p[3], e, h);
}
static void ed_mult(gf *p, gf *q, const unsigned char *s)
{
    int i, k;
    gnum(p[0], 0); gnum(p[1], 1); gnum(p[2], 1); gnum(p[3], 0);
    for (i = 255; i >= 0; i--) {
        int b = (s[i >> 3] >> (i & 7)) & 1;
        for (k = 0; k < 4; k++) gsel(p[k], q[k], b);
        ed_add(q, p); ed_add(p, p);
        for (k = 0; k < 4; k++) gsel(p[k], q[k], b);
    }
}
static int ed_unpackneg(gf *r, const unsigned char *p)
{
    gf t, chk, num, den, d2, d4, d6, z; unsigned char pk[32]; int i;
    gnum(r[2], 1); gnum(z, 0);
    for (i = 0; i < 16; i++) r[1][i] = p[2 * i] + ((i64)p[2 * i + 1] << 8);
    r[1][15] &= 0x7fff;
    gmul(num, r[1], r[1]); gmul(den, num, ed_d); gsub(num, num, r[2]); gplus(den, r[2], den);
    gmul(d2, den, den); gmul(d4, d2, d2); gmul(d6, d4, d2); gmul(t, d6, num); gmul(t, t, den);
    gpow(t, t, 0);
    gmul(t, t, num); gmul(t, t, den); gmul(t, t, den); gmul(r[0], t, den);
    gmul(chk, r[0], r[0]); gmul(chk, chk, den);
    if (gdiff(chk, num)) gmul(r[0], r[0], ed_i);
    gmul(chk, r[0], r[0]); gmul(chk, chk, den);
    if (gdiff(chk, num)) return -1;
    gpack(pk, r[0]);
    if ((pk[0] & 1) == (p[31] >> 7)) gsub(r[0], z, r[0]);
    gmul(r[3], r[0], r[1]);
    return 0;
}
static void ed_reduce(unsigned char *r)   /* 64 bytes modulo the group order, to 32 */
{
    i64 x[64], c; int i, j;
    for (i = 0; i < 64; i++) x[i] = r[i];
    for (i = 63; i >= 32; i--) {
        c = 0;
        for (j = i - 32; j < i - 12; j++) { x[j] += c - 16 * x[i] * ed_l[j - (i - 32)]; c = (x[j] + 128) >> 8; x[j] -= c * 256; }
        x[j] += c; x[i] = 0;
    }
    c = 0;
    for (j = 0; j < 32; j++) { x[j] += c - (x[31] >> 4) * ed_l[j]; c = x[j] >> 8; x[j] &= 255; }
    for (j = 0; j < 32; j++) x[j] -= c * ed_l[j];
    for (i = 0; i < 32; i++) { x[i + 1] += x[i] >> 8; r[i] = (unsigned char)(x[i] & 255); }
}
/* h: SHA-512 of R (first half of sig), the key and the message. 0 = signed with our key */
static int ed_check(const unsigned char *sig, unsigned char *h)
{
    static gf p[4], q[4], b[4]; unsigned char t[32]; int i, x = 0;
    for (i = 31; i >= 0 && sig[32 + i] == ed_l[i]; i--) ;
    if (i < 0 || sig[32 + i] > ed_l[i]) return -1;   /* only the one proper form of a signature */
    if (ed_unpackneg(q, upd_key)) return -1;
    ed_reduce(h);
    ed_mult(p, q, h);
    gset(b[0], ed_x); gset(b[1], ed_y); gnum(b[2], 1); gmul(b[3], ed_x, ed_y);
    ed_mult(q, b, sig + 32);
    ed_add(p, q);
    { gf zi, tx, ty; unsigned char px[32]; gpow(zi, p[2], 1); gmul(tx, p[0], zi); gmul(ty, p[1], zi); gpack(t, ty); gpack(px, tx); t[31] ^= (unsigned char)((px[0] & 1) << 7); }
    for (i = 0; i < 32; i++) x |= t[i] ^ sig[i];
    return x ? -1 : 0;
}
#define UPD_MAGIC "PTZUPD1\n"   /* file: this, 64 bytes signature, then the signed .tgz */
static unsigned char upd_buf[16384];
static long upd_read(long f, unsigned char *b, long n) { long k = 0, r; while (k < n && (r = sys(SYS_read, f, (long)(b + k), n - k, 0, 0, 0)) > 0) k += r; return k; }
static int upd_check(const char *in, const char *dst)   /* 0 = genuine, and the .tgz is in dst */
{
    unsigned char hd[72], h[64]; static sha5 s; long f, o, n; int i, rc = 1;
    if ((f = sys(SYS_open, (long)in, 0, 0, 0, 0, 0)) < 0) return 1;
    if (upd_read(f, hd, 72) == 72) {
        for (i = 0; i < 8 && hd[i] == (unsigned char)UPD_MAGIC[i]; i++) ;
        if (i == 8) {
            o = sys(SYS_open, (long)dst, 01 | 0100 | 01000, 0600, 0, 0, 0);
            if (o >= 0) {
                sha_start(&s); sha_add(&s, hd + 8, 32); sha_add(&s, upd_key, 32); rc = 0;
                while ((n = upd_read(f, upd_buf, sizeof(upd_buf))) > 0) { sha_add(&s, upd_buf, (u32)n); if (sys(SYS_write, o, (long)upd_buf, n, 0, 0, 0) != n) { rc = 3; break; } }
                sys(SYS_close, o, 0, 0, 0, 0, 0);
                sha_end(&s, h);
                if (!rc && ed_check(hd + 8, h)) rc = 2;
                if (rc) sys(SYS_unlink, (long)dst, 0, 0, 0, 0, 0);
            }
        }
    }
    sys(SYS_close, f, 0, 0, 0, 0, 0);
    return rc;
}
static int upd_selftest(void)   /* a good signature passes, a changed message does not */
{
    unsigned char h[64]; static sha5 s; int k, ok = 0;
    for (k = 0; k < 2; k++) {
        sha_start(&s); sha_add(&s, upd_tsig, 32); sha_add(&s, upd_key, 32);
        sha_add(&s, (const unsigned char *)upd_tmsg, (u32)sizeof(upd_tmsg) - 1 - (u32)k); sha_end(&s, h);
        if ((ed_check(upd_tsig, h) == 0) == !k) ok++;
    }
    return ok == 2 ? 0 : 1;
}
