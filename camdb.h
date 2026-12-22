/* camdb.h - edit the controller's camera list (/mnt/mtd/param/config/devices.db).
 *
 * The file is a small SQLite database written by the controller program (keyboard):
 *   CREATE TABLE DEVICES (ID INTEGER PRIMARY KEY, IP CHAR(16), PORT INTEGER,
 *                         USERNAME CHAR(32), PASSWORD CHAR(32), TYPE INTEGER)
 * with no indexes. The whole table lives in one leaf page. This code only ever rewrites that
 * one page (rows sorted by ID, packed from the end, rest zeroed) and bumps the file change
 * counter so SQLite readers drop any cached copy. Anything it does not recognise (other
 * layout, table too big for one page, hot journal) makes it refuse instead of guessing.
 *
 * Pure functions on a memory buffer: no system calls, no libc, no division, so the same
 * code runs in the freestanding ptzosd and in the test harness on the Mac.
 */
#ifndef CAMDB_H
#define CAMDB_H

typedef unsigned int cu32;

#define CAM_MAX 32
#define CAM_TXT 32            /* USERNAME/PASSWORD CHAR(32): up to 31 chars here */

struct cam {
    cu32 id, port, type;
    char ip[16], user[CAM_TXT], pass[CAM_TXT];
};

struct camdb {
    unsigned char *db;        /* whole file */
    cu32 len, pgsz, root;     /* root = DEVICES leaf page number */
    int n;
    struct cam c[CAM_MAX];
};

static cu32 cd_be16(const unsigned char *p) { return ((cu32)p[0] << 8) | p[1]; }
static cu32 cd_be32(const unsigned char *p) { return ((cu32)p[0] << 24) | ((cu32)p[1] << 16) | ((cu32)p[2] << 8) | p[3]; }
static void cd_put16(unsigned char *p, cu32 v) { p[0] = (unsigned char)(v >> 8); p[1] = (unsigned char)v; }
static void cd_put32(unsigned char *p, cu32 v) { p[0] = (unsigned char)(v >> 24); p[1] = (unsigned char)(v >> 16); p[2] = (unsigned char)(v >> 8); p[3] = (unsigned char)v; }

static cu32 cd_varint(const unsigned char *p, cu32 *v)
{
    cu32 i, x = 0;
    for (i = 0; i < 8; i++) { x = (x << 7) | (p[i] & 0x7f); if (!(p[i] & 0x80)) { *v = x; return i + 1; } }
    *v = (x << 8) | p[8];
    return 9;
}
/* varint for values < 2^28 (all we write) */
static cu32 cd_putvarint(unsigned char *p, cu32 v)
{
    unsigned char t[5];
    cu32 n = 0, i;
    do { t[n++] = (unsigned char)(v & 0x7f); v >>= 7; } while (v && n < 5);
    for (i = 0; i < n; i++) p[i] = (unsigned char)(t[n - 1 - i] | (i + 1 < n ? 0x80 : 0));
    return n;
}
static cu32 cd_collen(cu32 t)
{
    static const unsigned char isz[10] = { 0, 1, 2, 3, 4, 6, 8, 8, 0, 0 };
    if (t < 10) return isz[t];
    if (t >= 12) return (t - 12) >> 1;
    return 0xffffffff;        /* 10, 11 reserved */
}
static cu32 cd_colint(const unsigned char *p, cu32 t)
{
    cu32 i, n = cd_collen(t), v = 0;
    if (t == 8) return 0;
    if (t == 9) return 1;
    if (t > 6) return 0;
    for (i = 0; i < n; i++) v = (v << 8) | p[i];
    return v;
}
static int cd_slen(const char *s) { int n = 0; while (s[n]) n++; return n; }
static int cd_eq(const unsigned char *a, const char *b, cu32 n) { cu32 i; for (i = 0; i < n; i++) if (a[i] != (unsigned char)b[i]) return 0; return b[n] == 0; }
static void cd_copy(char *d, const char *s, int max) { int i; for (i = 0; s[i] && i < max - 1; i++) d[i] = s[i]; d[i] = 0; }

