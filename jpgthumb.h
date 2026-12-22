/* jpgthumb.h - tiny baseline JPEG decoder that makes small thumbnails, for ptzosd (no libc, no division
 * by variables, no floating point). Each 8x8 block is decoded straight to 2x2 pixels: the exact average
 * of each 4x4 quarter, worked out from the block's coefficients (only u,v = 0,1,3,5,7 count), so a
 * 640x360 picture becomes 160x90 without a full IDCT. Then a bilinear resize to the thumbnail size.
 * Handles baseline (SOF0/SOF1), 8-bit, 1 or 3 components, any sampling up to 2x2, restart markers.
 * Usage: jt_thumb(jpeg, len, out_rgb) -> 0 ok; out_rgb is JT_TW*JT_TH*3 bytes (R,G,B). */
#ifndef JPGTHUMB_H
#define JPGTHUMB_H

#ifndef JT_TW
#define JT_TW 112   /* thumbnail size: constants, so the resize needs no division routine */
#define JT_TH 63
#endif
#define JT_MAXW 1920
#define JT_MAXH 1088
#define JT_RW (JT_MAXW / 4)
#define JT_RH (JT_MAXH / 4)

struct jt_huff { unsigned char vals[256]; int mincode[17], maxcode[18], valptr[17]; };
struct jt_comp { int id, hs, vs, tq, td, ta, pred; };
static struct jt_huff jt_dc[4], jt_ac[4];
static unsigned short jt_q[4][64];
static struct jt_comp jt_c[3];
static unsigned char jt_plane[3][JT_RW * JT_RH];   /* reduced planes (1/4 size per component) */
static const unsigned char *jt_p, *jt_end;
static unsigned int jt_bits;
static int jt_nb, jt_hit_marker;

static const unsigned char jt_zz[64] = {   /* zigzag position -> natural (row*8+col) */
    0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21,
    28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61,
    54, 47, 55, 62, 63 };
/* weight of frequency u in the first half (C(u) x mean of cos over 4 pixels), x4096; second half: odd u flip sign */
static const int jt_w[8] = { 2896, 2624, 0, -922, 0, 616, 0, -522 };

static int jt_bit(void)
{
    if (!jt_nb) {
        unsigned int b = 0;
        if (jt_p < jt_end && !jt_hit_marker) {
            b = *jt_p++;
            if (b == 0xff) {
                unsigned int n = jt_p < jt_end ? *jt_p : 0;
                if (n == 0) jt_p++;                       /* stuffed 0xFF00 */
                else { jt_hit_marker = 1; jt_p--; b = 0; }   /* a marker: feed zeros */
            }
        }
        jt_bits = b; jt_nb = 8;
    }
    jt_nb--;
    return (int)((jt_bits >> jt_nb) & 1);
}
static int jt_getbits(int n) { int v = 0; if (n > 16) n = 16; while (n-- > 0) v = (v << 1) | jt_bit(); return v; }
static int jt_decode(const struct jt_huff *h)
{
    int code = 0, l;
    for (l = 1; l <= 16; l++) {
        code = (code << 1) | jt_bit();
        if (code <= h->maxcode[l]) return h->vals[h->valptr[l] + code - h->mincode[l]];
    }
    return -1;
}
static int jt_extend(int v, int s) { if (s < 1 || s > 16) return 0; return v < (1 << (s - 1)) ? v - (1 << s) + 1 : v; }
static int jt_clamp(int v) { return v > 16384 ? 16384 : v < -16384 ? -16384 : v; }   /* damaged files: no overflow */

/* one 8x8 block -> 2x2 pixels at (px,py) of plane ci (stride rw) */
static int jt_block(int ci, int px, int py, int rw, int rh)
{
    struct jt_comp *c = &jt_c[ci];
    int F[64], k, t, s, r, v, hx, hy;
    int R[8][2];
    for (k = 0; k < 64; k++) F[k] = 0;
    t = jt_decode(&jt_dc[c->td]);
    if (t < 0 || t > 11) return -1;   /* 8-bit DC differences need at most 11 bits */
    v = t ? jt_extend(jt_getbits(t), t) : 0;
    c->pred = jt_clamp(c->pred + v);
    F[0] = jt_clamp(c->pred * (int)(jt_q[c->tq][0] > 255 ? 255 : jt_q[c->tq][0]));
    for (k = 1; k < 64; ) {
        int rs = jt_decode(&jt_ac[c->ta]);
        if (rs < 0) return -1;
        r = rs >> 4; s = rs & 15;
        if (!s) { if (r == 15) { k += 16; continue; } break; }
        k += r;
        if (k > 63) break;
        F[jt_zz[k]] = jt_clamp(jt_extend(jt_getbits(s), s) * (int)(jt_q[c->tq][k] > 255 ? 255 : jt_q[c->tq][k]));
        k++;
    }
    /* rows (vertical frequency v) first: horizontal halves */
    for (v = 0; v < 8; v++) {
        if (v && !(v & 1)) continue;
        for (hx = 0; hx < 2; hx++) {
            int sum = 0, u;
            for (u = 0; u < 8; u++) {
                int w = jt_w[u];
                if (!w) continue;
                if (hx && (u & 1)) w = -w;
                sum += w * F[v * 8 + u];
            }
            R[v][hx] = (sum + 2048) >> 12;
        }
    }
    for (hy = 0; hy < 2; hy++)
        for (hx = 0; hx < 2; hx++) {
            int sum = 0, X = px + hx, Y = py + hy;
            for (v = 0; v < 8; v++) {
                int w = jt_w[v];
                if (!w) continue;
                if (hy && (v & 1)) w = -w;
                sum += w * R[v][hx];
            }
            sum = ((sum + 8192) >> 14) + 128;   /* >>12 for the weight, >>2 for the 1/4 */
            if (sum < 0) sum = 0; else if (sum > 255) sum = 255;
            if (X < rw && Y < rh) jt_plane[ci][Y * rw + X] = (unsigned char)sum;
        }
    return 0;
}