/* Parse a record into up to 8 columns; returns column count or -1. */
static int cd_record(const unsigned char *rec, cu32 len, cu32 *t, const unsigned char **col)
{
    cu32 h, hl, off;
    int nc = 0, i;
    h = cd_varint(rec, &hl);
    if (hl > len) return -1;
    while (h < hl && nc < 8) { h += cd_varint(rec + h, &t[nc]); nc++; }
    off = hl;
    for (i = 0; i < nc; i++) {
        cu32 l = cd_collen(t[i]);
        if (l == 0xffffffff || off + l > len) return -1;
        col[i] = rec + off; off += l;
    }
    return nc;
}

/* Load: find DEVICES in sqlite_master (page 1 must be a leaf) and read its rows (one leaf page).
 * Returns 0 or a negative error. */
static int camdb_load(struct camdb *d)
{
    unsigned char *p1, *pg;
    cu32 i, ncell;
    if (d->len < 512 || !cd_eq(d->db, "SQLite format 3", 15)) return -1;
    d->pgsz = cd_be16(d->db + 16);
    if (d->pgsz < 512 || d->pgsz > 32768 || (d->pgsz & (d->pgsz - 1))) return -2;
    if (d->db[20] != 0) return -3;                        /* reserved bytes per page */
    if (d->db[18] != 1 || d->db[19] != 1) return -4;      /* legacy (rollback journal) format only */
    p1 = d->db + 100;
    if (p1[0] != 0x0d) return -5;
    d->root = 0;
    ncell = cd_be16(p1 + 3);
    for (i = 0; i < ncell; i++) {
        cu32 off = cd_be16(p1 + 8 + 2 * i), plen, rowid, t[8];
        const unsigned char *col[8];
        int nc;
        if (off >= d->pgsz) return -6;
        off += cd_varint(d->db + off, &plen);
        off += cd_varint(d->db + off, &rowid);
        if (off + plen > d->pgsz) return -6;
        nc = cd_record(d->db + off, plen, t, col);
        if (nc >= 5 && t[0] >= 13 && cd_eq(col[0], "table", cd_collen(t[0]))
            && t[1] >= 13 && cd_eq(col[1], "DEVICES", cd_collen(t[1])) && t[3] >= 1 && t[3] <= 6) {
            d->root = cd_colint(col[3], t[3]);
        } else if (nc >= 5 && t[0] >= 13 && cd_eq(col[0], "index", cd_collen(t[0]))
                   && t[2] >= 13 && cd_eq(col[2], "DEVICES", cd_collen(t[2]))) {
            return -7;                                     /* an index we would have to maintain */
        }
    }
    if (d->root < 2 || d->root * d->pgsz > d->len) return -8;
    pg = d->db + (d->root - 1) * d->pgsz;
    if (pg[0] != 0x0d) return -9;                          /* table grew past one page */
    ncell = cd_be16(pg + 3);
    if (ncell > CAM_MAX) return -10;
    d->n = 0;
    for (i = 0; i < ncell; i++) {
        cu32 off = cd_be16(pg + 8 + 2 * i), plen, rowid, t[8], l;
        const unsigned char *col[8];
        struct cam *c = &d->c[d->n];
        int nc;
        if (off >= d->pgsz) return -11;
        off += cd_varint(pg + off, &plen);
        off += cd_varint(pg + off, &rowid);
        if (off + plen > d->pgsz) return -11;
        nc = cd_record(pg + off, plen, t, col);
        if (nc != 6 || t[0] != 0 || t[1] < 13 || !(t[1] & 1) || t[3] < 13 || !(t[3] & 1)
            || t[4] < 13 || !(t[4] & 1) || t[2] > 9 || t[5] > 9) return -12;
        c->id = rowid;
        l = cd_collen(t[1]); if (l > 15) return -13;
        { cu32 k; for (k = 0; k < l; k++) c->ip[k] = (char)col[1][k]; c->ip[l] = 0; }
        c->port = cd_colint(col[2], t[2]);
        l = cd_collen(t[3]); if (l > CAM_TXT - 1) return -13;
        { cu32 k; for (k = 0; k < l; k++) c->user[k] = (char)col[3][k]; c->user[l] = 0; }
        l = cd_collen(t[4]); if (l > CAM_TXT - 1) return -13;
        { cu32 k; for (k = 0; k < l; k++) c->pass[k] = (char)col[4][k]; c->pass[l] = 0; }
        c->type = cd_colint(col[5], t[5]);
        d->n++;
    }
    return 0;
}