static int jt_thumb(const unsigned char *d, int len, unsigned char *out)
{
    const unsigned char *p = d, *end = d + len;
    int w = 0, h = 0, nc = 0, dri = 0, i, k, hmax = 1, vmax = 1, rw, rh, ncs = 0;
    int sos_ci[3];
    if (len < 4 || d[0] != 0xff || d[1] != 0xd8) return 1;
    p += 2;
    for (;;) {   /* markers up to the scan */
        int m, L;
        if (p + 4 > end) return 2;
        if (p[0] != 0xff) return 3;
        m = p[1];
        if (m == 0xff) { p++; continue; }
        L = (p[2] << 8) | p[3];
        if (p + 2 + L > end) return 4;
        if (m == 0xdb) {   /* DQT */
            const unsigned char *q = p + 4, *qe = p + 2 + L;
            while (q < qe) {
                int pq = q[0] >> 4, tq = q[0] & 3;
                q++;
                for (k = 0; k < 64; k++) { jt_q[tq][k] = pq ? (unsigned short)((q[0] << 8) | q[1]) : q[0]; q += pq ? 2 : 1; }
            }
        } else if (m == 0xc0 || m == 0xc1) {   /* SOF baseline / extended, 8-bit */
            if (p[4] != 8) return 5;
            h = (p[5] << 8) | p[6]; w = (p[7] << 8) | p[8]; nc = p[9];
            if (nc != 1 && nc != 3) return 6;
            if (w < 8 || h < 8 || w > JT_MAXW || h > JT_MAXH) return 7;
            for (i = 0; i < nc; i++) {
                jt_c[i].id = p[10 + 3 * i]; jt_c[i].hs = p[11 + 3 * i] >> 4; jt_c[i].vs = p[11 + 3 * i] & 15;
                jt_c[i].tq = p[12 + 3 * i] & 3;
                if (jt_c[i].hs < 1 || jt_c[i].hs > 2 || jt_c[i].vs < 1 || jt_c[i].vs > 2) return 8;
                if (jt_c[i].hs > hmax) hmax = jt_c[i].hs;
                if (jt_c[i].vs > vmax) vmax = jt_c[i].vs;
            }
        } else if (m == 0xc2 || m == 0xc3 || (m >= 0xc5 && m <= 0xcf && m != 0xc8 && m != 0xcc)) {
            return 9;   /* progressive / lossless / arithmetic: not handled */
        } else if (m == 0xc4) {   /* DHT */
            const unsigned char *q = p + 4, *qe = p + 2 + L;
            while (q + 17 <= qe) {
                int tc = q[0] >> 4, th2 = q[0] & 3, code = 0, nv = 0, l;
                struct jt_huff *hf = tc ? &jt_ac[th2] : &jt_dc[th2];
                const unsigned char *cnt = q + 1;
                for (l = 1; l <= 16; l++) nv += cnt[l - 1];
                if (nv > 256 || q + 17 + nv > qe) return 10;
                for (k = 0; k < nv; k++) hf->vals[k] = q[17 + k];
                k = 0;
                for (l = 1; l <= 16; l++) {
                    hf->valptr[l] = k; hf->mincode[l] = code;
                    code += cnt[l - 1]; k += cnt[l - 1];
                    hf->maxcode[l] = cnt[l - 1] ? code - 1 : -1;
                    code <<= 1;
                }
                q += 17 + nv;
            }
        } else if (m == 0xdd) {
            dri = (p[4] << 8) | p[5];
        } else if (m == 0xda) {   /* SOS */
            ncs = p[4];
            if (!nc || ncs != nc) return 11;   /* only one interleaved scan */
            for (i = 0; i < ncs; i++) {
                int id = p[5 + 2 * i], j;
                for (j = 0; j < nc && jt_c[j].id != id; j++) ;
                if (j == nc) return 12;
                sos_ci[i] = j;
                jt_c[j].td = p[6 + 2 * i] >> 4 & 3; jt_c[j].ta = p[6 + 2 * i] & 3; jt_c[j].pred = 0;
            }
            p += 2 + L;
            break;
        } else if (m == 0xd9) return 13;
        p += 2 + L;
    }
    (void)sos_ci;
    {
        int mw = 8 * hmax, mh = 8 * vmax, mcux = (w + mw - 1) >> (hmax == 2 ? 4 : 3), mcuy = (h + mh - 1) >> (vmax == 2 ? 4 : 3);
        int mx, my, left = dri;
        rw = (w + 3) >> 2; rh = (h + 3) >> 2;
        jt_p = p; jt_end = end; jt_nb = 0; jt_hit_marker = 0;
        for (my = 0; my < mcuy; my++)
            for (mx = 0; mx < mcux; mx++) {
                if (dri) {
                    if (!left) {   /* restart: byte-align, skip RSTn, reset predictions */
                        jt_nb = 0;
                        if (jt_hit_marker || (jt_p + 1 < jt_end && jt_p[0] == 0xff)) {
                            if (jt_p + 1 < jt_end && jt_p[0] == 0xff && jt_p[1] >= 0xd0 && jt_p[1] <= 0xd7) jt_p += 2;
                            jt_hit_marker = 0;
                        }
                        for (i = 0; i < nc; i++) jt_c[i].pred = 0;
                        left = dri;
                    }
                    left--;
                }
                for (i = 0; i < nc; i++) {
                    struct jt_comp *c = &jt_c[i];
                    int by, bx;
                    /* reduced plane of this component: 2 px per block */
                    int cw = c->hs == hmax ? rw : (rw + 1) >> 1, ch = c->vs == vmax ? rh : (rh + 1) >> 1;
                    for (by = 0; by < c->vs; by++)
                        for (bx = 0; bx < c->hs; bx++)
                            if (jt_block(i, (mx * c->hs + bx) * 2, (my * c->vs + by) * 2, cw, ch)) return 14;
                }
            }
    }
    /* resize to tw x th (bilinear), colour convert */
    {
        const int tw = JT_TW, th = JT_TH;
        unsigned int sx = ((unsigned int)rw << 8) / JT_TW, sy = ((unsigned int)rh << 8) / JT_TH;
        int tx, ty;
        for (ty = 0; ty < th; ty++)
            for (tx = 0; tx < tw; tx++) {
                int fx = (int)(tx * sx + (sx >> 1)) - 128, fy = (int)(ty * sy + (sy >> 1)) - 128;   /* centre, in 1/256 */
                int val[3], ci;
                if (fx < 0) fx = 0;
                if (fy < 0) fy = 0;
                for (ci = 0; ci < nc; ci++) {
                    struct jt_comp *c = &jt_c[ci];
                    int halfx = c->hs != hmax, halfy = c->vs != vmax;
                    int cw = halfx ? (rw + 1) >> 1 : rw, ch = halfy ? (rh + 1) >> 1 : rh;
                    int gx = halfx ? (fx - 128) >> 1 : fx, gy = halfy ? (fy - 128) >> 1 : fy, x0, y0, ax, ay, x1, y1;
                    const unsigned char *pl = jt_plane[ci];
                    if (gx < 0) gx = 0;
                    if (gy < 0) gy = 0;
                    x0 = gx >> 8; y0 = gy >> 8; ax = gx & 255; ay = gy & 255;
                    if (x0 >= cw - 1) { x0 = cw - 1; ax = 0; }
                    if (y0 >= ch - 1) { y0 = ch - 1; ay = 0; }
                    x1 = x0 + (x0 < cw - 1); y1 = y0 + (y0 < ch - 1);
                    {
                        int a = pl[y0 * cw + x0] * (256 - ax) + pl[y0 * cw + x1] * ax;
                        int b = pl[y1 * cw + x0] * (256 - ax) + pl[y1 * cw + x1] * ax;
                        val[ci] = (a * (256 - ay) + b * ay + 32768) >> 16;
                    }
                }
                {
                    unsigned char *o = out + (ty * tw + tx) * 3;
                    if (nc == 1) { o[0] = o[1] = o[2] = (unsigned char)val[0]; }
                    else {
                        int Y = val[0], cb = val[1] - 128, cr = val[2] - 128, rr, gg, bb;
                        rr = Y + ((cr * 359 + 128) >> 8);
                        gg = Y - ((cb * 88 + cr * 183 + 128) >> 8);
                        bb = Y + ((cb * 454 + 128) >> 8);
                        o[0] = (unsigned char)(rr < 0 ? 0 : rr > 255 ? 255 : rr);
                        o[1] = (unsigned char)(gg < 0 ? 0 : gg > 255 ? 255 : gg);
                        o[2] = (unsigned char)(bb < 0 ? 0 : bb > 255 ? 255 : bb);
                    }
                }
            }
    }
    return 0;
}
#endif