/* serial type + size for a small non-negative integer, as SQLite itself chooses */
static cu32 cd_inttype(cu32 v, cu32 *sz)
{
    if (v == 0) { *sz = 0; return 8; }
    if (v == 1) { *sz = 0; return 9; }
    if (v < 0x80) { *sz = 1; return 1; }
    if (v < 0x8000) { *sz = 2; return 2; }
    if (v < 0x800000) { *sz = 3; return 3; }
    *sz = 4; return 4;
}
static void cd_putint(unsigned char *p, cu32 v, cu32 sz) { cu32 i; for (i = 0; i < sz; i++) p[i] = (unsigned char)(v >> (8 * (sz - 1 - i))); }

/* Rewrite the DEVICES page from d->c (sorted by id here). Returns 0 or negative (does not fit). */
static int camdb_store(struct camdb *d)
{
    unsigned char *pg = d->db + (d->root - 1) * d->pgsz;
    unsigned char cell[160];
    cu32 top = d->pgsz, ptr = 8, i, j;
    struct cam tmp;
    /* sort by id (insertion sort) */
    for (i = 1; i < (cu32)d->n; i++)
        for (j = i; j > 0 && d->c[j - 1].id > d->c[j].id; j--) { tmp = d->c[j]; d->c[j] = d->c[j - 1]; d->c[j - 1] = tmp; }
    for (i = 1; i < (cu32)d->n; i++) if (d->c[i].id == d->c[i - 1].id) return -20;
    if (8 + 2 * (cu32)d->n > d->pgsz) return -21;
    {   /* build into a scratch copy so a failure leaves the page untouched */
        static unsigned char np[32768];
        for (i = 0; i < d->pgsz; i++) np[i] = 0;
        for (i = 0; i < (cu32)d->n; i++) {
            struct cam *c = &d->c[i];
            cu32 lip = (cu32)cd_slen(c->ip), lu = (cu32)cd_slen(c->user), lp = (cu32)cd_slen(c->pass);
            cu32 szport, sztype, tport = cd_inttype(c->port, &szport), ttype = cd_inttype(c->type, &sztype);
            unsigned char hdr[16], body[128];
            cu32 hl = 1, bl = 0, k, plen, cl = 0;
            hl += cd_putvarint(hdr + hl, 0);              /* ID: alias of rowid -> NULL */
            hl += cd_putvarint(hdr + hl, 13 + 2 * lip);
            hl += cd_putvarint(hdr + hl, tport);
            hl += cd_putvarint(hdr + hl, 13 + 2 * lu);
            hl += cd_putvarint(hdr + hl, 13 + 2 * lp);
            hl += cd_putvarint(hdr + hl, ttype);
            hdr[0] = (unsigned char)hl;                   /* < 128, one byte */
            for (k = 0; k < lip; k++) body[bl++] = (unsigned char)c->ip[k];
            cd_putint(body + bl, c->port, szport); bl += szport;
            for (k = 0; k < lu; k++) body[bl++] = (unsigned char)c->user[k];
            for (k = 0; k < lp; k++) body[bl++] = (unsigned char)c->pass[k];
            cd_putint(body + bl, c->type, sztype); bl += sztype;
            plen = hl + bl;
            cl += cd_putvarint(cell + cl, plen);
            cl += cd_putvarint(cell + cl, c->id);
            for (k = 0; k < hl; k++) cell[cl++] = hdr[k];
            for (k = 0; k < bl; k++) cell[cl++] = body[k];
            if (cl < 4) cl = 4;                           /* minimum cell size */
            if (top < cl || top - cl < ptr + 2 + 2 * ((cu32)d->n - 1 - i)) return -22;
            top -= cl;
            for (k = 0; k < cl; k++) np[top + k] = cell[k];
            cd_put16(np + ptr, top); ptr += 2;
        }
        np[0] = 0x0d;
        cd_put16(np + 1, 0);                              /* no freeblocks */
        cd_put16(np + 3, (cu32)d->n);
        cd_put16(np + 5, top == 65536 ? 0 : top);
        np[7] = 0;                                        /* no fragmented bytes */
        if (d->n == 0) cd_put16(np + 5, d->pgsz == 65536 ? 0 : d->pgsz);
        for (i = 0; i < d->pgsz; i++) pg[i] = np[i];
    }
    {   /* file change counter + version-valid-for: readers must re-read */
        cu32 cnt = cd_be32(d->db + 24) + 1;
        cd_put32(d->db + 24, cnt);
        cd_put32(d->db + 92, cnt);
    }
    return 0;
}

/* ---- validation of user input (keeps SQL- and shell-sensitive characters out) ---- */
static int cam_ip_valid(const char *s)
{
    int i, parts = 0, digits = 0;
    cu32 v = 0;
    for (i = 0; ; i++) {
        char ch = s[i];
        if (ch >= '0' && ch <= '9') { v = v * 10 + (cu32)(ch - '0'); if (++digits > 3 || v > 255) return 0; }
        else if (ch == '.' || ch == 0) {
            if (!digits) return 0;
            parts++; digits = 0; v = 0;
            if (ch == 0) break;
        } else return 0;
    }
    return parts == 4 && i <= 15;
}
static int cam_text_valid(const char *s)
{
    int i;
    for (i = 0; s[i]; i++) {
        char ch = s[i];
        if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9')
              || ch == '.' || ch == '_' || ch == '-' || ch == '@' || ch == '!' || ch == '#'
              || ch == '%' || ch == '^' || ch == '*' || ch == '+' || ch == '=' || ch == '~')) return 0;
    }
    return i <= CAM_TXT - 1;
}

/* add (id 0 = next free number) or update. pass NULL = keep the current password.
 * Returns the camera id (>0) or a negative error. */
static int camdb_put(struct camdb *d, cu32 id, const char *ip, cu32 port, const char *user, const char *pass)
{
    int i, at = -1;
    if (!cam_ip_valid(ip)) return -30;
    if (port < 1 || port > 65535) return -31;
    if (!cam_text_valid(user) || (pass && !cam_text_valid(pass))) return -32;
    if (id == 0) {
        cu32 m = 0;
        for (i = 0; i < d->n; i++) if (d->c[i].id > m) m = d->c[i].id;
        id = m + 1;
    }
    if (id > 999) return -33;
    for (i = 0; i < d->n; i++) {
        if (d->c[i].id == id) at = i;
        else if (cd_eq((const unsigned char *)d->c[i].ip, ip, (cu32)cd_slen(d->c[i].ip)) && cd_slen(ip) == cd_slen(d->c[i].ip)) return -34; /* IP already used */
    }
    if (at < 0) {
        if (d->n >= CAM_MAX) return -35;
        if (!pass) pass = "";
        at = d->n++;
        d->c[at].id = id;
        d->c[at].type = 0;
        d->c[at].pass[0] = 0;
    }
    cd_copy(d->c[at].ip, ip, 16);
    d->c[at].port = port;
    cd_copy(d->c[at].user, user, CAM_TXT);
    if (pass) cd_copy(d->c[at].pass, pass, CAM_TXT);
    return (int)id;
}
static int camdb_del(struct camdb *d, cu32 id)
{
    int i, j;
    for (i = 0; i < d->n; i++)
        if (d->c[i].id == id) {
            for (j = i + 1; j < d->n; j++) d->c[j - 1] = d->c[j];
            d->n--;
            return 0;
        }
    return -40;
}
#endif
