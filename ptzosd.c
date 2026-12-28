/*
 * ptzosd: shows a 240x160 "TRACK ON / TRACK OFF" badge on the controller's
 * main screen layer (/dev/fb0, where the Qt UI draws). The pixels underneath
 * are saved and put back afterwards, except any the UI redrew meanwhile.
 * Freestanding (raw Linux ARM EABI syscalls), no libc needed.
 *
 *   ptzosd on|off <url>         show badge at once, send url, red NO CAM if no answer;
 *                               on success remember the state in /tmp/ptztrack.<ip>
 *   ptzosd on|off ok|fail [ms]  test: show a fixed badge
 *   ptzosd dot                  daemon: green dot top-right while the selected
 *                               camera's remembered state is ON; also a watchdog:
 *                               restarts the UI (qt) if it dies and logs crashes to
 *                               /mnt/mtd/param/ptzcrash.log (kept across reboots)
 *   ptzosd cam <1-9>            select a camera: types CAM, <n>, ENTER into the
 *                               button-panel input (/dev/ttyAMA2) as if pressed
 *   ptzosd probe                print layer info
 */

typedef unsigned int u32;
typedef unsigned short u16;

static long sys(long n, long a, long b, long c, long d, long e, long f)
{
    register long r0 __asm__("r0") = a;
    register long r1 __asm__("r1") = b;
    register long r2 __asm__("r2") = c;
    register long r3 __asm__("r3") = d;
    register long r4 __asm__("r4") = e;
    register long r5 __asm__("r5") = f;
    register long r7 __asm__("r7") = n;
    __asm__ volatile("svc 0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r3), "r"(r4), "r"(r5), "r"(r7) : "memory");
    return r0;
}
#define SYS_exit 1
#define SYS_write 4
#define SYS_open 5
#define SYS_close 6
#define SYS_ioctl 54
#define SYS_munmap 91
#define SYS_nanosleep 162
#define SYS_mmap2 192
#define SYS_unlink 10
#define SYS_mkdir 39
#define SYS_gettimeofday 78
#define SYS_clock_gettime 263
#define LOCK "/tmp/ptzosd.lock"
#define NEXT "/tmp/ptzosd.next"
#define HOLD "/tmp/ptzhold"   /* exists while F1/F2 is held down (made by the button hook) */
#define HOLD_MS 800             /* hold this long for every camera */
#define SYS_fork 2
#define SYS_execve 11
#define SYS_dup2 63
#define SYS_wait4 114
#define SYS_read 3
#define TIOCSTI 0x5412
#define SYS_getpid 20
#define SYS_rename 38
#define SYS_setsid 66
#define SYS_syslog 103
#define SYS_sysinfo 116
#define SYS_getdents64 217
#define SYS_lseek 19
#define SYS_stat64 195
#define SYS_fsync 118
#define SYS_socket 281
#define SYS_connect 283
#define SYS_setsockopt 294
#define SYS_sendto 290
#define SYS_poll 168
#define SYS_kill 37
#define SYS_getppid 64

#define FBIOGET_VSCREENINFO 0x4600
#define FBIOPUT_VSCREENINFO 0x4601
#define FBIOGET_FSCREENINFO 0x4602
#define FBIOPUT_SCREEN_ORIGIN_HIFB 0x4008465f
#define FBIOPUT_SHOW_HIFB 0x40044665

static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }
static void out(const char *s) { sys(SYS_write, 1, (long)s, slen(s), 0, 0, 0); }
static void outn(const char *label, u32 v)
{
    char b[12]; int i = 11; b[i] = 0;
    do { u32 q = 0, r = v; while (r >= 10) { r -= 10; q++; } b[--i] = (char)('0' + r); v = q; } while (v);
    out(label); out(b + i); out("\n");
}
static int streq(const char *a, const char *b)
{
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}
static void msleep(u32 ms)
{
    long ts[2];
    ts[0] = 0; while (ms >= 1000) { ms -= 1000; ts[0]++; }
    ts[1] = (long)ms * 1000000L;
    sys(SYS_nanosleep, (long)ts, 0, 0, 0, 0, 0);
}

/* Raise both for every release: the web page only installs a file with a higher BUILD (see "Software update" in README.md) */
#define BUILD "16"
#define VERSION "1.1.16"
#include "update/verify.h"

/* smooth letters (Roboto), made by badges/make_glyphs.py */
#include "badges/glyphs.h"

static int W = 240, H = 160;   /* badge size; the centred tracking message uses a bigger one */
#define WMAX 640
#define HMAX 250
static unsigned char *fb;
static u32 pitch, bx, by;
static u32 drawn[WMAX * HMAX], saved[WMAX * HMAX];

/* Drawing into drawn[] (premultiplied ARGB, like the screen); 0 = leave the screen pixel alone. */
static u32 mul255(u32 x, u32 a) { return ((x * a + 128) * 257) >> 16; }
static u32 over(u32 dst, u32 cov, u32 src)   /* src scaled by cov, over dst */
{
    u32 out = 0, sh, sv, dv, keep = 255 - mul255(src >> 24, cov);   /* premultiplied source-over */
    for (sh = 0; sh < 32; sh += 8) {
        sv = mul255((src >> sh) & 255, cov);
        dv = mul255((dst >> sh) & 255, keep);
        sv += dv; if (sv > 255) sv = 255;
        out |= sv << sh;
    }
    return out;
}
static u32 premul(u32 argb)
{
    u32 a = argb >> 24;
    return (a << 24) | (mul255((argb >> 16) & 255, a) << 16) | (mul255((argb >> 8) & 255, a) << 8) | mul255(argb & 255, a);
}
/* coverage 0..255 of pixel (x,y) in a w x h rectangle with corner radius r (4x4 samples at corners) */
static u32 corner_cov(int x, int y, int w, int h, int r)
{
    int cx = x < r ? r : (x >= w - r ? w - 1 - r : -1);
    int cy = y < r ? r : (y >= h - r ? h - 1 - r : -1);
    int n = 0, sx, sy;
    if (cx < 0 || cy < 0) return 255;
    for (sy = 0; sy < 4; sy++)
        for (sx = 0; sx < 4; sx++) {
            int dx = (x * 4 + sx) * 2 + 1 - (cx * 4 + 2) * 2, dy = (y * 4 + sy) * 2 + 1 - (cy * 4 + 2) * 2;
            if (dx * dx + dy * dy <= (r * 8) * (r * 8)) n++;
        }
    return n >= 16 ? 255 : (u32)(n * 255) >> 4;
}
static int rr_blend;   /* 1: lay a see-through colour over what is drawn (bars), 0: replace */
static void rrect(int x0, int y0, int w, int h, int r, u32 argb)
{
    u32 p = premul(argb), c;
    int x, y;
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) {
            u32 *d;
            if (y >= r && y < h - r && x0 >= 0 && y0 >= 0 && x0 + w <= W && y0 + h <= H && !(rr_blend && (argb >> 24) < 255)) {
                for (d = &drawn[(y0 + y) * W + x0]; x < w; x++) *d++ = p;   /* a row without corners */
                break;
            }
            if (x0 + x < 0 || y0 + y < 0 || x0 + x >= W || y0 + y >= H) continue;
            c = corner_cov(x, y, w, h, r);
            if (!c) continue;
            d = &drawn[(y0 + y) * W + x0 + x];
            *d = (c < 255 || (rr_blend && (argb >> 24) < 255)) ? over(*d, c, p) : p;
        }
}
static const struct glyph *gfind(const struct gfont *f, char ch)
{
    int i;
    for (i = 0; i < f->n; i++) if (f->g[i].ch == (unsigned char)ch) return &f->g[i];
    for (i = 0; i < f->n; i++) if (f->g[i].ch == ' ') return &f->g[i];
    return &f->g[0];
}
/* centred on x = xc, baseline at ybase, letter spacing track; color is premultiplied */
static void stext(int fi, const char *s, int xc, int ybase, u32 color, int track)
{
    const struct gfont *f = &gfonts[fi];
    int width = 0, n = 0, x, gx, gy;
    const char *p;
    for (p = s; *p; p++, n++) width += gfind(f, *p)->adv;
    if (n > 1) width += track * (n - 1);
    x = xc - (width >> 1);
    for (p = s; *p; p++) {
        const struct glyph *g = gfind(f, *p);
        const unsigned char *bits = f->bits + g->off;
        for (gy = 0; gy < g->h; gy++)
            for (gx = 0; gx < g->w; gx++) {
                u32 a = bits[gy * g->w + gx];
                int X = x + g->xo + gx, Y = ybase + g->yo + gy;
                if (a && X >= 0 && Y >= 0 && X < W && Y < H) drawn[Y * W + X] = over(drawn[Y * W + X], a, color);
            }
        x += g->adv + track;
    }
}
/* badge colours (ARGB, slightly see-through) */
#define C_GREEN  0xe82e9e4f
#define C_GREY   0xe8505a68
#define C_RED    0xe8d23c3c
#define C_BLUE   0xe8167fe0
#define C_PURPLE 0xe88a4fd8
#define C_TEAL   0xe8138a8a
#define C_ORANGE 0xf0f2b21c   /* bright amber (orange read as red on the panel LCD); dark text on it */
#define C_RIM    0x66ffffff
/* The display hides black and nearly black (hifb colour key 0x0; RGB 5,6,7 is hidden, 40,40,48 is not), whatever the alpha.
 * ob_* store colour x alpha, so a see-through plate needs a bright enough colour here: stored RGB must stay well above 8. */
#define PLATE 0x99434350   /* see-through backing, 60 %: stored as 40,40,48 (picked by the user from a test chart) */
#define BR 12   /* corner radius, like the panels */
static volatile u32 *at(u32 x, u32 y) { return (volatile u32 *)(fb + (by + y) * pitch + (bx + x) * 4); }


static int trkwarn;  /* the selected camera is tracking, so the move / preset just asked for will not work: amber message */
static int nocam;    /* the camera number that was asked for is not in the list: red badge */
static int camnum;   /* 0 = tracking badge, 1..9 = camera-selected badge */
static int presetnum;   /* 1..10 = preset/patrol/pattern-recalled badge */
static int callkind;    /* 0 preset, 1 patrol, 2 pattern */
/* 3..5: pattern recording badges */
static const char *const kind_label[7] = { "PRESET", "PATROL", "PATTERN", "RECORD", "SAVED", "NOT SAVED", "SCENE" };
static const u32 kind_color[7] = { C_PURPLE, C_TEAL, C_ORANGE, C_RED, C_GREEN, C_RED, C_BLUE };
static int allmode, alltotal, allok, alldone, handed;
static int patloop;   /* pattern badge: 1 = held, now looping */
static int notset;  /* 1: this pattern / patrol does not exist yet, 2: preset recalled but the camera did not move */
static int livewarn;   /* the camera is live on the switcher: this move needs a second press */
#define CENTRED (trkwarn || livewarn || (notset == 1 && callkind))   /* large message in the middle of the screen */
static int nosta;   /* this pattern has no saved start position: it begins wherever the camera is */
static const char *badge_note;   /* small line under the number, e.g. Finished / Stopped */
static int progmode, progpx = -1, progstart;   /* pattern playing: bar 0..168 px, 1 = going to the start */
static char prognote[24];   /* "Step 2 of 3" (patrol) */
static const char *c_label, *c_big, *c_note;   /* custom badge text (SET PATROL screen) */
static int profmode;   /* MENU held: PROFILES badge with a filling bar */
static int homemode;   /* SET HOME badge: 1 holding, 3 let go early (not changed) */
static int savemode;   /* SET PRESET / SET HOME badge: 1 saving, 2 saved, 3 not saved */
static long savepid;   /* child that asks the camera where it is: its answer decides between 2 and 3 */
static void save_state(int m, const char *note);
#define HOME_HOLD "/tmp/ptzhold.home"   /* exists while SET HOME is held down (ptzkeys.c) */
#define HOME_MS 1000            /* hold SET HOME this long to set the camera's home position */
static int holdbar = -1;   /* F1/F2 held: filled width 0..200 px of the hold-for-all bar, -1 = none */   /* on|off all: every camera in the list */
static int utoa(u32 v, char *b);

#define FOCUS_HOLD "/tmp/ptzfocus.hold"
#define RING "/tmp/ptzring"            /* clicks of the focus ring, one letter each (ptzkeys.c): far A-D, near a-d, slow to fast */
#define RING_PID "/tmp/ptzring.pid"    /* the process that follows it */
/* FOCUS+/- (see ptzkeys.c): while FOCUS_HOLD exists (key held), move the camera's focus with its own HTTP
 * command (its ONVIF focus move is accepted but does nothing); then stop. dir: 1 far, -1 near, 0 auto.
 * The camera's HTTP "focusout" goes far and "focusin" near (checked against its VISCA focus position). */
static int http_req(int post, const char *ip, u32 port, const char *path, const char *ctype, const char *body, char *rep, int rmax);
static int exists(const char *p);
static void msleep(u32 ms);
static int focus_run(const char *ip, int dir)
{
    char rep[256];
    int i;
    if (!dir) return http_req(0, ip, 80, "/cgi-bin/ptzctrl.cgi?ptzcmd&afocus", "", "", rep, sizeof(rep)) > 0 ? 0 : 1;
    http_req(0, ip, 80, dir > 0 ? "/cgi-bin/ptzctrl.cgi?ptzcmd&focusout&5" : "/cgi-bin/ptzctrl.cgi?ptzcmd&focusin&5", "", "", rep, sizeof(rep));
    for (i = 0; i < 400 && exists(FOCUS_HOLD); i++) msleep(50);   /* at most 20 s */
    http_req(0, ip, 80, "/cgi-bin/ptzctrl.cgi?ptzcmd&focusstop&5", "", "", rep, sizeof(rep));
    return 0;
}
static int focuswatch;   /* FOCUS badge: stays while the key is held */
static u32 cur[WMAX * HMAX];
static int taken;   /* the pixels of the badge before are still up: draw over them without a gap */
static void blit(u32 level, int first);
static u32 live_trk[6 * 520]; static int live_w;
static void paint(int on, int fail, int first)   /* first: 1 = new on the screen, 2 = only draw it in memory */
{
    int quiet = 0;
    u32 x, bg, soft = 0xffe6e9ee, note, white = 0xffffffff, track = 0x55ffffff;   /* soft: solid off-white */
    for (x = 0; x < (u32)(W * H); x++) drawn[x] = 0;
    if (presetnum) bg = kind_color[callkind];
    else if (camnum) bg = C_BLUE;
    else if (fail) bg = C_RED;
    else if (on) bg = C_GREEN;
    else bg = C_GREY;
    if (homemode) bg = homemode == 1 ? C_ORANGE : C_GREY;
    if (savemode) bg = savemode == 1 ? C_PURPLE : savemode == 2 ? C_GREEN : C_RED;
    if (nosta || notset) bg = C_ORANGE;
    if (profmode) bg = C_BLUE;
    if (nocam) bg = C_RED;
    if (livewarn) {   /* the bar runs down while the second press is awaited (live_bar) */
        int x1, y1, w = holdbar < 0 ? 520 : (holdbar * 333) >> 7;
        rrect(0, 0, W, H, 28, 0xf0e03a3a);
        rrect(4, 4, W - 8, H - 8, 24, 0xb0101216);
        stext(F_WORD, "CAMERA IS LIVE", W / 2, 78, 0xffff6b61, 1);
        stext(F_LRG, "Viewers will see this move", W / 2, 134, white, 0);
        rr_blend = 1; rrect(60, 160, W - 120, 2, 1, 0x50ffffff); rrect(60, 224, W - 120, 6, 0, 0x50ffffff); rr_blend = 0;
        stext(F_LRG, c_note, W / 2, 204, white, 0);
        for (y1 = 0; y1 < 6; y1++) for (x1 = 0; x1 < 520; x1++) {
            u32 *q = &drawn[(224 + y1) * W + 60 + x1];
            live_trk[y1 * 520 + x1] = *q;
            if (x1 < w) *q = 0xffff6b61;
        }
        live_w = w;
        goto painted;
    }
    if (CENTRED) {   /* large, centred: dark glass (see-through), amber edge and title, readable over any picture */
        rrect(0, 0, W, H, 28, 0xf0f2b21c);
        rrect(4, 4, W - 8, H - 8, 24, 0xb0101216);
        stext(F_WORD, trkwarn ? "TRACKING IS ON" : c_big, W / 2, 78, 0xffffbe2e, 1);
        stext(F_LRG, trkwarn ? "Manual controls and presets won't work" : "There is nothing to play", W / 2, 134, white, 0);
        rr_blend = 1; rrect(60, 160, W - 120, 2, 1, 0x50ffffff); rr_blend = 0;
        stext(F_LRG, trkwarn ? "Press F2 to turn tracking off" : c_note, W / 2, 208, white, 0);
        goto painted;
    }
    /* a problem fills the whole badge with its colour; everything routine is a see-through panel like the lens
     * scales, with the colour only on the tag behind the title */
    if (fail || nocam || nosta || notset || savemode == 3 || (presetnum && callkind == 5)) rrect(0, 0, W, H, BR, bg);
    else {
        rrect(0, 0, W, H, BR, PLATE);
        rrect(8, 8, W - 16, 36, 8, bg | 0xff000000);
        soft = bg == C_ORANGE ? 0xff1e1e1e : white;   /* title on the tag */
        quiet = 1;
    }
    if (bg == C_ORANGE && !quiet) { white = 0xff1e1e1e; soft = 0xff3a3226; track = 0x400c0e12; }   /* amber: dark text */
    note = quiet ? 0xffd6dae0 : soft;
    if (profmode) {   /* MENU: hold for the profile list */
        int bw = W - 72, fw = holdbar < 0 ? 0 : (holdbar * 215) >> 8;
        stext(F_MED, "PROFILES", W / 2, 35, soft, 1);
        stext(F_WORD, "HOLD", W / 2, 108, white, 1);
        rr_blend = 1; rrect(36, 130, bw, 6, 3, track); rr_blend = 0;
        if (fw > 6) rrect(36, 130, fw, 6, 3, white);
        goto painted;
    }
    if (homemode) {   /* SET HOME: hold to confirm, so a brush of the key never moves home */
        stext(F_MED, "SET HOME", W / 2, 35, soft, 1);
        stext(F_WORD, homemode == 1 ? "HOLD" : "HOME", W / 2, 108, white, 1);
        if (homemode == 1) {
            int bw = W - 72, fw = holdbar < 0 ? 0 : (holdbar * 215) >> 8;
            rr_blend = 1; rrect(36, 130, bw, 6, 3, track); rr_blend = 0;
            if (fw > 6) rrect(36, 130, fw, 6, 3, white);
        } else stext(F_SML, "Hold longer to set", W / 2, 145, note, 0);
        goto painted;
    }
    if (presetnum || camnum) {
        char num[3];
        int v = presetnum ? presetnum : camnum;
        num[0] = (char)('0' + (v >= 10 ? 1 : v)); num[1] = v >= 10 ? '0' : 0; num[2] = 0;
        if (c_label) {   /* SET PATROL: label, the number being typed, the steps so far */
            stext(F_MED, c_label, W / 2, 35, soft, 1);
            if (notset || savemode == 3) stext(F_LRG, c_big, W / 2, 98, white, 0);
            else if (c_big && c_big[0] >= 'A' && c_big[0] <= 'Z') stext(F_WORD, c_big, W / 2, 108, white, 1);   /* a word: AUTO */
            else if (c_big && c_big[0]) stext(F_BIG, c_big, W / 2, 115, white, 0);
            if (c_note) stext(F_SML, c_note, W / 2, 145, note, 0);
            goto painted;
        }
        stext(F_MED, presetnum ? kind_label[callkind] : "CAMERA", W / 2, 35, soft, 1);
        stext(F_BIG, num, W / 2, 115, white, 0);
        if (progmode && !(holdbar >= 0 && !patloop)) {   /* pattern playing: progress */
            rr_blend = 1; rrect(36, 124, W - 72, 6, 3, track); rr_blend = 0;
            if (progpx > 6) rrect(36, 124, progpx, 6, 3, white);
            stext(F_SML, progstart ? (nosta ? "No start position" : "Starting") : prognote[0] ? prognote : patloop ? "Looping" : "Playing", W / 2, 150, note, 0);
        } else if (holdbar >= 0 && !patloop) {   /* pattern: hold for loop */
            int bw = W - 72, fw = (holdbar * 215) >> 8;
            rr_blend = 1; rrect(36, 130, bw, 6, 3, track); rr_blend = 0;
            if (fw > 6) rrect(36, 130, fw, 6, 3, white);
        } else if (patloop) stext(F_SML, "Looping", W / 2, 145, note, 0);
        else if (badge_note) stext(F_SML, badge_note, W / 2, 145, note, 0);
    } else {
        stext(F_MED, "TRACKING", W / 2, 35, soft, 1);
        stext(F_BIG, on ? "ON" : "OFF", W / 2, 115, white, 0);
        if (allmode) {
            char b[32]; int n = 0, k;
            const char *t;
            if (!alldone) {
                t = "All "; for (k = 0; t[k]; k++) b[n++] = t[k];
                n += utoa((u32)alltotal, b + n);
                t = alltotal == 1 ? " camera" : " cameras"; for (k = 0; t[k]; k++) b[n++] = t[k];
            } else if (allok == alltotal) {
                t = "All "; for (k = 0; t[k]; k++) b[n++] = t[k];
                n += utoa((u32)alltotal, b + n);
                t = " OK"; for (k = 0; t[k]; k++) b[n++] = t[k];
            } else {
                n += utoa((u32)allok, b + n);
                t = " of "; for (k = 0; t[k]; k++) b[n++] = t[k];
                n += utoa((u32)alltotal, b + n);
                t = " OK"; for (k = 0; t[k]; k++) b[n++] = t[k];
            }
            b[n] = 0;
            stext(F_SML, b, W / 2, 145, note, 0);
        } else if (fail) stext(F_SML, "No camera", W / 2, 145, note, 0);
        else if (holdbar >= 0) {
            /* hold-for-all: a bar that fills while the key is held */
            int bw = W - 72, fw = (holdbar * 215) >> 8;   /* 0..200 -> 0..168 px, no division */
            rr_blend = 1; rrect(36, 130, bw, 6, 3, 0x55ffffff); rr_blend = 0;
            if (fw > 6) rrect(36, 130, fw, 6, 3, 0xffffffff);
        }
    }
painted:
    if (first == 2) return;                               /* only prepare it */
    blit(255, first);
}
/* put drawn[] on the screen at strength level (255 = solid); first: remember what is under it.
 * cur[] = what we have on the screen; only pixels that change are touched (screen memory is slow to read). */
static void blit(u32 level, int first)
{
    int x, y;
    u32 i = 0, v;
    for (y = 0; y < H; y++) {
        volatile u32 *q = at(0, y);
        for (x = 0; x < W; x++, i++) {
            v = drawn[i];
            if (first) {
                cur[i] = 0;
                if (!v) continue;                         /* outside the rounded badge */
                saved[i] = q[x];
            } else {
                if (!v && !cur[i]) continue;
                if (cur[i] && (level < 255 ? 0 : v == cur[i])) continue;
                if (cur[i] && q[x] != cur[i]) { cur[i] = 0; continue; }   /* UI drew here: leave it */
                if (!cur[i]) { if (!taken) continue; saved[i] = q[x]; }
            }
            if (!v) { q[x] = saved[i]; cur[i] = 0; continue; }
            if (level < 255) v = over(saved[i], level, v);
            q[x] = v; cur[i] = v;
        }
    }
    taken = 0;
}
static void live_bar(int w)   /* shorten the bar: only the pixels that change */
{
    int x, y;
    for (y = 0; y < 6; y++)
        for (x = w; x < live_w; x++) {
            int i = (224 + y) * W + 60 + x; volatile u32 *q = at((u32)(60 + x), (u32)(224 + y));
            drawn[i] = live_trk[y * 520 + x];
            if (cur[i] && *q == cur[i]) { *q = drawn[i]; cur[i] = drawn[i]; }
        }
    if (w < live_w) live_w = w;
}
static void unpaint(void);
/* a new badge comes in within about 20 ms, and goes out in two steps (the kernel's timer works in 10 ms steps) */
static void fade_in(void)
{
    blit(140, 1); msleep(5); blit(255, 0);
}
static void fade_out(void) { blit(160, 0); msleep(5); blit(70, 0); msleep(5); unpaint(); }

#define GRID "/mnt/mtd/oem/etc/ptzgrid.on"   /* kept across restarts (was /tmp/ptzgrid) */
#define GRIDC 0xa0ffffff   /* framing grid colour */
#define FRAMEC 0xffe02f2f  /* red frame: the camera on the screen is live */
#define OURS(v) ((v) == GRIDC || (v) == FRAMEC)
/* Restore only pixels the UI has not redrawn meanwhile. */
static void unpaint(void)
{
    u32 x, y;
    int gridoff = CENTRED && !exists(GRID);
    for (y = 0; y < H; y++)
        for (x = 0; x < W; x++)
            if (cur[y * W + x] && *at(x, y) == cur[y * W + x])
                *at(x, y) = (gridoff && saved[y * W + x] == GRIDC) ? 0 : saved[y * W + x];   /* grid switched off meanwhile */
}
static int exists(const char *p) { long f = sys(SYS_open, (long)p, 0, 0, 0, 0, 0); if (f < 0) return 0; sys(SYS_close, f, 0, 0, 0, 0, 0); return 1; }

static void logres(const char *s)
{
    long f = sys(SYS_open, (long)"/tmp/ptzkeys.log", 01 | 0100 | 02000, 0644, 0, 0, 0);
    if (f < 0) return;
    sys(SYS_write, f, (long)s, slen(s), 0, 0, 0);
    sys(SYS_close, f, 0, 0, 0, 0, 0);
}



/* ---- type keys into the button-panel input ---- */
#define KEY_CAM   0x23
#define KEY_ENTER 0x26
/* Keys we type carry this tag in byte 4 (the panel always sends 0 there; the checksum covers it),
 * so the button hook can tell them from real presses however late the screen program reads them. */
#define KEY_TAG 0x5a
static unsigned char key_tag = KEY_TAG;
static int inject_frame(long tty, unsigned char key, unsigned char state)
{
    unsigned char f[6];
    int i;
    f[0] = 0xff; f[1] = 0x01; f[2] = key; f[3] = state; f[4] = key_tag;
    f[5] = (unsigned char)(f[1] + f[2] + f[3] + f[4]);
    for (i = 0; i < 6; i++)
        if (sys(SYS_ioctl, tty, TIOCSTI, (long)&f[i], 0, 0, 0) < 0)
            return -1;
    return 0;
}
static int press(long tty, unsigned char key)
{
    if (inject_frame(tty, key, 1) < 0) return -1;
    msleep(20);
    if (inject_frame(tty, key, 0) < 0) return -1;
    msleep(40);
    return 0;
}
#define TYPELOCK "/tmp/ptztype.lock"   /* one key sequence at a time (fast presses queue up) */
static void type_lock(void)
{
    int i;
    for (i = 0; i < 100; i++) {   /* up to 2 s, then assume a stale lock */
        long f = sys(SYS_open, (long)TYPELOCK, 01 | 0100 | 0200, 0600, 0, 0, 0);
        if (f >= 0) { sys(SYS_close, f, 0, 0, 0, 0, 0); return; }
        msleep(20);
    }
}
static void type_unlock(void) { sys(SYS_unlink, (long)TYPELOCK, 0, 0, 0, 0, 0); }
/* number key codes for 0..9 (panel grid, see ptzkeys.c) */
static const unsigned char digit_key[10] = { 0x24, 0x0b, 0x0c, 0x0d, 0x13, 0x14, 0x15, 0x1b, 0x1c, 0x1d };
static int srv_call(u32 cmd, const unsigned char *body, int blen, unsigned char *reply, int rmax);
static long srv_timeout;
static int select_camera(int n)
{
    long tty;
    int rc;
    if (n < 1 || n > 99) return 2;
    /* Not via socket cmd 59: the controller program never replies to it and its request handler
     * stopped answering after a few of them (screen and web froze). Typing CAM n ENTER is reliable. */
    tty = sys(SYS_open, (long)"/dev/ttyAMA2", 2 | 0400 /* RDWR|NOCTTY */, 0, 0, 0, 0);
    if (tty < 0) { out("open ttyAMA2 failed\n"); return 3; }
    type_lock();
    rc = press(tty, KEY_CAM);
    if (n > 9) { int t = 0; while (n > 9) { n -= 10; t++; } rc |= press(tty, digit_key[t]); }
    rc |= press(tty, digit_key[n]) | press(tty, KEY_ENTER);
    type_unlock();
    sys(SYS_close, tty, 0, 0, 0, 0, 0);
    if (rc) { out("TIOCSTI failed\n"); return 4; }
    return 0;
}

/* ---- remembered tracking state, per camera IP ---- */
static int utoa(u32 v, char *b)   /* returns length; no division */
{
    char t[12]; int n = 0, i;
    do { u32 q = 0, r = v; while (r >= 10) { r -= 10; q++; } t[n++] = (char)('0' + r); v = q; } while (v);
    for (i = 0; i < n; i++) b[i] = t[n - 1 - i];
    b[n] = 0;
    return n;
}
static int state_path(const char *ip, int iplen, char *p)
{
    const char pre[] = "/tmp/ptztrack.";
    int i, n = 0;
    if (iplen < 7 || iplen > 15) return 0;
    for (i = 0; pre[i]; i++) p[n++] = pre[i];
    for (i = 0; i < iplen; i++) {
        if (!((ip[i] >= '0' && ip[i] <= '9') || ip[i] == '.')) return 0;
        p[n++] = ip[i];
    }
    p[n] = 0;
    return 1;
}
static void remember(const char *url, int on)
{
    char p[40];
    int n = 0;
    if (url[0] != 'h' || url[4] != ':' || url[5] != '/' || url[6] != '/') return;
    url += 7;
    while (url[n] && url[n] != '/' && url[n] != ':') n++;
    if (!state_path(url, n, p)) return;
    {
        long f = sys(SYS_open, (long)p, 01 | 0100 | 01000 /* WRONLY|CREAT|TRUNC */, 0644, 0, 0, 0);
        if (f < 0) return;
        sys(SYS_write, f, (long)(on ? "1" : "0"), 1, 0, 0, 0);
        sys(SYS_close, f, 0, 0, 0, 0, 0);
    }
}
/* ---- which camera is selected ----
 * The controller rewrites LastConnectDev only after it has connected to a camera. M1/M2, the web
 * buttons and the keypad's CAM n ENTER are recorded in /tmp/ptzsel as "<ip> <LastConnectDev mtime>"
 * (IP looked up in devices.db). That choice holds until the controller rewrites LastConnectDev
 * (it connected to a camera). The clock restarts at 0 every boot, so times are only compared
 * for equality, never for newer/older. */
#define LASTDEV "/mnt/mtd/param/config/LastConnectDev"
#ifdef FIND_TEST
#define SELFILE "ptzsel"
#else
#define SELFILE "/tmp/ptzsel"
#endif
static long mtime_of(const char *p)
{
    long st[26];   /* struct stat64 (104 bytes), st_mtime at byte 80 */
    if (sys(SYS_stat64, (long)p, (long)st, 0, 0, 0, 0) < 0) return -1;
    return st[20];
}
static int ip_ok(const char *s, int n)
{
    int i;
    if (n < 7 || n > 15) return 0;
    for (i = 0; i < n; i++) if (!((s[i] >= '0' && s[i] <= '9') || s[i] == '.')) return 0;
    return 1;
}
/* current camera IP into ip[16]; returns its length or 0 */
static u32 parse_u(const char *s, int n);
static const char *force_ip;   /* presetwrite: work on this camera, whichever is selected */
static int cur_ip(char *ip)
{
    unsigned char rec[92];
    int n = 0;
    long f;
    if (force_ip) { while (force_ip[n] && n < 15) { ip[n] = force_ip[n]; n++; } ip[n] = 0; return n; }
    f = sys(SYS_open, (long)SELFILE, 0, 0, 0, 0, 0);
    if (f >= 0) {
        char s[40];
        long r = sys(SYS_read, f, (long)s, sizeof(s) - 1, 0, 0, 0);
        int k = 0;
        sys(SYS_close, f, 0, 0, 0, 0, 0);
        if (r > 0) {
            s[r] = 0;
            while (k < 15 && s[k] && s[k] != ' ') { ip[k] = s[k]; k++; }
            if (s[k] == ' ' && ip_ok(ip, k) && (long)parse_u(s + k + 1, 12) == mtime_of(LASTDEV)) { ip[k] = 0; return k; }
        }
    }
    f = sys(SYS_open, (long)LASTDEV, 0, 0, 0, 0, 0);
    if (f < 0) return 0;
    if (sys(SYS_read, f, (long)rec, sizeof(rec), 0, 0, 0) != (long)sizeof(rec)) { sys(SYS_close, f, 0, 0, 0, 0, 0); return 0; }
    sys(SYS_close, f, 0, 0, 0, 0, 0);
    while (n < 16 && rec[12 + n]) { ip[n] = (char)rec[12 + n]; n++; }
    if (!ip_ok(ip, n)) return 0;
    ip[n] = 0;
    return n;
}

/* is this camera tracking, as last read from it (every ~2 s) or set with F1/F2 */
static int ip_tracking(const char *ip, int len)
{
    char p[40], c = 0; long f;
    if (len < 1 || !state_path(ip, len, p)) return 0;
    f = sys(SYS_open, (long)p, 0, 0, 0, 0, 0);
    if (f < 0) return 0;
    sys(SYS_read, f, (long)&c, 1, 0, 0, 0);
    sys(SYS_close, f, 0, 0, 0, 0, 0);
    return c == '1';
}
static int sel_tracking(void) { char ip[17]; int n = cur_ip(ip); return ip_tracking(ip, n); }

/* Minimal read-only SQLite reader for /mnt/mtd/param/config/devices.db:
 * DEVICES(ID INTEGER PRIMARY KEY, IP, PORT, USERNAME, PASSWORD, TYPE). */
static unsigned char db[65536];
static u32 dblen, pgsz;
static u32 be16(const unsigned char *p) { return ((u32)p[0] << 8) | p[1]; }
static u32 be32(const unsigned char *p) { return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]; }
static u32 varint(const unsigned char *p, u32 *v)
{
    u32 i, x = 0;
    for (i = 0; i < 8; i++) { x = (x << 7) | (p[i] & 0x7f); if (!(p[i] & 0x80)) { *v = x; return i + 1; } }
    *v = (x << 8) | p[8]; return 9;
}
static u32 col_len(u32 t)
{
    static const unsigned char isz[10] = { 0, 1, 2, 3, 4, 6, 8, 8, 0, 0 };
    if (t < 10) return isz[t];
    if (t >= 12) return (t - 12) >> 1;
    return 0;
}
static u32 col_int(const unsigned char *p, u32 t)
{
    u32 i, n = col_len(t), v = 0;
    if (t == 8) return 0;
    if (t == 9) return 1;
    for (i = 0; i < n; i++) v = (v << 8) | p[i];
    return v;
}
/* look for: mode 0 = sqlite_master row named DEVICES -> root page; mode 1 = DEVICES row with ID want */
static u32 want_id, found_root, row_idx;
static char found_ip[16], nth_ip[16];
static void visit_row(int mode, u32 rowid, const unsigned char *rec, u32 len)
{
    u32 h, hl, t[8], nc = 0, off, i;
    const unsigned char *col[8];
    h = varint(rec, &hl);
    while (h < hl && nc < 8) { h += varint(rec + h, &t[nc]); nc++; }
    off = hl;
    for (i = 0; i < nc; i++) { col[i] = rec + off; off += col_len(t[i]); }
    if (off > len) return;
    if (mode == 0) {
        if (nc >= 4 && t[1] == 13 + 2 * 7) {
            const char *nm = "DEVICES"; int k, eq = 1;
            for (k = 0; k < 7; k++) if (col[1][k] != nm[k]) eq = 0;
            if (eq && t[3] >= 1 && t[3] <= 6) found_root = col_int(col[3], t[3]);
        }
    } else if (nc >= 2 && t[1] >= 13 && (t[1] & 1)) {
        u32 n = col_len(t[1]), k;
        char ip[16];
        if (n > 15) return;
        for (k = 0; k < n; k++) ip[k] = (char)col[1][k];
        ip[n] = 0;
        if (!ip_ok(ip, (int)n)) return;
        row_idx++;
        if (rowid == want_id) for (k = 0; k <= n; k++) found_ip[k] = ip[k];
        if (row_idx == want_id) for (k = 0; k <= n; k++) nth_ip[k] = ip[k];
    }
}
static void walk(u32 page, int mode, int depth)
{
    const unsigned char *p, *hdr;
    u32 type, ncell, i;
    if (page < 1 || depth > 6 || (page * pgsz) > dblen) return;
    p = db + (page - 1) * pgsz;
    hdr = p + (page == 1 ? 100 : 0);
    type = hdr[0];
    ncell = be16(hdr + 3);
    if (type == 0x05) {
        for (i = 0; i < ncell; i++) walk(be32(p + be16(hdr + 12 + 2 * i)), mode, depth + 1);
        walk(be32(hdr + 8), mode, depth + 1);
    } else if (type == 0x0d) {
        for (i = 0; i < ncell; i++) {
            u32 off = be16(hdr + 8 + 2 * i), plen, rowid;
            if (off >= pgsz) continue;
            off += varint(p + off, &plen);
            off += varint(p + off, &rowid);
            if (off + plen > pgsz) continue;   /* overflow pages: not needed for these tables */
            visit_row(mode, rowid, p + off, plen);
        }
    }
}
/* IP of camera number n from the controller's camera list; length or 0 */
static int camera_ip(u32 n, char *ip)
{
    long f = sys(SYS_open, (long)"/mnt/mtd/param/config/devices.db", 0, 0, 0, 0, 0), r;
    int k;
    if (f < 0) return 0;
    dblen = 0;
    while (dblen < sizeof(db) && (r = sys(SYS_read, f, (long)(db + dblen), sizeof(db) - dblen, 0, 0, 0)) > 0) dblen += (u32)r;
    sys(SYS_close, f, 0, 0, 0, 0, 0);
    if (dblen < 512) return 0;
    pgsz = be16(db + 16); if (pgsz == 1) pgsz = 65536;
    found_root = 0; found_ip[0] = nth_ip[0] = 0; row_idx = 0; want_id = n;
    walk(1, 0, 0);
    if (!found_root) return 0;
    walk(found_root, 1, 0);
    {
        const char *s = found_ip[0] ? found_ip : nth_ip;
        for (k = 0; s[k]; k++) ip[k] = s[k];
        ip[k] = 0;
        return k;
    }
}
/* 1 = the camera list was read and has no camera with this number (the screen program goes by the number; asked for a
 * missing one it closes the picture and says nothing) */
static int cam_missing(u32 n)
{
    char ip[16];
    camera_ip(n, ip);
    return dblen >= 512 && found_root && !found_ip[0];
}
/* record camera n as selected; returns 1 if its IP was found */
static int set_selected(u32 n)
{
    char ip[16];
    int len = camera_ip(n, ip);
    long f;
    if (!len) return 0;
    f = sys(SYS_open, (long)SELFILE ".new", 01 | 0100 | 01000, 0644, 0, 0, 0);
    if (f < 0) return 0;
    {
        char line[40], num[12];
        long mt = mtime_of(LASTDEV);
        int p = 0, k, m = utoa(mt < 0 ? 0 : (u32)mt, num);
        for (k = 0; k < len; k++) line[p++] = ip[k];
        line[p++] = ' ';
        for (k = 0; k < m; k++) line[p++] = num[k];
        line[p++] = '\n';
        sys(SYS_write, f, (long)line, p, 0, 0, 0);
    }
    sys(SYS_close, f, 0, 0, 0, 0, 0);
    sys(SYS_rename, (long)SELFILE ".new", (long)SELFILE, 0, 0, 0, 0);
    return 1;
}

static int selected_is_on(void)
{
    char ip[16], p[40], c = 0;
    int n = cur_ip(ip);
    long f;
    if (!n || !state_path(ip, n, p)) return 0;
    f = sys(SYS_open, (long)p, 0, 0, 0, 0, 0);
    if (f < 0) return 0;
    sys(SYS_read, f, (long)&c, 1, 0, 0, 0);
    sys(SYS_close, f, 0, 0, 0, 0, 0);
    return c == '1';
}


/* ---- camera list editing (web page) ---- */
/* the compiler emits these for struct copies; no libc here */
void *memcpy(void *d, const void *s, unsigned int n) { unsigned char *a = d; const unsigned char *b = s; while (n--) *a++ = *b++; return d; }
void *memset(void *d, int c, unsigned int n) { unsigned char *a = d; while (n--) *a++ = (unsigned char)c; return d; }
void *memmove(void *d, const void *s, unsigned int n) { unsigned char *a = d; const unsigned char *b = s; if (a < b) while (n--) *a++ = *b++; else { a += n; b += n; while (n--) *--a = *--b; } return d; }
#include "camdb.h"
#ifdef FIND_TEST   /* "ptzosd findtest" in a folder of its own: never the real camera list or controller program */
#define DEVDB "devices.db"
#define FIND_ETC "etc/"
#else
#define DEVDB "/mnt/mtd/param/config/devices.db"
#endif
static unsigned char edb[65536];
static int json_mode;
static void outu(u32 v);
static void outn_json(const char *k, u32 v) { out("\""); out(k); out("\":"); outu(v); out(","); }
static void json_err(const char *msg);
static void cmsg(const char *m) { if (json_mode) json_err(m); else out(m); }
static struct camdb cdb;
static void outu(u32 v) { char b[12]; int n = utoa(v, b); b[n] = 0; out(b); }
static int cam_open(void)
{
    long f = sys(SYS_open, (long)DEVDB, 0, 0, 0, 0, 0), r;
    cdb.db = edb; cdb.len = 0;
    if (f < 0) { if (!json_mode) out("error: cannot open camera list\n"); return -1; }
    while (cdb.len < sizeof(edb) && (r = sys(SYS_read, f, (long)(edb + cdb.len), sizeof(edb) - cdb.len, 0, 0, 0)) > 0) cdb.len += (u32)r;
    sys(SYS_close, f, 0, 0, 0, 0, 0);
    r = camdb_load(&cdb);
    if (r) { if (json_mode) return -1; out("error: camera list format not recognised ("); outu((u32)-r); out(")\n"); return -1; }
    return 0;
}
static int write_file(const char *path, const unsigned char *b, u32 n)
{
    long f = sys(SYS_open, (long)path, 01 | 0100 | 01000, 0700, 0, 0, 0);
    u32 done = 0;
    if (f < 0) return -1;
    while (done < n) { long w = sys(SYS_write, f, (long)(b + done), n - done, 0, 0, 0); if (w <= 0) { sys(SYS_close, f, 0, 0, 0, 0, 0); return -1; } done += (u32)w; }
    sys(SYS_fsync, f, 0, 0, 0, 0, 0);
    sys(SYS_close, f, 0, 0, 0, 0, 0);
    return 0;
}
static int cam_commit(void)
{
    static unsigned char orig[65536];
    u32 i, n = cdb.len;
    long r;
    if (exists(DEVDB "-journal")) { cmsg("error: the controller is writing the camera list, try again\n"); return 1; }
    for (i = 0; i < n; i++) orig[i] = edb[i];
    r = camdb_store(&cdb);
    if (r) { cmsg("error: camera list is full\n"); return 1; }
    if (write_file(DEVDB ".bak", orig, n) || write_file(DEVDB ".new", edb, n)) { cmsg("error: could not write\n"); return 1; }
    if (sys(SYS_rename, (long)DEVDB ".new", (long)DEVDB, 0, 0, 0, 0) < 0) { cmsg("error: could not replace\n"); return 1; }
    sys(36 /* sync */, 0, 0, 0, 0, 0, 0);
    return 0;
}
static int cam_open_quiet(void);
static int cam_commit_quiet(void);
static void cam_list(void)
{
    int i;
    for (i = 0; i < cdb.n; i++) {
        outu(cdb.c[i].id); out("|"); out(cdb.c[i].ip); out("|"); outu(cdb.c[i].port); out("|");
        out(cdb.c[i].user); out("|"); out(cdb.c[i].pass[0] ? "1" : "0"); out("\n");
    }
}
static void json_err(const char *msg);
static const char *put_err(int r)
{
    switch (r) {
    case -30: return "error: invalid IP address\n";
    case -31: return "error: port must be 1-65535\n";
    case -32: return "error: user name / password: letters, digits and . _ - @ ! # % ^ * + = ~ only, up to 31\n";
    case -33: return "error: camera number too large\n";
    case -34: return "error: another camera already has that IP address\n";
    case -35: return "error: camera list is full\n";
    }
    return "error: could not save\n";
}


/* camform: the web page's save/delete request (form body on stdin, urlencoded). JSON reply. */
static int hexv(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
static int form_get(const char *body, const char *key, char *val, int max)
{
    int i = 0, kl = slen(key);
    while (body[i]) {
        int k, match = 1, o = 0;
        for (k = 0; k < kl; k++) if (body[i + k] != key[k]) { match = 0; break; }
        if (match && body[i + kl] == '=') {
            i += kl + 1;
            while (body[i] && body[i] != '&') {
                char c = body[i];
                if (c == '+') c = ' ';
                else if (c == '%' && hexv(body[i + 1]) >= 0 && hexv(body[i + 2]) >= 0) { c = (char)(hexv(body[i + 1]) * 16 + hexv(body[i + 2])); i += 2; }
                if (o >= max - 1) return -1;
                val[o++] = c; i++;
            }
            val[o] = 0;
            return o;
        }
        while (body[i] && body[i] != '&') i++;
        if (body[i] == '&') i++;
    }
    val[0] = 0;
    return -1;
}
static void json_err(const char *msg)
{
    int i;
    out("{\"ok\":false,\"error\":\"");
    if (msg[0] == 'e' && msg[5] == ':') msg += 7;     /* strip "error: " */
    for (i = 0; msg[i] && msg[i] != '\n'; i++) {
        char c[2]; c[0] = msg[i] == '"' ? '\'' : msg[i]; c[1] = 0; out(c);
    }
    out("\"}");
}
static int srv_set(u32 cmd, const unsigned char *body, int blen);
static int camdb_find(u32 id) { int i; for (i = 0; i < cdb.n; i++) if (cdb.c[i].id == id) return i; return -1; }
/* send one camera to the controller program's socket as its 92-byte record:
 * u32 id, u32 type, char domain[16], u32 port, char username[32], char password[32] */
static int cam_tell(u32 cmd, u32 id)
{
    unsigned char r[92];
    int i = camdb_find(id), k;
    if (i < 0) return -1;
#ifdef FIND_TEST
    return -1;
#endif
    for (k = 0; k < 92; k++) r[k] = 0;
    ((u32 *)r)[0] = cdb.c[i].id; ((u32 *)r)[1] = cdb.c[i].type; ((u32 *)r)[6] = cdb.c[i].port;
    for (k = 0; k < 15 && cdb.c[i].ip[k]; k++) r[8 + k] = (unsigned char)cdb.c[i].ip[k];
    for (k = 0; k < 31 && cdb.c[i].user[k]; k++) r[28 + k] = (unsigned char)cdb.c[i].user[k];
    for (k = 0; k < 31 && cdb.c[i].pass[k]; k++) r[60 + k] = (unsigned char)cdb.c[i].pass[k];
    return srv_set(cmd, r, 92);
}
static int cam_form(void)
{
    static char body[2048];
    char act[8], id[8], ip[20], port[8], user[40], pass[40], keep[4];
    long n = 0, r;
    while (n < (long)sizeof(body) - 1 && (r = sys(SYS_read, 0, (long)(body + n), sizeof(body) - 1 - n, 0, 0, 0)) > 0) n += r;
    body[n] = 0;
    if (form_get(body, "action", act, sizeof(act)) < 0) { json_err("missing action"); return 1; }
    if (form_get(body, "id", id, sizeof(id)) < 0) id[0] = 0;
    if (cam_open_quiet()) { json_err("camera list format not recognised"); return 1; }
    if (streq(act, "del")) {
        u32 di = parse_u(id, 4);
        int live;
        if (camdb_find(di) < 0) { json_err("no such camera"); return 1; }
        live = cam_tell(3, di) == 0;              /* the controller program deletes it and updates its own list */
        camdb_del(&cdb, di);
        if (!live && cam_commit_quiet()) return 1;
        out(live ? "{\"ok\":true,\"live\":true}" : "{\"ok\":true,\"live\":false}");
        return 0;
    }
    if (streq(act, "save")) {
        int rr;
        if (form_get(body, "ip", ip, sizeof(ip)) < 0 || form_get(body, "port", port, sizeof(port)) < 0
            || form_get(body, "user", user, sizeof(user)) < 0) { json_err("missing or too long field"); return 1; }
        if (form_get(body, "keep", keep, sizeof(keep)) < 0) keep[0] = 0;
        if (form_get(body, "pass", pass, sizeof(pass)) < 0 && !keep[0]) { json_err("password too long"); return 1; }
        u32 pi = parse_u(id, 4);
        int existed = pi && camdb_find(pi) >= 0, live;
        rr = camdb_put(&cdb, pi, ip, parse_u(port, 6), user, keep[0] == '1' ? 0 : pass);
        if (rr < 0) { json_err(put_err(rr)); return 1; }
        /* tell the controller program (2 = change, 5 = add): it saves the list and uses it at once.
         * Writing the file ourselves only takes effect after a restart, so that is the fallback. */
        live = cam_tell(existed ? 2 : 5, (u32)rr) == 0;
        if (!live && cam_commit_quiet()) return 1;
        out("{\"ok\":true,\"id\":"); outu((u32)rr); out(live ? ",\"live\":true}" : ",\"live\":false}");
        return 0;
    }
    json_err("unknown action");
    return 1;
}
static int cam_open_quiet(void) { json_mode = 1; return cam_open(); }
static int cam_commit_quiet(void) { json_mode = 1; return cam_commit(); }

/* preset mode: type CALL PRESET, n, ENTER (tagged, so the button hook passes them through) */
#define PRESETMODE "/tmp/ptzpreset"
static const char *const mode_files[4] = { "/tmp/ptzpreset", "/tmp/ptzpatrol", "/tmp/ptzpattern", "/tmp/ptzscene" };
#define SCENE_ARM "/tmp/ptzscene.arm"   /* CALL PRESET held long enough: the hook switches to scene mode on release */
#define SCENES "/mnt/mtd/oem/etc/ptzpat/scenes.txt"
static int hexbyte(const char *h)
{
    int v = 0, i;
    for (i = 0; i < 2 && h[i]; i++) {
        char c = h[i];
        v = v * 16 + (c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : 0);
    }
    return v;
}
static int type_preset(int n, unsigned char callkey, unsigned char zerokey)
{
    long tty;
    int rc;
    tty = sys(SYS_open, (long)"/dev/ttyAMA2", 2 | 0400, 0, 0, 0, 0);
    if (tty < 0) return 3;
    type_lock();
    rc = press(tty, callkey);
    if (n >= 10) rc |= press(tty, digit_key[1]) | press(tty, zerokey ? zerokey : digit_key[0]);
    else rc |= press(tty, digit_key[n]);
    rc |= press(tty, KEY_ENTER);
    type_unlock();
    sys(SYS_close, tty, 0, 0, 0, 0, 0);
    return rc ? 4 : 0;
}

/* ---- controller-side patterns (any camera) ----
 * SET PATTERN n (handled in ptzkeys.c): "patstart n" saves the start point as preset 90+n (10 -> 90)
 * on the selected camera; the hook records joystick (FF 02 / FF 03) and zoom/focus key frames with
 * times into /tmp/ptzpat.rec; "patsave n" keeps it as /mnt/mtd/oem/etc/ptzpat/<camera ip>_<n>.rec.
 * "pattern n" in pattern mode: if that file exists for the selected camera, go to the start preset
 * and replay the moves in a loop until /tmp/ptzplay no longer holds our pid (any key removes it). */
#define PAT_ARM  "/tmp/ptzpatarm"
#define PATROL_SET "/tmp/ptzpatrolset"   /* SET PATROL in progress (ptzkeys.c) */
#define PAT_REC  "/tmp/ptzrec"
#define PAT_PLAY "/tmp/ptzplay"
#define PLAY_FIX "/tmp/ptzplay.fix"   /* "PTZPAT2": recorded with the button hook's fix for ignored speeds, so play it with the fix */
#define PAT_TMP  "/tmp/ptzpat.rec"
#define PAT_HOLD "/tmp/ptzhold.pat"   /* number key still down (ptzkeys.c) */
#define PAT_LOOP "/tmp/ptzpatloop"    /* held long enough: keep looping */
#define PAT_PROG "/tmp/ptzplay.prog"  /* player -> badge: "S" going to start, "P <t0 ms> <length ms> [step steps]" playing */
#define PAT_PLAYT "/tmp/ptzplay.patrol"   /* the playing item is a patrol (teal banner) */
/* A pattern or patrol normally talks to its camera directly (drv_*), so it goes on when another camera is selected, and every
 * camera can have one of its own at the same time. Camera n's (0: not in the list) owns PAT_RUN ".n" instead of PAT_PLAY:
 * "<pid> <camera ip> <1 patrol, 2 pattern> <number>". The button hook leaves them alone when a camera is chosen and asks
 * "ptzosd runkey" about every other key: that ends the one of the selected camera. Beside it: ".n.prog" as PAT_PROG, ".n.loop"
 * as PAT_LOOP, ".n.by" as SLOWBY, ".n.busy" ("<pid> <ip>") until the player has really let go of the camera.
 * PAT_RUN itself only says that there has been one since the start (nobody needs to look for the others without it).
 * PAT_PLAY is left to slow preset moves and to cameras that do not take the direct commands (old way: typed into the panel,
 * for the selected camera, stops at any key). */
#define PAT_RUN  "/tmp/ptzrun"
#define RUN_N 10
static int direct_run;   /* this process is a player that owns a PAT_RUN file */
static int run_slot;     /* its n; for a badge: the selected camera's */
static const char *rf(int n, const char *ext)   /* PAT_RUN ".n" ext; good for the next 3 calls */
{
    static char b[4][32]; static int t; char *p = b[t = (t + 1) & 3]; const char *c = PAT_RUN "."; int k = 0;
    while (*c) p[k++] = *c++;
    p[k++] = (char)('0' + n);
    while (*ext) p[k++] = *ext++;
    p[k] = 0;
    return p;
}
static int rd_text(const char *p, char *b, int max);
static void wr_text(const char *p, const char *a, const char *b, const char *c);
/* Speed dials of a pattern: every stick and zoom frame is multiplied by them, so they belong to the recording.
 * <ip>_<n>.spd, one line per setting: "<ms> <pan 1-8><zoom 1-8>"; the first is the start of the recording, the others are
 * dial changes during it (same clock as the first). */
#define PAT_SPD_TMP "/tmp/ptzpat.spd"
#define PSPD_MAX 128
#define SPEEDS "/tmp/ptzspeeds"
static void pat_spd_note(const char *two, int first);
static void play_end(int n, int kind, int finished);
static void prog_write(const char *line)
{
    long f; int k = 0;
    if (direct_run) { wr_text(rf(run_slot, ".prog"), line, 0, 0); return; }
    f = sys(SYS_open, (long)PAT_PROG ".new", 01 | 0100 | 01000, 0644, 0, 0, 0);
    if (f < 0) return;
    while (line[k]) k++;
    sys(SYS_write, f, (long)line, k, 0, 0, 0);
    sys(SYS_close, f, 0, 0, 0, 0, 0);
    sys(SYS_rename, (long)PAT_PROG ".new", (long)PAT_PROG, 0, 0, 0, 0);
}
static u32 udiv(u32 a, u32 b)   /* no libgcc here: shift-subtract division */
{
    u32 q = 0, r = 0;
    int i;
    if (!b) return 0;
    for (i = 31; i >= 0; i--) { r = (r << 1) | ((a >> i) & 1); if (r >= b) { r -= b; q |= 1u << i; } }
    return q;
}
#define PAT_DIR  "/mnt/mtd/oem/etc/ptzpat"
#define PAT_MAX  3000   /* records of 10 bytes: u32 ms (little endian) + 6-byte frame */
static unsigned char patbuf[8 + PAT_MAX * 10];
static u32 now_ms(void)
{
    long ts[2];   /* CLOCK_MONOTONIC: the clock itself jumps when the time arrives from the internet */
    sys(SYS_clock_gettime, 1, (long)ts, 0, 0, 0, 0);
    return (u32)ts[0] * 1000 + (u32)(((unsigned long long)(u32)ts[1] * 4295ULL) >> 32);
}
static int pat_preset(int n) { return n >= 10 ? 90 : 90 + n; }
static int pat_path(int n, char *p)   /* PAT_DIR/<ip>_<n>.rec for the selected camera */
{
    char ip[16];
    int len = cur_ip(ip), k = 0, i;
    const char *d = PAT_DIR "/";
    if (!len) return 0;
    for (i = 0; d[i]; i++) p[k++] = d[i];
    for (i = 0; i < len; i++) p[k++] = ip[i];
    p[k++] = '_';
    k += utoa((u32)n, p + k);
    p[k++] = '.'; p[k++] = 'r'; p[k++] = 'e'; p[k++] = 'c'; p[k] = 0;
    return 1;
}
/* type <callkey> <two-digit number> ENTER */
static int type_key_num(unsigned char callkey, int num)
{
    long tty = sys(SYS_open, (long)"/dev/ttyAMA2", 2 | 0400, 0, 0, 0, 0);
    int rc, tens = 0, hund = 0;
    if (tty < 0) return 3;
    while (num >= 100) { num -= 100; hund++; }   /* presets up to 255: three digits */
    while (num >= 10) { num -= 10; tens++; }
    type_lock();
    rc = press(tty, callkey);
    if (hund) rc |= press(tty, digit_key[hund]);
    if (hund || tens) rc |= press(tty, digit_key[tens]);
    rc |= press(tty, digit_key[num]);
    rc |= press(tty, KEY_ENTER);
    type_unlock();
    sys(SYS_close, tty, 0, 0, 0, 0, 0);
    return rc ? 4 : 0;
}
static int raw6(long tty, const unsigned char *f)
{
    unsigned char g[6];
    int i;
    for (i = 0; i < 6; i++) g[i] = f[i];
    if (g[1] == 0x01) { g[4] = KEY_TAG; g[5] = (unsigned char)(g[1] + g[2] + g[3] + g[4]); }   /* our key: hook lets it pass */
    for (i = 0; i < 6; i++)
        if (sys(SYS_ioctl, tty, TIOCSTI, (long)&g[i], 0, 0, 0) < 0) return -1;
    return 0;
}
static u32 mypid_s(char *b) { return (u32)utoa((u32)sys(SYS_getpid, 0, 0, 0, 0, 0, 0), b); }
static int owns(const char *file, const char *pid)   /* the file starts with this process number */
{
    char got[48]; int k = 0;
    if (rd_text(file, got, sizeof(got)) < 1) return 0;
    while (pid[k] && got[k] == pid[k]) k++;
    return k && !pid[k] && (got[k] < '0' || got[k] > '9');
}
static int still_mine(void)
{
    char want[12];
    want[mypid_s(want)] = 0;
    return owns(direct_run ? rf(run_slot, "") : PAT_PLAY, want);
}
static int wait_mine(u32 until)   /* 1 = reached, 0 = stopped */
{
    for (;;) {
        u32 t = now_ms();
        if (!still_mine()) return 0;
        if ((int)(until - t) <= 0) return 1;
        msleep((int)(until - t) > 40 ? 40 : until - t);
    }
}
static void pat_stopall(long tty)
{
    static const unsigned char s2[6] = { 0xff, 0x02, 0x01, 0x00, 0x00, 0x03 }, s3[6] = { 0xff, 0x03, 0x01, 0x00, 0x00, 0x04 };
    static const unsigned char keys[4] = { 0x07, 0x08, 0x0f, 0x10 };
    unsigned char f[6];
    int i;
    raw6(tty, s2); msleep(20); raw6(tty, s3); msleep(20);
    for (i = 0; i < 4; i++) { f[0] = 0xff; f[1] = 1; f[2] = keys[i]; f[3] = 0; f[4] = 0; f[5] = 0; raw6(tty, f); msleep(20); }
}
static long long ipv4(const char *s);
/* ---- camera arrival (ONVIF GetStatus on the camera's ONVIF port, no login needed on these cameras) ----
 * The cameras always report MoveStatus IDLE, so "arrived" = the reported pan/tilt/zoom stopped changing. */
static int cam_onvif(char *ip, u32 *port)   /* selected camera's IP and ONVIF port (devices.db, default 81) */
{
    int len = cur_ip(ip), i;
    *port = 81;
    if (!len) return 0;
    json_mode = 1;
    if (cam_open() == 0)
        for (i = 0; i < cdb.n; i++) if (streq(cdb.c[i].ip, ip)) { if (cdb.c[i].port) *port = cdb.c[i].port; break; }
    return 1;
}
/* HTTP/1.0 POST to ip:port, whole reply (headers too) into rep; returns its length or -1. 1 s timeouts. */
static int http_req(int post, const char *ip, u32 port, const char *path, const char *ctype, const char *body, char *rep, int rmax);
static int http_post(const char *ip, u32 port, const char *path, const char *ctype, const char *body, char *rep, int rmax)
{ return http_req(1, ip, port, path, ctype, body, rep, rmax); }
static int http_req(int post, const char *ip, u32 port, const char *path, const char *ctype, const char *body, char *rep, int rmax)
{
    static char req[1600];
    struct { unsigned short fam, port; u32 addr; char z[8]; } sa;
    long tv[2], fd;
    long long a = ipv4(ip);
    int k = 0, i, got = 0, bl = slen(body);
    const char *h[4];
    if (a < 0 || bl > 1300) return -1;
    h[0] = post ? "POST " : "GET "; h[1] = " HTTP/1.0\r\nHost: "; h[2] = "\r\nContent-Type: "; h[3] = "\r\nContent-Length: ";
    for (i = 0; h[0][i]; i++) req[k++] = h[0][i];
    for (i = 0; path[i] && k < 200; i++) req[k++] = path[i];
    for (i = 0; h[1][i]; i++) req[k++] = h[1][i];
    for (i = 0; ip[i]; i++) req[k++] = ip[i];
    if (post) {
        for (i = 0; h[2][i]; i++) req[k++] = h[2][i];
        for (i = 0; ctype[i] && k < 300; i++) req[k++] = ctype[i];
        for (i = 0; h[3][i]; i++) req[k++] = h[3][i];
        k += utoa((u32)bl, req + k);
    }
    req[k++] = '\r'; req[k++] = '\n'; req[k++] = '\r'; req[k++] = '\n';
    if (post) for (i = 0; body[i]; i++) req[k++] = body[i];
    fd = sys(SYS_socket, 2 /* AF_INET */, 1 /* SOCK_STREAM */, 0, 0, 0, 0);
    if (fd < 0) return -1;
    tv[0] = 1; tv[1] = 0;
    sys(SYS_setsockopt, fd, 1, 20 /* SO_RCVTIMEO */, (long)tv, sizeof(tv), 0);
    sys(SYS_setsockopt, fd, 1, 21 /* SO_SNDTIMEO, also limits connect */, (long)tv, sizeof(tv), 0);
    for (i = 0; i < 8; i++) sa.z[i] = 0;
    sa.fam = 2; sa.port = (unsigned short)(((port & 255) << 8) | ((port >> 8) & 255));
    sa.addr = (u32)(((a >> 24) & 255) | (((a >> 16) & 255) << 8) | (((a >> 8) & 255) << 16) | ((a & 255) << 24));
    if (sys(SYS_connect, fd, (long)&sa, sizeof(sa), 0, 0, 0) < 0 || sys(SYS_write, fd, (long)req, k, 0, 0, 0) != k) {
        sys(SYS_close, fd, 0, 0, 0, 0, 0); return -1;
    }
    for (;;) { long r = sys(SYS_read, fd, (long)(rep + got), rmax - 1 - got, 0, 0, 0); if (r <= 0) break; got += (int)r; if (got >= rmax - 1) break; }
    sys(SYS_close, fd, 0, 0, 0, 0, 0);
    rep[got] = 0;
    return got;
}
static int onvif_pos(const char *ip, u32 port, char *key, int kmax)   /* 0 = ok, key = position text */
{
    static char rep[4096];
    static const char body[] = "<?xml version=\"1.0\" encoding=\"UTF-8\"?><s:Envelope xmlns:s=\"http://www.w3.org/2003/05/soap-envelope\" "
        "xmlns:tptz=\"http://www.onvif.org/ver20/ptz/wsdl\"><s:Body><tptz:GetStatus><tptz:ProfileToken>mainStream_Profile_Token"
        "</tptz:ProfileToken></tptz:GetStatus></s:Body></s:Envelope>";
    int i, kn = 0;
    if (http_post(ip, port, "/onvif/PTZ", "application/soap+xml; charset=utf-8", body, rep, sizeof(rep)) <= 0) return -1;
    /* key = the values of every x="..." / y="..." inside <tt:Position> */
    for (i = 0; rep[i] && !(rep[i] == 'P' && rep[i + 1] == 'o' && rep[i + 2] == 's' && rep[i + 3] == 'i' && rep[i + 4] == 't' && rep[i + 5] == 'i'); i++) ;
    for (; rep[i] && kn < kmax - 1; i++) {
        if (rep[i] == '/' && rep[i + 1] == 't' && rep[i + 2] == 't' && rep[i + 3] == ':' && rep[i + 4] == 'P' && rep[i + 5] == 'o') break;
        if ((rep[i] == 'x' || rep[i] == 'y') && rep[i + 1] == '=' && rep[i + 2] == '"') {
            i += 3;
            while (rep[i] && rep[i] != '"' && kn < kmax - 2) key[kn++] = rep[i++];
            key[kn++] = ',';
        }
    }
    key[kn] = 0;
    return kn ? 0 : -1;
}
/* send the camera to "pan,tilt,zoom," (as onvif_pos gives it) with ONVIF AbsoluteMove; 0 = sent */
static int onvif_absmove(const char *ip, u32 port, const char *key, const char *speed)   /* speed "0.1" or 0 */
{
    static char body[1300], rep[2000];
    static const char *part[] = {
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?><s:Envelope xmlns:s=\"http://www.w3.org/2003/05/soap-envelope\" "
        "xmlns:tptz=\"http://www.onvif.org/ver20/ptz/wsdl\" xmlns:tt=\"http://www.onvif.org/ver10/schema\"><s:Body>"
        "<tptz:AbsoluteMove><tptz:ProfileToken>mainStream_Profile_Token</tptz:ProfileToken><tptz:Position><tt:PanTilt x=\"",
        "\" y=\"", "\"/><tt:Zoom x=\"", "\"/></tptz:Position>" };
    static const char *tail = "</tptz:AbsoluteMove></s:Body></s:Envelope>";
    int k = 0, i, f = 0, j;
    for (j = 0; part[0][j]; j++) body[k++] = part[0][j];
    for (i = 0; key[i] && f < 3; i++) {
        char c = key[i];
        if (c == ',') { f++; for (j = 0; part[f][j]; j++) body[k++] = part[f][j]; continue; }
        if (!((c >= '0' && c <= '9') || c == '.' || c == '-' || c == 'e' || c == 'E' || c == '+')) return -1;
        if (k > 800) return -1;
        body[k++] = c;
    }
    if (f != 3) return -1;
    if (!speed) speed = "1";   /* without one the camera takes the speed of the move before, which may have been a slow one */
    {   /* how fast to get there (0..1); the camera honours it on AbsoluteMove, not on GotoPreset */
        const char *sp[] = { "<tptz:Speed><tt:PanTilt x=\"", "\" y=\"", "\"/><tt:Zoom x=\"", "\"/></tptz:Speed>" };
        for (f = 0; f < 4; f++) {
            for (j = 0; sp[f][j]; j++) body[k++] = sp[f][j];
            if (f < 3) for (j = 0; speed[j] && j < 8; j++) body[k++] = speed[j];
        }
    }
    for (j = 0; tail[j]; j++) body[k++] = tail[j];
    body[k] = 0;
    return http_post(ip, port, "/onvif/PTZ", "application/soap+xml; charset=utf-8", body, rep, sizeof(rep)) > 0 ? 0 : -1;
}
/* stop an AbsoluteMove: the camera ignores ONVIF Stop, VISCA stop and the joystick until it has arrived, but a new move to
 * where it is now ends it at once (and puts the remembered speed back to full) */
static void cam_halt(const char *ip, u32 port) { char here[96]; if (!onvif_pos(ip, port, here, sizeof(here))) onvif_absmove(ip, port, here, 0); }
/* real tracking state: the camera's own web page reads /data/track.conf with param.cgi?get_path (POST,
 * no login) and shows common.track="1" as on. Returns 1 on, 0 off, -1 no answer / not this kind of camera. */
/* VISCA tracking status (81 09 7E 11 54 FF -> 90 50 02 FF on / 03 off): 1 on, 0 off, -1 no answer */
static int track_visca(const char *ip)
{
    static const unsigned char q[] = { 0x81, 0x09, 0x7e, 0x11, 0x54, 0xff };
    unsigned char r[24];
    struct { unsigned short fam, port; u32 addr; char z[8]; } sa;
    long fd, tv[2], n;
    long long a;
    int k, res = -1;
    if ((a = ipv4(ip)) < 0) return -1;
    fd = sys(SYS_socket, 2, 2 /* SOCK_DGRAM */, 0, 0, 0, 0);
    if (fd < 0) return -1;
    tv[0] = 0; tv[1] = 400000;
    sys(SYS_setsockopt, fd, 1, 20 /* SO_RCVTIMEO */, (long)tv, sizeof(tv), 0);
    for (k = 0; k < 8; k++) sa.z[k] = 0;
    sa.fam = 2; sa.port = (unsigned short)(((1259 & 255) << 8) | (1259 >> 8));
    sa.addr = (u32)(((a >> 24) & 255) | (((a >> 16) & 255) << 8) | (((a >> 8) & 255) << 16) | ((a & 255) << 24));
    if (sys(SYS_connect, fd, (long)&sa, sizeof(sa), 0, 0, 0) == 0 && sys(SYS_write, fd, (long)q, 6, 0, 0, 0) == 6) {
        for (k = 0; k < 3; k++) {
            n = sys(SYS_read, fd, (long)r, sizeof(r), 0, 0, 0);
            if (n < 3) break;
            if ((r[1] & 0xf0) == 0x50) { res = r[2] == 2 ? 1 : r[2] == 3 ? 0 : -1; break; }
            if ((r[1] & 0xf0) == 0x60) break;
        }
    }
    sys(SYS_close, fd, 0, 0, 0, 0, 0);
    return res;
}
static int track_read(const char *ip)
{
    static char rep[3000];
    {   /* VISCA first (about 10 ms, a few bytes); the HTTP read below only if the camera does not answer it */
        int v = track_visca(ip);
        if (v >= 0) return v;
    }
    int n = http_post(ip, 80, "/cgi-bin/param.cgi?get_path", "application/x-www-form-urlencoded",
                      "path=%2Fdata%2Ftrack.conf", rep, sizeof(rep)), i;
    const char *k = "common.track=\"";
    for (i = 0; i < n; i++) {
        int j = 0;
        while (k[j] && rep[i + j] == k[j]) j++;
        if (!k[j]) return rep[i + j] == '1' ? 1 : rep[i + j] == '0' ? 0 : -1;
    }
    return -1;
}
/* "ptzosd trackpoll": read the selected camera's state into /tmp/ptztrack.<ip> (run every ~2 s by the
 * banner process). Skipped for 4 s after an F1/F2 wrote the file, so a slow camera cannot flip it back. */
/* camera's own name (param.cgi?get_device_conf, devname="..."), printable ASCII only; length or -1 */
#ifndef FIND_PORT
#define FIND_PORT 80
#endif
static int rd_text(const char *p, char *b, int max);
static int name_read(const char *ip, char *nm, int max)
{
#ifdef FIND_FAKE   /* tests: net/<ip> holds "<mac> <name>" */
    char fp[24] = "net/", ft[60]; int fi; for (fi = 0; ip[fi]; fi++) fp[4 + fi] = ip[fi]; fp[4 + fi] = 0;
    if (rd_text(fp, ft, sizeof(ft)) < 19) return -1;
    for (fi = 0; ft[18 + fi] && ft[18 + fi] != '\n' && fi < max - 1; fi++) nm[fi] = ft[18 + fi]; nm[fi] = 0; return fi;
#endif
    static char rep[2000];
    int n = http_req(0, ip, FIND_PORT, "/cgi-bin/param.cgi?get_device_conf", "", "", rep, sizeof(rep)), i, k = 0;
    const char *key = "devname=\"";
    for (i = 0; i < n; i++) {
        int j = 0;
        while (key[j] && rep[i + j] == key[j]) j++;
        if (key[j]) continue;
        i += j;
        while (i < n && rep[i] != '"' && rep[i] != '\n' && k < max - 1) { char c = rep[i++]; nm[k++] = (c >= 32 && c < 127) ? c : ' '; }
        while (k && nm[k - 1] == ' ') k--;
        nm[k] = 0;
        return k ? k : -1;
    }
    return -1;
}
#define NAMEF "/tmp/ptzname."
static int name_path(const char *ip, char *p)
{
    const char *pre = NAMEF; int k = 0, i;
    for (i = 0; pre[i]; i++) p[k++] = pre[i];
    for (i = 0; ip[i] && i < 15; i++) p[k++] = ip[i];
    p[k] = 0; return k;
}
/* ---- lens status over VISCA (UDP 1259; the cameras answer standard VISCA inquiries, no login) ----
 * Writes "fm fp ae eo el" to /tmp/ptzlens.<ip>: focus mode (2 auto, 3 manual), focus position (1398 near ..
 * 7356 far at the zoom tested), AE mode (0 auto, 3 manual, 10 shutter, 11 iris, 13 bright), exposure
 * compensation on (2) / off (3), level (0..14, 7 = 0), zoom position (0 wide .. 16384 tele).
 * Its mtime is the time of the last answer (the status pill only shows fresh values). */
static int visca_q(long fd, const unsigned char *q, int ql, u32 *val)
{
    unsigned char r[24];
    long n;
    int i;
    struct { unsigned short fam, port; u32 addr; char z[8]; } *sa = 0;
    (void)sa;
    if (sys(SYS_write, fd, (long)q, ql, 0, 0, 0) != ql) return -1;
    for (;;) {
        n = sys(SYS_read, fd, (long)r, sizeof(r), 0, 0, 0);
        if (n < 3) return -1;
        if ((r[1] & 0xf0) == 0x50) break;          /* completion with data (skip ack/other) */
    }
    *val = 0;
    for (i = 2; i < n - 1; i++) *val = (*val << 4) | (r[i] & 15);
    return 0;
}
/* Tracking on/off over VISCA (81 0A 11 54 02|03 FF, measured on the VX630A cameras: it switches the same
 * setting as param.cgi's autotracking). Runs in the request child: 0 = camera confirmed, else -1 (the child
 * then falls back to the HTTP request). url is "http://<ip>/...". */
static int visca_track(const char *url, int on)
{
    char ip[16];
    unsigned char q[6] = { 0x81, 0x0a, 0x11, 0x54, 0x02, 0xff }, r[24];
    struct { unsigned short fam, port; u32 addr; char z[8]; } sa;
    long fd, tv[2], n;
    long long a;
    int k, tries;
    for (k = 0; k < 15 && url[7 + k] && url[7 + k] != '/'; k++) ip[k] = url[7 + k];
    ip[k] = 0;
    if ((a = ipv4(ip)) < 0) return -1;
    if (!on) q[4] = 0x03;
    fd = sys(SYS_socket, 2, 2 /* SOCK_DGRAM */, 0, 0, 0, 0);
    if (fd < 0) return -1;
    tv[0] = 1; tv[1] = 0;
    sys(SYS_setsockopt, fd, 1, 20 /* SO_RCVTIMEO */, (long)tv, sizeof(tv), 0);
    for (k = 0; k < 8; k++) sa.z[k] = 0;
    sa.fam = 2; sa.port = (unsigned short)(((1259 & 255) << 8) | (1259 >> 8));
    sa.addr = (u32)(((a >> 24) & 255) | (((a >> 16) & 255) << 8) | (((a >> 8) & 255) << 16) | ((a & 255) << 24));
    if (sys(SYS_connect, fd, (long)&sa, sizeof(sa), 0, 0, 0) < 0 || sys(SYS_write, fd, (long)q, 6, 0, 0, 0) != 6) {
        sys(SYS_close, fd, 0, 0, 0, 0, 0); return -1;
    }
    for (tries = 0; tries < 4; tries++) {             /* ack (4x), then completion (5x) or error (6x) */
        n = sys(SYS_read, fd, (long)r, sizeof(r), 0, 0, 0);
        if (n < 3) break;
        if ((r[1] & 0xf0) == 0x50) { sys(SYS_close, fd, 0, 0, 0, 0, 0); return 0; }
        if ((r[1] & 0xf0) == 0x60) break;
    }
    sys(SYS_close, fd, 0, 0, 0, 0, 0);
    return -1;
}
/* joystick speed for the button hook (ptzkeys.c scales pan/tilt by it): 100 at wide .. 30 at full tele,
 * 100 when switched off on the web page or the camera does not answer */
#define SPEEDF "/tmp/ptzspeed"
#define ZSPEED_OFF "/mnt/mtd/oem/etc/ptzzoomspeed.off"
static int exists(const char *p);
static void speed_write(u32 zp, int ok)
{
    char t[8]; int n; long f;
    u32 pct = 100;
    if (ok && !exists(ZSPEED_OFF)) { if (zp > 16384) zp = 16384; pct = 100 - ((zp * 70) >> 14); }
    n = utoa(pct, t); t[n++] = '\n';
    f = sys(SYS_open, (long)SPEEDF ".n", 01 | 0100 | 01000, 0644, 0, 0, 0);
    if (f >= 0) { sys(SYS_write, f, (long)t, n, 0, 0, 0); sys(SYS_close, f, 0, 0, 0, 0, 0); sys(SYS_rename, (long)SPEEDF ".n", (long)SPEEDF, 0, 0, 0, 0); }
}
static int lens_poll(void)
{
    char ip[16], txt[48], lp[40];
    static const unsigned char qfm[] = { 0x81, 0x09, 0x04, 0x38, 0xff }, qfp[] = { 0x81, 0x09, 0x04, 0x48, 0xff },
        qae[] = { 0x81, 0x09, 0x04, 0x39, 0xff }, qeo[] = { 0x81, 0x09, 0x04, 0x3e, 0xff }, qel[] = { 0x81, 0x09, 0x04, 0x4e, 0xff },
        qzp[] = { 0x81, 0x09, 0x04, 0x47, 0xff };
    struct { unsigned short fam, port; u32 addr; char z[8]; } sa;
    long fd, tv[2];
    long long a;
    u32 fm, fp = 0, ae, eo = 3, el = 7, zp = 0;
    int k = 0, j, warn = 0;
    char tp[48];
    if (!cur_ip(ip) || (a = ipv4(ip)) < 0) return 1;
    fd = sys(SYS_socket, 2, 2 /* SOCK_DGRAM */, 0, 0, 0, 0);
    if (fd < 0) return 1;
    tv[0] = 0; tv[1] = 400000;
    sys(SYS_setsockopt, fd, 1, 20 /* SO_RCVTIMEO */, (long)tv, sizeof(tv), 0);
    for (j = 0; j < 8; j++) sa.z[j] = 0;
    sa.fam = 2; sa.port = (unsigned short)(((1259 & 255) << 8) | (1259 >> 8));
    sa.addr = (u32)(((a >> 24) & 255) | (((a >> 16) & 255) << 8) | (((a >> 8) & 255) << 16) | ((a & 255) << 24));
    if (sys(SYS_connect, fd, (long)&sa, sizeof(sa), 0, 0, 0) < 0 ||
        visca_q(fd, qfm, 5, &fm) || visca_q(fd, qae, 5, &ae)) { sys(SYS_close, fd, 0, 0, 0, 0, 0); speed_write(0, 0); return 1; }
    visca_q(fd, qfp, 5, &fp);
    { int zok = visca_q(fd, qzp, 5, &zp) == 0; speed_write(zp, zok); }
    if (ae == 0) { visca_q(fd, qeo, 5, &eo); if (eo == 2) visca_q(fd, qel, 5, &el); }
    sys(SYS_close, fd, 0, 0, 0, 0, 0);
    {   /* "fm fp ae eo el zp" */
        u32 v[6]; int n;
        v[0] = fm; v[1] = fp; v[2] = ae; v[3] = eo; v[4] = el; v[5] = zp;
        for (n = 0; n < 6; n++) { k += utoa(v[n], txt + k); txt[k++] = n < 5 ? ' ' : '\n'; }
        txt[k] = 0;
    }
    (void)warn;
    k = 0; { const char *pp = "/tmp/ptzlens."; for (j = 0; pp[j]; j++) lp[k++] = pp[j]; for (j = 0; ip[j]; j++) lp[k++] = ip[j]; lp[k] = 0; }
    for (j = 0; lp[j]; j++) tp[j] = lp[j];
    tp[j++] = '.'; tp[j++] = 'n'; tp[j] = 0;   /* write aside, then rename: a reader never sees a half file */
    fd = sys(SYS_open, (long)tp, 01 | 0100 | 01000, 0644, 0, 0, 0);
    if (fd >= 0) { sys(SYS_write, fd, (long)txt, slen(txt), 0, 0, 0); sys(SYS_close, fd, 0, 0, 0, 0, 0); sys(SYS_rename, (long)tp, (long)lp, 0, 0, 0, 0); }
    return 0;
}
/* ---- live status from the vision mixer (OSEE GoStream) ----
 * SWCONF holds the mixer's address; without that file all of this is off. "tally_run" (a child of the banner process) keeps
 * one connection to its TCP port 19010 and only ever sends "get" requests. A message is EB A6 00, length (u16, data + 2),
 * JSON {"id","type","value":[..]}, CRC-16/MODBUS. pgmTally / pvwTally list the sources on air / in preview (the mixer also
 * sends them by itself on every change), ndiSource n names the NDI camera ("ip:port") on input 4001 + n, and
 * multiSourceWindowSource the sources in the multi-window picture (5001).
 * TALLYF: "t <uptime>", then "<camera ip> <L|P|S>" per NDI input and per
 * wired input with a camera set in WIREDF: live, preview, standby. */
#ifdef FIND_TEST
#define SWCONF "ptzswitch"
#else
#define SWCONF "/mnt/mtd/oem/etc/ptzswitch"
#endif
#define TALLYF "/tmp/ptztally"
#define HOMEF "/tmp/ptzhomefix"                 /* exists while CALL HOME needs the noted home position (for the button hook) */
#define LIVEF "/tmp/ptzlive"                    /* exists while the selected camera is live (for the button hook) */
#define LIVEOFF "/mnt/mtd/oem/etc/ptzlive.off"  /* labels only: nothing is held back */
#define CONFIRM "/tmp/ptzconfirm"
#define LIVE_MS 3000
#define SW_PORT 19010
#define SW_IN 4                                 /* NDI inputs 4001..4004 */
#define SW_WI 4                                 /* wired inputs 1..4 (HDMI or SDI): the mixer cannot tell which camera is there */
#define SW_ALL (SW_IN + SW_WI)
#define WIREDF "/mnt/mtd/oem/etc/ptzwired"      /* so the user says it: "<camera ip or -> x4", inputs 1..4 */
static int rd_text(const char *p, char *b, int max);
static void wr_text(const char *p, const char *a, const char *b, const char *c);
static u32 uptime_s(void);
static u32 now_ms(void);
static long age_of(long t);
static u32 parse_u(const char *s, int n);
/* sources whose name in the mixer ("shortName", as its multiview shows it) is asked for the ON AIR tag */
#define SN_N 15
static const unsigned short sn_src[SN_N] = { 0, 1, 2, 3, 4, 4001, 4002, 4003, 4004, 3010, 3020, 5001, 1000, 2001, 2002 };
struct tly { int pgm[9], pvw[9], win[4]; char ip[SW_ALL][16], nm[SW_IN][32], sn[SN_N][12]; u32 got; };
static int tly_has(const int *l, int v) { int i; for (i = 0; i < 9 && l[i] >= 0; i++) if (l[i] == v) return 1; return 0; }
static int sw_src(int s) { return s < SW_IN ? 4001 + s : s - SW_IN + 1; }   /* slot -> source number in the mixer */
static const char *src_ip(const struct tly *t, int v)   /* the camera on source v, "" = none known */
{
    int s;
    for (s = 0; s < SW_ALL; s++) if (sw_src(s) == v) return t->ip[s];
    return "";
}
static void wired_read(struct tly *t)
{
    char b[SW_WI * 17 + 4]; int i = 0, s, k;
    if (rd_text(WIREDF, b, sizeof(b)) < 0) b[0] = 0;
    for (s = 0; s < SW_WI; s++) {
        while (b[i] == ' ') i++;
        for (k = 0; b[i] && b[i] != ' ' && b[i] != '\n'; i++) if (k < 15 && (b[i] == '.' || (b[i] >= '0' && b[i] <= '9'))) t->ip[SW_IN + s][k++] = b[i];
        t->ip[SW_IN + s][k] = 0;
    }
}
static int tly_on(const struct tly *t, const int *l, int src)
{
    int i;
    if (tly_has(l, src)) return 1;
    if (tly_has(l, 5001)) for (i = 0; i < 4; i++) if (t->win[i] == src) return 1;
    return 0;
}
static int tly_text(const struct tly *t, char *b)   /* the lines after "t <uptime>" */
{
    int s, k = 0, j;
    for (s = 0; s < SW_ALL; s++) {
        if (!t->ip[s][0]) continue;
        for (j = 0; t->ip[s][j]; j++) b[k++] = t->ip[s][j];
        b[k++] = ' ';
        b[k++] = tly_on(t, t->pgm, sw_src(s)) ? 'L' : tly_on(t, t->pvw, sw_src(s)) ? 'P' : 'S';
        b[k++] = '\n';
    }
    b[k] = 0;
    return k;
}
/* one JSON message */
static void tly_msg(struct tly *t, const char *m, int len)
{
    char id[28], str[2][64]; int num[9], nn = 0, ns = 0, i = 0, k;
    static const char kid[] = "\"id\"", kval[] = "\"value\"";
    id[0] = 0;
    for (; i + 4 < len; i++) { for (k = 0; k < 4 && m[i + k] == kid[k]; k++) ; if (k == 4) break; }
    for (i += 4; i < len && m[i] != '"'; i++) ;
    for (i++, k = 0; i < len && m[i] != '"' && k < 27; i++) id[k++] = m[i];
    id[k] = 0;
    for (; i + 7 < len; i++) { for (k = 0; k < 7 && m[i + k] == kval[k]; k++) ; if (k == 7) break; }
    while (i < len && m[i] != '[') i++;
    if (i >= len) return;
    str[0][0] = str[1][0] = 0;
    for (i++; i < len && m[i] != ']'; ) {
        if (m[i] == '"') {
            for (i++, k = 0; i < len && m[i] != '"'; i++) { if (m[i] == '\\') { i++; continue; } if (ns < 2 && k < 63) str[ns][k++] = m[i]; }
            if (ns < 2) str[ns++][k] = 0;
            i++;
        } else if (m[i] >= '0' && m[i] <= '9') {
            int v = 0;
            while (i < len && m[i] >= '0' && m[i] <= '9') { if (v < 1000000) v = v * 10 + (m[i] - '0'); i++; }
            if (nn < 8) num[nn++] = v;
        } else i++;
    }
    num[nn] = -1;
    if (streq(id, "pgmTally") || streq(id, "pvwTally")) {
        int *l = id[1] == 'g' ? t->pgm : t->pvw;
        for (k = 0; k <= nn; k++) l[k] = num[k];
        t->got |= id[1] == 'g' ? 1 : 2;
    } else if (streq(id, "shortName") && nn >= 1) {
        for (i = 0; i < SN_N; i++) if (sn_src[i] == num[0]) { for (k = 0; k < 11 && str[0][k]; k++) t->sn[i][k] = str[0][k] >= 32 && str[0][k] < 127 ? str[0][k] : ' '; t->sn[i][k] = 0; }
    } else if (streq(id, "multiSourceWindowSource") && nn >= 2 && num[0] < 4) t->win[num[0]] = num[1];
    else if (streq(id, "ndiSource") && nn >= 1 && num[0] < SW_IN) {
        for (k = 0; k < 15 && (str[1][k] == '.' || (str[1][k] >= '0' && str[1][k] <= '9')); k++) t->ip[num[0]][k] = str[1][k];
        t->ip[num[0]][k] = 0;
        for (k = 0; k < 31 && str[0][k] && !(str[0][k] == ' ' && str[0][k + 1] == '('); k++) t->nm[num[0]][k] = str[0][k];   /* "NAME (type, ...)" */
        t->nm[num[0]][k] = 0;
        t->got |= 4u << num[0];
    }
}
/* cut the received bytes into messages; returns how many bytes are left (moved to the front) */
static int tly_feed(struct tly *t, unsigned char *b, int n, int *msgs)
{
    int p = 0, i;
    for (;;) {
        int l;
        while (p < n && !(b[p] == 0xeb && (p + 1 >= n || b[p + 1] == 0xa6))) p++;
        if (n - p < 5) break;
        l = b[p + 3] | (b[p + 4] << 8);
        if (l < 2 || l > 6000) { p += 2; continue; }   /* not a header after all */
        if (n - p < 5 + l) break;
        tly_msg(t, (const char *)b + p + 5, l - 2);
        (*msgs)++;
        p += 5 + l;
    }
    for (i = p; i < n; i++) b[i - p] = b[i];
    return n - p;
}
static int tly_pack(unsigned char *b, const char *id, int idx)   /* {"id":"..","type":"get"[,"value":[n]]} */
{
    const char *a[4]; int k = 5, i, j; u32 c = 0xffff;
    a[0] = "{\"id\":\""; a[1] = id; a[2] = "\",\"type\":\"get\""; a[3] = idx >= 0 ? ",\"value\":[" : "}";
    for (i = 0; i < 4; i++) for (j = 0; a[i][j]; j++) b[k++] = (unsigned char)a[i][j];
    if (idx >= 0) { k += utoa((u32)idx, (char *)b + k); b[k++] = ']'; b[k++] = '}'; }
    b[0] = 0xeb; b[1] = 0xa6; b[2] = 0; b[3] = (unsigned char)((k - 3) & 255); b[4] = (unsigned char)((k - 3) >> 8);
    for (i = 0; i < k; i++) { c ^= b[i]; for (j = 0; j < 8; j++) c = c & 1 ? (c >> 1) ^ 0xa001 : c >> 1; }
    b[k++] = (unsigned char)(c & 255); b[k++] = (unsigned char)(c >> 8);
    return k;
}
/* what is on air, for the ON AIR tag. AIRF: line 1 = address of the PTZ camera that is on air alone, else "-";
 * line 2 = the words. Empty = nothing to show. */
#define AIRF "/tmp/ptzair"
static int air_add(char *b, int k, const char *a) { while (*a && k < 40) b[k++] = *a++; b[k] = 0; return k; }
static int air_src(const struct tly *t, int v, char *b, int k)   /* name of source v */
{
    char p[40], nm[40]; int i;
    {
        const char *cip = src_ip(t, v);
        if (cip[0]) {
            name_path(cip, p);
            if (rd_text(p, nm, 32) > 0) { for (i = 0; nm[i] && nm[i] != '\n'; i++) ; nm[i] = 0; return air_add(b, k, nm); }
        }
    }
    for (i = 0; i < SN_N; i++) if (sn_src[i] == v && t->sn[i][0]) return air_add(b, k, t->sn[i]);   /* named by the user in the mixer */
    if (v > 4000 && v <= 4000 + SW_IN) {
        if (t->nm[v - 4001][0]) return air_add(b, k, t->nm[v - 4001]);
        k = air_add(b, k, "NDI "); v -= 4000;
    } else if (v >= 1 && v < 100) k = air_add(b, k, "Input ");
    else if (v == 5001) return air_add(b, k, "Multi-source");
    else if (v == 3010 || v == 3020) { k = air_add(b, k, "Player "); v = v == 3010 ? 1 : 2; }
    else if (v == 2001 || v == 2002) { k = air_add(b, k, "Color "); v -= 2000; }
    else if (v == 1000) return air_add(b, k, "Color bars");
    else if (v == 0) return air_add(b, k, "Black");
    else k = air_add(b, k, "Source ");
    k += utoa((u32)v, b + k); b[k] = 0;
    return k;
}
static int air_short(char *w, int m)   /* two names: "Stage + Audience" */
{
    static const char c[] = " Camera"; int i;
    if (m <= 7) return m;
    for (i = 0; i < 7; i++) if (w[m - 7 + i] != c[i]) return m;
    w[m - 7] = 0; return m - 7;
}
static void air_text(const struct tly *t, char *b)
{
    int i, n = 0, k = 0, s[9], over = 0;
    b[0] = 0;
    for (i = 0; i < 9 && t->pgm[i] >= 0; i++) if (t->pgm[i] < 3000 || t->pgm[i] >= 4000) over = 1;
    for (i = 0; i < 9 && t->pgm[i] >= 0; i++) {
        int v = t->pgm[i];
        if (v == 5001) { s[0] = v; n = 1; break; }              /* its windows are listed too */
        if (v == 3011 || v == 3021 || (over && v >= 3000 && v < 4000)) continue;   /* graphics laid over the picture */
        s[n++] = v;
    }
    if (!n) return;
    { const char *one = n == 1 ? src_ip(t, s[0]) : "";
    if (one[0]) { for (i = 0; one[i]; i++) b[k++] = one[i]; }
      else b[k++] = '-'; }
    b[k++] = '\n';
    { char w[64]; int m = air_src(t, s[0], w, 0);
      if (n > 1) { m = air_short(w, m); m = air_add(w, m, " + "); m = air_short(w, air_src(t, s[1], w, m)); }
      if (n > 2) m = air_add(w, m, " ...");
      for (i = 0; i < m; i++) b[k++] = w[i]; b[k] = 0; }
}
static int tly_ask(long fd, const char *id, int idx)
{
    unsigned char b[96]; int k = tly_pack(b, id, idx);
    return sys(SYS_sendto, fd, (long)b, k, 0x4000 /* MSG_NOSIGNAL */, 0, 0) == k ? 0 : -1;
}
struct sa4 { unsigned short fam, port; u32 addr; char z[8]; };
static void sw_addr(struct sa4 *sa, u32 a)   /* a: a.b.c.d with a in the top byte */
{
    int j;
    for (j = 0; j < 8; j++) sa->z[j] = 0;
    sa->fam = 2; sa->port = (unsigned short)(((SW_PORT & 255) << 8) | (SW_PORT >> 8));
    sa->addr = (a >> 24) | (((a >> 16) & 255) << 8) | (((a >> 8) & 255) << 16) | ((a & 255) << 24);
}
static int find_run(u32 secs);
static u32 net_own(u32 *mask);
/* the mixer got another address: look for its port on the network of `near` (about 3 s); 0 = not found */
static u32 sw_scan(u32 near)
{
    struct { int fd; short ev, rev; } pf[32];
    u32 h, base = near & 0xffffff00, hit = 0;
    int i, n;
    for (h = 1; h < 255 && !hit; h += 32) {
        u32 t0 = now_ms();
        for (n = 0; n < 32 && h + n < 255; n++) {
            struct sa4 sa;
            pf[n].fd = (int)sys(SYS_socket, 2, 1 | 04000 /* NONBLOCK */, 0, 0, 0, 0); pf[n].ev = 4 /* POLLOUT */; pf[n].rev = 0;
            sw_addr(&sa, base + h + (u32)n);
            if (pf[n].fd >= 0) sys(SYS_connect, pf[n].fd, (long)&sa, sizeof(sa), 0, 0, 0);
        }
        while (!hit && now_ms() - t0 < 350) {
            if (sys(SYS_poll, (long)pf, n, 60, 0, 0, 0) <= 0) continue;
            for (i = 0; i < n; i++) {
                if (pf[i].rev == 4) { hit = base + h + (u32)i; break; }
                if (pf[i].rev) { if (pf[i].fd >= 0) sys(SYS_close, pf[i].fd, 0, 0, 0, 0, 0); pf[i].fd = -1; }
            }
        }
        for (i = 0; i < n; i++) if (pf[i].fd >= 0) sys(SYS_close, pf[i].fd, 0, 0, 0, 0, 0);
    }
    return hit;
}
static void ip_text(u32 a, char *t) { int k = 0, s; for (s = 24; s >= 0; s -= 8) { k += utoa((a >> s) & 255, t + k); if (s) t[k++] = '.'; } t[k] = 0; }
/* secs 0: until the banner process that started it is gone; else a test run that writes to `outf` */
static int tally_run(const char *outf, u32 secs)
{
    static unsigned char b[16384];
    static struct tly t;
    char conf[20], ip[20], last[SW_ALL * 20], now[SW_ALL * 20], line[SW_ALL * 20 + 16];
    u32 start = now_ms(), fails = 0, scanned = 0, scans = 0, a = 0;
    int i;
    for (;;) {
        long fd, tv[2], r; long long v;
        int n = 0, msgs = 0, saved = 0;
        u32 asked = 0, slots = 0, rx, began, wrote = 0;
        struct sa4 sa;
        if (secs ? now_ms() - start > secs * 1000 : sys(SYS_getppid, 0, 0, 0, 0, 0, 0) == 1) return 0;
        i = rd_text(SWCONF, conf, sizeof(conf));
        for (i = 0; conf[i] && conf[i] != '\n' && conf[i] != ' '; i++) ;
        conf[i] = 0;
        if (!exists(SWCONF) || (v = ipv4(conf)) < 0) { sys(SYS_unlink, (long)outf, 0, 0, 0, 0, 0); return 1; }
        if (!a) a = (u32)v;
        fd = sys(SYS_socket, 2, 1, 0, 0, 0, 0);
        if (fd < 0) return 1;
        tv[0] = 1; tv[1] = 0;
        sys(SYS_setsockopt, fd, 1, 21 /* SO_SNDTIMEO, also limits connect */, (long)tv, sizeof(tv), 0);
        tv[0] = 0; tv[1] = 250000;
        sys(SYS_setsockopt, fd, 1, 20 /* SO_RCVTIMEO */, (long)tv, sizeof(tv), 0);
        sw_addr(&sa, a);
        if (sys(SYS_connect, fd, (long)&sa, sizeof(sa), 0, 0, 0) < 0) {
            sys(SYS_close, fd, 0, 0, 0, 0, 0);
            a = 0; fails++;
            /* another address? after about 20 s, or at once when it belongs to another network than the controller is on now
             * (new router); then every 20 s for a few minutes (it may still be starting), then every 5 min */
            u32 own = net_own(0);
            if (fails >= (own && ((own ^ (u32)v) & 0xffffff00) ? 2 : 6) && (!scanned || now_ms() - scanned > (scans < 10 ? 20000 : 300000))) {
                char cip[17]; u32 near = cur_ip(cip) && ipv4(cip) >= 0 ? (u32)ipv4(cip) : (u32)v;
                scanned = now_ms(); scans++;
                a = own ? sw_scan(own) : 0;
                if (!a && ((near ^ own) & 0xffffff00)) a = sw_scan(near);   /* the camera's network, if that is another one */
                if (a) continue;
            }
            msleep(2500);
            continue;
        }
        for (i = 0; i < (int)sizeof(t); i++) ((char *)&t)[i] = 0;
        for (i = 0; i < 9; i++) t.pgm[i] = t.pvw[i] = -1;
        last[0] = 1; last[1] = 0;
        rx = began = now_ms();
        for (;;) {
            u32 ms = now_ms();
            if (secs ? ms - start > secs * 1000 : sys(SYS_getppid, 0, 0, 0, 0, 0, 0) == 1) { sys(SYS_close, fd, 0, 0, 0, 0, 0); return 0; }
            if (!asked || ms - asked >= 1000) {   /* changes arrive by themselves; asking keeps the answer fresh */
                char c2[20];
                asked = ms;
                rd_text(SWCONF, c2, sizeof(c2));
                for (i = 0; c2[i] && c2[i] != '\n' && c2[i] != ' '; i++) ;
                c2[i] = 0;
                if (!streq(c2, conf)) break;                    /* another address was set, or none */
                wired_read(&t);
                r = tly_ask(fd, "pgmTally", -1) | tly_ask(fd, "pvwTally", -1);
                for (i = 0; i < 4; i++) r |= tly_ask(fd, "multiSourceWindowSource", i);
                if (!slots || ms - slots >= 10000) { slots = ms; for (i = 0; i < SW_IN; i++) r |= tly_ask(fd, "ndiSource", i); for (i = 0; i < SN_N; i++) r |= tly_ask(fd, "shortName", sn_src[i]); }
                if (r) break;
            }
            r = sys(SYS_read, fd, (long)b + n, sizeof(b) - n, 0, 0, 0);
            ms = now_ms();
            if (r == 0 || (r < 0 && r != -11 && r != -4)) break;
            if (r > 0) {
                int m0 = msgs;
                n = tly_feed(&t, b, n + (int)r, &msgs);
                if (n >= (int)sizeof(b)) n = 0;
                if (msgs != m0) rx = ms;
            }
            if (ms - rx > 4000) break;
            if (t.got != 0x3f && ((t.got & 3) != 3 || ms - began < 2000)) continue;   /* all inputs known (or it has fewer) */
            fails = scans = 0;
            if (!saved) {   /* it speaks the mixer's language: keep the address if it is a new one */
                saved = 1; ip_text(a, ip);
                if (!secs && !streq(ip, conf) && exists(SWCONF) /* not switched off meanwhile */) { wr_text(SWCONF, ip, "\n", 0); for (i = 0; (conf[i] = ip[i]); i++) ; logres("SWITCHER found at a new address\n"); }
            }
            tly_text(&t, now);
            { static int lp[9]; int ch = 0; for (i = 0; i < 9; i++) { if (lp[i] != t.pgm[i]) ch = 1; lp[i] = t.pgm[i]; if (t.pgm[i] < 0) break; } if (ch) wrote = ms - 1000; }
            if (!streq(now, last) || ms - wrote >= 1000) {
                char up[14]; int k = 0;
                line[k++] = 't'; line[k++] = ' '; up[utoa(uptime_s(), up)] = 0;
                for (i = 0; up[i]; i++) line[k++] = up[i];
                line[k++] = '\n';
                for (i = 0; now[i]; i++) { line[k++] = now[i]; }
                line[k] = 0;
                for (i = 0; now[i]; i++) last[i] = now[i]; last[i] = 0;
                { long f = sys(SYS_open, (long)TALLYF "~", 01 | 0100 | 01000, 0644, 0, 0, 0);   /* aside, then rename */
                  if (f >= 0) { sys(SYS_write, f, (long)line, k, 0, 0, 0); sys(SYS_close, f, 0, 0, 0, 0, 0); sys(SYS_rename, (long)TALLYF "~", (long)outf, 0, 0, 0, 0); } }
                if (!secs) { char at[90]; air_text(&t, at); wr_text(AIRF, at, 0, 0); }
                wrote = ms;
            }
        }
        sys(SYS_close, fd, 0, 0, 0, 0, 0);
        a = 0; fails++;
        msleep(1000);
    }
}
static int tally_read(char *b, int max)   /* the camera lines, or 0 when there is no fresh answer from the mixer */
{
    int n = rd_text(TALLYF, b, max), i = 2, k;
    if (n < 3 || b[0] != 't') return 0;
    if (uptime_s() - parse_u(b + 2, 10) > 5) return 0;
    while (b[i] && b[i] != '\n') i++;
    if (b[i]) i++;
    for (k = 0; b[i + k]; k++) b[k] = b[i + k];
    b[k] = 0;
    return 1;
}
/* 0 no mixer set up, or it does not answer (no tag then: nothing is known); 'L' live, 'P' preview, 'S' standby,
 * 'U' the mixer answers but does not have this camera */
static int tally_of(const char *ip)
{
    char b[SW_ALL * 20 + 16]; int i = 0, k, best = 'U';
    if (!exists(SWCONF)) return 0;
    if (!tally_read(b, sizeof(b))) return 0;
    while (b[i]) {
        for (k = 0; ip[k] && b[i + k] == ip[k]; k++) ;
        if (!ip[k] && b[i + k] == ' ') {   /* the same camera on two inputs: live wins */
            int c = b[i + k + 1];
            if (best == 'U' || c == 'L' || (c == 'P' && best == 'S')) best = c;
        }
        while (b[i] && b[i] != '\n') i++;
        if (b[i]) i++;
    }
    return best;
}
/* The light on the cameras follows the mixer: 81 01 7E 01 0A 00 02 FF red (on air), .. 01 FF green (preview), .. 03 FF off
 * (VX630A). Only for cameras in the controller's own list, only on a change, and again every 10 s while lit (a camera that was
 * restarted, a lost packet). Off when the mixer does not answer or tally is switched off. Own process; ends by itself. */
#define LIGHTOFF "/mnt/mtd/oem/etc/ptzlight.off"
static int light_set(const char *ip, int how)   /* 1 off, 2 red, 3 green */   /* 0 = the camera confirmed */
{
    unsigned char q[8] = { 0x81, 0x01, 0x7e, 0x01, 0x0a, 0x00, 0x03, 0xff }, r[24];
    struct { unsigned short fam, port; u32 addr; char z[8]; } sa;
    long fd, tv[2], n; long long a; int k, res = -1;
    if ((a = ipv4(ip)) < 0 || (fd = sys(SYS_socket, 2, 2, 0, 0, 0, 0)) < 0) return -1;
    if (how > 1) q[6] = how == 2 ? 0x02 : 0x01;
    tv[0] = 0; tv[1] = 300000;
    sys(SYS_setsockopt, fd, 1, 20 /* SO_RCVTIMEO */, (long)tv, sizeof(tv), 0);
    for (k = 0; k < 8; k++) sa.z[k] = 0;
    sa.fam = 2; sa.port = (unsigned short)(((1259 & 255) << 8) | (1259 >> 8));
    sa.addr = (u32)(((a >> 24) & 255) | (((a >> 16) & 255) << 8) | (((a >> 8) & 255) << 16) | ((a & 255) << 24));
    if (sys(SYS_connect, fd, (long)&sa, sizeof(sa), 0, 0, 0) == 0 && sys(SYS_write, fd, (long)q, 8, 0, 0, 0) == 8)
        for (k = 0; k < 3; k++) {
            n = sys(SYS_read, fd, (long)r, sizeof(r), 0, 0, 0);
            if (n < 3 || (r[1] & 0xf0) == 0x60) break;
            if ((r[1] & 0xf0) == 0x50) { res = 0; break; }
        }
    sys(SYS_close, fd, 0, 0, 0, 0, 0);
    return res;
}
static int light_run(void)
{
    static char ip[8][16]; static int have[8]; static int was[8]; static u32 next[8];   /* have: 0 not known yet, else as light_set */
    u32 listed = 0; int n = 0, i, j;
    for (;;) {
        int use = exists(SWCONF) && !exists(LIGHTOFF), lit = 0;
        if (sys(SYS_getppid, 0, 0, 0, 0, 0, 0) == 1) return 0;
        if (!listed || now_ms() - listed > 30000) {
            if (!cam_open_quiet()) {
                char o[8][16]; int oh[8], on = n;
                for (i = 0; i < n; i++) { oh[i] = have[i]; for (j = 0; j < 16; j++) o[i][j] = ip[i][j]; }
                for (n = 0; n < cdb.n && n < 8; n++) {
                    for (j = 0; j < 15 && cdb.c[n].ip[j]; j++) ip[n][j] = cdb.c[n].ip[j];
                    ip[n][j] = 0; have[n] = was[n] = 0; next[n] = now_ms();
                    for (i = 0; i < on; i++) if (streq(o[i], ip[n])) have[n] = oh[i];
                }
            }
            listed = now_ms();
        }
        for (i = 0; i < n; i++) {
            int t = use ? tally_of(ip[i]) : 0, want = t == 'L' ? 2 : t == 'P' ? 3 : 1;
            u32 ms = now_ms();
            if (want == 1 && !have[i] && !t) continue;   /* nothing known yet: leave its light alone */
            if (want != was[i]) { was[i] = want; next[i] = ms; }   /* a change goes out at once */
            if ((want != have[i] || want > 1) && (int)(ms - next[i]) >= 0) {
                int ok = !light_set(ip[i], want);
                if (ok) have[i] = want;
                next[i] = now_ms() + (!ok ? 3000 : want > 1 ? 10000 : 0);
            }
            if (have[i] > 1) lit = 1;
        }
        if (!use && !lit) return 0;
        msleep(100);
    }
}
static int live_sel(void) { char ip[17]; return !exists(LIVEOFF) && cur_ip(ip) && tally_of(ip) == 'L'; }
/* is a camera of scene n live? (scenes.txt: n|name|ip:p ip:p ...) */
static int live_scene(int n)
{
    static char s[2048]; char b[SW_ALL * 20 + 16]; int i = 0, k, j, e;
    if (exists(LIVEOFF) || !exists(SWCONF) || !tally_read(b, sizeof(b)) || rd_text("/mnt/mtd/oem/etc/ptzpat/scenes.txt", s, sizeof(s)) <= 0) return 0;
    while (s[i]) {
        for (e = i; s[e] && s[e] != '\n'; e++) ;
        if ((int)parse_u(s + i, 2) == n && (s[i + 1] == '|' || s[i + 2] == '|'))
            for (j = 0; b[j]; ) {
                int l; for (l = 0; b[j + l] && b[j + l] != ' '; l++) ;
                if (b[j + l] == ' ' && b[j + l + 1] == 'L')
                    for (k = i; k + l < e; k++) { int q; for (q = 0; q < l && s[k + q] == b[j + q]; q++) ; if (q == l && s[k + l] == ':' && (s[k - 1] == ' ' || s[k - 1] == '|')) return 1; }
                while (b[j] && b[j] != '\n') j++;
                if (b[j]) j++;
            }
        i = s[e] ? e + 1 : e;
    }
    return 0;
}
/* 1 = first press: hold it back and wait for the same key again; 0 = pressed again in time, carry on */
static int live_gate(const char *kind, const char *n)
{
    char b[48], t[14]; int k = 0, i;
    if (rd_text(CONFIRM, b, sizeof(b)) > 0) {
        for (i = 0; kind[i] && b[k] == kind[i]; i++) k++;
        if (!kind[i] && b[k] == ' ') {
            for (i = 0, k++; n[i] && b[k] == n[i]; i++) k++;
            if (!n[i] && b[k] == ' ' && now_ms() - parse_u(b + k + 1, 10) < LIVE_MS + 300) { sys(SYS_unlink, (long)CONFIRM, 0, 0, 0, 0, 0); return 0; }
        }
    }
    t[utoa(now_ms(), t)] = 0;
    { char h[24]; for (i = 0, k = 0; kind[i] && k < 14; i++) h[k++] = kind[i]; h[k++] = ' '; for (i = 0; n[i] && k < 20; i++) h[k++] = n[i]; h[k++] = ' '; h[k] = 0; wr_text(CONFIRM, h, t, 0); }
    return 1;
}
static void live_say(const char *what, int n)   /* "Press 3 again for preset 3" */
{
    static char m[48]; int k = 0, i; const char *a = "Press ", *c = " again for ";
    for (i = 0; a[i]; i++) m[k++] = a[i];
    m[k++] = (char)(n >= 10 ? '0' : '0' + n);
    for (i = 0; c[i]; i++) m[k++] = c[i];
    for (i = 0; what[i] && k < 40; i++) m[k++] = what[i];
    m[k++] = ' '; k += utoa((u32)n, m + k); m[k] = 0;
    livewarn = 1; c_note = m;
}
/* write a camera's tracking state to /tmp/ptztrack.<ip>; left alone for 4 s after an F1/F2 wrote it,
 * so a slow camera cannot flip it back */
static int track_store(const char *ip, int iplen, int on)
{
    char p[40], c = 0;
    long f, mt;
    if (!state_path(ip, iplen, p)) return 1;
    mt = mtime_of(p);
    if (mt >= 0 && age_of(mt) < 4) return 0;
    f = sys(SYS_open, (long)p, 0, 0, 0, 0, 0);
    if (f >= 0) { sys(SYS_read, f, (long)&c, 1, 0, 0, 0); sys(SYS_close, f, 0, 0, 0, 0, 0); }
    if (c == (on ? '1' : '0')) return 0;
    f = sys(SYS_open, (long)p, 01 | 0100 | 01000, 0644, 0, 0, 0);
    if (f < 0) return 1;
    sys(SYS_write, f, (long)(on ? "1" : "0"), 1, 0, 0, 0);
    sys(SYS_close, f, 0, 0, 0, 0, 0);
    return 0;
}
/* every camera in the list: tracking state into /tmp/ptztrackall, for the screen's camera chips and the
 * web page. Line 1 "t <seconds>" (time of this poll), then "<id> <ip> <1|0|->" per camera (- = no answer).
 * Cameras other than the selected one are asked over VISCA only (about 10 ms, at most 0.4 s if silent);
 * at most TRK_MAX of them, so a list of silent cameras cannot outlast the 2 s poll. */
#define TRKALL "/tmp/ptztrackall"
#define TRK_MAX 5
static void track_poll_all(const char *selip, int selon)
{
    char b[16 + TRK_MAX * 24];
    int k = 0, c, j;
    long f, tv[2];
    json_mode = 1;   /* no error text on the banner process's output */
    if (cam_open() || cdb.n == 0) { sys(SYS_unlink, (long)TRKALL, 0, 0, 0, 0, 0); return; }
    sys(SYS_gettimeofday, (long)tv, 0, 0, 0, 0, 0);
    b[k++] = 't'; b[k++] = ' '; k += utoa((u32)tv[0], b + k); b[k++] = '\n';
    for (c = 0; c < cdb.n && c < TRK_MAX; c++) {
        const char *ip = cdb.c[c].ip;
        int on, il = 0;
        while (ip[il] && il < 15) il++;
        if (streq(ip, selip)) on = selon;
        else { on = track_visca(ip); if (on >= 0) track_store(ip, il, on); }
        k += utoa(cdb.c[c].id, b + k); b[k++] = ' ';
        for (j = 0; j < il; j++) b[k++] = ip[j];
        b[k++] = ' '; b[k++] = on > 0 ? '1' : on == 0 ? '0' : '-'; b[k++] = '\n';
    }
    f = sys(SYS_open, (long)TRKALL "~", 01 | 0100 | 01000, 0644, 0, 0, 0);
    if (f < 0) return;
    sys(SYS_write, f, (long)b, k, 0, 0, 0);
    sys(SYS_close, f, 0, 0, 0, 0, 0);
    sys(SYS_rename, (long)TRKALL "~", (long)TRKALL, 0, 0, 0, 0);
}
static int track_poll(void)
{
    char ip[16], p[40], c = 0;
    int n = cur_ip(ip), on;
    long f, mt, now;
    if (!n || !state_path(ip, n, p)) return 1;
    {   /* camera name for the bottom label; gone = camera not answering (the screen program's own text shows) */
        char nm[32], np[40], old[32]; int nl = name_read(ip, nm, sizeof(nm)), ol = 0;
        name_path(ip, np);
        if (nl >= 0) {
            char op[40]; int k;   /* /tmp/ptzok.<ip>: its time = last answer from the camera */
            const char *pre = "/tmp/ptzok."; for (k = 0; pre[k]; k++) op[k] = pre[k];
            { int j; for (j = 0; ip[j]; j++) op[k++] = ip[j]; } op[k] = 0;
            f = sys(SYS_open, (long)op, 01 | 0100 | 01000, 0644, 0, 0, 0);
            if (f >= 0) { sys(SYS_write, f, (long)"1", 1, 0, 0, 0); sys(SYS_close, f, 0, 0, 0, 0, 0); }
            f = sys(SYS_open, (long)np, 0, 0, 0, 0, 0);
            if (f >= 0) { ol = (int)sys(SYS_read, f, (long)old, sizeof(old) - 1, 0, 0, 0); sys(SYS_close, f, 0, 0, 0, 0, 0); }
            if (ol < 0) ol = 0;
            old[ol] = 0;
            if (!streq(old, nm)) {
                char tp[48]; int k;
                for (k = 0; np[k]; k++) tp[k] = np[k];
                tp[k++] = '~'; tp[k] = 0;
                f = sys(SYS_open, (long)tp, 01 | 0100 | 01000, 0644, 0, 0, 0);
                if (f >= 0) { sys(SYS_write, f, (long)nm, nl, 0, 0, 0); sys(SYS_close, f, 0, 0, 0, 0, 0); sys(SYS_rename, (long)tp, (long)np, 0, 0, 0, 0); }
            }
        }
    }
    on = track_read(ip);
    (void)mt; (void)now; (void)c; (void)f;
    if (on >= 0) track_store(ip, n, on);
    track_poll_all(ip, on);
    return on < 0;
}
static int keyeq(const char *a, const char *b) { int i; for (i = 0; a[i] || b[i]; i++) if (a[i] != b[i]) return 0; return 1; }
/* wait until the camera stops moving (or maxms). 1 = carry on, 0 = stopped by a key press.
 * No answer from the camera: fall back to the old fixed 3 s wait. */
static int wait_arrive_m(const char *ip, u32 port, u32 maxms, int *moved_out);
static int arrive_free;   /* 1: wait_arrive does not need to own PAT_PLAY (web page jobs) */
static int wait_arrive_free(const char *ip, u32 port, u32 maxms, int *moved_out) { int r; arrive_free = 1; r = wait_arrive_m(ip, port, maxms, moved_out); arrive_free = 0; return r; }
static int wait_arrive(const char *ip, u32 port, u32 maxms) { return wait_arrive_m(ip, port, maxms, 0); }
static int wait_arrive_m(const char *ip, u32 port, u32 maxms, int *moved_out)   /* *moved_out: it travelled, then stopped */
{
    char last[96], key[96];
    u32 t0 = now_ms(), since = t0, t;
    int moved = 0, have = 0, fails = 0;
    last[0] = 0;
    for (;;) {
        if (!arrive_free && !still_mine()) return 0;
        t = now_ms();
        if (t - t0 >= maxms) { if (moved_out) *moved_out = 0; return 1; }
        if (onvif_pos(ip, port, key, sizeof(key)) < 0) {
            if (++fails >= 2) { if (arrive_free) { msleep(3000); return 1; } return wait_mine(t0 + 3000); }
        } else if (!have || !keyeq(key, last)) {
            if (have) moved = 1;
            have = 1; since = now_ms();
            { int i; for (i = 0; key[i]; i++) last[i] = key[i]; last[i] = 0; }
        } else if (moved ? now_ms() - since >= 500 : now_ms() - t0 >= 1500) { if (moved_out) *moved_out = moved; return 1; }   /* still / never moved */
        if (arrive_free) msleep(150); else if (!wait_mine(now_ms() + 150)) return 0;
    }
}
static int pat_sta_path(int n, char *p);
static int align_shift(const char *ip, char *key, int back);
/* How far a pattern swings, noted while it plays (own process): PAT_DIR/<ip>_<n>.ext = "<lowest pan> <highest> <lowest tilt>
 * <highest>", 1/100000, without today's correction. The web page warns with it when a correction would push the pattern past
 * the camera's limits: it stops there (at 0.994 on a VX630A), and what is lost shifts the rest of the pattern. */
#define PAN_END 99300
static int dec5(const char **sp);
static int align_get(const char *ip, int *off);
static void pat_extent(int n, const char *cip, u32 cport, u32 t0, u32 plen, const char *pid)
{
    int lo[2] = { 0, 0 }, hi[2] = { 0, 0 }, o[2], v, i, k = 0, cnt = 0, last = 0; char key[96], p[72], b[64]; const char *c;
    align_get(cip, o);
    for (;;) {
        if (now_ms() - t0 >= plen) { last = 1; msleep(150); }
        else if (!owns(direct_run ? rf(run_slot, "") : PAT_PLAY, pid)) return;   /* stopped early: only part of it seen */
        if (!onvif_pos(cip, cport, key, sizeof(key))) {
            c = key;
            for (i = 0; i < 2; i++) { v = dec5(&c); if (!cnt || v < lo[i]) lo[i] = v; if (!cnt || v > hi[i]) hi[i] = v; }
            cnt++;
        }
        if (last) break;
        msleep(250);
    }
    if (cnt < 3 || !pat_path(n, p)) return;
    if (o[0] || o[1]) for (i = 0; i < 2; i++) if (lo[i] <= -PAN_END || hi[i] >= PAN_END) return;   /* cut short by the correction itself */
    for (i = 0; i < 4; i++) {
        v = (i & 1 ? hi : lo)[i >> 1] - o[i >> 1];
        if (v < 0) { b[k++] = '-'; v = -v; }
        k += utoa((u32)v, b + k); b[k++] = i < 3 ? ' ' : '\n';
    }
    b[k] = 0;
    for (k = 0; p[k]; k++) ;
    p[k - 3] = 'e'; p[k - 2] = 'x'; p[k - 1] = 't';
    { char old[64]; if (rd_text(p, old, sizeof(old)) > 0 && streq(old, b)) return; }
    wr_text(p, b, 0, 0);
}
static void pat_spd_note(const char *two, int first)   /* while recording: "<now> <pan><zoom>" */
{
    char b[20]; int k = utoa(now_ms(), b);
    long f = sys(SYS_open, (long)PAT_SPD_TMP, 01 | (first ? 0100 | 01000 : 02000 /* O_APPEND */), 0644, 0, 0, 0);
    if (f < 0) return;
    b[k++] = ' '; b[k++] = two[0]; b[k++] = two[1]; b[k++] = '\n';
    sys(SYS_write, f, (long)b, k, 0, 0, 0);
    sys(SYS_close, f, 0, 0, 0, 0, 0);
}
static int two_speeds(const char *s) { return s[0] >= '1' && s[0] <= '8' && s[1] >= '1' && s[1] <= '8'; }
static int pat_spd_path(int n, char *p)
{
    int k;
    if (!pat_path(n, p)) return 0;
    for (k = 0; p[k]; k++) ;
    p[k - 3] = 's'; p[k - 2] = 'p'; p[k - 1] = 'd';
    return 1;
}
/* the speeds of a recording: at[i] ms after its start; 0 = none kept (older recording), the dials count as before */
static int pat_spd_load(int n, u32 *at, char (*two)[2])
{
    static char b[2400]; char p[72]; int i = 0, k = 0, len; u32 v, t0 = 0;
    if (!pat_spd_path(n, p) || (len = rd_text(p, b, sizeof(b))) <= 0) return 0;
    while (i < len && k < PSPD_MAX) {
        for (v = 0; b[i] >= '0' && b[i] <= '9'; i++) v = v * 10 + (u32)(b[i] - '0');
        if (b[i] != ' ' || !two_speeds(b + i + 1) || b[i + 3] != '\n') break;
        if (!k) t0 = v;
        at[k] = v - t0; two[k][0] = b[i + 1]; two[k][1] = b[i + 2]; k++; i += 4;
    }
    return k;
}
/* ---- a player that talks to its camera itself ----
 * What the controller program would send for the same frames (read in its code, 2026-12-26):
 *   pan/tilt  FF 02 01 <dir> <pan|tilt> : ContinuousMove, speed = stick / 8 * pan dial / 8, at most 1.
 *             dir 1 pan -, 2 pan +, 3 tilt +, 4 tilt -, 5 -+, 6 ++, 7 --, 8 +-, 0 stop
 *   zoom      FF 03 01 <1 tele, 2 wide, 0 stop> and ZOOM+ / ZOOM- : zoom dial / 8, how far the twist goes does not count
 *   stop      ContinuousMove 0 and ONVIF Stop.
 * The hook's share is done here too: slower with zoom (this camera's own, not the selected one's) and js_out(). */
static struct { char ip[16]; u32 port, asked; int pan, zoom, pct, fix, jd, jt, pt_on, z_on, f_on, bad, vx, vy, skipped; long vs; } D;
static long vs_open(const char *ip);
static int vs_ask(long fd, const unsigned char *q, int len, u32 *val);
static int cam_number(const char *ip);
static int has_text(const char *s, const char *w)
{
    int i, j;
    for (i = 0; s[i]; i++) { for (j = 0; w[j] && s[i + j] == w[j]; j++) ; if (!w[j]) return 1; }
    return 0;
}
static int http_ok(const char *rep)   /* "HTTP/1.x 200" and no SOAP fault */
{
    int i;
    for (i = 0; rep[i] && rep[i] != ' ' && i < 12; i++) ;
    return rep[i] == ' ' && rep[i + 1] == '2' && rep[i + 2] == '0' && !has_text(rep, "Fault");
}
static int soap_ptz(const char *a, const char *b, const char *c, const char *d, const char *e)   /* 0 = done */
{
    static char body[1300], rep[2000];
    const char *part[8]; int i, k = 0;
    part[0] = "<?xml version=\"1.0\" encoding=\"UTF-8\"?><s:Envelope xmlns:s=\"http://www.w3.org/2003/05/soap-envelope\" "
        "xmlns:tptz=\"http://www.onvif.org/ver20/ptz/wsdl\" xmlns:tt=\"http://www.onvif.org/ver10/schema\"><s:Body>";
    part[1] = a; part[2] = b; part[3] = c; part[4] = d; part[5] = e; part[6] = "</s:Body></s:Envelope>";
    for (i = 0; i < 7; i++) { const char *t = part[i]; while (*t && k < (int)sizeof(body) - 1) body[k++] = *t++; }
    body[k] = 0;
    if (http_post(D.ip, D.port, "/onvif/PTZ", "application/soap+xml; charset=utf-8", body, rep, sizeof(rep)) <= 0) return -1;
    return http_ok(rep) ? 0 : 1;
}
static void fmt64(int v, char *o)   /* v / 64 as "-0.234375" */
{
    int k = 0, i; u32 a, d = 100000;
    if (v < 0) { o[k++] = '-'; v = -v; }
    if (v >= 64) { o[k++] = '1'; o[k] = 0; return; }
    a = (u32)v * 15625; o[k++] = '0'; o[k++] = '.';
    for (i = 0; i < 6; i++) { int q = 0; while (a >= d) { a -= d; q++; } o[k++] = (char)('0' + q); d = udiv(d, 10); }
    o[k] = 0;
}
#define CM_A "<tptz:ContinuousMove><tptz:ProfileToken>mainStream_Profile_Token</tptz:ProfileToken><tptz:Velocity>"
#define CM_Z "\"/></tptz:Velocity></tptz:ContinuousMove>"
#define ST_A "<tptz:Stop><tptz:ProfileToken>mainStream_Profile_Token</tptz:ProfileToken><tptz:PanTilt>"
static int cont_pt(int x, int y) { char a[12], b[12]; fmt64(x, a); fmt64(y, b); return soap_ptz(CM_A "<tt:PanTilt x=\"", a, "\" y=\"", b, CM_Z); }
static int cont_z(int z) { char a[12]; fmt64(z, a); return soap_ptz(CM_A "<tt:Zoom x=\"", a, CM_Z, "", ""); }
/* a stop must arrive: up to three tries */
static int stop_pt(void)
{
    int i, a, b;
    for (i = 0; i < 3; i++) {
        a = cont_pt(0, 0); b = soap_ptz(ST_A, "true</tptz:PanTilt><tptz:Zoom>false", "</tptz:Zoom></tptz:Stop>", "", "");
        if (!a || !b) { D.pt_on = 0; return 0; }
    }
    return -1;
}
static int stop_z(void)
{
    int i, a, b;
    for (i = 0; i < 3; i++) {
        a = cont_z(0); b = soap_ptz(ST_A, "false</tptz:PanTilt><tptz:Zoom>true", "</tptz:Zoom></tptz:Stop>", "", "");
        if (!a || !b) { D.z_on = 0; return 0; }
    }
    return -1;
}
static int cam_get(const char *path) { char rep[256]; return http_req(0, D.ip, 80, path, "", "", rep, sizeof(rep)) > 0 && http_ok(rep) ? 0 : -1; }
static void drv_focus(int dir)   /* 1 far, -1 near, 0 stop: as focus_run() */
{
    cam_get(dir > 0 ? "/cgi-bin/ptzctrl.cgi?ptzcmd&focusout&5" : dir < 0 ? "/cgi-bin/ptzctrl.cgi?ptzcmd&focusin&5" : "/cgi-bin/ptzctrl.cgi?ptzcmd&focusstop&5");
    D.f_on = dir != 0;
}
static void drv_zoomread(void)   /* the stick's speed limit at this zoom, as speed_write() */
{
    static const unsigned char q[5] = { 0x81, 9, 4, 0x47, 0xff }; u32 z;
    D.asked = now_ms();
    if (D.vs < 0) return;
    if (vs_ask(D.vs, q, 7, &z)) { if (++D.bad >= 3) { sys(SYS_close, D.vs, 0, 0, 0, 0, 0); D.vs = -1; D.pct = 100; } return; }
    D.bad = 0; if (z > 16384) z = 16384;
    D.pct = 100 - (int)((z * 70) >> 14);
}
static void drv_dials(const char *two)   /* "<pan><zoom>"; 0: the recording has none, the panel's now */
{
    char sp[8];
    if (!two) two = rd_text(SPEEDS, sp, sizeof(sp)) >= 2 && two_speeds(sp) ? sp : "44";
    D.pan = two[0] - '0'; D.zoom = two[1] - '0';
}
static int drv_open(const char *ip, u32 port, int fix)   /* 0 = this camera takes direct moves */
{
    int i;
    for (i = 0; ip[i] && i < 15; i++) D.ip[i] = ip[i];
    D.ip[i] = 0; D.port = port; D.fix = fix; D.pan = D.zoom = 4; D.pct = 100; D.vs = -1;
    if (cont_pt(0, 0)) return -1;   /* speed 0: moves nothing, only asks */
    if (!exists(ZSPEED_OFF)) { D.vs = vs_open(ip); drv_zoomread(); }
    return 0;
}
static int drv_wait(u32 until)   /* wait_mine(), and the zoom is looked at while there is time */
{
    for (;;) {
        u32 t = now_ms(); int left = (int)(until - t);
        if (!still_mine()) return 0;
        if (left <= 0) return 1;
        if (D.vs >= 0 && t - D.asked >= 400 && left > 80) { drv_zoomread(); continue; }
        msleep(left > 40 ? 40 : (u32)left);
    }
}
static int nib_pct(int n) { u32 v; if (!n) return 0; v = ((u32)n * (u32)D.pct * 41u + 2048u) >> 12; return v < 1 ? 1 : v > 15 ? 15 : (int)v; }
static int lim64(int v) { return v > 64 ? 64 : v; }
/* one recorded frame; -1 = the camera is gone. late: a newer stick frame is due already (the camera answers slower than the
 * stick was moved), so this one is only noted: sending all of them would let the pattern fall behind and end somewhere else */
static int drv_frame(const unsigned char *f, int late)
{
    static int fails; int rc = 0;
    if (f[1] == 0x02) {
        int d = f[3], p = f[4] >> 4, t = f[4] & 15;
        if (d > 8) return 0;
        if (f[4] && !exists(ZSPEED_OFF)) {
            if (now_ms() - D.asked >= 900) drv_zoomread();
            if (D.pct < 100) { p = nib_pct(p); t = nib_pct(t); }
        }
        if (d && (p || t) && d == D.jd && p == d && t == D.jt) {   /* the screen program would ignore this one (js_out) */
            if (D.fix) t = d <= 2 ? (t ? 0 : 1) : t > 1 ? t - 1 : t + 1;
            else { if (!D.skipped) return 0; goto send; }
        }
        D.jd = d; D.jt = t;
        {
            static const signed char sx[9] = { 0, -1, 1, 0, 0, -1, 1, -1, 1 }, sy[9] = { 0, 0, 0, 1, -1, 1, 1, -1, -1 };
            D.vx = sx[d] * lim64(p * D.pan); D.vy = sy[d] * lim64(t * D.pan);
        }
send:
        D.skipped = late;
        if (late) return 0;
        if (!D.jd) rc = stop_pt();
        else { D.pt_on = 1; rc = cont_pt(D.vx, D.vy); }   /* pt_on also when no answer comes: it may have arrived */
    } else if (f[1] == 0x03 || (f[1] == 0x01 && (f[2] == 0x07 || f[2] == 0x08))) {
        int go = f[1] == 0x03 ? (f[3] == 1 ? 1 : f[3] == 2 ? -1 : 0) : f[3] != 1 ? 0 : f[2] == 0x07 ? 1 : -1;
        if (!go) rc = stop_z(); else { D.z_on = 1; rc = cont_z(go * lim64(D.zoom * 8)); }
    } else if (f[1] == 0x01 && (f[2] == 0x0f || f[2] == 0x10)) drv_focus(f[3] != 1 ? 0 : f[2] == 0x0f ? 1 : -1);
    fails = rc ? fails + 1 : 0;
    return fails >= 3 ? -1 : 0;
}
static void drv_halt(void)   /* let go of whatever still moves */
{
    if (D.pt_on) stop_pt();
    if (D.z_on) stop_z();
    if (D.f_on) drv_focus(0);
    D.jd = D.jt = D.skipped = 0;
}
/* the camera's own preset p, sent to the camera itself (as scenes do); 0 = taken */
static int cam_preset(const char *ip, int p)
{
    char path[64], rep[256]; const char *t = "/cgi-bin/ptzctrl.cgi?ptzcmd&poscall&"; int k = 0;
    while (*t) path[k++] = *t++;
    path[k + utoa((u32)p, path + k)] = 0;
    return http_req(0, ip, 80, path, "", "", rep, sizeof(rep)) > 0 && http_ok(rep) ? 0 : -1;
}
static const char *cam_copy(const char *ip) { static char b[17]; int i; for (i = 0; ip[i] && i < 16; i++) b[i] = ip[i]; b[i] = 0; return b; }
static int sel_is(const char *ip)   /* is this the camera selected now (whatever force_ip says)? */
{
    const char *keep = force_ip; char now[17]; int r;
    force_ip = 0; r = cur_ip(now) && streq(now, ip); force_ip = keep;
    return r;
}
static int type_sel(const char *ip, int p) { return sel_is(ip) ? type_key_num(0x02, p) : -1; }   /* CALL PRESET p on the panel goes to the selected camera */
static int slot_of(const char *ip) { int n = cam_number(ip); return n < 0 || n >= RUN_N ? 0 : n; }
static int run_at(int slot, char *pid, char *ip, int *kind, int *n)   /* what camera number "slot" runs; 0 = nothing */
{
    char b[48]; int i = 0, k = 0;
    if (rd_text(rf(slot, ""), b, sizeof(b)) < 5) return 0;
    while (b[i] >= '0' && b[i] <= '9' && k < 11) pid[k++] = b[i++];
    pid[k] = 0; if (!k || b[i++] != ' ') return 0;
    for (k = 0; b[i] && b[i] != ' ' && k < 15; ) ip[k++] = b[i++];
    ip[k] = 0; if (!k || b[i++] != ' ') return 0;
    *kind = b[i++] == '1' ? 1 : 2; if (b[i++] != ' ') return 0;
    *n = (int)parse_u(b + i, 2);
    return 1;
}
static int run_of(const char *ip, char *pid, int *kind, int *n)   /* the slot of what runs on this camera (0: the selected one), -1 none */
{
    char rip[16]; int s;
    if (exists(PAT_RUN)) for (s = 0; s < RUN_N; s++) if (run_at(s, pid, rip, kind, n) && (ip ? streq(rip, ip) : sel_is(rip))) return s;
    return -1;
}
static int run_any(void) { int s; if (exists(PAT_RUN)) for (s = 0; s < RUN_N; s++) if (exists(rf(s, ""))) return 1; return 0; }
static int run_held(const char *ip)   /* a player that is still alive has not let go of this camera yet */
{
    char b[40], *c; int s;
    for (s = 0; s < RUN_N; s++) {
        if (rd_text(rf(s, ".busy"), b, sizeof(b)) <= 3) continue;
        for (c = b; *c && *c != ' '; c++) ;
        if (*c) *c++ = 0;
        if (streq(c, ip) && sys(SYS_kill, (long)parse_u(b, 9), 0, 0, 0, 0, 0) >= 0) return 1;
    }
    return 0;
}
static void run_halt(const char *ip)   /* end what runs on this camera and wait until it has let go of it */
{
    char rp[12]; int k, n, s; u32 t0 = now_ms();
    if (!exists(PAT_RUN)) return;
    if ((s = run_of(ip, rp, &k, &n)) >= 0) sys(SYS_unlink, (long)rf(s, ""), 0, 0, 0, 0, 0);
    while (now_ms() - t0 < 2500 && run_held(ip)) msleep(20);
}
static void run_own(const char *pid, const char *ip, int kind, int n)
{
    char t[10], who[32]; int k = 0, i = 0; const char *c;
    t[k++] = ' '; t[k++] = (char)('0' + kind); t[k++] = ' '; k += utoa((u32)n, t + k); t[k++] = '\n'; t[k] = 0;
    for (c = pid; *c; c++) who[i++] = *c;
    who[i++] = ' ';
    for (c = ip; *c; c++) who[i++] = *c;
    who[i] = 0;
    run_slot = slot_of(ip);
    if (!exists(PAT_RUN)) wr_text(PAT_RUN, "1\n", 0, 0);
    sys(SYS_unlink, (long)rf(run_slot, ".by"), 0, 0, 0, 0, 0);
    wr_text(rf(run_slot, ".busy"), who, 0, 0);
    wr_text(rf(run_slot, ""), who, t, 0);
    direct_run = 1;
}
static int run_done(int finished, int lost)   /* the camera is free again; 1 = another one took over (it shows its own badge) */
{
    char me[12]; int r = 0;
    me[mypid_s(me)] = 0;
    if ((finished || lost) && still_mine()) {
        sys(SYS_unlink, (long)rf(run_slot, ".prog"), 0, 0, 0, 0, 0);
        sys(SYS_unlink, (long)rf(run_slot, ""), 0, 0, 0, 0, 0);
    }
    if (owns(rf(run_slot, ".busy"), me)) sys(SYS_unlink, (long)rf(run_slot, ".busy"), 0, 0, 0, 0, 0);
    if (!finished) { msleep(300); r = exists(rf(run_slot, "")); }
    return r;
}
/* hold = loop: PAT_LOOP for the old way, the camera's own otherwise */
static int looping(void) { return exists(direct_run ? rf(run_slot, ".loop") : PAT_LOOP); }
static void loop_set(int on)   /* for the selected camera (run_slot): which way it will be played is not known yet */
{
    sys(SYS_unlink, (long)PAT_LOOP, 0, 0, 0, 0, 0); sys(SYS_unlink, (long)rf(run_slot, ".loop"), 0, 0, 0, 0, 0);
    if (on) { wr_text(PAT_LOOP, "1\n", 0, 0); wr_text(rf(run_slot, ".loop"), "1\n", 0, 0); }
}
static int pat_play(int n, const char *path)
{
    static u32 sat[PSPD_MAX]; static char stwo[PSPD_MAX][2]; int sn, si, direct;
    int seen = 0, lost = 0;
    long f = sys(SYS_open, (long)path, 0, 0, 0, 0, 0), tty, r;
    u32 len = 0, cnt, i, t0, plen;
    char pid[12], cip[16];
    u32 cport;
    int m;
    if (f < 0) return 2;
    if (!cam_onvif(cip, &cport)) { sys(SYS_close, f, 0, 0, 0, 0, 0); return 2; }
    while (len < sizeof(patbuf) && (r = sys(SYS_read, f, (long)(patbuf + len), sizeof(patbuf) - len, 0, 0, 0)) > 0) len += (u32)r;
    sys(SYS_close, f, 0, 0, 0, 0, 0);
    if (len < 8 || patbuf[0] != 'P' || patbuf[1] != 'T' || patbuf[2] != 'Z' || patbuf[3] != 'P') return 2;
    cnt = 0; for (i = 8; i + 10 <= len; i += 10) cnt++;
    m = (int)mypid_s(pid); pid[m] = 0;
    force_ip = cam_copy(cip);          /* its files are this camera's, whichever is selected later */
    sn = pat_spd_load(n, sat, stwo);
    run_halt(cip);
    direct = !drv_open(cip, cport, patbuf[6] == '2');
    if (direct) { run_own(pid, cip, 2, n); tty = -1; goto play; }
    logres("    the camera takes no direct moves: played through the panel\n");
    f = sys(SYS_open, (long)PAT_PLAY ".new", 01 | 0100 | 01000, 0644, 0, 0, 0);
    if (f < 0) return 3;
    sys(SYS_write, f, (long)pid, m, 0, 0, 0);
    sys(SYS_close, f, 0, 0, 0, 0, 0);
    if (patbuf[6] == '2') { f = sys(SYS_open, (long)PLAY_FIX, 01 | 0100, 0644, 0, 0, 0); if (f >= 0) sys(SYS_close, f, 0, 0, 0, 0, 0); }
    else sys(SYS_unlink, (long)PLAY_FIX, 0, 0, 0, 0, 0);
    sys(SYS_unlink, (long)PAT_PLAYT, 0, 0, 0, 0, 0);
    sys(SYS_rename, (long)PAT_PLAY ".new", (long)PAT_PLAY, 0, 0, 0, 0);
    tty = sys(SYS_open, (long)"/dev/ttyAMA2", 2 | 0400, 0, 0, 0, 0);
    if (tty < 0) { sys(SYS_unlink, (long)PAT_PLAY, 0, 0, 0, 0, 0); return 3; }
play:
    {   /* length of the pattern = time of its last record */
        const unsigned char *last = patbuf + 8 + (cnt ? cnt - 1 : 0) * 10;
        plen = cnt ? ((u32)last[0] | (u32)last[1] << 8 | (u32)last[2] << 16 | (u32)last[3] << 24) : 0;
        if (plen < 100) plen = 100;
    }
    while (still_mine()) {
        prog_write("S\n");
        {   /* back to the start: the saved position, else (older recordings) preset 90+n */
            char sp[72], key[96]; long sf; int ok = 0;
            if (pat_sta_path(n, sp) && (sf = sys(SYS_open, (long)sp, 0, 0, 0, 0, 0)) >= 0) {
                long r = sys(SYS_read, sf, (long)key, sizeof(key) - 1, 0, 0, 0);
                sys(SYS_close, sf, 0, 0, 0, 0, 0);
                if (r > 5) { key[r] = 0; align_shift(cip, key, 0); ok = onvif_absmove(cip, cport, key, 0) == 0; }
            }
            if (!ok && (!direct || cam_preset(cip, pat_preset(n)))) type_sel(cip, pat_preset(n));
        }
        if (direct) { drv_dials(sn ? stwo[0] : 0); si = 1; }
        if (!wait_arrive(cip, cport, 12000)) break;    /* until the camera stops moving */
        t0 = now_ms();
        {
            char pl[32]; int k = 0;
            pl[k++] = 'P'; pl[k++] = ' '; k += utoa(t0, pl + k); pl[k++] = ' '; k += utoa(plen, pl + k); pl[k++] = '\n'; pl[k] = 0;
            prog_write(pl);
        }
        if (!seen++ && sys(SYS_fork, 0, 0, 0, 0, 0, 0) == 0) { pat_extent(n, cip, cport, t0, plen, pid); sys(SYS_exit, 0, 0, 0, 0, 0, 0); }
        for (i = 0; i < cnt; i++) {
            const unsigned char *rec = patbuf + 8 + i * 10;
            u32 at = (u32)rec[0] | (u32)rec[1] << 8 | (u32)rec[2] << 16 | (u32)rec[3] << 24;
            if (direct) {
                if (!drv_wait(t0 + at)) break;
                while (si < sn && sat[si] <= at) drv_dials(stwo[si++]);   /* a dial was turned while recording */
                {
                    int late = 0; u32 j, a2;
                    for (j = i + 1; rec[5] == 0x02 && j < cnt && !late; j++) {
                        const unsigned char *q = patbuf + 8 + j * 10;
                        a2 = (u32)q[0] | (u32)q[1] << 8 | (u32)q[2] << 16 | (u32)q[3] << 24;
                        if ((int)(now_ms() - (t0 + a2)) < 0) break;
                        late = q[5] == 0x02;
                    }
                    if (drv_frame(rec + 4, late)) { lost = 1; break; }
                }
                continue;
            }
            if (!wait_mine(t0 + at)) break;
            raw6(tty, rec + 4);
        }
        if (i < cnt) break;
        if (direct) drv_halt(); else pat_stopall(tty);
        if (!looping()) break;                 /* a tap plays once and stays on the last frame */
        if (!wait_mine(now_ms() + 1000)) break;
    }
    {
        int finished = !lost && still_mine(), replaced = 0;
        if (direct) {
            char by[4]; by[0] = 0; rd_text(rf(run_slot, ".by"), by, sizeof(by));
            if (finished || by[0] != 'm') drv_halt();   /* 'm': CALL HOME moves it now */
            if (lost) logres("    the camera does not answer\n");
            replaced = run_done(finished, lost);
            if (!replaced) play_end(n, 2, finished);
            return 0;
        }
        pat_stopall(tty);
        if (finished) sys(SYS_unlink, (long)PAT_PROG, 0, 0, 0, 0, 0);
        if (finished) sys(SYS_unlink, (long)PAT_PLAY, 0, 0, 0, 0, 0);
        else { msleep(300); replaced = exists(PAT_PLAY); }   /* another pattern took over: it shows its own badge */
        sys(SYS_close, tty, 0, 0, 0, 0, 0);
        if (!replaced) play_end(n, 2, finished);   /* PATTERN n badge saying Finished / Stopped */
    }
    return 0;
}
/* the pattern's start point: the camera's exact position when recording began, as "pan,tilt,zoom,"
 * (ONVIF GetStatus). Kept beside the recording as <ip>_<n>.sta; replay sends the camera there with an
 * ONVIF AbsoluteMove. (The first version saved preset 90+n instead, but these cameras do not store
 * presets in the 90s: recalling one never moved the camera.) */
#define PAT_STA_TMP "/tmp/ptzpat.sta"
static int pat_sta_path(int n, char *p)
{
    int k;
    if (!pat_path(n, p)) return 0;
    for (k = 0; p[k]; k++) ;
    p[k - 3] = 's'; p[k - 2] = 't'; p[k - 1] = 'a';
    return 1;
}
static int pat_has_sta(int n) { char p[72]; return pat_sta_path(n, p) && exists(p); }
static int file_copy(const char *src, const char *dst)   /* via dst.new + rename; 0 = ok */
{
    char np[80];
    long in, out, r;
    int k;
    static unsigned char b[512];
    for (k = 0; dst[k] && k < 70; k++) np[k] = dst[k];
    np[k++] = '.'; np[k++] = 'n'; np[k++] = 'e'; np[k++] = 'w'; np[k] = 0;
    in = sys(SYS_open, (long)src, 0, 0, 0, 0, 0);
    if (in < 0) return 2;
    out = sys(SYS_open, (long)np, 01 | 0100 | 01000, 0644, 0, 0, 0);
    if (out < 0) { sys(SYS_close, in, 0, 0, 0, 0, 0); return 3; }
    while ((r = sys(SYS_read, in, (long)b, sizeof(b), 0, 0, 0)) > 0) sys(SYS_write, out, (long)b, r, 0, 0, 0);
    sys(SYS_fsync, out, 0, 0, 0, 0, 0);
    sys(SYS_close, out, 0, 0, 0, 0, 0);
    sys(SYS_close, in, 0, 0, 0, 0, 0);
    sys(SYS_rename, (long)np, (long)dst, 0, 0, 0, 0);
    return 0;
}
static int pat_save(int n)   /* copy /tmp/ptzpat.rec to PAT_DIR; 0 = ok */
{
    char p[64], np[72];
    long in, out, r;
    int k;
    static unsigned char b[4096];
    if (!pat_path(n, p)) return 1;
    sys(SYS_mkdir, (long)PAT_DIR, 0755, 0, 0, 0, 0);
    for (k = 0; p[k]; k++) np[k] = p[k];
    np[k++] = '.'; np[k++] = 'n'; np[k++] = 'e'; np[k++] = 'w'; np[k] = 0;
    in = sys(SYS_open, (long)PAT_TMP, 0, 0, 0, 0, 0);
    if (in < 0) return 2;
    out = sys(SYS_open, (long)np, 01 | 0100 | 01000, 0644, 0, 0, 0);
    if (out < 0) { sys(SYS_close, in, 0, 0, 0, 0, 0); return 3; }
    while ((r = sys(SYS_read, in, (long)b, sizeof(b), 0, 0, 0)) > 0) sys(SYS_write, out, (long)b, r, 0, 0, 0);
    sys(SYS_fsync, out, 0, 0, 0, 0, 0);
    sys(SYS_close, out, 0, 0, 0, 0, 0);
    sys(SYS_close, in, 0, 0, 0, 0, 0);
    sys(SYS_rename, (long)np, (long)p, 0, 0, 0, 0);
    sys(SYS_unlink, (long)PAT_TMP, 0, 0, 0, 0, 0);
    if (pat_spd_path(n, p) && (!exists(PAT_SPD_TMP) || file_copy(PAT_SPD_TMP, p))) sys(SYS_unlink, (long)p, 0, 0, 0, 0, 0);
    sys(SYS_unlink, (long)PAT_SPD_TMP, 0, 0, 0, 0, 0);
    if (pat_sta_path(n, p)) {   /* start point: the new one, or none (then replay falls back to preset 90+n) */
        if (!exists(PAT_STA_TMP) || file_copy(PAT_STA_TMP, p)) sys(SYS_unlink, (long)p, 0, 0, 0, 0, 0);
        sys(SYS_unlink, (long)PAT_STA_TMP, 0, 0, 0, 0, 0);
        for (k = 0; p[k]; k++) ;
        p[k - 3] = 'e'; p[k - 2] = 'x'; p[k - 1] = 't'; sys(SYS_unlink, (long)p, 0, 0, 0, 0, 0);   /* its swing: noted when it plays */
    }
    return 0;
}

/* ---- controller-run patrols (any camera) ----
 * SET PATROL n, then preset numbers each followed by ENTER, then SET PATROL (ptzkeys.c) -> "patrolsave n"
 * keeps the list as PAT_DIR/<camera ip>_patrol<n>.txt ("1 2 1"). "patrol n" in patrol mode: if that file
 * exists, recall each preset in turn, PAT_DIR/steptime seconds per step (default 6); tap = once,
 * hold = loop (PAT_LOOP), any key stops (PAT_PLAY). */
#define PATROL_TMP  "/tmp/ptzpatrol.new"
#define PATROL_MAX  16
static int patrol_path(int n, char *p)
{
    char ip[16];
    int len = cur_ip(ip), k = 0, i;
    const char *d = PAT_DIR "/", *e = "_patrol";
    if (!len) return 0;
    for (i = 0; d[i]; i++) p[k++] = d[i];
    for (i = 0; i < len; i++) p[k++] = ip[i];
    for (i = 0; e[i]; i++) p[k++] = e[i];
    k += utoa((u32)n, p + k);
    p[k++] = '.'; p[k++] = 't'; p[k++] = 'x'; p[k++] = 't'; p[k] = 0;
    return 1;
}
static u32 step_ms(void)
{
    char b[8];
    long f = sys(SYS_open, (long)PAT_DIR "/steptime", 0, 0, 0, 0, 0), r;
    u32 v = 0;
    int k;
    if (f < 0) return 6000;
    r = sys(SYS_read, f, (long)b, sizeof(b), 0, 0, 0);
    sys(SYS_close, f, 0, 0, 0, 0, 0);
    for (k = 0; k < r && b[k] >= '0' && b[k] <= '9'; k++) v = v * 10 + (u32)(b[k] - '0');
    if (v < 2 || v > 60) v = 6;
    return v * 1000;
}
/* "1 2 1" (keypad) or "1:15 2:25:3 3" (web page: preset[:hold seconds 2..300, 0 = Time per Step[:move speed
 * 1..5, 0 = the camera's own preset move]]) */
static int patrol_read_ts(const char *path, int *steps, int *times, int *speeds)   /* number of steps */
{
    char b[320];
    long f = sys(SYS_open, (long)path, 0, 0, 0, 0, 0), r;
    int k, cnt = 0, v[3], fi = 0;
    if (f < 0) return 0;
    r = sys(SYS_read, f, (long)b, sizeof(b) - 1, 0, 0, 0);
    sys(SYS_close, f, 0, 0, 0, 0, 0);
    if (r <= 0) return 0;
    v[0] = v[1] = v[2] = -1;
    for (k = 0; k <= r; k++) {
        char c = k < r ? b[k] : ' ';
        if (c >= '0' && c <= '9') { v[fi] = (v[fi] < 0 ? 0 : v[fi] * 10) + (c - '0'); if (v[fi] > 9999) v[fi] = 9999; }
        else if (c == ':' && v[0] >= 0 && fi < 2) fi++;
        else if (v[0] >= 0) {
            if (v[0] >= 1 && v[0] <= 255 && cnt < PATROL_MAX) {
                if (times) times[cnt] = (v[1] >= 2 && v[1] <= 300) ? v[1] : 0;
                if (speeds) speeds[cnt] = (v[2] >= 1 && v[2] <= 5) ? v[2] : 0;
                steps[cnt++] = v[0];
            }
            v[0] = v[1] = v[2] = -1; fi = 0;
        }
    }
    return cnt;
}
static int patrol_read_t(const char *path, int *steps, int *times) { return patrol_read_ts(path, steps, times, 0); }
static int patrol_read(const char *path, int *steps) { return patrol_read_t(path, steps, 0); }
static void play_end(int n, int kind, int finished)   /* exec the Finished / Stopped badge */
{
    char *aa[7], *env[2], num[4], cn[4], ip[17]; int other = 0;
    if (direct_run && cur_ip(ip) && !sel_is(ip)) other = cam_number(ip);   /* another camera is on the screen: say whose it was */
    cn[utoa((u32)other, cn)] = 0;
    num[0] = (char)('0' + (n >= 10 ? 1 : n)); num[1] = n >= 10 ? '0' : 0; num[2] = 0;
    aa[0] = (char *)"ptzosd"; aa[1] = (char *)"patend"; aa[2] = num; aa[3] = (char *)(finished ? "done" : "stop");
    aa[4] = (char *)(kind == 1 ? "patrol" : kind == 2 ? "pattern" : "preset"); aa[5] = other ? cn : 0; aa[6] = 0;
    env[0] = (char *)"PATH=/bin:/sbin:/usr/bin:/usr/sbin"; env[1] = 0;
    sys(SYS_execve, (long)"/mnt/mtd/oem/bin/ptzosd", (long)aa, (long)env, 0, 0, 0);
}
/* After a preset recall. Empty presets cannot be asked for: the cameras list all 128 as set. So, only when no position
 * is noted for this preset (never saved or recalled in a way we could note), watch the camera; if it stays where it is,
 * say so. It may also simply have been there already, so the badge does not claim that the preset is empty. */
static long log_end(void) { long f = sys(SYS_open, (long)"/tmp/ptzkeys.log", 0, 0, 0, 0, 0), r; if (f < 0) return 0; r = sys(SYS_lseek, f, 0, 2, 0, 0, 0); sys(SYS_close, f, 0, 0, 0, 0, 0); return r; }
static int prepos_read(int p, char *key, int max);
static int prepos_own(const char *key);
static void preset_moved(int n)
{
    char ip[16], a[96], b[96], num[4], *aa[4], *env[2];
    u32 port, t0 = now_ms(); long l0 = log_end();
    if (prepos_read(n, a, sizeof(a)) || !cam_onvif(ip, &port) || onvif_pos(ip, port, a, sizeof(a))) return;
    while (now_ms() - t0 < 1500) {
        msleep(150);
        if (log_end() != l0) return;   /* something else was pressed */
        if (onvif_pos(ip, port, b, sizeof(b)) || !keyeq(a, b)) return;   /* it moves (or does not answer) */
    }
    num[utoa((u32)n, num)] = 0;
    aa[0] = (char *)"ptzosd"; aa[1] = (char *)"presetidle"; aa[2] = num; aa[3] = 0;
    env[0] = (char *)"PATH=/bin:/sbin:/usr/bin:/usr/sbin"; env[1] = 0;
    sys(SYS_execve, (long)"/mnt/mtd/oem/bin/ptzosd", (long)aa, (long)env, 0, 0, 0);
}
static u32 patrol_prog(u32 before, u32 total, int i, int cnt)   /* bar at before/total now; returns that anchor */
{
    char pl[48]; int k = 0;
    u32 t0 = now_ms() - before;
    pl[k++] = 'P'; pl[k++] = ' '; k += utoa(t0, pl + k); pl[k++] = ' '; k += utoa(total, pl + k);
    pl[k++] = ' '; k += utoa((u32)(i + 1), pl + k); pl[k++] = ' '; k += utoa((u32)cnt, pl + k); pl[k++] = '\n'; pl[k] = 0;
    prog_write(pl);
    return t0;
}
/* exact position of preset p on the selected camera, learnt when it is saved (SET PRESET p ENTER, see
 * ptzkeys.c) or reached by a patrol: PAT_DIR/<ip>_pos<p>.txt = "pan,tilt,zoom,". The camera's own preset
 * list has only rough positions (some read 0,0,0), so they cannot be used. */
#define HOMEP (-1)   /* "preset" number of the home position: <ip>_home.txt, noted by SET HOME */
static int prepos_path(int p, char *q)
{
    char ip[16];
    int len = cur_ip(ip), k = 0, i;
    const char *d = PAT_DIR "/", *e = p < 0 ? "_home" : "_pos";
    if (!len) return 0;
    for (i = 0; d[i]; i++) q[k++] = d[i];
    for (i = 0; i < len; i++) q[k++] = ip[i];
    for (i = 0; e[i]; i++) q[k++] = e[i];
    if (p >= 0) k += utoa((u32)p, q + k);
    q[k++] = '.'; q[k++] = 't'; q[k++] = 'x'; q[k++] = 't'; q[k] = 0;
    return 1;
}
/* picture of preset p: the camera's small snapshot (640x360, ~10 KB, no login) saved next to its position
 * as PAT_DIR/<ip>_pic<p>.jpg, for the web page's preset buttons. Runs detached: the caller does not wait. */
static void prepic_take(int p, const char *cip)
{
    long c = sys(SYS_fork, 0, 0, 0, 0, 0, 0);
    if (c < 0) return;
    if (c > 0) { int st; sys(SYS_wait4, c, (long)&st, 0, 0, 0, 0); return; }
    if (sys(SYS_fork, 0, 0, 0, 0, 0, 0) != 0) sys(SYS_exit, 0, 0, 0, 0, 0, 0);   /* worker is orphaned: no zombie */
    {
        static char url[64], tmp[80], fin[80];
        char *wa[8], *env[2];
        int k = 0, i, n; long w, st[30];
        const char *a = "http://", *b = "/snapshot.jpg?stream=1", *d = PAT_DIR "/", *e = "_pic";
        for (i = 0; a[i]; i++) url[k++] = a[i];
        for (i = 0; cip[i] && i < 15; i++) url[k++] = cip[i];
        for (i = 0; b[i]; i++) url[k++] = b[i];
        url[k] = 0;
        k = 0;
        for (i = 0; d[i]; i++) fin[k++] = d[i];
        for (i = 0; cip[i] && i < 15; i++) fin[k++] = cip[i];
        for (i = 0; e[i]; i++) fin[k++] = e[i];
        k += utoa((u32)p, fin + k);
        fin[k++] = '.'; fin[k++] = 'j'; fin[k++] = 'p'; fin[k++] = 'g'; fin[k] = 0;
        for (n = 0; n <= k; n++) tmp[n] = fin[n];
        tmp[k] = '.'; tmp[k + 1] = 'n'; tmp[k + 2] = 0;
        wa[0] = (char *)"wget"; wa[1] = (char *)"-q"; wa[2] = (char *)"-T"; wa[3] = (char *)"4";
        wa[4] = (char *)"-O"; wa[5] = tmp; wa[6] = url; wa[7] = 0;
        env[0] = (char *)"PATH=/bin:/sbin:/usr/bin:/usr/sbin"; env[1] = 0;
        msleep(600);   /* let focus and exposure settle */
        w = sys(SYS_fork, 0, 0, 0, 0, 0, 0);
        if (w == 0) { sys(SYS_execve, (long)"/usr/bin/wget", (long)wa, (long)env, 0, 0, 0); sys(SYS_exit, 127, 0, 0, 0, 0, 0); }
        if (w > 0) {
            int ws = 0; long fd;
            sys(SYS_wait4, w, (long)&ws, 0, 0, 0, 0);
            fd = sys(SYS_open, (long)tmp, 0, 0, 0, 0, 0);
            if (fd >= 0) {
                long sz = sys(SYS_lseek, fd, 0, 2 /* SEEK_END */, 0, 0, 0);
                unsigned char m[2] = { 0, 0 };
                sys(SYS_lseek, fd, 0, 0, 0, 0, 0);
                sys(SYS_read, fd, (long)m, 2, 0, 0, 0);
                sys(SYS_close, fd, 0, 0, 0, 0, 0);
                if ((ws & 0xffff) == 0 && sz > 1000 && sz < 400000 && m[0] == 0xff && m[1] == 0xd8)   /* a JPEG */
                    sys(SYS_rename, (long)tmp, (long)fin, 0, 0, 0, 0);
            }
            sys(SYS_unlink, (long)tmp, 0, 0, 0, 0, 0);
        }
        (void)st;
    }
    sys(SYS_exit, 0, 0, 0, 0, 0, 0);
}
static int prepos_learn(int p, const char *cip, u32 cport, int saved)   /* note where the camera is now as preset p; 0 = it answered */
{   /* saved: SET PRESET was just used (see "Quick Align"); else the camera went to its own preset p */
    char q[72], key[128];
    long f;
    if (!prepos_path(p, q) || onvif_pos(cip, cport, key, 96)) return -1;
    if (saved && align_shift(cip, key, 1)) { int k = slen(key); key[k++] = 'a'; key[k] = 0; }
    sys(SYS_mkdir, (long)PAT_DIR, 0755, 0, 0, 0, 0);
    f = sys(SYS_open, (long)q, 01 | 0100 | 01000, 0644, 0, 0, 0);
    if (f >= 0) { sys(SYS_write, f, (long)key, slen(key), 0, 0, 0); sys(SYS_close, f, 0, 0, 0, 0, 0); }
    if (p >= 0) prepic_take(p, cip);
    return 0;
}
/* SET PRESET n ENTER / SET HOME went to the screen program, which tells the camera to save and never says how that went.
 * So a child asks the camera for its position (needed anyway): an answer = "SAVED", none = "NOT SAVED". The camera's
 * reply to the save itself is not seen here. */
static void save_state(int m, const char *note)
{
    savemode = m; c_note = note;
    c_big = m == 1 ? "SAVING" : m == 2 ? "SAVED" : "Not saved";
}
static void save_ask(int p, u32 wait)   /* p: preset number or HOMEP */
{
    camnum = 1; presetnum = 0; homemode = 0;
    save_state(1, "Asking the camera");
    savepid = sys(SYS_fork, 0, 0, 0, 0, 0, 0);
    if (savepid == 0) {
        char ip[16]; u32 port; int rc = 2;
        sys(SYS_setsid, 0, 0, 0, 0, 0, 0);
        if (cam_onvif(ip, &port)) { msleep(wait); rc = prepos_learn(p, ip, port, 1) ? 1 : 0; }
        logres(rc ? "    FAIL (camera did not answer)\n" : "    saved\n");
        sys(SYS_exit, rc, 0, 0, 0, 0, 0);
    }
    if (savepid < 0) { savepid = 0; save_state(3, "Try again"); }
}
/* "pan,tilt,zoom," texts: the same spot? (pan and tilt within 0.004, about half a degree; zoom within 0.02) */
static int dec5(const char **sp)   /* next number x 100000, also "-1.5e-05" */
{
    const char *c = *sp; int neg = 0, v = 0, d = -1, e = 0;
    if (*c == '-') { neg = 1; c++; }
    for (; (*c >= '0' && *c <= '9') || *c == '.'; c++) {
        if (*c == '.') { d = 0; continue; }
        if (d >= 5) continue;
        v = v * 10 + (*c - '0'); if (d >= 0) d++;
    }
    for (d = d < 0 ? 0 : d; d < 5; d++) v *= 10;
    if (*c == 'e' || *c == 'E') { c++; if (*c == '-') { for (c++; *c >= '0' && *c <= '9'; c++) e = e * 10 + (*c - '0'); while (e-- > 0 && v) v = (int)udiv((u32)v, 10); } }
    while (*c && *c != ',') c++;
    if (*c == ',') c++;
    *sp = c;
    return neg ? -v : v;
}
static int pos_near(const char *a, const char *b)
{
    int i;
    for (i = 0; i < 3; i++) {
        int d, lim = i < 2 ? 400 : 2000;
        if (!*a || !*b) return 0;
        d = dec5(&a) - dec5(&b);
        if (d > lim || d < -lim) return 0;
    }
    return 1;
}
static int prepos_read(int p, char *key, int max)   /* 1 = known */
{
    char q[72];
    long f, r;
    if (!prepos_path(p, q) || (f = sys(SYS_open, (long)q, 0, 0, 0, 0, 0)) < 0) return 0;
    r = sys(SYS_read, f, (long)key, max - 1, 0, 0, 0);
    sys(SYS_close, f, 0, 0, 0, 0, 0);
    if (r < 6) return 0;
    key[r] = 0;
    return 1;
}
/* ---- Quick Align (web page): correction for a camera that was set up slightly turned ----
 * Reference: PAT_DIR/<ip>_ref.txt = "pan,tilt,zoom," of a fixed mark in the hall, with a picture. Correction: ALIGN_DIR/<ip> =
 * "<pan> <tilt> <time>", 1/100000 of the ONVIF range: where the mark is found today minus the reference, never added up.
 * All noted positions (presets, pattern starts, reference) stay in the reference frame; they are shifted when used and
 * shifted back when noted. The camera's own presets cannot be shifted, so with a correction the noted position is used
 * instead of CALL PRESET. A preset saved while a correction is on is stored shifted in the camera: its note gets an "a" at
 * the end and is always used, also without a correction, until presetrestore writes the camera's copy anew. */
#define SLOWRUN "/tmp/ptzslowrun"             /* exists while one runs (with PAT_PLAY, so any key stops it) */
#define SLOWBY "/tmp/ptzslowby"               /* from the hook: 'm' = CALL HOME took over */
static long now_s(void);
#define ALIGN_DIR "/mnt/mtd/oem/etc/ptzalign"
/* 1.0 of the position is about 175 degrees of pan but only about 28 of tilt: limits of about 17 and 11 degrees */
#define ALIGN_LIM(i) ((i) ? 40000 : 10000)   /* larger differences are a mistake (another mark, or the camera was turned the wrong way) */
static int fmt5(int v, char *b)   /* 1/100000 -> "-0.01230" */
{
    int k = 0, i; char t[12];
    if (v < 0) { b[k++] = '-'; v = -v; }
    utoa((u32)v + 1000000, t);   /* 1dddddd: one digit before, five after the point */
    b[k++] = t[1]; b[k++] = '.'; for (i = 2; i < 7; i++) b[k++] = t[i];
    b[k] = 0;
    return k;
}
static int align_get(const char *ip, int *off)   /* 1 = a correction that is not zero */
{
    char p[64], b[48]; int k = 0, i = 0, j; const char *d = ALIGN_DIR "/";
    while (*d) p[k++] = *d++;
    for (j = 0; ip[j] && j < 15; j++) p[k++] = ip[j];
    p[k] = 0; off[0] = off[1] = 0;
    if (rd_text(p, b, sizeof(b)) < 3) return 0;
    for (j = 0; j < 2; j++) {
        int neg = b[i] == '-', v = 0;
        if (neg) i++;
        while (b[i] >= '0' && b[i] <= '9' && v < 1000000) v = v * 10 + (b[i++] - '0');
        if (b[i] != ' ') { off[0] = off[1] = 0; return 0; }
        i++;
        if (v > ALIGN_LIM(j)) { off[0] = off[1] = 0; return 0; }
        off[j] = neg ? -v : v;
    }
    return off[0] || off[1];
}
static void key_add(char *key, int dx, int dy)   /* key: at least 128 bytes when it can grow; keeps the zoom as it is */
{
    const char *c = key; char z[40]; int p = dec5(&c), t = dec5(&c), k = 0, i;
    while (c[k] && k < 39) { z[k] = c[k]; k++; }
    z[k] = 0;
    p += dx; t += dy;
    p = p > 100000 ? 100000 : p < -100000 ? -100000 : p; t = t > 100000 ? 100000 : t < -100000 ? -100000 : t;
    k = fmt5(p, key); key[k++] = ','; k += fmt5(t, key + k); key[k++] = ',';
    for (i = 0; z[i]; i++) key[k++] = z[i];
    key[k] = 0;
}
static int align_shift(const char *ip, char *key, int back)   /* 1 = shifted */
{
    int o[2];
    if (!align_get(ip, o)) return 0;
    key_add(key, back ? -o[0] : o[0], back ? -o[1] : o[1]);
    return 1;
}
static int prepos_own(const char *key) { int k = slen(key); while (k && (key[k - 1] == '\n' || key[k - 1] == ' ')) k--; return k && key[k - 1] == 'a'; }
/* where to send the selected camera for preset p today (key: 128 bytes). 0 = not known, 1 = known, but CALL PRESET goes to
 * the same place, 2 = only this position is right */
static int prepos_go(int p, char *key)
{
    char ip[17]; int own, sh;
    if (!cur_ip(ip) || !prepos_read(p, key, 96)) return 0;
    own = prepos_own(key); sh = align_shift(ip, key, 0);
    return own || sh ? 2 : 1;
}
/* go there at full speed. Like a slow move it owns PAT_PLAY, so any key or the joystick stops it: the camera itself would
 * not listen to the joystick until it has arrived */
static int corr_move(const char *key)
{
    char cip[16], now[96], last[96], pid[12]; u32 port, t0, still; long f; int m, done = 0, n;
    if (!cam_onvif(cip, &port)) return 2;
    m = (int)mypid_s(pid);
    f = sys(SYS_open, (long)PAT_PLAY ".new", 01 | 0100 | 01000, 0644, 0, 0, 0);
    if (f < 0) return 3;
    sys(SYS_write, f, (long)pid, m, 0, 0, 0); sys(SYS_close, f, 0, 0, 0, 0, 0);
    sys(SYS_unlink, (long)PAT_PLAYT, 0, 0, 0, 0, 0); sys(SYS_unlink, (long)SLOWBY, 0, 0, 0, 0, 0);
    wr_text(SLOWRUN, pid, 0, 0);
    sys(SYS_rename, (long)PAT_PLAY ".new", (long)PAT_PLAY, 0, 0, 0, 0);
    last[0] = 0; t0 = still = now_ms();
    if (onvif_absmove(cip, port, key, 0)) done = -1;
    while (!done) {
        for (n = 0; n < 6 && still_mine(); n++) msleep(20);
        if (n < 6) break;
        if (onvif_pos(cip, port, now, sizeof(now))) { if (now_ms() - t0 > 6000) done = 1; continue; }
        if (!keyeq(now, last)) { int i; for (i = 0; now[i]; i++) last[i] = now[i]; last[i] = 0; still = now_ms(); }
        if (now_ms() - still >= 600 && now_ms() - t0 >= 1200) done = 1;
        if (now_ms() - t0 > 20000) done = 1;
    }
    if (!done) {   /* stopped: hold still, unless something else moves the camera now */
        char by[4]; by[0] = 0; rd_text(SLOWBY, by, sizeof(by));
        if (by[0] != 'm' && !exists(PAT_PLAY)) cam_halt(cip, port);
    }
    if (still_mine()) sys(SYS_unlink, (long)PAT_PLAY, 0, 0, 0, 0, 0);
    { char r[12]; if (rd_text(SLOWRUN, r, sizeof(r)) > 0 && streq(r, pid)) sys(SYS_unlink, (long)SLOWRUN, 0, 0, 0, 0, 0); }
    logres(done < 0 ? "    camera did not answer\n" : done ? "    aligned position reached\n" : "    aligned move stopped\n");
    return done < 0 ? 4 : 0;
}
static void slow_halt(void);
static int corr_go(int p)   /* 1 = preset p needed its noted position and was sent there; 0 = recall it the usual way */
{
    char key[128];
    if (prepos_go(p, key) != 2) return 0;
    slow_halt();
    return corr_move(key) == 0;
}
/* ---- slow move to a preset (number key held in preset mode) ----
 * Pan and tilt: one ONVIF AbsoluteMove at a chosen speed (far smoother than many small steps); the camera has only a few
 * speeds, so each axis runs at the two nearest ones, the faster first. It ignores the zoom speed there, so the zoom runs
 * with VISCA "zoom at speed 0..7" and ends with "zoom to position". The slowest zoom crosses the whole range in 12 s and the
 * slowest tilt is quick too: on long moves they arrive first. Speeds measured on the VX630A, per second:
 * pan and tilt in 1/100000 of the ONVIF range, zoom in VISCA units (16384 = full tele). */
#define SLOWCONF "/mnt/mtd/oem/etc/ptzslow"   /* seconds; 0 = off */
#define PRE_MS 600
static const u32 pan_v[18] = { 630, 930, 1330, 1800, 2490, 3400, 4500, 5880, 7300, 9100, 10900, 13000, 15400, 17600, 20300, 23400, 26800, 29000 };
static const u32 tilt_v[10] = { 4100, 4860, 6350, 8430, 11300, 16000, 22000, 28300, 34000, 42000 };
static const u32 zoom_v[8] = { 1334, 1417, 1840, 2205, 2638, 3139, 3991, 4402 };
static int newer(void);
static u32 slow_secs(void)
{
    char b[8]; u32 s;
    if (rd_text(SLOWCONF, b, sizeof(b)) < 1) return 10;
    s = parse_u(b, 2);
    return s > 30 ? 30 : s;
}
struct axis { u32 k1, k2, sw; };   /* speed k1 until sw ms, then k2 */
static struct axis axis_plan(u32 d, u32 ms, const u32 *v, u32 n)
{
    struct axis a; u32 run = ms - 400, want = udiv(d * 1000, run), k = 0, hi;   /* 0.4 s: until it is up to speed */
    while (k + 1 < n && v[k + 1] <= want) k++;
    a.k1 = a.k2 = k; a.sw = 0;
    if (want <= v[0] || k + 1 >= n) return a;
    hi = udiv(d * 1000 - v[k] * run, v[k + 1] - v[k]);
    if (hi < 600) return a;
    a.k1 = k + 1;
    if (hi + 800 > run) a.k2 = k + 1; else a.sw = hi + 400;
    return a;
}
static int pt_move(const char *ip, u32 port, const char *key, u32 ps, u32 ts)   /* ps, ts: speed in 1/1000 */
{
    static char body[1300], rep[2000]; char num[2][8]; const char *part[7]; int i, j, k = 0, c = 0, st[2], en[2];
    for (i = 0; key[i] && c < 2; i++) if (key[i] == ',') { en[c++] = i; }
    if (c < 2) return -1;
    st[0] = 0; st[1] = en[0] + 1;
    for (i = 0; i < 2; i++) { u32 v = 1000 + (i ? ts : ps); char t[8]; if (v > 1999) v = 1999; utoa(v, t); num[i][0] = '0'; num[i][1] = '.'; num[i][2] = t[1]; num[i][3] = t[2]; num[i][4] = t[3]; num[i][5] = 0; }
    part[0] = "<?xml version=\"1.0\" encoding=\"UTF-8\"?><s:Envelope xmlns:s=\"http://www.w3.org/2003/05/soap-envelope\" "
        "xmlns:tptz=\"http://www.onvif.org/ver20/ptz/wsdl\" xmlns:tt=\"http://www.onvif.org/ver10/schema\"><s:Body>"
        "<tptz:AbsoluteMove><tptz:ProfileToken>mainStream_Profile_Token</tptz:ProfileToken><tptz:Position><tt:PanTilt x=\"";
    part[1] = "\" y=\""; part[2] = "\"/></tptz:Position><tptz:Speed><tt:PanTilt x=\""; part[3] = num[0]; part[4] = "\" y=\""; part[5] = num[1];
    part[6] = "\"/></tptz:Speed></tptz:AbsoluteMove></s:Body></s:Envelope>";
    for (i = 0; i < 7; i++) {
        for (j = 0; part[i][j]; j++) body[k++] = part[i][j];
        if (i < 2) for (j = st[i]; j < en[i] && j < st[i] + 24; j++) {
            char ch = key[j]; if (!((ch >= '0' && ch <= '9') || ch == '.' || ch == '-' || ch == 'e' || ch == 'E' || ch == '+')) return -1;
            body[k++] = ch;
        }
    }
    body[k] = 0;
    return http_post(ip, port, "/onvif/PTZ", "application/soap+xml; charset=utf-8", body, rep, sizeof(rep)) > 0 ? 0 : -1;
}
static long vs_open(const char *ip)
{
    struct { unsigned short fam, port; u32 addr; char z[8]; } sa;
    long fd, tv[2]; long long a = ipv4(ip); int k;
    if (a < 0 || (fd = sys(SYS_socket, 2, 2, 0, 0, 0, 0)) < 0) return -1;
    tv[0] = 0; tv[1] = 60000;
    sys(SYS_setsockopt, fd, 1, 20 /* SO_RCVTIMEO */, (long)tv, sizeof(tv), 0);
    for (k = 0; k < 8; k++) sa.z[k] = 0;
    sa.fam = 2; sa.port = (unsigned short)(((1259 & 255) << 8) | (1259 >> 8));
    sa.addr = (u32)(((a >> 24) & 255) | (((a >> 16) & 255) << 8) | (((a >> 8) & 255) << 16) | ((a & 255) << 24));
    if (sys(SYS_connect, fd, (long)&sa, sizeof(sa), 0, 0, 0) < 0) { sys(SYS_close, fd, 0, 0, 0, 0, 0); return -1; }
    return fd;
}
static int vs_ask(long fd, const unsigned char *q, int len, u32 *val)   /* only an answer of len bytes counts (not an ack) */
{
    unsigned char r[24]; long n; int i, k;
    sys(SYS_write, fd, (long)q, 5, 0, 0, 0);
    for (k = 0; k < 5; k++) {
        n = sys(SYS_read, fd, (long)r, sizeof(r), 0, 0, 0);
        if (n < 0) return -1;
        if (n != len || r[1] != 0x50) continue;
        for (*val = 0, i = 2; i < n - 1; i++) *val = *val * 16 + (r[i] & 15);   /* pan+tilt: 32 bits */
        return 0;
    }
    return -1;
}
static void vs_zoom(long fd, int v) { unsigned char c[6] = { 0x81, 1, 4, 7, 0, 0xff }; c[4] = (unsigned char)v; sys(SYS_write, fd, (long)c, 6, 0, 0, 0); }
static void vs_zoomto(long fd, u32 z)
{
    unsigned char c[9] = { 0x81, 1, 4, 0x47, 0, 0, 0, 0, 0xff }; int i;
    for (i = 0; i < 4; i++) c[4 + i] = (unsigned char)((z >> (12 - 4 * i)) & 15);
    sys(SYS_write, fd, (long)c, 9, 0, 0, 0);
}
static int slow_play(int n, const char *key, u32 ms)   /* key = the preset's noted position */
{
    static const unsigned char qz[5] = { 0x81, 9, 4, 0x47, 0xff }, qp[5] = { 0x81, 9, 6, 0x12, 0xff };
    char cip[16], now[96], pid[12]; const char *a = key, *b = now; u32 port, z = 0, zt, d[3], t0, still = 0, lastp = 0, p, asked = 0;
    struct axis ax[2]; long f, vs; int i, m, zdir = 0, zk = 0, zout = 0, part = 0, finished = 0, replaced = 0;
    if (!cam_onvif(cip, &port) || onvif_pos(cip, port, now, sizeof(now)) || (vs = vs_open(cip)) < 0) return 2;
    for (i = 0; i < 3; i++) { int x = dec5(&a), y = dec5(&b), e = x - y; d[i] = (u32)(e < 0 ? -e : e); if (i == 2) { if (x < 0) x = 0; z = ((u32)x * 10737) >> 16; } }
    if (!vs_ask(vs, qz, 7, &zt)) { zdir = z > zt + 40 ? 1 : zt > z + 40 ? -1 : 0; d[2] = zdir > 0 ? z - zt : zdir < 0 ? zt - z : 0; }
    else { zdir = 0; if (d[2] > 300) { sys(SYS_close, vs, 0, 0, 0, 0, 0); return 2; } }   /* cannot steer the zoom: caller recalls normally */
    m = (int)mypid_s(pid);
    f = sys(SYS_open, (long)PAT_PLAY ".new", 01 | 0100 | 01000, 0644, 0, 0, 0);
    if (f < 0) { sys(SYS_close, vs, 0, 0, 0, 0, 0); return 3; }
    sys(SYS_write, f, (long)pid, m, 0, 0, 0); sys(SYS_close, f, 0, 0, 0, 0, 0);
    sys(SYS_unlink, (long)PAT_PLAYT, 0, 0, 0, 0, 0); sys(SYS_unlink, (long)SLOWBY, 0, 0, 0, 0, 0);
    wr_text(SLOWRUN, pid, 0, 0);
    sys(SYS_rename, (long)PAT_PLAY ".new", (long)PAT_PLAY, 0, 0, 0, 0);
    ax[0] = axis_plan(d[0], ms, pan_v, 18); ax[1] = axis_plan(d[1], ms, tilt_v, 10);
#define PS(x) (((x) * 1000 + 300) / 24)
#define TS(x) (((x) * 1000 + 300) / 20)
    while (zk < 7 && udiv(d[2] * 1000, zoom_v[zk]) + 200 > ms) zk++;
    t0 = now_ms();
    { char pl[32]; int k = 0; pl[k++] = 'P'; pl[k++] = ' '; k += utoa(t0, pl + k); pl[k++] = ' '; k += utoa(ms, pl + k); pl[k++] = '\n'; pl[k] = 0; prog_write(pl); }
    if (d[0] > 150 || d[1] > 150) { if (pt_move(cip, port, key, PS(ax[0].k1), TS(ax[1].k1))) finished = -1; }
    if (zdir && !finished) { vs_zoom(vs, (zdir > 0 ? 0x20 : 0x30) | zk); zout = 1; }
    still = now_ms();
    while (!finished) {
        u32 el = now_ms() - t0, q;
        if (!still_mine()) break;
        if (zout && !vs_ask(vs, qz, 7, &q)) {   /* the last bit: exactly to the position */
            int left = zdir > 0 ? (int)(z - q) : (int)(q - z);
            if (left <= (int)(zoom_v[zk] >> 3)) { vs_zoomto(vs, z); zout = 0; }
        }
        if (part < 3 && ((!(part & 1) && ax[0].sw && el >= ax[0].sw) || (!(part & 2) && ax[1].sw && el >= ax[1].sw))) {
            if (ax[0].sw && el >= ax[0].sw) part |= 1;
            if (ax[1].sw && el >= ax[1].sw) part |= 2;
            if (!still_mine()) break;
            pt_move(cip, port, key, PS(part & 1 ? ax[0].k2 : ax[0].k1), TS(part & 2 ? ax[1].k2 : ax[1].k1));
        }
        if (now_ms() - asked >= 200) {
            asked = now_ms();
            if (vs_ask(vs, qp, 11, &p) || p != lastp) { lastp = p; still = asked; }   /* no answer is not "standing still" */
            if (!zout && el > 1500 && asked - still >= 700) { finished = 1; break; }
        }
        if (el > ms + (ms >> 1) + 6000) { finished = 1; break; }
        msleep(20);
    }
    if (finished < 1) {   /* stopped: hold still, unless CALL HOME moves it now */
        char by[4]; by[0] = 0; rd_text(SLOWBY, by, sizeof(by));
        if (by[0] != 'm') { vs_zoom(vs, 0); cam_halt(cip, port); }
    } else onvif_absmove(cip, port, key, 0);   /* already there: exact, and the camera forgets the slow speed */
    sys(SYS_close, vs, 0, 0, 0, 0, 0);
    if (still_mine()) { sys(SYS_unlink, (long)PAT_PROG, 0, 0, 0, 0, 0); sys(SYS_unlink, (long)PAT_PLAY, 0, 0, 0, 0, 0); }
    else { msleep(300); replaced = exists(PAT_PLAY); }
    { char r[12]; if (rd_text(SLOWRUN, r, sizeof(r)) > 0 && streq(r, pid)) sys(SYS_unlink, (long)SLOWRUN, 0, 0, 0, 0, 0); }
    { char tx[12]; tx[utoa(now_ms() - t0, tx)] = 0; logres("    slow move took ms "); logres(tx); logres("\n"); }
    if (!replaced && (finished == 1 || !newer())) play_end(n, 0, finished == 1);   /* another badge is up: no "Stopped" over it */
    return 0;
}
static void slow_halt(void)   /* before another way of moving the camera takes over */
{
    if (exists(SLOWRUN)) { sys(SYS_unlink, (long)PAT_PLAY, 0, 0, 0, 0, 0); msleep(350); }
}
static void sel_halt(void) { char ip[17]; if (cur_ip(ip)) run_halt(ip); }   /* a pattern or patrol on the selected camera */
static const char *move_speed[6] = { 0, "0.05", "0.1", "0.2", "0.4", "0.7" };   /* very slow .. fast */
static int patrol_play(int n, const char *path)
{
    int steps[PATROL_MAX], times[PATROL_MAX], speeds[PATROL_MAX], cnt = patrol_read_ts(path, steps, times, speeds), m, i = 0, finished, replaced = 0;
    u32 st = step_ms(), t0, cport, hold[PATROL_MAX], before[PATROL_MAX], total = 0;
    char pid[12], cip[16], here[96];
    long f; int direct, lost = 0;
    if (!cnt || !cam_onvif(cip, &cport)) return 2;
    force_ip = cam_copy(cip);
    run_halt(cip);
    direct = !onvif_pos(cip, cport, here, sizeof(here));   /* presets are then sent to the camera itself */
    for (i = 0; i < cnt; i++) {   /* each stop's own hold time (web page), else Time per Step */
        hold[i] = times[i] ? (u32)times[i] * 1000 : st;
        before[i] = total; total += hold[i];
    }
    i = 0;
    m = (int)mypid_s(pid); pid[m] = 0;
    if (direct) { run_own(pid, cip, 1, n); goto play; }
    f = sys(SYS_open, (long)PAT_PLAY ".new", 01 | 0100 | 01000, 0644, 0, 0, 0);
    if (f < 0) return 3;
    sys(SYS_write, f, (long)pid, m, 0, 0, 0);
    sys(SYS_close, f, 0, 0, 0, 0, 0);
    f = sys(SYS_open, (long)PAT_PLAYT, 01 | 0100, 0644, 0, 0, 0);
    if (f >= 0) sys(SYS_close, f, 0, 0, 0, 0, 0);
    sys(SYS_unlink, (long)SLOWBY, 0, 0, 0, 0, 0);
    sys(SYS_rename, (long)PAT_PLAY ".new", (long)PAT_PLAY, 0, 0, 0, 0);
play:
    while (still_mine()) {
        for (i = 0; i < cnt; i++) {
            /* bar: step i of cnt, filling while the camera holds at the preset (its hold time, from arrival) */
            if (!still_mine()) break;
            patrol_prog(before[i], total, i, cnt);
            {   /* move speed: glide to the learnt position; else (normal, or not learnt yet) CALL PRESET p */
                char key[128];
                int kn = prepos_go(steps[i], key);   /* 2: the camera's own preset is not right today (Quick Align) */
                int glide = (kn == 2 || (speeds[i] && kn)) && onvif_absmove(cip, cport, key, move_speed[speeds[i]]) == 0;
                if (!glide && (!direct || cam_preset(cip, steps[i])) && type_sel(cip, steps[i])) { lost = 1; break; }
                int travelled = 0;
                if (!wait_arrive_m(cip, cport, glide ? 120000 : 15000, &travelled)) {   /* travel: until it stops */
                    char by[4]; by[0] = 0; rd_text(direct ? rf(run_slot, ".by") : SLOWBY, by, sizeof(by));
                    if (glide && by[0] != 'm') cam_halt(cip, cport);
                    break;
                }
                if (!glide && travelled) prepos_learn(steps[i], cip, cport, 0);   /* exact position, for slow moves; only
                                                         * after a real trip (a lost key press must not teach the wrong spot) */
            }
            t0 = patrol_prog(before[i], total, i, cnt);
            if (!wait_mine(t0 + before[i] + hold[i])) break;   /* this stop's hold time, from arrival */
        }
        if (i < cnt) break;
        if (!looping()) break;                      /* tap: once, stays on the last preset */
    }
    finished = !lost && still_mine();
    if (direct) {
        if (lost) logres("    the camera does not answer\n");
        if (!run_done(finished, lost)) play_end(n, 1, finished);
        return 0;
    }
    if (finished) {
        sys(SYS_unlink, (long)PAT_PROG, 0, 0, 0, 0, 0);
        sys(SYS_unlink, (long)PAT_PLAY, 0, 0, 0, 0, 0);
    } else { msleep(300); replaced = exists(PAT_PLAY); }
    if (!replaced) { sys(SYS_unlink, (long)PAT_PLAYT, 0, 0, 0, 0, 0); play_end(n, 1, finished); }
    return 0;
}
/* ---- the ZOOM SPEED dial as a focus ring ----
 * The button hook takes the dial's clicks (FF 07 02 01 up, 02 down) and starts this. Each click moves a target position; only
 * the newest target is sent (VISCA focus direct), so turning fast never leaves a queue behind. Up = far, as FOCUS+.
 * A camera that refuses it gets short pulses of its own focus command instead. Ends 2.5 s after the last click. */
#define FOC_LO 1398
#define FOC_HI 7356
#define RING_LO 1000     /* a little wider than the scale (FOC_LO, FOC_HI): the end moves with the zoom, the camera stops there */
#define RING_HI 8000
static int ring_cmd(long fd, const unsigned char *q, int len)   /* 0 taken, 1 busy: again later, 2 refused, -1 no answer */
{
    unsigned char a[24]; long n; int k, done = 0;
    if (sys(SYS_write, fd, (long)q, len, 0, 0, 0) != len) return -1;
    for (k = 0; k < 6; k++) {
        n = sys(SYS_read, fd, (long)a, sizeof(a), 0, 0, 0);
        if (n < 0) return done ? 0 : -1;
        if (n == 4 && (a[1] & 0xf0) == 0x60) return a[2] == 0x02 || a[2] == 0x01 ? 2 : 1;
        if (n == 3 && (a[1] & 0xf0) == 0x40) return 0;
        if (n == 3 && (a[1] & 0xf0) == 0x50) done = 1;   /* mostly the end of the move before this one: go on reading */
    }
    return -1;
}
static int ring_clicks(int *off)   /* the clicks since the last call, added up; *off = how many were read. far + */
{
    static const short st[4] = { 12, 30, 80, 200 };
    char b[64]; long f = sys(SYS_open, (long)RING, 0, 0, 0, 0, 0), n, i; int sum = 0;
    if (f < 0) return 0;
    sys(SYS_lseek, f, *off, 0, 0, 0, 0);
    while ((n = sys(SYS_read, f, (long)b, sizeof(b), 0, 0, 0)) > 0)
        for (i = 0, *off += (int)n; i < n; i++)
            sum += b[i] >= 'A' && b[i] <= 'D' ? st[b[i] - 'A'] : b[i] >= 'a' && b[i] <= 'd' ? -st[b[i] - 'a'] : 0;
    sys(SYS_close, f, 0, 0, 0, 0, 0);
    return sum;
}
static void ring_pulse(const char *ip, int sum)   /* the camera's own focus command, as long as the turn was big */
{
    char rep[256]; int ms = sum < 0 ? -sum : sum;
    http_req(0, ip, 80, sum > 0 ? "/cgi-bin/ptzctrl.cgi?ptzcmd&focusout&5" : "/cgi-bin/ptzctrl.cgi?ptzcmd&focusin&5", "", "", rep, sizeof(rep));
    msleep(ms < 30 ? 30 : ms > 400 ? 400 : (u32)ms);
    http_req(0, ip, 80, "/cgi-bin/ptzctrl.cgi?ptzcmd&focusstop&5", "", "", rep, sizeof(rep));
}
static int ring_run(void)
{
    static const unsigned char qpos[5] = { 0x81, 9, 4, 0x48, 0xff }, manual[6] = { 0x81, 1, 4, 0x38, 3, 0xff };
    unsigned char go[9] = { 0x81, 1, 4, 0x48, 0, 0, 0, 0, 0xff };
    char me[12], old[16], ip[17], at[17]; int off = 0, sum, i, rc, target = 0, first = 0, dirty = 0, pulses = 0, noans = 0; u32 v, last; long f, fd = -1;
    me[mypid_s(me)] = 0; at[0] = 0;
    for (i = 0; ; i++) {   /* one at a time; one that is just ending makes room */
        f = sys(SYS_open, (long)RING_PID, 01 | 0100 | 0200, 0644, 0, 0, 0);
        if (f >= 0) { sys(SYS_write, f, (long)me, slen(me), 0, 0, 0); sys(SYS_close, f, 0, 0, 0, 0, 0); break; }
        if (rd_text(RING_PID, old, sizeof(old)) > 0 && sys(SYS_kill, (long)parse_u(old, 9), 0, 0, 0, 0, 0) < 0) sys(SYS_unlink, (long)RING_PID, 0, 0, 0, 0, 0);
        if (i >= 20) return 0;
        msleep(20);
    }
    logres("FOCUS ring\n");
    last = now_ms() - 1000;
    for (;;) {
        sum = ring_clicks(&off);
        if (sum) {
            if (!cur_ip(ip)) break;
            if (!streq(ip, at) || now_ms() - last > 400) {   /* another camera, or a new turn: from where the lens is now */
                if (!streq(ip, at)) { if (fd >= 0) sys(SYS_close, fd, 0, 0, 0, 0, 0); fd = vs_open(ip); pulses = 0; for (i = 0; (at[i] = ip[i]); i++) ; }
                noans = 0; dirty = 0;
                if (!pulses) {
                    if (fd < 0 || (vs_ask(fd, qpos, 7, &v) && vs_ask(fd, qpos, 7, &v))) pulses = 1;
                    else { target = first = (int)v; if (ring_cmd(fd, manual, 6) == 2) pulses = 1; }
                }
            }
            else if (!pulses && ((sum < 0 && target > FOC_HI) || (sum > 0 && target < FOC_LO)) && !vs_ask(fd, qpos, 7, &v)) target = (int)v;
            /* ^ turned past the end and now back: at once, not only after as many clicks back */
            last = now_ms();
            if (pulses) ring_pulse(ip, sum);
            else {
                target += sum; dirty = 1;
                if (target < RING_LO) target = RING_LO;
                if (target > RING_HI) target = RING_HI;
            }
        }
        if (dirty) {
            go[4] = (unsigned char)((target >> 12) & 15); go[5] = (unsigned char)((target >> 8) & 15);
            go[6] = (unsigned char)((target >> 4) & 15); go[7] = (unsigned char)(target & 15);
            rc = ring_cmd(fd, go, 9);
            if (!rc) { dirty = 0; noans = 0; }
            else if (rc == 2 || (rc < 0 && ++noans >= 5)) { pulses = 1; dirty = 0; logres("    no direct focus, using pulses\n"); ring_pulse(at, target - first); }
        }
        if (now_ms() - last > 2500) {
            i = off;
            if (ring_clicks(&i)) continue;   /* one more in the last moment */
            sys(SYS_unlink, (long)RING, 0, 0, 0, 0, 0);
            break;
        }
        msleep(20);
    }
    if (fd >= 0) sys(SYS_close, fd, 0, 0, 0, 0, 0);
    sys(SYS_unlink, (long)RING_PID, 0, 0, 0, 0, 0);
    return 0;
}
static int corr_scene(const char *ip, int p)   /* scene: camera ip to preset p; 1 = done here (Quick Align), 0 = use the camera's preset */
{
    char sel[17], cip[16], key[128]; u32 port; int mine = cur_ip(sel) && streq(sel, ip);
    force_ip = ip;
    run_halt(ip);
    if (prepos_go(p, key) != 2) return 0;
    if (mine) return corr_move(key) == 0;   /* the joystick can stop it */
    return cam_onvif(cip, &port) && onvif_absmove(cip, port, key, 0) == 0;
}
/* web page: align pos|go|set|ref <ip>, align move <ip> <pan> <tilt> (1/100000). pos prints "pan tilt zoom" */
static int align_cmd(int argc, char **argv)
{
    char cip[16], key[128], ref[96], path[72], out1[64], num[12]; u32 port; int i, k = 0, v[3]; const char *c, *d;
    if (argc < 4 || slen(argv[3]) > 15 || ipv4(argv[3]) < 0) return 2;
    force_ip = argv[3];
    if (!cam_onvif(cip, &port)) return 2;
    if (streq(argv[2], "go") || streq(argv[2], "move")) run_halt(cip);
    d = PAT_DIR "/"; while (*d) path[k++] = *d++;
    for (i = 0; cip[i]; i++) path[k++] = cip[i];
    d = "_ref.txt"; while (*d) path[k++] = *d++; path[k] = 0;
    if (streq(argv[2], "go")) {
        if (rd_text(path, ref, sizeof(ref)) < 6) return 3;
        return onvif_absmove(cip, port, ref, 0) ? 4 : 0;
    }
    if (onvif_pos(cip, port, key, 96)) return 4;
    if (streq(argv[2], "ref") || streq(argv[2], "set"))   /* the last small step may still be under way */
        for (i = 0; i < 12; i++) {
            char k2[96]; int j;
            msleep(250);
            if (onvif_pos(cip, port, k2, sizeof(k2))) return 4;
            if (keyeq(k2, key)) break;
            for (j = 0; k2[j]; j++) key[j] = k2[j]; key[j] = 0;
        }
    if (streq(argv[2], "pos")) {
        c = key; k = 0;
        for (i = 0; i < 3; i++) { int x = dec5(&c); if (x < 0) { out1[k++] = '-'; x = -x; } k += utoa((u32)x, out1 + k); out1[k++] = i < 2 ? ' ' : '\n'; }
        out1[k] = 0; out(out1); return 0;
    }
    if (streq(argv[2], "ref")) {
        align_shift(cip, key, 1);
        sys(SYS_mkdir, (long)PAT_DIR, 0755, 0, 0, 0, 0);
        wr_text(path, key, 0, 0);
        return exists(path) ? 0 : 5;
    }
    if (streq(argv[2], "move") && argc > 5) {
        for (i = 0; i < 2; i++) { const char *a = argv[4 + i]; int neg = *a == '-'; v[i] = (int)parse_u(a + neg, 5); if (v[i] > (i ? 20000 : 5000)) v[i] = i ? 20000 : 5000; if (neg) v[i] = -v[i]; }
        key_add(key, v[0], v[1]);
        return onvif_absmove(cip, port, key, 0) ? 4 : 0;
    }
    if (streq(argv[2], "set")) {   /* the camera shows the mark as in the picture: today's correction */
        if (rd_text(path, ref, sizeof(ref)) < 6) return 3;
        c = key; d = ref; v[0] = dec5(&c) - dec5(&d); v[1] = dec5(&c) - dec5(&d);
        for (i = 0; i < 2; i++) if (v[i] > ALIGN_LIM(i) || v[i] < -ALIGN_LIM(i)) return 6;
        k = 0;
        for (i = 0; i < 2; i++) { int x = v[i]; if (x < 0) { out1[k++] = '-'; x = -x; } k += utoa((u32)x, out1 + k); out1[k++] = ' '; }
        out1[k] = 0; num[utoa((u32)now_s(), num)] = 0;
        k = 0; d = ALIGN_DIR "/"; while (*d) path[k++] = *d++;
        path[k - 1] = 0; sys(SYS_mkdir, (long)path, 0755, 0, 0, 0, 0); path[k - 1] = '/';
        for (i = 0; cip[i]; i++) path[k++] = cip[i];
        path[k] = 0;
        { char prev[72]; for (i = 0; path[i]; i++) prev[i] = path[i]; d = ".prev"; while (*d) prev[i++] = *d++; prev[i] = 0;
          if (exists(path)) file_copy(path, prev); else wr_text(prev, "0 0 0\n", 0, 0); }
        wr_text(path, out1, num, "\n");
        sys(36 /* SYS_sync */, 0, 0, 0, 0, 0, 0);
        logres("ALIGN "); logres(cip); logres(": "); logres(out1); logres("\n");
        out(out1); return 0;
    }
    return 2;
}
static int patrol_save(int n)
{
    char p[64], np[72];
    int steps[PATROL_MAX], cnt = patrol_read(PATROL_TMP, steps), k;
    long in, out, r;
    static char b[160];
    if (!cnt || !patrol_path(n, p)) return 1;
    sys(SYS_mkdir, (long)PAT_DIR, 0755, 0, 0, 0, 0);
    for (k = 0; p[k]; k++) np[k] = p[k];
    np[k++] = '.'; np[k++] = 'n'; np[k++] = 'e'; np[k++] = 'w'; np[k] = 0;
    in = sys(SYS_open, (long)PATROL_TMP, 0, 0, 0, 0, 0);
    if (in < 0) return 2;
    r = sys(SYS_read, in, (long)b, sizeof(b), 0, 0, 0);
    sys(SYS_close, in, 0, 0, 0, 0, 0);
    out = sys(SYS_open, (long)np, 01 | 0100 | 01000, 0644, 0, 0, 0);
    if (out < 0 || r <= 0) return 3;
    sys(SYS_write, out, (long)b, r, 0, 0, 0);
    sys(SYS_fsync, out, 0, 0, 0, 0, 0);
    sys(SYS_close, out, 0, 0, 0, 0, 0);
    sys(SYS_rename, (long)np, (long)p, 0, 0, 0, 0);
    sys(SYS_unlink, (long)PATROL_TMP, 0, 0, 0, 0, 0);
    return 0;
}

/* ---- persistent dot ---- */

static int already_running(void)
{
    char b[16], path[32] = "/proc/", cmd[40];
    long f = sys(SYS_open, (long)"/tmp/ptzdot.pid", 0, 0, 0, 0, 0);
    int n, i;
    if (f >= 0) {
        n = (int)sys(SYS_read, f, (long)b, sizeof(b) - 1, 0, 0, 0);
        sys(SYS_close, f, 0, 0, 0, 0, 0);
        if (n > 0) {
            for (i = 0; i < n && b[i] >= '0' && b[i] <= '9'; i++) path[6 + i] = b[i];
            path[6 + i] = 0;
            { const char s[] = "/cmdline"; int k; for (k = 0; s[k]; k++) path[6 + i + k] = s[k]; path[6 + i + k] = 0; }
            f = sys(SYS_open, (long)path, 0, 0, 0, 0, 0);
            if (f >= 0) {
                n = (int)sys(SYS_read, f, (long)cmd, sizeof(cmd), 0, 0, 0);
                sys(SYS_close, f, 0, 0, 0, 0, 0);
                for (i = 0; i + 6 <= n; i++)   /* "ptzosd" anywhere in argv[0] */
                    if (cmd[i] == 'p' && cmd[i+1] == 't' && cmd[i+2] == 'z' && cmd[i+3] == 'o' && cmd[i+4] == 's' && cmd[i+5] == 'd')
                        return 1;
            }
        }
    }
    f = sys(SYS_open, (long)"/tmp/ptzdot.pid", 01 | 0100 | 01000, 0644, 0, 0, 0);
    if (f >= 0) {
        n = utoa((u32)sys(SYS_getpid, 0, 0, 0, 0, 0, 0), b);
        sys(SYS_write, f, (long)b, n, 0, 0, 0);
        sys(SYS_close, f, 0, 0, 0, 0, 0);
    }
    return 0;
}


/* ---- watchdog + persistent crash log ---- */
#ifdef FIND_TEST
#define CRASHLOG "log"
#else
#define CRASHLOG "/mnt/mtd/param/ptzcrash.log"
#endif
#define CRASHOLD "/mnt/mtd/param/ptzcrash.log.old"
#define BOOTCNT  "/mnt/mtd/param/ptzboot.count"
static char kbuf[16384];
static u32 klen_seen;
static u32 bootno;

static u32 uptime_s(void)
{
    long si[16];
    if (sys(SYS_sysinfo, (long)si, 0, 0, 0, 0, 0) < 0) return 0;
    return (u32)si[0];
}
static u32 parse_u(const char *s, int n)
{
    u32 v = 0; int i;
    for (i = 0; i < n && s[i] >= '0' && s[i] <= '9'; i++) v = v * 10 + (u32)(s[i] - '0');
    return v;
}
static void clog_write(const char *s, int n)
{
    long f = sys(SYS_open, (long)CRASHLOG, 01 | 0100 | 02000, 0644, 0, 0, 0);
    if (f < 0) return;
    if (sys(SYS_lseek, f, 0, 2 /* SEEK_END */, 0, 0, 0) > 32768) {   /* cap size: keep one old copy */
        sys(SYS_close, f, 0, 0, 0, 0, 0);
        sys(SYS_rename, (long)CRASHLOG, (long)CRASHOLD, 0, 0, 0, 0);
        f = sys(SYS_open, (long)CRASHLOG, 01 | 0100 | 02000, 0644, 0, 0, 0);
        if (f < 0) return;
    }
    sys(SYS_write, f, (long)s, n, 0, 0, 0);
    sys(SYS_close, f, 0, 0, 0, 0, 0);
    sys(36 /* sync */, 0, 0, 0, 0, 0, 0);
}
static void clog(const char *msg)
{
    char line[200], num[12];
    int p = 0, i, n;
    const char *a = "boot ";
    for (i = 0; a[i]; i++) line[p++] = a[i];
    n = utoa(bootno, num); for (i = 0; i < n; i++) line[p++] = num[i];
    a = ", uptime "; for (i = 0; a[i]; i++) line[p++] = a[i];
    n = utoa(uptime_s(), num); for (i = 0; i < n; i++) line[p++] = num[i];
    a = "s: "; for (i = 0; a[i]; i++) line[p++] = a[i];
    for (i = 0; msg[i] && p < 196; i++) line[p++] = msg[i];
    line[p++] = '\n';
    clog_write(line, p);
}
/* Kernel messages that arrived since the last look (crash reports land here). */
static void clog_kernel_new(void)
{
    long n = sys(SYS_syslog, 3 /* READ_ALL */, (long)kbuf, sizeof(kbuf), 0, 0, 0);
    u32 from;
    if (n <= 0) return;
    from = ((u32)n >= klen_seen) ? klen_seen : 0;   /* smaller = log was cleared/wrapped */
    if ((u32)n - from > 3000) from = (u32)n - 3000;
    if ((u32)n > from) {
        clog_write("  kernel messages:\n", 19);
        clog_write(kbuf + from, (int)((u32)n - from));
        if (kbuf[n - 1] != '\n') clog_write("\n", 1);
    } else {
        clog_write("  (no kernel crash report - the program was stopped by a signal)\n", 66);
    }
    klen_seen = (u32)n;
}
static void kernel_mark(void)
{
    long n = sys(SYS_syslog, 3, (long)kbuf, sizeof(kbuf), 0, 0, 0);
    if (n > 0) klen_seen = (u32)n;
}
/* Is a live process with this name (or this prefix + ".") running? */
static int running(const char *name)
{
    static char dbuf[4096];
    char path[40], st[128];
    long d = sys(SYS_open, (long)"/proc", 0 | 040000 /* O_DIRECTORY */, 0, 0, 0, 0);
    int found = 0, nl = slen(name);
    if (d < 0) return 1;   /* cannot tell: assume alive */
    for (;;) {
        long n = sys(SYS_getdents64, d, (long)dbuf, sizeof(dbuf), 0, 0, 0), pos = 0;
        if (n <= 0) break;
        while (pos < n && !found) {
            unsigned short rl = *(unsigned short *)(dbuf + pos + 16);
            const char *nm = dbuf + pos + 19;
            if (nm[0] >= '1' && nm[0] <= '9') {
                const char *pre = "/proc/"; int p = 0, i; long f;
                for (i = 0; pre[i]; i++) path[p++] = pre[i];
                for (i = 0; nm[i] && p < 30; i++) path[p++] = nm[i];
                pre = "/stat"; for (i = 0; pre[i]; i++) path[p++] = pre[i];
                path[p] = 0;
                f = sys(SYS_open, (long)path, 0, 0, 0, 0, 0);
                if (f >= 0) {
                    long r = sys(SYS_read, f, (long)st, sizeof(st) - 1, 0, 0, 0);
                    sys(SYS_close, f, 0, 0, 0, 0, 0);
                    if (r > 0) {
                        int a = 0, b;
                        st[r] = 0;
                        while (st[a] && st[a] != '(') a++;
                        b = a + 1;
                        while (st[b] && st[b] != ')') b++;
                        if (st[a] == '(' && st[b] == ')' && st[b + 2] != 'Z') {
                            int len = b - a - 1, k, eq = 1;
                            if (len >= nl) {
                                for (k = 0; k < nl; k++) if (st[a + 1 + k] != name[k]) eq = 0;
                                if (eq && (len == nl || st[a + 1 + nl] == '.')) found = 1;
                            }
                        }
                    }
                }
            }
            pos += rl;
        }
        if (found) break;
    }
    sys(SYS_close, d, 0, 0, 0, 0, 0);
    return found;
}
static void start_qt(void)
{
    long pid = sys(SYS_fork, 0, 0, 0, 0, 0, 0);
    if (pid == 0) {
        char *a[4], *e[2];
        sys(SYS_setsid, 0, 0, 0, 0, 0, 0);
        a[0] = (char *)"sh"; a[1] = (char *)"-c";
        a[2] = (char *)". /mnt/mtd/oem/etc/profile; cd /mnt/mtd/oem/bin; exec /mnt/mtd/oem/bin/qt </dev/null >/dev/console 2>&1";
        a[3] = 0;
        e[0] = (char *)"PATH=/bin:/sbin:/usr/bin:/usr/sbin"; e[1] = 0;
        sys(SYS_execve, (long)"/bin/sh", (long)a, (long)e, 0, 0, 0);
        sys(SYS_exit, 127, 0, 0, 0, 0, 0);
    }
}
static void watchdog_start(void)
{
    char b[12];
    long f = sys(SYS_open, (long)BOOTCNT, 0, 0, 0, 0, 0);
    long n = 0;
    if (f >= 0) { n = sys(SYS_read, f, (long)b, sizeof(b) - 1, 0, 0, 0); sys(SYS_close, f, 0, 0, 0, 0, 0); }
    bootno = (n > 0 ? parse_u(b, (int)n) : 0);
    /* a new boot (not just a UI restart) if uptime is low */
    if (uptime_s() < 300 || bootno == 0) {
        bootno++;
        f = sys(SYS_open, (long)BOOTCNT, 01 | 0100 | 01000, 0644, 0, 0, 0);
        if (f >= 0) { n = utoa(bootno, b); sys(SYS_write, f, (long)b, n, 0, 0, 0); sys(SYS_close, f, 0, 0, 0, 0, 0); }
        clog("controller started");
    }
    kernel_mark();
}
static void watchdog_tick(void)
{
    static int qt_missing, kb_logged;
    int st;
    while (sys(SYS_wait4, -1, (long)&st, 1 /* WNOHANG */, 0, 0, 0) > 0) ;   /* reap a restarted qt */
    if (running("qt")) {
        qt_missing = 0;
    } else if (++qt_missing == 3) {          /* gone for ~6 s */
        clog("screen program (qt) stopped - restarting it");
        clog_kernel_new();
        start_qt();
    } else if (qt_missing > 3 && qt_missing % 15 == 0 && qt_missing <= 3 + 15 * 5) {
        clog(qt_missing == 3 + 15 * 5 ? "screen program still not running - last retry, giving up"
                                      : "screen program still not running - retrying");
        start_qt();
    }
    if (!running("keyboard")) {
        if (!kb_logged) { clog("controller program (keyboard) stopped - power-cycle the controller"); clog_kernel_new(); kb_logged = 1; }
    } else kb_logged = 0;
}

/* framing grid (hold the . key): rule-of-thirds lines and a centre cross, semi-transparent white */
#define GMAX 12000
static unsigned short gxs[GMAX], gys[GMAX];
static int gn;
static void gadd(u32 x, u32 y) { if (gn < GMAX) { gxs[gn] = (unsigned short)x; gys[gn] = (unsigned short)y; gn++; } }
static void grid_build(u32 xres, u32 yres)
{
    u32 x, y, t, a = 0, b = 0, cx = xres >> 1, cy = yres >> 1;
    /* thirds without division: a = xres/3, b = yres/3 */
    for (t = 0; t + 3 <= xres; t += 3) a++;
    for (t = 0; t + 3 <= yres; t += 3) b++;
    /* vertical lines stop above the bottom status strip (ID / IP / camera name / prompts) */
    for (y = 0; y < yres; y++) { gadd(a, y); gadd(a + 1, y); gadd(2 * a, y); gadd(2 * a + 1, y); }
    for (x = 0; x < xres; x++) { if (x == a || x == a + 1 || x == 2 * a || x == 2 * a + 1) continue;
                                 gadd(x, b); gadd(x, b + 1); gadd(x, 2 * b); gadd(x, 2 * b + 1); }
    for (t = 0; t < 40; t++) { gadd(cx - 20 + t, cy); gadd(cx - 20 + t, cy + 1); }   /* centre cross */
    for (t = 0; t < 40; t++) { if (t == 20 || t == 21) continue; gadd(cx, cy - 20 + t); gadd(cx + 1, cy - 20 + t); }
}

#define CLR 0x00000001   /* "make see-through" (hides the text under it); 0 = leave alone */
/* one grid pixel, only if the screen is empty (see-through) there: the screen program's text always wins */
static void grid_put(int k, u32 xres, u32 yoff, u32 gyres)
{
    volatile u32 *q = (volatile u32 *)(fb + (yoff + gys[k]) * pitch + gxs[k] * 4);
    if (*q == GRIDC || (*q >> 24) != 0 || *q == CLR) return;
    if (gys[k] + 72 >= gyres && gxs[k] >= 6 && gxs[k] + 6 < xres) {   /* bottom strip: keep clear of text */
        int d;
        for (d = -6; d <= 6; d++) { u32 v = q[d]; if ((v >> 24) && !OURS(v)) return; }
    }
    *q = GRIDC;
}
/* a panel changes its picture: write only the pixels that differ, nothing is wiped in between (no blink) */
static void swap_show(const u32 *old, const u32 *nw, u32 *sv, int bw, int bh, int sx, int sy)
{
    int x, y, i = 0, g = exists(GRID);
    for (y = 0; y < bh; y++) for (x = 0; x < bw; x++, i++) {
        volatile u32 *q; u32 o = old[i], v = nw[i], c;
        if (o == v) continue;
        q = (volatile u32 *)(fb + (sy + y) * pitch + (sx + x) * 4); c = *q;
        if (v) { if (c != v) { if (!(o && c == o)) sv[i] = c; *q = v; } }
        else if (c == o) *q = sv[i] == GRIDC && !g ? 0 : sv[i];
    }
}
/* red frame, 8 px, round the whole picture; only over see-through pixels and the grid */
#define FRW 8
static void frame_tick(u32 xres, u32 yres, u32 yoff, int on, int full, int grid)
{
    static int shown; u32 x, y;
    if (!on && !shown) return;
    if (on && shown && !full) {   /* sample */
        int ok = 1;
        for (x = 3; x < xres && ok; x += 37) { u32 v = *(volatile u32 *)(fb + (yoff + 3) * pitch + x * 4), w = *(volatile u32 *)(fb + (yoff + yres - 4) * pitch + x * 4);
            if (!(v >> 24) || v == GRIDC || !(w >> 24) || w == GRIDC) ok = 0; }
        for (y = 9; y < yres && ok; y += 37) { u32 v = *(volatile u32 *)(fb + (yoff + y) * pitch + 3 * 4), w = *(volatile u32 *)(fb + (yoff + y) * pitch + (xres - 4) * 4);
            if (!(v >> 24) || v == GRIDC || !(w >> 24) || w == GRIDC) ok = 0; }
        if (ok) return;
    }
    for (y = 0; y < yres; y++)
        for (x = 0; x < xres; x++) {
            volatile u32 *q; u32 v;
            if (y >= FRW && y < yres - FRW && x == FRW) x = xres - FRW;
            q = (volatile u32 *)(fb + (yoff + y) * pitch + x * 4); v = *q;
            if (on) { if (!(v >> 24) || v == GRIDC) *q = FRAMEC; }
            else if (v == FRAMEC) *q = 0;
        }
    if (!on && grid) {   /* the grid's ends that were under the frame: back at once */
        int k;
        for (k = 0; k < gn; k++)
            if (gys[k] < FRW || gys[k] >= yres - FRW || gxs[k] < FRW || gxs[k] >= xres - FRW) grid_put(k, xres, yoff, yres);
    }
    shown = on;
}
#define BW 264      /* mode label: same panel, top (y 16) and height as zoom and tracking */
#define BH 52
static u32 banc[10][BW * BH], bsaved[BW * BH];
/* camera name label, bottom left, over the screen program's "ID:1  IP:..." text (which it hides) */
#define NSW 640
#define NSH 56
#define NSY 650          /* strip top on the 720-line screen; the ID/IP text sits at about 665..695 */
static u32 nbuf[NSW * NSH], nsaved[NSW * NSH];
static int twidth(int fi, const char *s, int track)
{
    const struct gfont *f = &gfonts[fi]; int w = 0, n = 0;
    for (; *s; s++, n++) w += gfind(f, *s)->adv;
    return n > 1 ? w + track * (n - 1) : w;
}
static void ob_rbox(u32 *b, int bw, int bh, int x0, int y0, int w, int h, int r, u32 argb);
static void ob_text(u32 *b, int bw, int bh, int fi, const char *t, int xc, int yb, u32 c);
static void ob_textt(u32 *b, int bw, int bh, int fi, const char *t, int xc, int yb, u32 c, int track);
/* text from x to the right, any length (ob_text alone is limited to 240 px): drawn in pieces */
static void name_text(int fi, const char *t, int x, int yb, u32 c, int track)
{
    while (*t) {
        char p[40]; int k = 0, w;
        while (t[k] && k < 39) { p[k] = t[k]; p[k + 1] = 0; k++; if (twidth(fi, p, track) > 190) break; }
        w = twidth(fi, p, track);
        ob_textt(nbuf, NSW, NSH, fi, p, x + w / 2, yb, c, track);
        x += w + track; t += k;
    }
}
/* camera name panel, same style, height (52) and margins as the zoom and tracking panels.
 * key[0] = camera number '1'..'9' (else no tile), then the name, then maybe "  -  " and a state
 * ("Connecting", "Reconnecting": grey; warn: "No connection" on a red tag). */
static int fb_differs(const u32 *want, int bw, int bh, int sx, int sy);
static int name_tag;   /* tally: L P S U, M = the mixer does not answer, 0 = none */
static void name_render(const char *key, int warn)
{
    char nm[48], d[2];
    const char *st = "", *t = key + 1;
    int num = key[0] >= '1' && key[0] <= '9', x, k = 0, pw, tw, sw, tx = num ? 56 : 16, tr = 1, tag = name_tag;
    while (t[k] && k < 47) {
        if (t[k] == ' ' && t[k + 1] == ' ' && t[k + 2] == '-' && t[k + 3] == ' ' && t[k + 4] == ' ') { st = t + k + 5; break; }
        nm[k] = t[k]; k++;
    }
    nm[k] = 0;
    if (*st) tag = 0;
    if (tag) st = tag == 'L' ? "LIVE" : tag == 'P' ? "PREVIEW" : tag == 'S' ? "STANDBY" : tag == 'M' ? "MIXER OFFLINE" : "NO TALLY";
    sw = tag == 'M' ? twidth(F_SML, st, 1) + 20 : tag ? twidth(F_MED, st, 1) + 20 : *st ? twidth(F_SML, st, 0) + (warn ? 18 : 8) : 0;
    for (;;) {   /* a very long name is cut so the panel fits */
        tw = twidth(F_MED, nm, tr);
        pw = tx + tw + (sw ? 10 + sw + 8 : 16);
        if (pw <= NSW - 32 || k <= 1) break;
        if (tr) { tr = 0; continue; }   /* first set the letters closer */
        nm[--k] = 0;
    }
    for (x = 0; x < NSW * NSH; x++) nbuf[x] = 0;
    ob_rbox(nbuf, NSW, NSH, 24, 2, pw, 52, 12, PLATE);
    if (num) {
        d[0] = key[0]; d[1] = 0;
        ob_rbox(nbuf, NSW, NSH, 32, 10, 36, 36, 8, 0xffffffff);
        ob_text(nbuf, NSW, NSH, F_MED, d, 50, 37, 0xff141414);
    }
    name_text(F_MED, nm, 24 + tx, 37, 0xffffffff, tr);
    if (sw) {
        x = 24 + tx + tw + 10;
        if (tag == 'M') {   /* about the mixer, not the camera: smaller and quieter than the camera's own tags */
            ob_rbox(nbuf, NSW, NSH, x, 10, sw, 36, 8, 0xff44484f);
            name_text(F_SML, st, x + 10, 35, 0xffd5dae0, 1);
            return;
        }
        if (tag) {
            ob_rbox(nbuf, NSW, NSH, x, 10, sw, 36, 8, tag == 'L' ? 0xffd62f2f : tag == 'P' ? 0xff2e9e4f : tag == 'S' ? 0xff6a6e78 : 0xfff2b21c);
            name_text(F_MED, st, x + 10, 37, tag == 'U' ? 0xff1e1e1e : 0xffffffff, 1);
            return;
        }
        if (warn) ob_rbox(nbuf, NSW, NSH, x, 10, sw, 36, 8, 0xffa83030);
        name_text(F_SML, st, x + (warn ? 9 : 4), 35, warn ? 0xffffffff : 0xffcdd2d9, 0);
    }
}
/* ON AIR tag above the camera name: what the vision mixer sends out, unless that is just the camera on this screen */
#define AIW 408     /* ends left of the exposure panel (x 440) */
#define AIH 44
#define AIY 600
static u32 aibuf[AIW * AIH], aisaved[AIW * AIH];
static void name_text_b(u32 *b, int bw, int bh, int fi, const char *t, int x, int yb, u32 c, int track)
{
    while (*t) {
        char p[40]; int k = 0, w;
        while (t[k] && k < 39) { p[k] = t[k]; p[k + 1] = 0; k++; if (twidth(fi, p, track) > 190) break; }
        w = twidth(fi, p, track);
        ob_textt(b, bw, bh, fi, p, x + w / 2, yb, c, track);
        x += w + track; t += k;
    }
}
static void air_render(const char *what)
{
    char nm[48]; int k = 0, i, w, tg = twidth(F_SML, "ON AIR", 1) + 16;
    while (what[k] && k < 44) { nm[k] = what[k]; k++; }
    nm[k] = 0;
    while ((w = twidth(F_SML, nm, 0)) > AIW - tg - 32 && k > 4) { nm[--k] = 0; nm[k - 1] = nm[k - 2] = nm[k - 3] = '.'; }
    for (i = 0; i < AIW * AIH; i++) aibuf[i] = 0;
    ob_rbox(aibuf, AIW, AIH, 0, 0, tg + w + 30, AIH, 11, PLATE);
    ob_rbox(aibuf, AIW, AIH, 7, 7, tg, AIH - 14, 7, 0xffd62f2f);
    name_text_b(aibuf, AIW, AIH, F_SML, "ON AIR", 15, 29, 0xffffffff, 1);
    name_text_b(aibuf, AIW, AIH, F_SML, nm, tg + 17, 29, 0xffffffff, 0);
}
/* words for the tag; 0 = no tag */
static int air_want(const char *sel, char *what, int max)
{
    char b[90], c[SW_ALL * 20 + 16]; int i, k = 0;
    if (!exists(SWCONF) || !tally_read(c, sizeof(c)) || rd_text(AIRF, b, sizeof(b)) < 3) return 0;
    for (i = 0; b[i] && b[i] != '\n'; i++) ;
    if (!b[i]) return 0;
    b[i] = 0;
    if (streq(b, sel)) return 0;               /* only the selected camera: its name already says LIVE */
    for (i++; b[i] && b[i] != '\n' && k < max - 1; i++) what[k++] = b[i];
    what[k] = 0;
    return k > 0;
}
static void air_tick(u32 yoff, int show, const char *what, int full)
{
    static int shown; static char cur_t[64]; u32 x, y, i; static u32 old[AIW * AIH];
    if (shown && show && !streq(what, cur_t)) {   /* other words */
        for (i = 0; i < AIW * AIH; i++) old[i] = aibuf[i];
        for (i = 0; what[i] && i < 63; i++) cur_t[i] = what[i]; cur_t[i] = 0;
        air_render(cur_t); swap_show(old, aibuf, aisaved, AIW, AIH, 24, (int)(yoff + AIY));
    }
    if (shown && (!show || !streq(what, cur_t))) {
        for (i = 0, y = 0; y < AIH; y++) for (x = 0; x < AIW; x++, i++) {
            volatile u32 *q = (volatile u32 *)(fb + (yoff + AIY + y) * pitch + (24 + x) * 4);
            if (aibuf[i] && *q == aibuf[i]) *q = aisaved[i] == GRIDC && !exists(GRID) ? 0 : aisaved[i];
        }
        shown = 0;
    }
    if (!show) return;
    if (!shown) { for (i = 0; what[i] && i < 63; i++) cur_t[i] = what[i]; cur_t[i] = 0; air_render(cur_t); }
    if (!shown || full || fb_differs(aibuf, AIW, AIH, 24, (int)(yoff + AIY)))
        for (i = 0, y = 0; y < AIH; y++) for (x = 0; x < AIW; x++, i++) {
            volatile u32 *q = (volatile u32 *)(fb + (yoff + AIY + y) * pitch + (24 + x) * 4);
            if (aibuf[i] && *q != aibuf[i]) { aisaved[i] = *q; *q = aibuf[i]; }
        }
    shown = 1;
}
/* ---- tracking panel (top right, above the pop-up badges) ----
 * One see-through panel in the style of the lens scales: the word TRACKING (on a green tag while the camera on the screen
 * is tracking) and one tile per camera: green = tracking, plain number = off, red = no answer for 6 s; white outline =
 * the camera on the screen. No camera tracking: no panel. Camera states come from TRKALL (track_poll_all). */
#define TKW 392     /* 5 cameras fit; stays clear of the zoom scale (ends at x 840) */
#define TKH 52      /* same top (y 16) and height as the zoom panel: one row */
#define TKT 34      /* tile width */
#define TKI 36      /* tile height */
static u32 tkbuf[TKW * TKH], tksaved[TKW * TKH];
static void ob_rbox(u32 *b, int bw, int bh, int x0, int y0, int w, int h, int r, u32 argb);
static void ob_text(u32 *b, int bw, int bh, int fi, const char *t, int xc, int yb, u32 c);
/* key: 3 chars per camera: number ('1'..'9', '+' for 10 and up), state '1' / '0' / '-', 's' = on the screen;
 * then 'T' if the camera on the screen is tracking (also when it is not among the cameras listed) */
static void trk_render(const char *key)
{
    int n = 0, i, x, y, lw = twidth(F_MED, "TRACKING", 1) + 24, pw, x0, cx, on;
    while (key[n * 3] && key[n * 3] != 'T') n++;
    on = key[n * 3] == 'T';
    pw = 8 + lw + (n ? 6 + n * 40 : 0) + 8;
    if (pw > TKW) pw = TKW;
    x0 = TKW - pw;
    for (i = 0; i < TKW * TKH; i++) tkbuf[i] = 0;
    ob_rbox(tkbuf, TKW, TKH, x0, 0, pw, TKH, 12, PLATE);
    if (on) ob_rbox(tkbuf, TKW, TKH, x0 + 8, 8, lw, TKI, 8, 0xff2e9e4f);
    ob_text(tkbuf, TKW, TKH, F_MED, "TRACKING", x0 + 8 + lw / 2, 35, on ? 0xffffffff : 0xffe1e5e9);
    for (i = 0, cx = x0 + 8 + lw + 9; i < n && cx + TKT <= TKW; i++, cx += 40) {
        char d[2], st = key[i * 3 + 1];
        d[0] = key[i * 3]; d[1] = 0;
        if (key[i * 3 + 2] == 's') {   /* outline: a white tile, then its inside put back to the plate */
            static u32 plate[TKT * TKI];
            for (y = 0; y < TKI; y++) for (x = 0; x < TKT; x++) plate[y * TKT + x] = tkbuf[(8 + y) * TKW + cx + x];
            ob_rbox(tkbuf, TKW, TKH, cx - 2, 6, TKT + 4, TKI + 4, 10, 0xffffffff);
            for (y = 0; y < TKI; y++) for (x = 0; x < TKT; x++) {
                u32 *q = &tkbuf[(8 + y) * TKW + cx + x], cv = corner_cov(x, y, TKT, TKI, 8), r = 0; int sh;
                for (sh = 0; sh < 32; sh += 8)
                    r |= (mul255((*q >> sh) & 255, 255 - cv) + mul255((plate[y * TKT + x] >> sh) & 255, cv)) << sh;
                *q = r;
            }
        }
        if (st != '0') ob_rbox(tkbuf, TKW, TKH, cx, 8, TKT, TKI, 8, st == '1' ? 0xff2e9e4f : 0xffa83030);
        ob_text(tkbuf, TKW, TKH, F_MED, d, cx + TKT / 2, 35, st == '0' ? 0xffc8cdd4 : 0xffffffff);
    }
}
static long now_s(void);
/* build the key from TRKALL; "" when there is nothing fresh to show (no list, or no poll for 8 s) */
static void trk_key(char *key)
{
    static char b[16 + 5 * 24];
    char sip[16];
    long f = sys(SYS_open, (long)"/tmp/ptztrackall", 0, 0, 0, 0, 0), n, t = 0;
    int i = 0, k = 0, have = cur_ip(sip);
    key[0] = 0;
    if (f < 0) return;
    n = sys(SYS_read, f, (long)b, sizeof(b) - 1, 0, 0, 0);
    sys(SYS_close, f, 0, 0, 0, 0, 0);
    if (n < 3 || b[0] != 't') return;
    b[n] = 0;
    for (i = 2; b[i] >= '0' && b[i] <= '9'; i++) t = t * 10 + (b[i] - '0');
    if (age_of(t) > 8) return;
    while (b[i] && b[i] != '\n') i++;
    while (b[i] == '\n' && k < 5 * 3) {
        u32 id = 0; char ip[16]; int j = 0;
        i++;
        if (b[i] < '0' || b[i] > '9') break;
        while (b[i] >= '0' && b[i] <= '9') id = id * 10 + (u32)(b[i++] - '0');
        if (b[i++] != ' ') break;
        while (b[i] && b[i] != ' ' && j < 15) ip[j++] = b[i++];
        ip[j] = 0;
        if (b[i++] != ' ') break;
        {
            static struct { char ip[16]; char st; long t; } seen[TRK_MAX];   /* last answer, per list position */
            int m = k / 3;
            char st = b[i], p[40], c = 0;
            if (st == '0' || st == '1') {
                /* F1/F2 write the camera's own state file at once, before the next poll: prefer it */
                if (state_path(ip, j, p)) {
                    long g = sys(SYS_open, (long)p, 0, 0, 0, 0, 0);
                    if (g >= 0) { sys(SYS_read, g, (long)&c, 1, 0, 0, 0); sys(SYS_close, g, 0, 0, 0, 0, 0); }
                    if (c == '0' || c == '1') st = c;
                }
                for (j = 0; ip[j]; j++) seen[m].ip[j] = ip[j];
                seen[m].ip[j] = 0; seen[m].st = st; seen[m].t = (long)uptime_s();
            } else {   /* one lost message is not "no answer": keep the last state for 6 s */
                st = streq(ip, seen[m].ip) && (long)uptime_s() - seen[m].t < 6 ? seen[m].st : '-';
            }
            key[k++] = id >= 1 && id <= 9 ? (char)('0' + id) : '+';
            key[k++] = st;
            key[k++] = have && streq(ip, sip) ? 's' : ' ';
        }
        while (b[i] && b[i] != '\n') i++;
    }
    key[k] = 0;
    for (i = 0; i < k; i += 3) if (key[i + 1] == '1') return;
    key[0] = 0;   /* no camera is tracking: no pill */
}
/* ---- viewfinder-style lens overlay (always on), like a camera's own display ----
 * right edge: focus scale (+ far at the top, - near at the bottom) with a marker and an AF/MF tag;
 * bottom centre: exposure compensation scale -7..+7 with a pointer and an AE/M/SHUT/IRIS/BRT tag.
 * Thin white lines with a soft shadow; amber when something is manual or shifted. */
#define OFW 84
#define OFH 364
#define OFY 256     /* focus panel: 20 px below the pop-up badges (y 76..236), 32 px above the speed panel (y 652) */
#define OEW 400
#define OEH 52
#define OEY 592     /* exposure panel y 592..644: must stay above NSY. The screen program writes and wipes its own
                     * text on the camera name's row, which made this panel flash at every camera change (tried) */
#define LENS_OFF "/mnt/mtd/oem/etc/ptzlens.off"   /* web page: lens display switched off */
static int lens_moved = -100;   /* tick of the last change seen in the lens reading */
#define OZW 400
#define OZH 52
#define ZOOM_MAX 16384
static u32 ofbuf[OFW * OFH], ofsaved[OFW * OFH], oebuf[OEW * OEH], oesaved[OEW * OEH];
static u32 ozbuf[OZW * OZH], ozsaved[OZW * OZH];
static u32 ofcur[OFW * OFH], oecur[OEW * OEH], ozcur[OZW * OZH];   /* what is on screen now */
static u32 pblend(u32 d, u32 sp)   /* premultiplied sp over premultiplied d */
{
    u32 a = 255 - (sp >> 24), r = 0;
    int sh;
    for (sh = 0; sh < 32; sh += 8) r |= mul255((d >> sh) & 255, a) << sh;
    return r + sp;
}
static void ob_rect(u32 *b, int bw, int bh, int x0, int y0, int w, int h, u32 c)
{
    int x, y;
    for (y = y0; y < y0 + h; y++) for (x = x0; x < x0 + w; x++)
        if (x >= 0 && y >= 0 && x < bw && y < bh) b[y * bw + x] = c;
}
/* rounded box, colour argb (not premultiplied), blended over what is there */
static void ob_rbox(u32 *b, int bw, int bh, int x0, int y0, int w, int h, int r, u32 argb)
{
    int x, y;
    for (y = 0; y < h; y++) for (x = 0; x < w; x++) {
        u32 cv = corner_cov(x, y, w, h, r);
        int X = x0 + x, Y = y0 + y;
        if (!cv || X < 0 || Y < 0 || X >= bw || Y >= bh) continue;
        b[Y * bw + X] = pblend(b[Y * bw + X], premul(((u32)mul255(argb >> 24, cv) << 24) | (argb & 0xffffff)));
    }
}
static void ob_textt(u32 *b, int bw, int bh, int fi, const char *t, int xc, int yb, u32 c, int track)
{
    int x, y, ox = xc - W / 2, oy = yb - 100;
    for (x = 0; x < W * H; x++) drawn[x] = 0;
    stext(fi, t, W / 2, 100, c, track);
    for (y = 0; y < H; y++) for (x = 0; x < W; x++) {
        u32 v = drawn[y * W + x];
        int X = ox + x, Y = oy + y;
        if (v && X >= 0 && Y >= 0 && X < bw && Y < bh) b[Y * bw + X] = pblend(b[Y * bw + X], v);
    }
}
static void ob_text(u32 *b, int bw, int bh, int fi, const char *t, int xc, int yb, u32 c) { ob_textt(b, bw, bh, fi, t, xc, yb, c, 1); }
#define INK   0xff141414
/* filled tag (like a camera's boxed mode tag): colour box, dark letters */
static void ob_tag(u32 *b, int bw, int bh, int x, int y, int w, const char *t, u32 c)
{
    ob_rbox(b, bw, bh, x, y, w, 30, 6, c);
    ob_text(b, bw, bh, F_MED, t, x + w / 2, y + 24, INK);
}
/* grid on: the thirds lines (y 240, 480) go on behind the see-through focus panel, dimmed by its backing.
 * There is one screen layer only, so the panel's own picture has to contain them. */
static int foc_grid;
static void focus_grid(void)
{
    static const short gy[4] = { 240, 241, 480, 481 };
    int i, x;
    if (!foc_grid) return;
    for (i = 0; i < 4; i++) for (x = 0; x < OFW; x++) {
        u32 *p;
        if (gy[i] < OFY || gy[i] >= OFY + OFH) break;
        p = &ofbuf[(gy[i] - OFY) * OFW + x];
        if (*p) *p = pblend(GRIDC, *p);
    }
}
#define LENS_WAIT 255          /* as focus or exposure mode: another camera was chosen, its values are not here yet */
#define LENS_DIM  0xff8a93a0
static int lens_old;        /* draw the values grey: the last known ones, the camera has not confirmed them yet */
static void focus_render(u32 fm, u32 fp)
{
    u32 white = 0xffffffff, amber = 0xfff2b21c, c = fm == LENS_WAIT || lens_old ? LENS_DIM : fm == 3 ? amber : white;
    int i, cx = OFW / 2, top = 84, len = OFH - 156, my;
    char n[8];
    static u32 base[OFW * OFH]; static int bm = -1, bg = -1;   /* the parts that stay the same, for this mode and grid */
    if (bm == (int)(fm | (u32)lens_old << 8) && bg == foc_grid) { for (i = 0; i < OFW * OFH; i++) ofbuf[i] = base[i]; goto moving; }
    for (i = 0; i < OFW * OFH; i++) ofbuf[i] = 0;
    ob_rbox(ofbuf, OFW, OFH, 0, 0, OFW, OFH, 12, PLATE);
    focus_grid();
    ob_tag(ofbuf, OFW, OFH, 12, 10, OFW - 24, fm == LENS_WAIT ? "--" : fm == 3 ? "MF" : "AF", c);
    ob_rect(ofbuf, OFW, OFH, cx - 9, 58, 18, 4, white); ob_rect(ofbuf, OFW, OFH, cx - 2, 51, 4, 18, white);   /* + far */
    ob_rect(ofbuf, OFW, OFH, cx - 1, top, 3, len + 3, white);                                                  /* scale */
    for (i = 0; i <= 8; i++) {
        int tw = i == 0 || i == 4 || i == 8 ? 26 : 14;
        ob_rect(ofbuf, OFW, OFH, cx - tw / 2, top + (i * len >> 3), tw + 1, 3, white);
    }
    ob_rect(ofbuf, OFW, OFH, cx - 9, top + len + 20, 18, 4, white);                                           /* - near */
    for (i = 0; i < OFW * OFH; i++) base[i] = ofbuf[i];
    bm = (int)(fm | (u32)lens_old << 8); bg = foc_grid;
moving:
    if (fm == LENS_WAIT) return;
    if (fp < FOC_LO) fp = FOC_LO;
    if (fp > FOC_HI) fp = FOC_HI;
    my = top + (int)udiv((FOC_HI - fp) * (u32)len, FOC_HI - FOC_LO) + 1;   /* far at the top */
    ob_rbox(ofbuf, OFW, OFH, cx - 22, my - 5, 45, 11, 4, 0xff0c0e12);    /* marker with a dark rim */
    ob_rbox(ofbuf, OFW, OFH, cx - 20, my - 3, 41, 7, 3, c);
    utoa(fp, n);
    ob_text(ofbuf, OFW, OFH, F_MED, n, cx, OFH - 18, c);
}
static void expo_render(u32 ae, u32 eo, u32 el, int px)   /* px: pointer offset from -7, in pixels (glides); < 0: waiting, no pointer */
{
    u32 white = 0xffffffff, amber = 0xfff2b21c;
    int i, x0 = 100, st = 20, ln = 32, lv = (ae == 0 && eo == 2 && el <= 14) ? (int)el : 7;
    const char *tag = ae == 0 ? "AE" : ae == 3 ? "M" : ae == 10 ? "SHUT" : ae == 11 ? "IRIS" : ae == 13 ? "BRT" : "AE?";
    u32 c = (ae != 0 || lv != 7) ? amber : white;
    if (lens_old) c = LENS_DIM;
    if (px < 0) { tag = "--"; c = LENS_DIM; }
    static const char *lab[5] = { "-6", "-3", "0", "+3", "+6" };
    for (i = 0; i < OEW * OEH; i++) oebuf[i] = 0;
    if (ae != 0) {   /* compensation only applies in auto exposure: just the mode tag */
        ob_rbox(oebuf, OEW, OEH, 0, 0, 96, OEH, 12, PLATE);
        ob_rbox(oebuf, OEW, OEH, 8, 8, 80, 36, 8, c);
        ob_text(oebuf, OEW, OEH, F_MED, tag, 48, 35, INK);
        return;
    }
    ob_rbox(oebuf, OEW, OEH, 0, 0, OEW, OEH, 12, PLATE);
    ob_rbox(oebuf, OEW, OEH, 8, 8, 64, 36, 8, c);
    ob_text(oebuf, OEW, OEH, F_MED, tag, 40, 35, INK);
    ob_rect(oebuf, OEW, OEH, x0 - 1, ln, 14 * st + 3, 3, white);                     /* scale */
    for (i = 0; i <= 14; i++) {
        int major = i == 1 || i == 4 || i == 7 || i == 10 || i == 13, th = major ? 9 : 5;
        ob_rect(oebuf, OEW, OEH, x0 + i * st - 1, ln - th, 3, th, white);
    }
    for (i = 0; i < 5; i++) ob_text(oebuf, OEW, OEH, F_SML, lab[i], x0 + (1 + 3 * i) * st, 20, white);
    if (px < 0) return;
    for (i = 0; i < 11; i++) ob_rect(oebuf, OEW, OEH, x0 + px - i, ln + 5 + i, 2 * i + 1, 1, c);   /* pointer */
}
static void zoom_render(u32 zp)   /* ~0: waiting, no marker */
{
    u32 white = 0xffffffff, c = lens_old ? LENS_DIM : white;
    int i, x0 = 58, len = 208, mx;
    char n[8];
    static u32 base[OZW * OZH]; static int ready;   /* the parts that never change are drawn once */
    if (ready) { for (i = 0; i < OZW * OZH; i++) ozbuf[i] = base[i]; goto moving; }
    for (i = 0; i < OZW * OZH; i++) ozbuf[i] = 0;
    ob_rbox(ozbuf, OZW, OZH, 0, 0, OZW, OZH, 12, PLATE);
    ob_tag(ozbuf, OZW, OZH, 10, 11, 34, "W", white);            /* filled tags, like AF / AE */
    ob_tag(ozbuf, OZW, OZH, x0 + len + 14, 11, 34, "T", white);
    ob_rect(ozbuf, OZW, OZH, x0, 24, len + 4, 4, white);
    for (i = 0; i <= 8; i++) { int th = i == 0 || i == 4 || i == 8 ? 22 : 12; ob_rect(ozbuf, OZW, OZH, x0 + i * 26, 26 - th / 2, 4, th, white); }
    for (i = 0; i < OZW * OZH; i++) base[i] = ozbuf[i];
    ready = 1;
moving:
    if (zp == ~0u) {
        ob_rect(ozbuf, OZW, OZH, 318, 12, 2, 28, 0x66ffffff);
        ob_text(ozbuf, OZW, OZH, F_MED, "Z --", 360, 35, LENS_DIM);
        return;
    }
    if (zp > ZOOM_MAX) zp = ZOOM_MAX;
    mx = x0 + 2 + (int)udiv(zp * (u32)len, ZOOM_MAX);
    ob_rbox(ozbuf, OZW, OZH, mx - 8, 7, 17, 39, 6, 0xff0c0e12);
    ob_rbox(ozbuf, OZW, OZH, mx - 6, 9, 13, 35, 5, c);
    ob_rect(ozbuf, OZW, OZH, 318, 12, 2, 28, 0x66ffffff);   /* divider */
    n[0] = 'Z'; n[1] = ' '; utoa((zp * 99) >> 14, n + 2);   /* 0..99 like a camcorder */
    ob_text(ozbuf, OZW, OZH, F_MED, n, 360, 35, c);
}
/* put buffer nw on screen where cur is shown now; changes only the pixels that differ (no flicker).
 * sv keeps what was under each pixel; pixels the screen program painted over are drawn again. */
/* Screen memory is slow to read. Overlays that have not changed are checked on a sparse sample
 * (one pixel in about 15); a full repair pass runs only when the sample shows the screen program
 * drew over them, or once a second (ov_full) as a safety net. */
static int ov_full = 1;
static int ov_quick;   /* glide step: write only the pixels that changed, never read the (slow) screen memory for the rest */
static int fb_differs(const u32 *want, int bw, int bh, int sx, int sy)
{
    int x, y;
    for (y = 1; y < bh; y += 3)
        for (x = (y * 2) % 5; x < bw; x += 5) {
            u32 w = want[y * bw + x];
            if (w && *(volatile u32 *)(fb + (sy + y) * pitch + (sx + x) * 4) != w) return 1;
        }
    return 0;
}
static void ov_show(u32 *nw, u32 *cur, u32 *sv, int bw, int bh, int sx, int sy)
{
    int x, y;
    if (nw && !ov_full) {   /* nothing new to draw and the sample is intact: done */
        int i, same = 1;
        for (i = 0; i < bw * bh; i++) if (nw[i] != cur[i]) { same = 0; break; }
        if (same && (ov_quick || !fb_differs(cur, bw, bh, sx, sy))) return;
    }
    for (y = 0; y < bh; y++)
        for (x = 0; x < bw; x++) {
            int i = y * bw + x;
            u32 o = cur[i], v = nw ? nw[i] : 0;
            if (ov_quick && o == v) continue;
            volatile u32 *q = (volatile u32 *)(fb + (sy + y) * pitch + (sx + x) * 4);
            if (v) {
                if (*q != v) { if (!(o && *q == o)) sv[i] = *q; *q = v; }
            } else if (o && *q == o) *q = sv[i];
            cur[i] = v;
        }
}
/* camera number (1..9) of the camera with this IP in the camera list, 0 if none */
static int cam_number(const char *ip)
{
    char b[16]; int n;
    for (n = 1; n <= 9; n++) if (camera_ip((u32)n, b) && streq(b, ip)) return n;
    return 0;
}
/* the screen program's own status line (ID / IP / connect messages) is hidden while the pill shows */
#define TBX 864          /* up to the speed / number panel; that is wider while SLOW shows, its pixels are left alone (cp_at) */
#define CPW 464
#define CPH 52
#define CPX 792      /* right edge at x 1256, like the tracking and focus panels */
#define CPY 652
static u32 cpbuf[CPW * CPH], cpcur[CPW * CPH], cpsaved[CPW * CPH];
#define cp_at(x, y) ((x) >= CPX && (y) >= CPY - NSY && (y) < CPY - NSY + CPH && cpcur[((y) - (CPY - NSY)) * CPW + (x) - CPX])   /* y from NSY */
#define TBY0 6
#define TBY1 54
static u32 tbsave[(TBY1 - TBY0) * TBX];
/* The controller has no clock battery: it starts in 1970 and jumps to the real time about a minute later. Seconds since clock
 * time t (a file's, or one written in a file), also when t is from before that jump and it is now after it. */
static long clk0;   /* clock minus uptime when the overlay started; its children know it too */
static long age_of(long t)
{
    long now = now_s();
    if (clk0 && clk0 < 1500000000L && now >= 1600000000L && t >= 0 && t < 1600000000L) t += now - (long)uptime_s() - clk0;
    return now - t;
}
static long now_s(void) { long tv[2]; sys(SYS_gettimeofday, (long)tv, 0, 0, 0, 0, 0); return tv[0]; }
static int fresh(const char *ip, int secs)   /* camera answered the poll within secs */
{
    char op[40]; int k = 0, j; long mt;
    const char *pre = "/tmp/ptzok."; for (j = 0; pre[j]; j++) op[k++] = pre[j];
    for (j = 0; ip[j]; j++) op[k++] = ip[j];
    op[k] = 0;
    mt = mtime_of(op);
    return mt >= 0 && age_of(mt) <= secs;
}
static int name_want(char *ip, char *nm, int max)   /* selected camera (ip) and its last known name ("" if none) */
{
    char np[40]; long f, r;
    nm[0] = 0;
    if (!cur_ip(ip)) return 0;
    name_path(ip, np);
    f = sys(SYS_open, (long)np, 0, 0, 0, 0, 0);
    if (f < 0) return 1;
    r = sys(SYS_read, f, (long)nm, max - 1, 0, 0, 0);
    sys(SYS_close, f, 0, 0, 0, 0, 0);
    nm[r > 0 ? r : 0] = 0;
    return 1;
}
/* ---- scene list (left side, under the SCENE MODE banner) while scene mode is on ----
 * one row per scene 1-10 (the number keys): number in a blue circle, name, then each camera's preset,
 * e.g. "Stage 3 · Audience 1" (first word of the camera's name, else Cam n). Drawn in 240x160 tiles. */
#define SPW 500
#define SPMAXH 560
#define SPY 76             /* top of the list, 8 px under the mode label */
#define SPR 44             /* row height */
#define SPP 0xde2e2e37     /* backing: denser than PLATE, small text has to stay readable */
#define SPX 16             /* text margin */
static u32 spbuf[SPW * SPMAXH], spsaved[SPW * SPMAXH];
static int sph, spbar;   /* spbar: y of the profile panel's dividing line (shows the hold bar), 0 = none */
static int sp_left(int fi, const char *t, int x, int base, u32 col, int track, int ox, int oy)
{   /* left-aligned text at x; returns its width */
    int w = twidth(fi, t, track);
    stext(fi, t, x + (w >> 1) - ox, base - oy, col, track);
    return w;
}
static void sp_camlabel(const char *ip, char *out)   /* first word of the camera's name, else "Cam n" */
{
    char np[48], nm[40]; long f; int r = 0, k = 0;
    nm[0] = 0;
    if (name_path(ip, np) && (f = sys(SYS_open, (long)np, 0, 0, 0, 0, 0)) >= 0) {
        r = (int)sys(SYS_read, f, (long)nm, sizeof(nm) - 1, 0, 0, 0); sys(SYS_close, f, 0, 0, 0, 0, 0);
        if (r < 0) r = 0;
        nm[r] = 0;
    }
    while (nm[k] && nm[k] != ' ' && nm[k] != '\n' && k < 10) { out[k] = nm[k]; k++; }
    if (!k) { int c = cam_number(ip); const char *t = "Cam "; for (; t[k]; k++) out[k] = t[k]; if (c > 0) out[k++] = (char)('0' + c); else out[k++] = '?'; }
    out[k] = 0;
}
static void sp_render(char *txt, int len)
{
    static char names[10][28], steps[10][64];
    int nums[10], rows = 0, p0, k, ox, oy, x, y;
    u32 soft = 0xffc8ced8, white = 0xffffffff;
    for (p0 = 0; p0 < len && rows < 10; ) {
        int e = p0, v = 0, q, j = 0, sl = 0;
        while (e < len && txt[e] != '\n') e++;
        for (q = p0; q < e && txt[q] >= '0' && txt[q] <= '9'; q++) v = v * 10 + (txt[q] - '0');
        if (v >= 1 && v <= 10 && q < e && txt[q] == '|') {
            for (q++; q < e && txt[q] != '|' && j < 24; q++) names[rows][j++] = txt[q];
            names[rows][j] = 0;
            while (q < e && txt[q] != '|') q++;
            if (q < e) q++;
            while (q < e) {   /* ip:p tokens -> "Stage 3 · Audience 1" */
                char ip[16], lab[16]; int il = 0, pr = 0, t;
                while (q < e && txt[q] == ' ') q++;
                while (q < e && txt[q] != ':' && txt[q] != ' ' && il < 15) ip[il++] = txt[q++];
                ip[il] = 0;
                if (q >= e || txt[q] != ':') { while (q < e && txt[q] != ' ') q++; continue; }
                for (q++; q < e && txt[q] >= '0' && txt[q] <= '9'; q++) pr = pr * 10 + (txt[q] - '0');
                sp_camlabel(ip, lab);
                if (sl && sl < 50) { steps[rows][sl++] = ' '; steps[rows][sl++] = '-'; steps[rows][sl++] = ' '; }
                for (t = 0; lab[t] && sl < 54; t++) steps[rows][sl++] = lab[t];
                if (sl < 54) { steps[rows][sl++] = ' '; sl += utoa((u32)pr, steps[rows] + sl); }
            }
            steps[rows][sl] = 0;
            nums[rows++] = v;
        }
        p0 = e + 1;
    }
    sph = 48 + (rows ? rows : 1) * SPR + 8; spbar = 0;
    for (k = 0; k < SPW * sph; k++) spbuf[k] = 0;
    for (oy = 0; oy < sph; oy += H)
        for (ox = 0; ox < SPW; ox += W) {
            for (k = 0; k < W * H; k++) drawn[k] = 0;
            rrect(-ox, -oy, SPW, sph, 12, SPP);
            sp_left(F_SML, rows ? "Scenes: press a number" : "Scenes", SPX, 32, soft, 0, ox, oy);
            if (!rows) sp_left(F_SML, "None yet: make them on the web page", SPX, 76, white, 0, ox, oy);
            for (k = 0; k < rows; k++) {
                int y0 = 48 + k * SPR, sw = twidth(F_SML, steps[k], 0), room = SPW - 56 - SPX - sw - 14, n;
                char d[3], nm[28];
                d[0] = (char)('0' + (nums[k] == 10 ? 0 : nums[k])); d[1] = 0;
                rrect(8 - ox, y0 - oy, 36, 36, 8, white);
                stext(F_MED, d, 26 - ox, y0 + 27 - oy, 0xff141414, 0);
                for (n = 0; names[k][n]; n++) nm[n] = names[k][n];
                nm[n] = 0;
                if (twidth(F_MED, nm, 0) > room) {   /* too long: cut a letter at a time and end with ... */
                    do {
                        n--;
                        while (n > 1 && nm[n - 1] == ' ') n--;   /* no space before the dots */
                        nm[n] = '.'; nm[n + 1] = '.'; nm[n + 2] = '.'; nm[n + 3] = 0;
                    } while (n > 1 && twidth(F_MED, nm, 0) > room);
                }
                sp_left(F_MED, nm, 56, y0 + 27, white, 0, ox, oy);
                sp_left(F_SML, steps[k], SPW - SPX - sw, y0 + 25, soft, 0, ox, oy);
            }
            for (y = 0; y < H && oy + y < sph; y++)
                for (x = 0; x < W && ox + x < SPW; x++) spbuf[(oy + y) * SPW + ox + x] = drawn[y * W + x];
        }
}
/* ---- profile list on the screen (hold MENU) ----
 * PROF_MODE exists while the list is open (the hook then sends numbers, ENTER, EXIT and CLEAR to `ptzosd profkey`):
 *   "L\n[note]"               the list
 *   "S<n>\n+<presets>\n!<presets>"  switch to profile n? (+ would be written, ! no copy of the present one here)
 *   "R<n>\n"                 replace profile n?
 * PROF_MSG "<headline>\n<text>" shows a result or the progress. Both are replaced by rename, never half written. */
#define PROF_MODE "/tmp/ptzprofmode"
#define PROF_MSG  "/tmp/ptzprofmsg"
#define PROF_HOLD "/tmp/ptzhold.prof"   /* a number or ENTER is down in the list (ptzkeys.c) */
#define PROF_BAR  "/tmp/ptzprofbar"     /* "<ms>": that key must stay down this long; the panel's line fills up */
#define MENU_HOLD "/tmp/ptzhold.menu"
#define MENU_GO "/tmp/ptzmenu.go"       /* MENU was just typed: the overlays leave before the menu is drawn */
#define PROF_MS 500                     /* MENU: 0.2 s without, then this long with the badge */
#define PROF_DIR  "/mnt/mtd/oem/etc/ptzprof/"
static int rd_text(const char *p, char *b, int max)   /* whole small text file; length, or -1 */
{
    long f = sys(SYS_open, (long)p, 0, 0, 0, 0, 0); int n;
    b[0] = 0;
    if (f < 0) return -1;
    n = (int)sys(SYS_read, f, (long)b, max - 1, 0, 0, 0); sys(SYS_close, f, 0, 0, 0, 0, 0);
    if (n < 0) n = 0;
    b[n] = 0;
    return n;
}
static void wr_text(const char *p, const char *a, const char *b, const char *c)   /* p = a b c */
{
    char tmp[48]; int k = 0; long f;
    while (p[k] && k < 34) { tmp[k] = p[k]; k++; }
    tmp[k++] = '.'; k += mypid_s(tmp + k); tmp[k] = 0;
    f = sys(SYS_open, (long)tmp, 01 | 0100 | 01000, 0644, 0, 0, 0);
    if (f < 0) return;
    sys(SYS_write, f, (long)a, slen(a), 0, 0, 0);
    if (b) sys(SYS_write, f, (long)b, slen(b), 0, 0, 0);
    if (c) sys(SYS_write, f, (long)c, slen(c), 0, 0, 0);
    sys(SYS_close, f, 0, 0, 0, 0, 0);
    sys(SYS_rename, (long)tmp, (long)p, 0, 0, 0, 0);
}
static int prof_name(int n, char *nm)   /* name of saved profile n (nm[32]); 0 = none */
{
    char p[] = PROF_DIR "0/name"; int i;
    p[sizeof(PROF_DIR) - 1] = (char)('0' + n);
    if (rd_text(p, nm, 32) <= 0) return 0;
    for (i = 0; nm[i] && nm[i] != '\n'; i++) ;
    nm[i] = 0;
    return i > 0;
}
static void pp_fit(int fi, char *t, int room)   /* cut a text that is too wide, end it with ... */
{
    int n = slen(t);
    if (twidth(fi, t, 0) <= room || n < 5) return;
    while (n > 4 && twidth(fi, t, 0) > room) { n--; t[n - 3] = '.'; t[n - 2] = '.'; t[n - 1] = '.'; t[n] = 0; }
}
static void pp_render(const char *txt, int msg)
{
    static char nm[9][32], ln[3][120]; char act[8];
    static const char *const ft[3][3][2] = {
        { { "Tap a number", "switch" }, { "Hold a number", "save here" }, { "EXIT", "close" } },
        { { "ENTER", "controller only" }, { "Hold ENTER", "also set up cameras" }, { "EXIT", "back" } },
        { { "ENTER", "save current setup" }, { "EXIT", "back" }, { 0, 0 } } };
    int kind = msg ? 3 : txt[0] == 'S' ? 1 : txt[0] == 'R' ? 2 : 0, n = kind == 1 || kind == 2 ? txt[1] - '0' : 0;
    int nl = 0, rows = 0, num[9], k, j, ox, oy, x, y, a = 0, fy;
    u32 soft = 0xffc8ced8, white = 0xffffffff, amber = 0xffffb020;
    spbar = 0;
    /* text lines: a message uses all of them, the panels those after the first */
    ln[0][0] = ln[1][0] = ln[2][0] = 0;
    for (k = 0, j = 0; ; k++) {
        if (!txt[k] || txt[k] == '\n') { if (nl < 3) ln[nl][j] = 0; nl++; j = 0; if (!txt[k] || nl >= 3) break; continue; }
        if (j < 118) ln[nl][j++] = txt[k];
    }
    if (msg) {   /* long text: second half on a third line */
        if (!ln[2][0] && twidth(F_SML, ln[1], 0) > SPW - 2 * SPX) {
            int c = 0, w = 0;
            for (k = 1; ln[1][k]; k++) if (ln[1][k] == ' ') { ln[1][k] = 0; w = twidth(F_SML, ln[1], 0); ln[1][k] = ' '; if (w <= SPW - 2 * SPX) c = k; }
            if (c) { for (k = 0; ln[1][c + 1 + k]; k++) ln[2][k] = ln[1][c + 1 + k]; ln[2][k] = 0; ln[1][c] = 0; }
        }
        sph = 58 + (ln[1][0] ? 28 : 0) + (ln[2][0] ? 28 : 0);
    } else {
        rd_text(PROF_DIR "active", act, sizeof(act)); a = act[0] - '0';
        for (k = 1; k <= 8; k++) if ((!n || k == n) && prof_name(k, nm[rows])) num[rows++] = k;
        sph = 48 + (rows ? rows : 1) * SPR + (ln[1][0] ? 28 : 0) + (kind == 1 && ln[2][0] ? 28 : 0) + 16 + (kind == 2 ? 2 : 3) * 28 + 12;
    }
    for (k = 1; k < 3; k++) pp_fit(F_SML, ln[k], SPW - 2 * SPX);
    for (k = 0; k < SPW * sph; k++) spbuf[k] = 0;
    for (oy = 0; oy < sph; oy += H)
        for (ox = 0; ox < SPW; ox += W) {
            for (k = 0; k < W * H; k++) drawn[k] = 0;
            rrect(-ox, -oy, SPW, sph, 12, SPP);
            if (msg) {
                sp_left(F_MED, ln[0], SPX, 37, white, 0, ox, oy);
                if (ln[1][0]) sp_left(F_SML, ln[1], SPX, 66, soft, 0, ox, oy);
                if (ln[2][0]) sp_left(F_SML, ln[2], SPX, 94, soft, 0, ox, oy);
            } else {
                sp_left(F_SML, kind == 1 ? "Switch to this profile?" : kind == 2 ? "Replace this profile?" : "Profiles for each place", SPX, 32, soft, 0, ox, oy);
                if (!rows) sp_left(F_SML, "None saved yet", SPX, 76, white, 0, ox, oy);
                for (k = 0; k < rows; k++) {
                    int y0 = 48 + k * SPR, w = twidth(F_SML, "In use", 0) + 20; char d[2];
                    d[0] = (char)('0' + num[k]); d[1] = 0;
                    rrect(8 - ox, y0 - oy, 36, 36, 8, kind ? amber : white);
                    stext(F_MED, d, 26 - ox, y0 + 27 - oy, 0xff141414, 0);
                    if (num[k] == a) { rrect(SPW - 8 - w - ox, y0 - oy, w, 36, 8, 0xff2e9e4f); sp_left(F_SML, "In use", SPW - 8 - w + 10, y0 + 25, white, 0, ox, oy); }
                    pp_fit(F_MED, nm[k], SPW - 56 - 8 - w - 14);
                    sp_left(F_MED, nm[k], 56, y0 + 27, white, 0, ox, oy);
                }
                fy = 48 + (rows ? rows : 1) * SPR;
                for (k = 1; k < 3; k++) if (ln[k][0]) { sp_left(F_SML, ln[k], SPX, fy + 21, k == 2 || !kind ? amber : soft, 0, ox, oy); fy += 28; }
                rrect(SPX - ox, fy + 6 - oy, SPW - 2 * SPX, 2, 0, C_RIM);
                spbar = fy + 6;
                fy += 16;
                for (k = 0; k < 3 && ft[kind][k][0]; k++) {
                    int w = twidth(F_SML, ft[kind][k][1], 0);
                    sp_left(F_SML, ft[kind][k][0], SPX, fy + 21, white, 0, ox, oy);
                    sp_left(F_SML, ft[kind][k][1], SPW - SPX - w, fy + 21, soft, 0, ox, oy);
                    fy += 28;
                }
            }
            for (y = 0; y < H && oy + y < sph; y++)
                for (x = 0; x < W && ox + x < SPW; x++) spbuf[(oy + y) * SPW + ox + x] = drawn[y * W + x];
        }
}
/* run a shell script (text) with up to three one-word arguments and wait for it */
static void sh_wait(const char *script, const char *a1, const char *a2, const char *a3)
{
    long c = sys(SYS_fork, 0, 0, 0, 0, 0, 0);
    if (c == 0) {
        const char *av[8]; const char *ev[2];
        av[0] = "sh"; av[1] = "-c"; av[2] = script; av[3] = "sh"; av[4] = a1; av[5] = a2; av[6] = a3; av[7] = 0;
        ev[0] = "PATH=/bin:/sbin:/usr/bin:/usr/sbin"; ev[1] = 0;
        sys(SYS_execve, (long)"/bin/sh", (long)av, (long)ev, 0, 0, 0);
        sys(SYS_exit, 127, 0, 0, 0, 0, 0);
    }
    if (c > 0) { int st; sys(SYS_wait4, c, (long)&st, 0, 0, 0, 0); }
}
#define PROF_OUT "/tmp/ptzprof.out"
/* the web page's own script does the work, so both save and switch in the same way */
static const char prof_do[] =
    "n=$1; P=" PROF_DIR "$n/name; if [ $2 = save ]; then nm=$(head -1 $P 2>/dev/null | tr ' ' +); b=\"n=$n&name=${nm:-Profile+$n}\"; else b=\"n=$n&write=$3\"; fi\n"
    "r=$(printf '%s' \"$b\" | QUERY_STRING=action=prof$2 REQUEST_METHOD=POST CONTENT_LENGTH=${#b} PROF_SRC=controller sh /mnt/mtd/oem/web/html/cgi-bin/mgc.cgi 2>/dev/null | tail -1)\n"
    "case \"$r\" in *'\"ok\":true'*) echo OK;; *'\"error\":\"'*) e=${r#*'\"error\":\"'}; echo \"${e%%'\"'*}\";; *) echo 'no answer';; esac > " PROF_OUT "\n";
static const char prof_plan[] = "QUERY_STRING=\"action=profplan&n=$1\" REQUEST_METHOD=GET sh /mnt/mtd/oem/web/html/cgi-bin/mgc.cgi 2>/dev/null </dev/null | grep '^[+!]' > " PROF_OUT "\n";
static int prof_held(int ms)   /* 1 = the key is still down after ms */
{
    u32 t0 = now_ms(); char b[8]; int down = 1;
    b[utoa((u32)ms, b)] = 0;
    wr_text(PROF_BAR, b, 0, 0);
    while (down && now_ms() - t0 < (u32)ms) { down = exists(PROF_HOLD); if (down) msleep(30); }
    sys(SYS_unlink, (long)PROF_BAR, 0, 0, 0, 0, 0);
    return down && exists(PROF_HOLD);
}
static void prof_say(const char *head, const char *text, int secs)   /* secs 0: leave it up */
{
    static char mine[200], cur[200]; int i;
    wr_text(PROF_MSG, head, text[0] ? "\n" : 0, text);
    if (!secs) return;
    rd_text(PROF_MSG, mine, sizeof(mine));
    for (i = 0; i < secs * 5; i++) {   /* gone early when another message took over or the list was opened */
        msleep(200);
        rd_text(PROF_MSG, cur, sizeof(cur));
        if (!streq(mine, cur)) return;
    }
    sys(SYS_unlink, (long)PROF_MSG, 0, 0, 0, 0, 0);
}
static void prof_run(int n, int save, int write)   /* the list is closed; show what happens */
{
    static char res[120], st[80], line[120]; char d[2], nm[32]; int k, i, loops;
    d[0] = (char)('0' + n); d[1] = 0;
    if (sys(SYS_unlink, (long)PROF_MODE, 0, 0, 0, 0, 0) < 0) return;   /* another key press was first */
    sys(SYS_unlink, (long)PROF_OUT, 0, 0, 0, 0, 0);
    prof_say(save ? "Saving the profile..." : "Switching...", "", 0);
    sh_wait(prof_do, d, save ? "save" : "load", write ? "1" : "0");
    rd_text(PROF_OUT, res, sizeof(res));
    for (k = 0; res[k] && res[k] != '\n'; k++) ;
    res[k] = 0;
    if (!prof_name(n, nm)) { nm[0] = d[0]; nm[1] = 0; }
    if (!streq(res, "OK")) { prof_say(save ? "Not saved" : "Not switched", res, 6); return; }
    if (save) { prof_say(nm, "Saved", 4); return; }
    if (!write) { prof_say(nm, "In use now", 4); return; }
    for (loops = 0; loops < 1800; loops++) {   /* presetwrite's progress */
        rd_text("/tmp/ptzprof.state", st, sizeof(st));
        for (k = 0; st[k] && st[k] != '\n'; k++) ;
        st[k] = 0;
        if (st[0] == 'd') break;                                   /* "done <ok> <failed>" */
        if (loops > 3 && !exists("/tmp/ptzprof.pid")) { rd_text("/tmp/ptzprof.state", st, sizeof(st)); break; }
        if (st[0] == 'w' && st[7] == ' ') {                        /* "writing <ip> <preset>" */
            char ip[16], lab[16]; const char *w = ", preset ";
            for (i = 0; i < 15 && st[8 + i] && st[8 + i] != ' '; i++) ip[i] = st[8 + i];
            ip[i] = 0; sp_camlabel(ip, lab);
            for (k = 0; lab[k]; k++) line[k] = lab[k];
            while (*w) line[k++] = *w++;
            if (st[8 + i] == ' ') for (i += 9; st[i] && k < 100; i++) line[k++] = st[i];
            line[k] = 0;
            prof_say("Setting up the cameras...", line, 0);
        }
        msleep(1000);
    }
    if (st[0] != 'd') { prof_say("Cameras not finished", "Check the presets before you use them", 10); return; }
    for (k = 0, i = 5; st[i] >= '0' && st[i] <= '9'; i++) line[k++] = st[i];
    { const char *w = " presets written"; while (*w) line[k++] = *w++; }
    if (st[i] == ' ' && st[i + 1] != '0') { const char *w = ", not written: "; while (*w) line[k++] = *w++; for (i++; st[i] >= '0' && st[i] <= '9'; i++) line[k++] = st[i]; i = -1; }
    line[k] = 0;
    prof_say(i < 0 ? "Some presets were not written" : "Cameras are ready", line, 10);
}
static int prof_key(int code)
{
    char m[4], nm[32], d[8]; static char plan[240]; int n = -1;
    static const unsigned char num[8] = { 0x0b, 0x0c, 0x0d, 0x13, 0x14, 0x15, 0x1b, 0x1c };
    if (rd_text(PROF_MODE, m, sizeof(m)) <= 0) return 0;
    if (code == 0x03 || code == 0x1e) {   /* EXIT / CLEAR: back, then close */
        if (m[0] == 'L') sys(SYS_unlink, (long)PROF_MODE, 0, 0, 0, 0, 0); else wr_text(PROF_MODE, "L\n", 0, 0);
        return 0;
    }
    if (code == 0x26) {                   /* ENTER */
        n = m[1] - '0';
        if (m[0] == 'R') prof_run(n, 1, 0);
        else if (m[0] == 'S') prof_run(n, 0, prof_held(1200));
        return 0;
    }
    for (n = 0; n < 8 && num[n] != code; n++) ;
    if (n++ == 8) { wr_text(PROF_MODE, "L\nUse the numbers 1 to 8", 0, 0); return 0; }
    d[1] = (char)('0' + n); d[2] = '\n'; d[3] = 0;
    if (prof_held(800)) {                 /* held: save here */
        if (!prof_name(n, nm)) { prof_run(n, 1, 0); return 0; }
        d[0] = 'R'; wr_text(PROF_MODE, d, 0, 0);
    } else if (!prof_name(n, nm)) {
        d[0] = d[1]; d[1] = 0;
        wr_text(PROF_MODE, "L\nNothing saved as ", d, ". Hold it to save.");
    } else {
        char one[2]; one[0] = d[1]; one[1] = 0;
        sh_wait(prof_plan, one, "", "");
        rd_text(PROF_OUT, plan, sizeof(plan));
        if (!exists(PROF_MODE)) return 0;   /* closed meanwhile */
        {   /* "+Stage 1, 2" / "!Stage 3" -> two lines with a caption */
            static char t[300]; int i, k = 0;
            for (i = 0; plan[i] && k < 280; i++) {
                if (plan[i] == '+' && (!i || plan[i - 1] == '\n')) { const char *w = "Presets: "; while (*w) t[k++] = *w++; }
                else if (plan[i] == '!' && (!i || plan[i - 1] == '\n')) { const char *w = "Not learnt here: "; while (*w) t[k++] = *w++; }
                else t[k++] = plan[i];
            }
            t[k] = 0;
            d[0] = 'S'; wr_text(PROF_MODE, d, t, 0);
        }
    }
    return 0;
}
/* a menu screen of the screen program is solid; the live view is see-through (video below).
 * Sample 20 points in the middle (clear of our own drawings): most solid = a menu is open,
 * and then the overlays stay away. */
/* ---- video reconnect ----
 * The video decoder's own statistics count the pictures it has decoded (FmNewPic). The selected camera answers
 * but that count stands still: no picture on screen. Then the camera is selected again (CAM n ENTER), which
 * closes and reopens its video stream - the same thing a restart was needed for. */
#define VDEC_STAT "/proc/umap/vdec"
#define VDEC_TEST "/tmp/ptzvdec.test"   /* tests only: read this copy instead, so the count stands still */
#define VID_WAIT 10                     /* seconds without a picture (a normal camera change takes about 2 s) */
#define VID_TRIES 6
static long vid_count(void)   /* pictures decoded; -1 = no video channel */
{
    static char b[8192];
    long f = sys(SYS_open, (long)VDEC_TEST, 0, 0, 0, 0, 0), n = 0, r, v = 0;
    const char *m = "FmNewPic";
    int i, k;
    if (f < 0) f = sys(SYS_open, (long)VDEC_STAT, 0, 0, 0, 0, 0);
    if (f < 0) return -2;
    while (n < (long)sizeof(b) - 1 && (r = sys(SYS_read, f, (long)b + n, sizeof(b) - 1 - n, 0, 0, 0)) > 0) n += r;
    sys(SYS_close, f, 0, 0, 0, 0, 0);
    b[n] = 0;
    for (i = 0; b[i]; i++) {
        for (k = 0; m[k] && b[i + k] == m[k]; k++) ;
        if (!m[k]) break;
    }
    if (!b[i]) return -2;                                   /* not the layout we know: never act on it */
    while (b[i] && b[i] != '\n') i++;
    while (b[i] == '\n' || b[i] == ' ') i++;               /* next line: "<channel> <count> ..." */
    if (b[i] < '0' || b[i] > '9') return -1;
    while (b[i] >= '0' && b[i] <= '9') i++;
    while (b[i] == ' ') i++;
    if (b[i] < '0' || b[i] > '9') return -1;
    while (b[i] >= '0' && b[i] <= '9') v = v * 10 + (b[i++] - '0');
    return v & 0x7fffffff;
}
static u32 vid_shown;   /* "Reconnecting video" stays on the name pill until this uptime (0 = not shown) */
/* once a second; ok = the camera answers and nothing is open or playing that a key press would disturb */
static void vid_tick(const char *ip, int camno, int ok)
{
    static char last_ip[16];
    static long last = -3;
    static u32 since, seen, next;
    static int tries;
    u32 t = uptime_s();   /* not the clock: it jumps when the time arrives from the internet */
    long v;
    int k;
    if (vid_shown && (int)(t - vid_shown) >= 0) vid_shown = 0;
    if (!ok || camno < 1 || camno > 9 || !streq(ip, last_ip)) {
        if (!streq(ip, last_ip)) { tries = 0; next = 0; vid_shown = 0; }
        for (k = 0; ip[k] && k < 15; k++) last_ip[k] = ip[k];
        last_ip[k] = 0;
        since = seen = t; last = -3;
        return;
    }
    v = vid_count();
    if (v == -2) return;
    if (last != -3 && v > last && v > 0) {   /* pictures are coming */
        if (tries) { logres("VIDEO back\n"); clog("video is back"); }
        tries = 0; next = 0; vid_shown = 0; seen = since = t;
    } else if (v != last) since = t;         /* stream closed or opened just now: give it time ... */
    last = v;
    if (tries >= VID_TRIES || (next && (int)(t - next) < 0)) return;
    if (t - since < VID_WAIT && t - seen < 3 * VID_WAIT) return;   /* ... but not for ever */
    tries++;
    next = t + (tries < 3 ? 2 * VID_WAIT : 6 * VID_WAIT);          /* then after 20 s, 20 s, 1 min, 1 min, 1 min */
    since = seen = t;
    vid_shown = t + 5;
    {
        char m[64] = "no video from camera 0, selecting it again\n";
        m[21] = (char)('0' + camno);
        logres(m);
        for (k = 0; m[k] != '\n'; k++) ;
        m[k] = 0; clog(m);
    }
    if (sys(SYS_fork, 0, 0, 0, 0, 0, 0) == 0) sys(SYS_exit, select_camera(camno), 0, 0, 0, 0, 0);   /* reaped by watchdog_tick */
}
static int menu_open(u32 yoff)
{
    int sx, sy, solid = 0;
    for (sy = 0; sy < 4; sy++)
        for (sx = 0; sx < 5; sx++) {
            u32 v = *(volatile u32 *)(fb + (yoff + 130 + sy * 90) * pitch + (240 + sx * 160) * 4);
            if ((v >> 24) >= 0xf0 && v != GRIDC) solid++;
        }
    return solid >= 14;
}
/* CAM n / Mn for the camera that is already on screen: typing it again would close and reopen its video for nothing.
 * 1 = camera n is selected, the screen program is connected to it (LastConnectDev), no menu is open and pictures are
 * arriving; or it was chosen less than 4 s ago. In every other case (black or frozen picture) the caller types it as before. */
static int on_screen(u32 n)
{
    char want[16], ip[17]; unsigned char rec[92];
    u32 var[40], fix[17];
    long f, a, r; int k, menu = 1;
    if (!camera_ip(n, want) || !found_ip[0] || !cur_ip(ip) || !streq(ip, want)) return 0;
    r = age_of(mtime_of(SELFILE));    /* chosen moments ago: the switch (about 2 s) is still under way, don't restart it */
    if (r >= 0 && r < 4) return 1;
    f = sys(SYS_open, (long)LASTDEV, 0, 0, 0, 0, 0);
    if (f < 0) return 0;
    r = sys(SYS_read, f, (long)rec, sizeof(rec), 0, 0, 0);
    sys(SYS_close, f, 0, 0, 0, 0, 0);
    if (r != (long)sizeof(rec)) return 0;
    for (k = 0; want[k] && rec[12 + k] == (unsigned char)want[k]; k++) ;
    if (want[k] || rec[12 + k]) return 0;
    f = sys(SYS_open, (long)"/dev/fb0", 2, 0, 0, 0, 0);
    if (f < 0) return 0;
    if (sys(SYS_ioctl, f, FBIOGET_VSCREENINFO, (long)var, 0, 0, 0) >= 0 && sys(SYS_ioctl, f, FBIOGET_FSCREENINFO, (long)fix, 0, 0, 0) >= 0 && var[6] == 32) {
        unsigned char *m = (unsigned char *)sys(SYS_mmap2, 0, (long)fix[5], 3, 1, f, 0);
        if ((unsigned long)m <= 0xfffff000UL) {
            fb = m; pitch = fix[11];
            menu = menu_open(var[5]);
            sys(SYS_munmap, (long)m, (long)fix[5], 0, 0, 0, 0);
            fb = 0;
        }
    }
    sys(SYS_close, f, 0, 0, 0, 0, 0);
    if (menu) return 0;
    a = vid_count();
    if (a < 0) return 0;
    for (k = 0; k < 10; k++) {          /* pictures come 25-60 times a second */
        msleep(40);
        r = vid_count();
        if (r < a) return 0;            /* stream closed or restarted meanwhile */
        if (r >= a + 2) return 1;
    }
    return 0;
}
/* name pill repair: put the pill back and hide the screen program's own text on its line.
 * pill_guard runs between the main loop's checks (every 20 ms): while no camera is connected the screen
 * program rewrites its status line about every 0.8 s, and waiting 100 ms to repair it showed as a flash. */
static int pill_up;
static void pill_fix(u32 yoff)
{
    u32 x, y, i;
    for (y = 0; y < NSH; y++)
        for (x = 0; x < NSW; x++) {
            volatile u32 *q = (volatile u32 *)(fb + (yoff + NSY + y) * pitch + x * 4);
            i = y * NSW + x;
            if (nbuf[i] && *q != nbuf[i]) { nsaved[i] = *q; *q = nbuf[i]; }
        }
    for (y = TBY0; y < TBY1; y++)
        for (x = 0; x < TBX; x++) {
            volatile u32 *q = (volatile u32 *)(fb + (yoff + NSY + y) * pitch + x * 4);
            u32 v = *q;
            if ((x < NSW && nbuf[y * NSW + x]) || cp_at(x, y)) continue;
            if ((v >> 24) && !OURS(v)) { tbsave[(y - TBY0) * TBX + x] = v; *q = 0; }
        }
}
static void pill_guard(u32 yoff)
{
    u32 x, y;
    if (!pill_up || menu_open(yoff)) return;
    if (fb_differs(nbuf, NSW, NSH, 0, (int)(yoff + NSY))) { pill_fix(yoff); return; }
    for (y = TBY0 + 2; y < TBY1; y += 6)
        for (x = y % 6; x < TBX; x += 6) {
            u32 v = *(volatile u32 *)(fb + (yoff + NSY + y) * pitch + x * 4);
            if ((x < NSW && nbuf[y * NSW + x]) || cp_at(x, y)) continue;
            if ((v >> 24) && !OURS(v)) { pill_fix(yoff); return; }
        }
}
/* ---- corner panel (bottom right, in line with the camera name): speeds and typed numbers ----
 * The hook (ptzkeys.c) writes "<label>\t<number>" to CORNER while the screen program would show its own text there. */
#define CORNER "/tmp/ptzcorner"
/* SPEEDS (defined further up): "<pan 1-8><zoom 1-8>". The controller starts at 4 and 4 and keeps the speeds until it
                                  * is switched off (also when only qt or this program restarts), like this file */
static int live_now;         /* the selected camera is live and protected: the joystick is slower */
static int js_nudge;         /* how many JS_AGAIN bytes to send (ptzkeys.c) */
static int spd_zoom = 4;     /* the zoom speed set on the panel, 1-8 */
static int lens_up;          /* the lens scales are on the screen */
/* both speeds, always on together with the lens scales; act: 1 pan, 2 zoom is being changed (its word is white) */
static void speeds_render(int pan, int zoom, int act, int slow)
{
    int k, i, x, sw = 0, pw = 16 + 16, w[2]; char d[2];
    static const char *const nm[2] = { "PAN", "ZOOM" };
    for (k = 0; k < 2; k++) { w[k] = twidth(F_SML, nm[k], 1); pw += w[k] + 10 + 69 + 10 + 16; }
    pw += 30;
    if (slow) { sw = twidth(F_SML, "SLOW", 1) + 16; pw += sw + 4; }
    for (i = 0; i < CPW * CPH; i++) cpbuf[i] = 0;
    x = CPW - pw;
    ob_rbox(cpbuf, CPW, CPH, x, 0, pw, CPH, 12, PLATE);
    x += 16;
    if (slow) {   /* live: pan and tilt run at 60 % (ptzkeys.c) */
        ob_rbox(cpbuf, CPW, CPH, x - 6, 12, sw, 28, 6, 0xfff2b21c);
        ob_text(cpbuf, CPW, CPH, F_SML, "SLOW", x - 6 + sw / 2, 33, 0xff1e1e1e);
        x += sw + 4;
    }
    for (k = 0; k < 2; k++) {
        int v = k ? zoom : pan;
        ob_text(cpbuf, CPW, CPH, F_SML, nm[k], x + w[k] / 2, 33, act == k + 1 ? 0xffffffff : 0xffcdd2d9);
        x += w[k] + 10;
        for (i = 0; i < 8; i++, x += 9) ob_rbox(cpbuf, CPW, CPH, x, 17, 6, 18, 2, i < v ? 0xffffffff : 0x46ffffff);
        x += 7;
        d[0] = (char)('0' + v); d[1] = 0;
        ob_text(cpbuf, CPW, CPH, F_MED, d, x + 8, 35, 0xffffffff);
        x += 16;
        if (!k) { ob_rbox(cpbuf, CPW, CPH, x + 14, 12, 2, 28, 0, 0x46ffffff); x += 30; }
    }
}
static void corner_render(const char *t)   /* "<label>\t<number>" */
{
    char lb[28], v[8]; int i, k = 0, lw, tw = 0, bars = 0, val = 0, tile, pw, x;
    while (t[k] && t[k] != '\t' && k < 27) { lb[k] = t[k]; k++; }
    lb[k] = 0;
    while (*t && *t != '\t') t++;
    if (*t) t++;
    for (k = 0; t[k] && k < 5; k++) { v[k] = t[k]; val = t[k] >= '0' && t[k] <= '9' ? val * 10 + (t[k] - '0') : 0; }
    v[k] = 0;
    if (streq(lb, "PT SPEED")) { lb[1] = 'A'; lb[2] = 'N'; lb[3] = ' '; lb[4] = 'S'; lb[5] = 'P'; lb[6] = 'E'; lb[7] = 'E'; lb[8] = 'D'; lb[9] = 0; bars = 1; }
    else if (streq(lb, "ZOOM SPEED")) bars = 1;
    tile = k > 0 || (lb[0] == 'S' && lb[1] == 'E' && lb[2] == 'T') || streq(lb, "CAMERA");   /* empty tile: type a number */
    lw = twidth(F_MED, lb, 1);
    if (lw > 232) lw = 232;
    if (tile) { tw = twidth(F_MED, v, 1) + 20; if (tw < 36) tw = 36; }
    pw = 16 + lw + (bars ? 14 + 8 * 14 - 4 : 0) + (tile ? 12 + tw + 8 : 16);
    for (i = 0; i < CPW * CPH; i++) cpbuf[i] = 0;
    x = CPW - pw;
    ob_rbox(cpbuf, CPW, CPH, x, 0, pw, CPH, 12, PLATE);
    ob_text(cpbuf, CPW, CPH, F_MED, lb, x + 16 + lw / 2, 35, 0xffffffff);
    x += 16 + lw + 14;
    if (bars) for (i = 0; i < 8; i++, x += 14) ob_rbox(cpbuf, CPW, CPH, x, 16, 10, 20, 3, i < val ? 0xffffffff : 0x46ffffff);
    if (tile) {
        ob_rbox(cpbuf, CPW, CPH, CPW - 8 - tw, 8, tw, 36, 8, k ? 0xffffffff : 0x46ffffff);
        if (k) ob_text(cpbuf, CPW, CPH, F_MED, v, CPW - 8 - tw / 2, 35, 0xff141414);
    }
}
static void corner_tick(u32 yoff, int hidden)   /* every 20 ms */
{
    static char cur[64], in[64], last[64]; static int shown; static u32 seen, since, cnt; static char spd[3];
    char want[64], sp[8]; int n = rd_text(CORNER, in, sizeof(in)), i, speed, full = ov_full, quick = ov_quick;
    u32 now = now_ms();
    want[0] = 0;
    speed = n <= 0 ? 0 : in[0] == 'P' && in[1] == 'T' ? 1 : in[0] == 'Z' && in[5] == 'S' ? 2 : 0;
    if (n > 0) {
        seen = now;
        if (!streq(in, last)) { since = now; for (i = 0; i < 64; i++) last[i] = in[i]; }
        if (!(speed && lens_up) && !(in[0] == 'C' && in[2] == 'M' && now - since >= 10000 /* CAM pressed, then nothing */))
            for (i = 0; i < 64; i++) want[i] = in[i];
    } else if (n == 0 || (shown && cur[0] != 1 && now - seen < 60)) {   /* being rewritten right now */
        for (i = 0; i < 64; i++) want[i] = cur[i];
    } else last[0] = 0;
    if (!spd[0]) {
        spd[0] = spd[1] = '4';
        if (rd_text(SPEEDS, sp, sizeof(sp)) >= 2 && sp[0] >= '1' && sp[0] <= '8' && sp[1] >= '1' && sp[1] <= '8') { spd[0] = sp[0]; spd[1] = sp[1]; }
    }
    if (speed) {   /* a speed was changed: remember it */
        const char *t = in;
        while (*t && *t != '\t') t++;
        if (*t && t[1] >= '1' && t[1] <= '8' && !t[2] && spd[speed - 1] != t[1]) {
            long f;
            spd[speed - 1] = t[1];
            f = sys(SYS_open, (long)SPEEDS, 01 | 0100, 0644, 0, 0, 0);
            if (f >= 0) { sys(SYS_write, f, (long)spd, 2, 0, 0, 0); sys(SYS_close, f, 0, 0, 0, 0, 0); }
            if (exists(PAT_REC)) pat_spd_note(spd, 0);   /* a pattern is being recorded: part of it */
        }
    }
    spd_zoom = spd[1] - '0';
    if (!want[0] && lens_up) {
        want[0] = 1; want[1] = spd[0]; want[2] = spd[1]; want[3] = (char)('0' + speed); want[4] = (char)('0' + live_now); want[5] = 0;
    }
    if (hidden) want[0] = 0;
    ov_full = 0;
    if (!want[0]) {
        if (shown) { ov_quick = 0; ov_show(0, cpcur, cpsaved, CPW, CPH, CPX, (int)(yoff + CPY)); shown = 0; cur[0] = 0; }
    } else {
        int diff = !shown || !streq(want, cur);
        if (diff) {
            for (i = 0; i < 64; i++) cur[i] = want[i];
            if (cur[0] == 1) speeds_render(cur[1] - '0', cur[2] - '0', cur[3] - '0', cur[4] - '0'); else corner_render(cur);
        }
        /* only the pixels that change are written: no wipe in between, so nothing flickers */
        ov_quick = diff && shown;
        if (diff || ++cnt % 3 == 0) ov_show(cpbuf, cpcur, cpsaved, CPW, CPH, CPX, (int)(yoff + CPY));
        shown = 1;
    }
    ov_full = full; ov_quick = quick;
}
/* Live camera: zoom at about 60 % too. The controller program keeps one zoom speed (1-8) for the joystick twist and
 * the ZOOM keys; the screen program sends it (command 56) when it is changed on the panel. While the selected camera
 * is live, a lower one is sent here, and the panel's own again afterwards. Not while a pattern plays or is recorded.
 * ZSLOW holds the lower speed in force, so a restart of this program knows it.
 * Then the button hook is asked to repeat what is held (one byte every 100 ms, one held thing per byte). */
#define ZSLOW "/tmp/ptzzslow"
static int zoom_live(int z) { z = (z * 154 + 128) >> 8; return z < 1 ? 1 : z; }
static void zoom_slow_tick(void)   /* every 20 ms */
{
    static int cur, own; static u32 due, nudged;
    u32 now = now_ms(); int want; char b[8];
    if (!cur) {
        own = cur = spd_zoom;
        due = nudged = now;   /* the clock is large: against 0 the differences below would be negative */
        if (rd_text(ZSLOW, b, sizeof(b)) > 0 && b[0] >= '1' && b[0] <= '8') cur = b[0] - '0';
    }
    if (own != spd_zoom) { own = cur = spd_zoom; due = now + 150; if (exists("/tmp/ptzzoom.hold")) { js_nudge = 3; nudged = now + 100; } }   /* changed on the panel: the screen program is sending it now */
    want = live_now && !exists(PAT_PLAY) && !exists(PAT_REC) && !exists(PAT_ARM) ? zoom_live(own) : own;
    if (want != cur && (int)(now - due) >= 0) {
        unsigned char v[4] = { 0, 0, 0, 0 };
        v[0] = (unsigned char)want;
        srv_call(56, v, 4, v, 0);   /* no answer comes */
        cur = want;
        if (cur != own) { b[0] = (char)('0' + cur); b[1] = 0; wr_text(ZSLOW, b, "\n", 0); }
        else sys(SYS_unlink, (long)ZSLOW, 0, 0, 0, 0, 0);
        js_nudge = 4; nudged = now - 70;   /* the speed first, then the repeat */
    }
    if (js_nudge && (int)(now - nudged) >= 100) {
        static const unsigned char again = 0xfe;
        long tt = sys(SYS_open, (long)"/dev/ttyAMA2", 2 | 0400, 0, 0, 0, 0);
        if (tt >= 0) { sys(SYS_ioctl, tt, TIOCSTI, (long)&again, 0, 0, 0); sys(SYS_close, tt, 0, 0, 0, 0, 0); }
        js_nudge--; nudged = now;
    }
}
/* a number or ENTER is held in the profile list: its dividing line grows into a filling amber bar (every 20 ms) */
static void prof_bar(u32 yoff)
{
    static u32 line[SPW * 6]; static int on, px, y0; static u32 t0; static int need;
    char b[8]; int x, y, w = 0, go = 0;
    if (spbar && rd_text(PROF_BAR, b, sizeof(b)) > 0) {
        if (!on) {
            on = 1; px = 0; y0 = spbar - 2; t0 = now_ms(); need = (int)parse_u(b, 4);
            for (y = 0; y < 6; y++) for (x = 0; x < SPW; x++) line[y * SPW + x] = spbuf[(y0 + y) * SPW + x];
        }
        go = 1;
    }
    if (!on) return;
    if (go && y0 != spbar - 2) { on = 0; return; }   /* the panel changed under it */
    if (go) {
        u32 el = now_ms() - t0;
        if (el < 150) return;                        /* a tap shows nothing */
        w = need > 150 ? (int)udiv((el - 150) * (SPW - 2 * SPX), (u32)(need - 150)) : 0;
        if (w > SPW - 2 * SPX) w = SPW - 2 * SPX;
        if (w == px) return;
    }
    if (!go && !(spbar && y0 == spbar - 2)) { on = 0; return; }
    for (y = 0; y < 6; y++)
        for (x = SPX; x < SPW - SPX; x++) {
            int k = (y0 + y) * SPW + x; volatile u32 *q = (volatile u32 *)(fb + (yoff + SPY + y0 + y) * pitch + (24 + x) * 4);
            u32 v = go && x < SPX + w ? 0xffffb020 : line[y * SPW + x];
            if (*q == spbuf[k]) *q = v;
            spbuf[k] = v;
        }
    px = w;
    if (!go) on = 0;
}
/* a marker on its way from one reading to the next: even speed, so it does not stop between readings */
struct glide { int from, to, on; u32 t0, dur; };
static int glide(struct glide *g, int to, int jump, u32 most)
{
    u32 now = now_ms(), el = now - g->t0;
    int at;
    if (jump) { g->from = g->to = to; g->on = 0; g->t0 = now; return to; }
    if (g->on && el < g->dur) {
        int d = g->to - g->from, neg = d < 0;
        u32 m = udiv((u32)(neg ? -d : d) * el, g->dur);
        at = g->from + (neg ? -(int)m : (int)m);
    } else { at = g->to; g->on = 0; }
    if (to != g->to) {      /* new reading: be there about when the next one comes */
        g->dur = el + (el >> 3);
        if (g->dur < 100) g->dur = 100;
        if (g->dur > most) g->dur = most;
        g->from = at; g->to = to; g->t0 = now; g->on = 1;
    }
    return at;
}
static int lens_fast(u32 tick) { return exists(FOCUS_HOLD) || exists(RING_PID) || exists("/tmp/ptzzoom.hold") || (int)tick - lens_moved < 15; }
static int lens_gliding;   /* a marker is on its way, or a new reading can come any moment */
static int lens_waiting;   /* another camera was chosen: panels stay up until it answers, at most 3 s */
static int lens_values(const char *t, u32 *v)   /* "fm fp ae eo el zp" */
{
    int j = 0, n;
    for (n = 0; n < 6; n++) { v[n] = 0; while (t[j] >= '0' && t[j] <= '9') v[n] = v[n] * 10 + (u32)(t[j++] - '0'); if (t[j]) j++; }
    return 1;
}
static int expo_px(const u32 *v) { return 20 * (int)((v[2] == 0 && v[3] == 2 && v[4] <= 14) ? v[4] : 7); }
static void lens_overlay(u32 xres, u32 yoff, int menu, int gshown, u32 tick, int quick)
{   /* lens overlay (always on): zoom bar top centre, focus scale right, exposure scale bottom centre.
     * Markers glide to the camera's value at an even speed; while they move this runs every 20 ms (quick). */
    static u32 tv[6], rf[2], re[4], rz; static int have_last, dfp = -1, dzp = -1, dpx = -1, shown;
    static struct glide gf, gz, ge;
    static char lip[16]; static int noip, wdrawn, wseen; static u32 wait_t;   /* wseen: last known values are shown meanwhile */
    int full = ov_full, on, got;
    char ip[16], lp[40], raw[64];
    u32 v[6];
    int have = 0, k = 0, j, n;
    int fsx = (int)xres - 24 - OFW, fsy = (int)yoff + OFY,
        esx = ((int)xres - OEW) / 2, esy = (int)yoff + OEY, zsx = ((int)xres - OZW) / 2, zsy = (int)yoff + 16;
    if (quick) {
        if (!shown || !lens_gliding || menu_open(yoff)) return;
        ov_full = 0; ov_quick = 1;
    }
    on = !menu && !exists(LENS_OFF);
    got = on && cur_ip(ip);
    if (!on) lens_waiting = 0;
    else {
        if (got ? !streq(ip, lip) : !noip) {   /* another camera (or its record is being written right now) */
            lens_waiting = shown; wdrawn = 0; wseen = 0; wait_t = now_ms();
            have_last = 0;                     /* its markers start at its own values, no glide from the old ones */
            if (got) { for (n = 0; ip[n]; n++) lip[n] = ip[n]; lip[n] = 0; }
        }
        noip = !got;
        if (lens_waiting && now_ms() - wait_t >= 3000) lens_waiting = 0;
    }
    if (got && fresh(ip, 6)) {
        const char *pp = "/tmp/ptzlens."; for (j = 0; pp[j]; j++) lp[k++] = pp[j]; for (j = 0; ip[j]; j++) lp[k++] = ip[j]; lp[k] = 0;
        if (age_of(mtime_of(lp)) < 5) {
            long f = sys(SYS_open, (long)lp, 0, 0, 0, 0, 0), r = 0;
            if (f >= 0) { r = sys(SYS_read, f, (long)raw, sizeof(raw) - 1, 0, 0, 0); sys(SYS_close, f, 0, 0, 0, 0, 0); }
            if (r > 10) {
                raw[r] = 0;
                have = lens_values(raw, v);
            } else if (have_last) { for (n = 0; n < 6; n++) v[n] = tv[n]; have = 1; }   /* keep the last reading */
        }
    }
    if (have) {
        lens_waiting = 0;
        if (wseen) { wseen = 0; have_last = 1; }   /* glide from the last known values to the real ones */
        {   /* the camera reports a new exposure level seconds late: right after an IRIS key, show the
             * level ptzosd just sent (written by irisopen/irisclose/irisauto) */
            char xp[40], lb[4]; long f, r; k = 0;
            { const char *pp = "/tmp/ptzexp."; for (j = 0; pp[j]; j++) xp[k++] = pp[j]; for (j = 0; ip[j]; j++) xp[k++] = ip[j]; xp[k] = 0; }
            if (age_of(mtime_of(xp)) < 6 && (f = sys(SYS_open, (long)xp, 0, 0, 0, 0, 0)) >= 0) {
                r = sys(SYS_read, f, (long)lb, 3, 0, 0, 0); sys(SYS_close, f, 0, 0, 0, 0, 0);
                if (r > 0 && lb[0] >= '0' && lb[0] <= '9') {
                    u32 l = (u32)(lb[0] - '0');
                    if (r > 1 && lb[1] >= '0' && lb[1] <= '9') l = l * 10 + (u32)(lb[1] - '0');
                    if (l <= 14) { v[2] = 0; v[3] = l == 7 ? 3 : 2; v[4] = l; }
                }
            }
        }
        if (v[1] != tv[1] || v[5] != tv[5] || v[4] != tv[4]) lens_moved = tick;
        for (n = 0; n < 6; n++) tv[n] = v[n];
        dfp = glide(&gf, (int)v[1], dfp < 0 || !have_last, 260);
        dzp = glide(&gz, (int)v[5], dzp < 0 || !have_last, 260);
        if (!shown || v[0] != rf[0] || (u32)dfp != rf[1] || foc_grid != gshown) {
            foc_grid = gshown;
            focus_render(v[0], (u32)dfp); ov_show(ofbuf, ofcur, ofsaved, OFW, OFH, fsx, fsy); rf[0] = v[0]; rf[1] = (u32)dfp;
        } else ov_show(ofbuf, ofcur, ofsaved, OFW, OFH, fsx, fsy);   /* also redraws over the UI */
        {
            int tpx = expo_px(v);
            dpx = glide(&ge, tpx, dpx < 0 || !have_last, 120);   /* glide to the step */
            if (!shown || v[2] != re[0] || v[3] != re[1] || v[4] != re[2] || (u32)dpx != re[3]) {
                expo_render(v[2], v[3], v[4], dpx); re[0] = v[2]; re[1] = v[3]; re[2] = v[4]; re[3] = (u32)dpx;
            }
        }
        ov_show(oebuf, oecur, oesaved, OEW, OEH, esx, esy);
        if (!shown || (u32)dzp != rz) { zoom_render((u32)dzp); rz = (u32)dzp; }
        ov_show(ozbuf, ozcur, ozsaved, OZW, OZH, zsx, zsy);
        shown = 1;
    } else if (lens_waiting) {
        if (!wdrawn || foc_grid != gshown) {
            foc_grid = gshown; wdrawn = 1;
            gf.on = gz.on = ge.on = 0;
            raw[0] = 0;
            if (got) {
                const char *pp = "/tmp/ptzlens."; for (k = 0; pp[k]; k++) lp[k] = pp[k]; for (j = 0; ip[j]; j++) lp[k++] = ip[j]; lp[k] = 0;
                rd_text(lp, raw, sizeof(raw));
            }
            if (slen(raw) > 10) {              /* seen before: its last known values at once, in grey */
                lens_values(raw, v); wseen = 1; lens_old = 1;
                dfp = glide(&gf, (int)v[1], 1, 0); dzp = glide(&gz, (int)v[5], 1, 0); dpx = glide(&ge, expo_px(v), 1, 0);
                focus_render(v[0], (u32)dfp); expo_render(v[2], v[3], v[4], dpx); zoom_render((u32)dzp);
                lens_old = 0; re[0] = v[2];
            } else { focus_render(LENS_WAIT, 0); expo_render(re[0], 0, 7, -1); zoom_render(~0u); }
            rf[0] = re[3] = rz = ~0u;          /* the next values are drawn afresh */
        }
        ov_show(ofbuf, ofcur, ofsaved, OFW, OFH, fsx, fsy);
        ov_show(oebuf, oecur, oesaved, OEW, OEH, esx, esy);
        ov_show(ozbuf, ozcur, ozsaved, OZW, OZH, zsx, zsy);
    } else if (shown) {
        ov_show(0, ofcur, ofsaved, OFW, OFH, fsx, fsy);
        ov_show(0, oecur, oesaved, OEW, OEH, esx, esy);
        ov_show(0, ozcur, ozsaved, OZW, OZH, zsx, zsy);
        shown = 0;
    }
    have_last = have; lens_up = shown;
    ov_full = full; ov_quick = 0;
    lens_gliding = shown && (gf.on || gz.on || ge.on || lens_fast(tick));
}

/* What runs directly on the cameras, for the mode label and the tag. Returns 1 when the selected camera has one (*kind); *okind
 * and *ono tell about the others: kind of the first, number * 256 + how many more * 16 + its camera. The badge comes back once
 * the CAMERA badge (or "Finished on CAM n" of another camera) has had its time. */
static int run_look(int *kind, int *okind, int *ono, u32 tick)
{
    static int mask, gone, pend, cn[RUN_N]; static u32 due, pn[RUN_N]; static char cip[RUN_N][16];
    char pid[12], ip[16]; int s, i, k, no, here = -1, more = 0, m = 0; u32 v;
    *kind = *okind = *ono = 0;
    if (!exists(PAT_RUN)) return 0;
    for (s = 0; s < RUN_N; s++) {
        if (!run_at(s, pid, ip, &k, &no)) continue;
        if (tick % 10 == 5 && sys(SYS_kill, (long)parse_u(pid, 9), 0, 0, 0, 0, 0) < 0 && owns(rf(s, ""), pid)) {   /* its process died */
            sys(SYS_unlink, (long)rf(s, ""), 0, 0, 0, 0, 0); continue;
        }
        m |= 1 << s;
        v = parse_u(pid, 9);
        if (v != pn[s]) { pn[s] = v; gone &= ~(1 << s); if (sel_is(ip)) pend = 0; }   /* a new one: it shows its badge itself */
        if (sel_is(ip)) { here = s; *kind = k; continue; }
        gone |= 1 << s;   /* seen while another camera is selected */
        if (*okind) { more++; continue; }
        if (!streq(cip[s], ip) || tick % 50 == 0) { cn[s] = cam_number(ip); for (i = 0; (cip[s][i] = ip[i]); i++) ; }   /* not at every pass */
        *okind = k; *ono = no * 256 + cn[s];
    }
    *ono += more * 16;
    gone &= m;
    if (here < 0) pend = 0;
    else if (gone & (1 << here)) { gone &= ~(1 << here); pend = 1; due = now_ms() + 1700; }              /* come back to */
    else if (mask & ~m & ~(1 << here)) { pend = 1; due = now_ms() + 2600; }   /* another one ended: its badge covers this one's */
    if (pend && (int)(now_ms() - due) >= 0) {
        pend = 0;
        if (sys(SYS_fork, 0, 0, 0, 0, 0, 0) == 0) {
            char *aa[3], *env[2];
            aa[0] = (char *)"ptzosd"; aa[1] = (char *)"patresume"; aa[2] = 0;
            env[0] = (char *)"PATH=/bin:/sbin:/usr/bin:/usr/sbin"; env[1] = 0;
            sys(SYS_execve, (long)"/mnt/mtd/oem/bin/ptzosd", (long)aa, (long)env, 0, 0, 0);
            sys(SYS_exit, 127, 0, 0, 0, 0, 0);
        }
    }
    mask = m;
    return here >= 0;
}
/* "CAM 1: PATTERN 3", top left under the mode label (in its place when there is none), while another camera is selected */
#define TGW 340
static u32 tgbuf[TGW * BH], tgsaved[TGW * BH];
static void tag_text(int kind, int no, char *t)
{
    int k = 0; const char *c = "CAM ";
    while (*c) t[k++] = *c++;
    if (no & 15) k += utoa((u32)(no & 15), t + k); else k--;
    for (c = kind == 1 ? ": PATROL " : ": PATTERN "; *c; c++) t[k++] = *c;
    k += utoa((u32)(no >> 8), t + k);
    if (no & 0xf0) { t[k++] = ' '; t[k++] = '+'; k += utoa((u32)((no >> 4) & 15), t + k); }
    t[k] = 0;
}
static void tag_render(int kind, int no)
{
    char t[32]; int tw, i; u32 col = kind == 1 ? C_TEAL : C_ORANGE;
    tag_text(kind, no, t);
    tw = twidth(F_MED, t, 1) + 24;
    if (tw > TGW - 16) tw = TGW - 16;
    for (i = 0; i < TGW * BH; i++) tgbuf[i] = 0;
    ob_rbox(tgbuf, TGW, BH, 0, 0, tw + 16, BH, 12, PLATE);
    ob_rbox(tgbuf, TGW, BH, 8, 8, tw, 36, 8, col | 0xff000000);
    ob_text(tgbuf, TGW, BH, F_MED, t, 8 + tw / 2, 35, kind == 1 ? 0xffffffff : 0xff1e1e1e);
}
static void run_tag(int kind, int no, u32 x0, u32 y0, int force)   /* kind 0 = none */
{
    static int up, uno; static u32 uy; u32 x, y, i;
    if (up && (up != kind || uno != no || uy != y0)) {
        for (y = 0; y < BH; y++) for (x = 0; x < TGW; x++) {
            volatile u32 *q = (volatile u32 *)(fb + (uy + y) * pitch + (x0 + x) * 4);
            i = y * TGW + x; if (tgbuf[i] && *q == tgbuf[i]) *q = tgsaved[i];
        }
        up = 0;
    }
    if (!kind) return;
    if (!up) tag_render(kind, no);
    if (!up || force || fb_differs(tgbuf, TGW, BH, (int)x0, (int)y0))
        for (y = 0; y < BH; y++) for (x = 0; x < TGW; x++) {
            volatile u32 *q = (volatile u32 *)(fb + (y0 + y) * pitch + (x0 + x) * 4);
            i = y * TGW + x; if (tgbuf[i] && *q != tgbuf[i]) { tgsaved[i] = *q; *q = tgbuf[i]; }
        }
    up = kind; uno = no; uy = y0;
}
static int mode_bits(void)   /* which mode banners are wanted: the loop wakes early when this changes */
{
    int i, b = 0;
    static const char *const f[5] = { PAT_REC, PAT_ARM, PATROL_SET, PAT_PLAY, PROF_MODE };
    for (i = 0; i < 5; i++) b |= exists(f[i]) << i;
    for (i = 0; i < 4; i++) b |= exists(mode_files[i]) << (5 + i);
    b |= run_any() << 9;
    return b;
}
/* The controller program prints about 9 KB of debug text to the service port (/dev/ttyAMA0) at every camera change and
 * waits for it: 0.8 s at 115200 baud. At 921600 a camera change is about 0.3 s faster. Back to 115200 at every start. */
static void fast_console(void)
{
    u32 t[16];   /* struct termios: iflag, oflag, cflag, lflag, line, cc[19] = 36 bytes */
    long f = sys(SYS_open, (long)"/dev/ttyAMA0", 2 | 0400 | 04000 /* RDWR|NOCTTY|NONBLOCK */, 0, 0, 0, 0);
    if (f < 0) return;
    if (sys(SYS_ioctl, f, 0x5401 /* TCGETS */, (long)t, 0, 0, 0) >= 0 && (t[2] & 0x100f) == 0x1002 /* B115200 */) {
        t[2] = (t[2] & ~0x100fu) | 0x1007;   /* B921600 */
        sys(SYS_ioctl, f, 0x5402 /* TCSETS */, (long)t, 0, 0, 0);
    }
    sys(SYS_close, f, 0, 0, 0, 0, 0);
}
static void dot_daemon(u32 xres, u32 yoff, u32 gyres)
{
    u32 tick = 0;
    u32 bx0 = 24, by0 = yoff + 16;   /* PRESET MODE banner: top left */
    int bshown = 0, gshown = 0;
    grid_build(xres, gyres);
    clk0 = now_s() - (long)uptime_s();
    u32 x, y, i;
    fast_console();
    /* draw the banner once into the badge buffer, keep a copy */
    {
        static const char *const btxt[10] = { "PRESET MODE", "PATROL MODE", "PATTERN MODE", "SET PATTERN #", "RECORDING", "PLAYING", "PLAYING", "SET PATROL", "SCENE MODE", "PROFILES" };
        static const u32 bcol[10] = { C_PURPLE, C_TEAL, C_ORANGE, C_RED, C_RED, C_ORANGE, C_TEAL, C_TEAL, C_BLUE, C_BLUE };
        int k;
        for (k = 0; k < 10; k++) {
            int tw = twidth(F_MED, btxt[k], 1) + 24;
            ob_rbox(banc[k], BW, BH, 0, 0, tw + 16, BH, 12, PLATE);
            ob_rbox(banc[k], BW, BH, 8, 8, tw, 36, 8, bcol[k] | 0xff000000);
            ob_text(banc[k], BW, BH, F_MED, btxt[k], 8 + tw / 2, 35, bcol[k] == C_ORANGE ? 0xff1e1e1e : 0xffffffff);
        }
    }
    (void)xres;
    for (y = 0; y < gyres; y++)   /* grid lines left by an earlier copy of this process (restarted while showing) */
        for (x = 0; x < xres; x++) { volatile u32 *q = (volatile u32 *)(fb + (yoff + y) * pitch + x * 4); if (OURS(*q)) *q = 0; }
    /* lens overlay areas: clear what an earlier copy of this process left there (nothing else draws there) */
    for (y = 190; y < OFY + OFH && y < (int)gyres; y++)
        for (x = (int)xres - 24 - OFW; x < (int)xres - 24; x++) { volatile u32 *q = (volatile u32 *)(fb + (yoff + y) * pitch + x * 4); *q = 0; }
    for (y = 16; y < 16 + OZH; y++)
        for (x = ((int)xres - OZW) / 2; x < ((int)xres + OZW) / 2; x++) { volatile u32 *q = (volatile u32 *)(fb + (yoff + y) * pitch + x * 4); *q = 0; }
    for (y = 566; y < NSY + 56 && y < gyres; y++)   /* also where other versions had it */
        for (x = ((int)xres - OEW) / 2 - 48; x < ((int)xres + OEW) / 2 + 48; x++) { volatile u32 *q = (volatile u32 *)(fb + (yoff + y) * pitch + x * 4); *q = 0; }
    {   /* scene list left by an earlier copy of this process (restarted while showing): clear its area,
         * but only over the live view (a menu screen is solid there and must stay) */
        int sx2, sy2, solid = 0;
        for (sy2 = 0; sy2 < 4; sy2++)
            for (sx2 = 0; sx2 < 5; sx2++) {
                u32 v = *(volatile u32 *)(fb + (yoff + 130 + sy2 * 90) * pitch + (240 + sx2 * 160) * 4);
                if ((v >> 24) >= 0xf0 && v != GRIDC) solid++;
            }
        if (solid < 14)   /* name and corner panels left by an earlier copy */
            for (y = AIY; y < NSY + NSH && y < gyres; y++)
                for (x = 0; x < CPX + CPW && x < xres; x++) { volatile u32 *q = (volatile u32 *)(fb + (yoff + y) * pitch + x * 4); if (*q >> 24) *q = 0; }
        if (solid < 14)
            for (y = 8; y < SPY + SPMAXH && y < gyres; y++)   /* from y 8: the mode label too */
                for (x = 24; x < 24 + SPW && x < xres; x++) { volatile u32 *q = (volatile u32 *)(fb + (yoff + y) * pitch + x * 4); if (*q >> 24) *q = 0; }
    }
    watchdog_start();
    for (;;) {
        /* raw: a menu is on the screen now. leaving: MENU was typed, the screen program needs about 0.5 s to draw it.
         * menu: also for 0.3 s after a menu closed, while the screen program still redraws (else the grid and the
         * lens display come back in pieces). The name pill does not wait: it covers the program's own text. */
        static u32 go_t, closed_t; static int going, wasopen;
        static long tallypid, lightpid, findpid;
        int want, menu = 0, raw, leaving, tal;
        ov_full = tick % 10 == 0;
        raw = menu_open(yoff);
        if (exists(MENU_GO)) {
            sys(SYS_unlink, (long)MENU_GO, 0, 0, 0, 0, 0);
            if (!raw) { going = 1; go_t = now_ms(); }
        }
        if (raw) { going = 0; wasopen = 1; closed_t = now_ms(); }
        if (going && now_ms() - go_t >= 1500) going = 0;          /* no menu came: overlays back */
        if (wasopen && !raw && now_ms() - closed_t >= 300) wasopen = 0;
        leaving = raw || going;
        menu = leaving || wasopen;
        if (exists(GRID) && !menu) {
            int k;
            for (k = 0; k < gn; k++) grid_put(k, xres, yoff, gyres);
            gshown = 1;
        } else if (gshown) {
            int k;
            for (k = 0; k < gn; k++) {
                volatile u32 *q = (volatile u32 *)(fb + (yoff + gys[k]) * pitch + gxs[k] * 4);
                if (*q == GRIDC) *q = 0;   /* back to see-through */
            }
            for (k = 0; k < OFW * OFH; k++) if (ofsaved[k] == GRIDC) ofsaved[k] = 0;   /* nor from under the panels */
            for (k = 0; k < NSW * NSH; k++) if (nsaved[k] == GRIDC) nsaved[k] = 0;
            for (k = 0; k < CPW * CPH; k++) if (cpsaved[k] == GRIDC) cpsaved[k] = 0;
            for (k = 0; k < TGW * BH; k++) if (tgsaved[k] == GRIDC) tgsaved[k] = 0;
            gshown = 0;
        }
        {
            int run_kind, tag_kind, tag_no, run_here = run_look(&run_kind, &tag_kind, &tag_no, tick);
            int bk = exists(PAT_REC) ? 5 : exists(PAT_ARM) ? 4 : exists(PATROL_SET) ? 8 :
                     run_here ? (run_kind == 1 ? 7 : 6) :
                     exists(PAT_PLAY) && !exists(SLOWRUN) ? (exists(PAT_PLAYT) ? 7 : 6) :
                     exists(mode_files[3]) ? 9 : exists(mode_files[0]) ? 1 : exists(mode_files[1]) ? 2 : exists(mode_files[2]) ? 3 : 0;
            if (exists(PROF_MODE)) bk = 10;
            if (menu) bk = 0;   /* no mode banner over a menu screen */
            if (bshown && bshown != bk) {   /* mode ended or switched: take the old banner away */
                const u32 *bc = banc[bshown - 1];
                for (y = 0; y < BH; y++)
                    for (x = 0; x < BW; x++) {
                        volatile u32 *q = (volatile u32 *)(fb + (by0 + y) * pitch + (bx0 + x) * 4);
                        i = y * BW + x;
                        if (bc[i] && *q == bc[i]) *q = bsaved[i];
                    }
                bshown = 0;
            }
            if (bk && (bshown != bk || ov_full || fb_differs(banc[bk - 1], BW, BH, (int)bx0, (int)by0))) {
                const u32 *bc = banc[bk - 1];
                for (y = 0; y < BH; y++)
                    for (x = 0; x < BW; x++) {
                        volatile u32 *q = (volatile u32 *)(fb + (by0 + y) * pitch + (bx0 + x) * 4);
                        i = y * BW + x;
                        if (bc[i] && *q != bc[i]) { bsaved[i] = *q; *q = bc[i]; }
                    }
            }
            if (bk) bshown = bk;
            run_tag(menu || exists(mode_files[3]) || exists(PROF_MODE) || exists(PROF_MSG) ? 0 : tag_kind, tag_no,
                    bx0, by0 + (bk ? BH + 8 : 0), ov_full);
        }
        {   /* live on the vision mixer? red frame, and the flag for the button hook */
            static int flag = -1; char sip[17]; int l;
            static u32 okt; u32 nw = now_ms();
            tal = cur_ip(sip) ? tally_of(sip) : 0;
            if (tal || !okt || !exists(SWCONF)) okt = nw;
            else if (nw - okt >= 10000) tal = 'M';   /* a mixer is set up, but silent for a while (it also needs a moment after a start) */
            l = tal == 'L' && !exists(LIVEOFF);
            live_now = l;
            if (l != flag) {
                if (l) { long f = sys(SYS_open, (long)LIVEF, 01 | 0100, 0644, 0, 0, 0); if (f >= 0) sys(SYS_close, f, 0, 0, 0, 0, 0); }
                else sys(SYS_unlink, (long)LIVEF, 0, 0, 0, 0, 0);
                if (flag >= 0 || l) js_nudge = 4;   /* a stick held still sends nothing */
                flag = l;
            }
            {   /* does CALL HOME need the noted position? then the hook hands the key to ptzosd */
                static int hf = -1; static u32 ht; char hk[128]; int h;
                if (hf < 0 || nw - ht >= 500) {
                    ht = nw; h = prepos_go(HOMEP, hk) == 2;
                    if (h != hf) {
                        if (h) wr_text(HOMEF, "1", 0, 0); else sys(SYS_unlink, (long)HOMEF, 0, 0, 0, 0, 0);
                        hf = h;
                    }
                }
            }
            frame_tick(xres, gyres, yoff, tal == 'L' && !menu, ov_full, gshown);
            {   /* hidden while the tall scene / profile list is there */
                static char aw[64]; static int a;
                if (tick % 2 == 0 || menu) a = air_want(tal ? sip : "", aw, sizeof(aw));
                air_tick(yoff, a && !menu && !exists(mode_files[3]) && !exists(PROF_MODE) && !exists(PROF_MSG), aw, ov_full);
            }
        }
        {   /* the panel top left: profile list (hold MENU) or its messages, else the scene list in scene mode */
            static int spshown, sprend, splen, spkind; static u32 profat; static char spcache[1600], sptmp[1600];
            u32 sx = 24, sy = yoff + SPY;
            int want, re = 0, kind = 0, n = -1;
            if (raw) { if (exists(PROF_MODE)) sys(SYS_unlink, (long)PROF_MODE, 0, 0, 0, 0, 0); }   /* a menu is open: its keys are the menu's */
            else if ((n = rd_text(PROF_MODE, sptmp, sizeof(sptmp))) > 0) kind = 2;
            else if ((n = rd_text(PROF_MSG, sptmp, sizeof(sptmp))) > 0) kind = 3;
            else if (exists(mode_files[3])) {
                kind = 1; n = -1;
                if (!sprend || spkind != 1 || tick % 20 == 5) { n = rd_text(SCENES, sptmp, sizeof(sptmp)); if (n < 0) n = 0; }   /* edited on the web page meanwhile? */
            }
            want = kind != 0;
            if (want && n >= 0) {
                if (!sprend || kind != spkind || n != splen) re = 1;
                else for (i = 0; i < (u32)n; i++) if (sptmp[i] != spcache[i]) { re = 1; break; }
                if (re) { for (i = 0; i <= (u32)n; i++) spcache[i] = sptmp[i]; splen = n; profat = uptime_s(); }
            }
            /* a list nobody uses, or a message whose process died, does not stay for ever */
            if (kind == 2 && !re && !exists(PROF_HOLD) && uptime_s() - profat > 30) sys(SYS_unlink, (long)PROF_MODE, 0, 0, 0, 0, 0);
            if (kind == 3 && !re && uptime_s() - profat > 90) sys(SYS_unlink, (long)PROF_MSG, 0, 0, 0, 0, 0);
            if (spshown && (!want || re)) {   /* take it away (or the old size) */
                for (y = 0; y < (u32)sph; y++)
                    for (x = 0; x < SPW; x++) {
                        volatile u32 *q = (volatile u32 *)(fb + (sy + y) * pitch + (sx + x) * 4);
                        i = y * SPW + x;
                        if (spbuf[i] && *q == spbuf[i]) *q = spsaved[i];
                    }
                spshown = 0;
            }
            if (!want) sprend = 0;
            if (re) { if (kind == 1) sp_render(spcache, splen); else pp_render(spcache, kind == 3); sprend = 1; spkind = kind; }
            if (want && sprend && (!spshown || ov_full || fb_differs(spbuf, SPW, sph, (int)sx, (int)sy))) {
                for (y = 0; y < (u32)sph; y++)
                    for (x = 0; x < SPW; x++) {
                        volatile u32 *q = (volatile u32 *)(fb + (sy + y) * pitch + (sx + x) * 4);
                        i = y * SPW + x;
                        if (spbuf[i] && *q != spbuf[i]) { spsaved[i] = *q; *q = spbuf[i]; }
                    }
                spshown = 1;
            }
        }
        {   /* lens status: every 0.2 s while a lens key is held or the lens just moved, else every 1 s;
             * at once when another camera is chosen, then every 0.3 s until it answers */
            static u32 last_poll; static char pip[16];
            u32 now = now_ms(); char nip[16]; int sw = 0;
            if (cur_ip(nip) && !streq(nip, pip)) { for (i = 0; nip[i]; i++) pip[i] = nip[i]; pip[i] = 0; sw = 1; }
            if (sw || now - last_poll >= (lens_fast(tick) ? 180u : lens_waiting ? 300u : 1000u)) {
                last_poll = now;
                if (!exists("/tmp/ptzlens.test") /* tests only: made-up readings */ && sys(SYS_fork, 0, 0, 0, 0, 0, 0) == 0) sys(SYS_exit, lens_poll(), 0, 0, 0, 0, 0);
            }
        }
        if (++tick % 20 == 0) {   /* about every 2 s */
            watchdog_tick();
            if (exists(SWCONF) && (!tallypid || sys(SYS_kill, tallypid, 0, 0, 0, 0, 0) < 0)) {
                tallypid = sys(SYS_fork, 0, 0, 0, 0, 0, 0);
                if (tallypid == 0) sys(SYS_exit, tally_run(TALLYF, 0), 0, 0, 0, 0, 0);
            }
            if (exists(SWCONF) && !exists(LIGHTOFF) && (!lightpid || sys(SYS_kill, lightpid, 0, 0, 0, 0, 0) < 0)) {
                lightpid = sys(SYS_fork, 0, 0, 0, 0, 0, 0);
                if (lightpid == 0) sys(SYS_exit, light_run(), 0, 0, 0, 0, 0);
            }
            if (!exists("/mnt/mtd/oem/etc/ptzfind.off") && (!findpid || sys(SYS_kill, findpid, 0, 0, 0, 0, 0) < 0)) {
                findpid = sys(SYS_fork, 0, 0, 0, 0, 0, 0);
                if (findpid == 0) sys(SYS_exit, find_run(0), 0, 0, 0, 0, 0);
            }
            {   /* the controller has no clock battery: set the time from the internet (UTC), first 30 s after
                 * start, then every 5 min until it works, then every 6 h. Children are reaped by watchdog_tick. */
                static u32 ntp_next = 300;
                if (tick >= ntp_next) {
                    char *na[7], *ne[2];
                    ntp_next = tick + (now_s() < 1600000000L ? 3000 : 216000);
                    na[0] = (char *)"ntpd"; na[1] = (char *)"-n"; na[2] = (char *)"-q"; na[3] = (char *)"-p"; na[4] = (char *)"pool.ntp.org";
                    na[5] = 0;
                    ne[0] = (char *)"PATH=/bin:/sbin:/usr/bin:/usr/sbin"; ne[1] = 0;
                    if (sys(SYS_fork, 0, 0, 0, 0, 0, 0) == 0) {
                        long nul = sys(SYS_open, (long)"/dev/null", 2, 0, 0, 0, 0);
                        if (nul >= 0) { sys(SYS_dup2, nul, 1, 0, 0, 0, 0); sys(SYS_dup2, nul, 2, 0, 0, 0, 0); }
                        sys(SYS_execve, (long)"/usr/sbin/ntpd", (long)na, (long)ne, 0, 0, 0);
                        sys(SYS_exit, 127, 0, 0, 0, 0, 0);
                    }
                }
            }
            if (sys(SYS_fork, 0, 0, 0, 0, 0, 0) == 0) sys(SYS_exit, track_poll(), 0, 0, 0, 0, 0);   /* reaped by watchdog_tick */
        }
        {   /* tracking label: only the camera's own fresh answer counts (not a previous camera's state) */
            char sip[16];
            want = !menu && cur_ip(sip) && fresh(sip, 6) && selected_is_on();
        }
        {   /* tracking panel (key re-read every 0.5 s; redrawn only when it changes) */
            static char tkey[TRK_MAX * 3 + 2], nkey[TRK_MAX * 3 + 2];
            static int tkshown, tkhave, tkfirst = 1, tkon;
            static u32 tklast;
            u32 tx = xres - 24 - TKW, ty = yoff + 16;
            int tw;
            if (tkfirst && !menu)   /* a pill left by an overlay that was stopped: clear it (also the older, wider pair of pills: from x 848) */
                for (y = 0; y < 60; y++)
                    for (x = 0; x < 408; x++) {
                        volatile u32 *q = (volatile u32 *)(fb + (yoff + 8 + y) * pitch + (xres - 432 + x) * 4);
                        if (*q && *q != GRIDC) *q = 0;
                    }
            if (tkfirst || tick - tklast >= 5 || tkon != want) {
                tkfirst = 0; tklast = tick; tkon = want;
                trk_key(nkey);
                if (want) { for (i = 0; nkey[i]; i++) { } nkey[i++] = 'T'; nkey[i] = 0; }
                if (!streq(nkey, tkey)) {
                    if (tkshown && nkey[0]) {
                        static u32 tkold[TKW * TKH];
                        for (i = 0; i < TKW * TKH; i++) tkold[i] = tkbuf[i];
                        trk_render(nkey); swap_show(tkold, tkbuf, tksaved, TKW, TKH, (int)tx, (int)ty);
                    } else if (tkshown) {   /* no panel any more */
                        for (y = 0; y < TKH; y++)
                            for (x = 0; x < TKW; x++) {
                                volatile u32 *q = (volatile u32 *)(fb + (ty + y) * pitch + (tx + x) * 4);
                                i = y * TKW + x;
                                if (tkbuf[i] && *q == tkbuf[i]) *q = tksaved[i];
                            }
                        tkshown = 0;
                    }
                    for (i = 0; nkey[i]; i++) tkey[i] = nkey[i];
                    tkey[i] = 0;
                    tkhave = tkey[0] != 0;
                    if (tkhave && !tkshown) trk_render(tkey);
                }
            }
            tw = tkhave && !menu;
            if (tw && (!tkshown || ov_full || fb_differs(tkbuf, TKW, TKH, (int)tx, (int)ty))) {
                for (y = 0; y < TKH; y++)
                    for (x = 0; x < TKW; x++) {
                        volatile u32 *q = (volatile u32 *)(fb + (ty + y) * pitch + (tx + x) * 4);
                        i = y * TKW + x;
                        if (tkbuf[i] && *q != tkbuf[i]) { tksaved[i] = *q; *q = tkbuf[i]; }
                    }
                tkshown = 1;
            } else if (!tw && tkshown) {
                for (y = 0; y < TKH; y++)
                    for (x = 0; x < TKW; x++) {
                        volatile u32 *q = (volatile u32 *)(fb + (ty + y) * pitch + (tx + x) * 4);
                        i = y * TKW + x;
                        if (tkbuf[i] && *q == tkbuf[i]) *q = tksaved[i];
                    }
                tkshown = 0;
            }
        }
        {   /* camera name pill (bottom left): name / IP + Connecting / No connection */
            static char cur[100], lastip[16]; static int nshown; static long swt;
            char ip[16], nm[32], txt[100];
            u32 bg = 0xe81c2430, fg = 0xffffffff;
            static int camno;
            int have = name_want(ip, nm, sizeof(nm)), k, j;
            if (leaving) have = 0;
            if (tick % 10 == 7 && have && exists("/tmp/ptzfind.sel") && !exists(PAT_REC) && !exists(PAT_ARM) && !exists(PATROL_SET) && !exists(PAT_PLAY)) {
                char fs[8]; int fnr;   /* cameras got new addresses (find_run): show the chosen one again */
                rd_text("/tmp/ptzfind.sel", fs, sizeof(fs)); sys(SYS_unlink, (long)"/tmp/ptzfind.sel", 0, 0, 0, 0, 0);
                fnr = (int)parse_u(fs, 3);
                if (fnr && sys(SYS_fork, 0, 0, 0, 0, 0, 0) == 0) sys(SYS_exit, select_camera(fnr), 0, 0, 0, 0, 0);
            }
            if (tick % 10 == 3)
                vid_tick(have ? ip : "", have ? camno : 0, have && streq(ip, lastip) && fresh(ip, 6) &&
                         !exists(PAT_REC) && !exists(PAT_ARM) && !exists(PATROL_SET) && !exists(PAT_PLAY));
            txt[0] = 0;
            if (have) {
                if (!streq(ip, lastip)) {          /* new camera (or start-up): ask it right away */
                    for (k = 0; ip[k]; k++) lastip[k] = ip[k]; lastip[k] = 0;
                    swt = (long)uptime_s();
                    camno = cam_number(ip);
                    if (sys(SYS_fork, 0, 0, 0, 0, 0, 0) == 0) sys(SYS_exit, track_poll(), 0, 0, 0, 0, 0);
                } else if (tick % 20 == 10) camno = cam_number(ip);   /* camera list edited on the web page */
                txt[0] = (char)('0' + camno);
                k = 1;
#ifdef TEST_NOCON
                swt = 0;
                if (0) {
#else
                if (fresh(ip, 6)) {
#endif
                    const char *n = nm[0] ? nm : ip, *t = "  -  Reconnecting";
                    for (j = 0; n[j]; j++) txt[k++] = n[j];
                    if (vid_shown) { for (j = 0; t[j] && k < (int)sizeof(txt) - 4; j++) txt[k++] = t[j]; fg = 0xffc8ced8; }
                }
                else {
                    int connecting = (long)uptime_s() - swt < 6;
                    const char *n = nm[0] ? nm : ip, *t = connecting ? "  -  Connecting" : "  -  No connection";
                    for (j = 0; n[j]; j++) txt[k++] = n[j];
                    for (j = 0; t[j]; j++) txt[k++] = t[j];
                    if (!connecting && nm[0]) { txt[k++] = ' '; txt[k++] = ' '; for (j = 0; ip[j]; j++) txt[k++] = ip[j]; }   /* the address helps to find the fault */
                    if (connecting) fg = 0xffc8ced8; else bg = C_RED;
                }
                txt[k] = 0;
                txt[k + 1] = (char)(bg == C_RED ? 'r' : fg != 0xffffffff ? 'g' : 'n');   /* style, part of the cache key */
                txt[k + 2] = (char)(tal && txt[k + 1] == 'n' ? tal : '-');   /* tally tag */
                txt[k + 3] = 0;
            }
            if (nshown && have && (!streq(txt, cur) || txt[slen(txt) + 1] != cur[slen(cur) + 1] || txt[slen(txt) + 2] != cur[slen(cur) + 2])) {
                static u32 nold[NSW * NSH];   /* other text or tag */
                for (i = 0; i < NSW * NSH; i++) nold[i] = nbuf[i];
                for (k = 0; k < (int)sizeof(cur); k++) cur[k] = txt[k];
                name_tag = cur[slen(cur) + 2] == '-' ? 0 : cur[slen(cur) + 2]; name_render(cur, bg == C_RED);
                swap_show(nold, nbuf, nsaved, NSW, NSH, 0, (int)(yoff + NSY));
            }
            if (nshown && (!have || !streq(txt, cur) || txt[slen(txt) + 1] != cur[slen(cur) + 1] || txt[slen(txt) + 2] != cur[slen(cur) + 2])) {
                for (y = 0; y < NSH; y++)
                    for (x = 0; x < NSW; x++) {
                        volatile u32 *q = (volatile u32 *)(fb + (yoff + NSY + y) * pitch + x * 4);
                        i = y * NSW + x;
                        if (nbuf[i] && *q == nbuf[i]) *q = nsaved[i];
                    }
                nshown = 0; pill_up = 0;
            }
            if (have) {
                int full = !nshown || ov_full || fb_differs(nbuf, NSW, NSH, 0, (int)(yoff + NSY));
                if (!full) {   /* sample the text band too: did the screen program write its status line again? */
                    for (y = TBY0; y < TBY1 && !full; y += 3)
                        for (x = (u32)(y % 3); x < TBX; x += 3) {
                            u32 v = *(volatile u32 *)(fb + (yoff + NSY + y) * pitch + x * 4);
                            if ((x < NSW && nbuf[y * NSW + x]) || cp_at(x, y)) continue;
                            if ((v >> 24) && !OURS(v)) { full = 1; break; }
                        }
                }
                if (!nshown) { for (k = 0; k < (int)sizeof(cur); k++) cur[k] = txt[k]; name_tag = cur[slen(cur) + 2] == '-' ? 0 : cur[slen(cur) + 2]; name_render(cur, bg == C_RED); }
                if (full) pill_fix(yoff);   /* pill back, screen program's own text on that line hidden (kept) */
                nshown = 1; pill_up = 1;
            } else if (nshown == 0 && !going) {   /* going: keep the program's old text hidden until the menu covers it */
                for (y = TBY0; y < TBY1; y++)
                    for (x = 0; x < TBX; x++) {
                        u32 *sv = &tbsave[(y - TBY0) * TBX + x];
                        volatile u32 *q = (volatile u32 *)(fb + (yoff + NSY + y) * pitch + x * 4);
                        if (*sv) { if (*q == 0 && !cp_at(x, y)) *q = *sv; *sv = 0; }
                    }
            }
        }
        lens_overlay(xres, yoff, menu, gshown, tick, 0);
        {   /* banner and dot react within 0.1 s; the name pill is guarded every 20 ms in between */
            int w;
            int m0 = mode_bits();
            for (w = 0; w < 5; w++) {
                msleep(20);
                if (exists(MENU_GO) || mode_bits() != m0) break;
                pill_guard(yoff); prof_bar(yoff); corner_tick(yoff, menu); zoom_slow_tick();
                if (!menu && lens_gliding) lens_overlay(xres, yoff, 0, gshown, tick, 1);
            }
        }
    }
}

/* ---- controller program's settings socket (/tmp/Server.sock, as the touchscreen uses it) ----
 * request: 84-byte header (u32 cmd, u32 total length, rest 0) + body; reply: 84-byte header + body. */
static long srv_timeout = 3;   /* (declared earlier for select_camera) */
static int srv_call(u32 cmd, const unsigned char *body, int blen, unsigned char *reply, int rmax)
{
    unsigned char req[84 + 256];
    struct { unsigned short fam; char path[108]; } sa;
    long tv[2]; tv[0] = srv_timeout; tv[1] = 0;
    int fd, i, got = 0;
    const char *sp = "/tmp/Server.sock";
    if (blen < 0 || blen > 256) return -1;
    for (i = 0; i < 84 + blen; i++) req[i] = 0;
    ((u32 *)req)[0] = cmd; ((u32 *)req)[1] = 84 + blen;
    for (i = 0; i < blen; i++) req[84 + i] = body[i];
    fd = sys(SYS_socket, 1 /* AF_UNIX */, 1 /* SOCK_STREAM */, 0, 0, 0, 0);
    if (fd < 0) return -2;
    for (i = 0; i < 108; i++) sa.path[i] = 0;
    for (i = 0; sp[i]; i++) sa.path[i] = sp[i];
    sa.fam = 1;
    sys(SYS_setsockopt, fd, 1 /* SOL_SOCKET */, 20 /* SO_RCVTIMEO */, (long)tv, sizeof(tv), 0);
    if (sys(SYS_connect, fd, (long)&sa, sizeof(sa), 0, 0, 0) < 0) { sys(SYS_close, fd, 0, 0, 0, 0, 0); return -3; }
    if (sys(SYS_write, fd, (long)req, 84 + blen, 0, 0, 0) != 84 + blen) { sys(SYS_close, fd, 0, 0, 0, 0, 0); return -4; }
    while (got < rmax) {
        long n = sys(SYS_read, fd, (long)(reply + got), rmax - got, 0, 0, 0);
        if (n <= 0) break;
        got += n;
        if (got >= 8 && got >= (int)((u32 *)reply)[1] && ((u32 *)reply)[1] >= 84) break;
    }
    sys(SYS_close, fd, 0, 0, 0, 0, 0);
    return got;
}

static void out_hex(const unsigned char *b, int n)
{
    const char hx[] = "0123456789abcdef";
    char line[4];
    int i;
    for (i = 0; i < n; i++) {
        line[0] = hx[b[i] >> 4]; line[1] = hx[b[i] & 15]; line[2] = ((i & 15) == 15 || i == n - 1) ? '\n' : ' '; line[3] = 0;
        out(line);
    }
}

/* strict dotted quad -> value; -1 if invalid */
static long long ipv4(const char *s)
{
    u32 v = 0, part = 0; int dots = 0, digits = 0, i;
    for (i = 0; ; i++) {
        char c = s[i];
        if (c >= '0' && c <= '9') { if (digits == 3 || (digits == 1 && part == 0)) return -1; part = part * 10 + (u32)(c - '0'); digits++; if (part > 255) return -1; }
        else if (c == '.' || c == 0) {
            if (!digits) return -1;
            v = (v << 8) | part; part = 0; digits = 0;
            if (c == 0) break;
            if (++dots > 3) return -1;
        } else return -1;
    }
    return dots == 3 ? (long long)v : -1;
}
static void json_s(const char *k, const char *v, int n, int comma)
{
    int i;
    out("\""); out(k); out("\":\"");
    for (i = 0; i < n && v[i]; i++) { char c[2]; c[0] = (v[i] == '"' || v[i] == '\\' || (unsigned char)v[i] < 32) ? '?' : v[i]; c[1] = 0; out(c); }
    out(comma ? "\"," : "\"");
}
#define SYSB 48     /* system body: u32 language, u32 sound, u32 x, u32 y, char version[32] */
#define NETB 148    /* network body: u32 type, char ip[16], mask[32], gw[32], dns[32], mac[32] */
static int srv_get(u32 cmd, unsigned char *body, int blen)
{
    unsigned char rep[84 + 256];
    int n = srv_call(cmd, 0, 0, rep, sizeof(rep)), i;
    if (n < 84 + blen || ((u32 *)rep)[3] != 1) return -1;
    for (i = 0; i < blen; i++) body[i] = rep[84 + i];
    return 0;
}
static int srv_set(u32 cmd, const unsigned char *body, int blen)
{
    unsigned char rep[84 + 256];
    int n = srv_call(cmd, body, blen, rep, sizeof(rep));
    return (n >= 84 && ((u32 *)rep)[3] == 1) ? 0 : -1;
}
/* settings: JSON of the touchscreen's System and Network pages */
static int settings_json(void)
{
    unsigned char sb[SYSB], nb[NETB];
    if (srv_get(6, sb, SYSB) || srv_get(8, nb, NETB)) { json_err("controller program did not answer"); return 1; }
    out("{\"ok\":true,");
    outn_json("language", ((u32 *)sb)[0]); outn_json("sound", ((u32 *)sb)[1]);
    json_s("version", (char *)sb + 16, 32, 1);
    out("\"net\":{"); outn_json("type", ((u32 *)nb)[0]);
    json_s("ip", (char *)nb + 4, 16, 1); json_s("mask", (char *)nb + 20, 32, 1); json_s("gateway", (char *)nb + 52, 32, 1);
    json_s("dns", (char *)nb + 84, 32, 1); json_s("mac", (char *)nb + 116, 32, 0);
    out("}}");
    return 0;
}
static void put_str(unsigned char *d, int max, const char *v) { int i; for (i = 0; i < max; i++) d[i] = 0; for (i = 0; i < max - 1 && v[i]; i++) d[i] = (unsigned char)v[i]; }
/* search: ask the controller program to look for ONVIF cameras (as the touchscreen's Auto Search does).
 * Reply records are 280 bytes: u32 ?, char addr[16], u32 port, char name[256]. JSON list out. */
static int search_json(void)
{
    static unsigned char rep[84 + 280 * 100];
    int n, cnt, i, k, haveList, first = 1;
    srv_timeout = 25;
    n = srv_call(4, 0, 0, rep, sizeof(rep));
    if (n < 84 || ((u32 *)rep)[3] != 1) { json_err("controller program did not answer"); return 1; }
    haveList = cam_open() == 0;
    cnt = 0; { int left = n - 84; while (left >= 280) { left -= 280; cnt++; } }
    out("{\"ok\":true,\"found\":[");
    for (i = 0; i < cnt; i++) {
        unsigned char *r = rep + 84 + i * 280;
        char addr[17]; int known = 0, al;
        for (k = 0; k < 16 && r[4 + k]; k++) addr[k] = (char)r[4 + k];
        addr[k] = 0; al = k;
        if (!al) continue;
        if (haveList) for (k = 0; k < cdb.n; k++) if (streq(cdb.c[k].ip, addr)) { known = (int)cdb.c[k].id; break; }
        if (!first) out(",");
        first = 0;
        out("{"); json_s("ip", addr, 16, 1);
        outn_json("port", r[20] | (r[21] << 8) | (r[22] << 16) | ((u32)r[23] << 24));
        outn_json("known", (u32)known);
        out("\"valid\":"); out(ipv4(addr) >= 0 ? "true," : "false,");
        json_s("name", (char *)r + 24, 255, 0);
        out("}");
    }
    out("]}");
    return 0;
}
/* ---- cameras that come back with another address (another router, a new DHCP lease) ----
 * find_run (a child of the banner process) asks every camera in the list for its name. Who is who is kept in FINDF, one line
 * per camera: "<id> <ip> <mac or -> <name>". A camera that is silent, or whose address now belongs to another device, is
 * looked for on the controller's own network, and at the addresses the vision mixer names. It is known again by its MAC
 * address, or by its name when only one camera has that name. A router can answer for other devices with its own MAC
 * address, so a MAC address that shows up at two addresses counts as unknown. Then the camera list and everything stored
 * under the old address follow. Off: FINDOFF. */
#ifndef FIND_ETC
#define FIND_ETC "/mnt/mtd/oem/etc/"
#endif
#define FINDF    FIND_ETC "ptzfind"
#define FINDOFF  FIND_ETC "ptzfind.off"
#define FINDJ    FIND_ETC "ptzfind.move"   /* "<old> <new>" while files are being renamed: a power cut then resumes */
#define FIND_OLD FIND_ETC "ptzpat-old/"    /* files of some earlier camera that were in the way */
#ifndef FINDSEL
#define FINDSEL  "/tmp/ptzfind.sel"        /* camera number the overlay should select again (when no menu is open) */
#endif
#define FIND_MAX 9
#define CAND_MAX 24
struct fcam { u32 id; char ip[16], mac[18], nm[32]; int bad, tries; };   /* bad: looks without an answer, tries: searches */
struct fcand { char ip[16], mac[18], nm[32]; };
static struct fcam fc[FIND_MAX];
static struct fcand cand[CAND_MAX];
static int fcn, candn;
static void scopy(char *d, const char *s, int max) { int i; for (i = 0; i < max - 1 && s[i]; i++) d[i] = s[i]; d[i] = 0; }
static int sjoin(char *d, int k, const char *s, int max) { while (*s && k < max - 1) d[k++] = *s++; d[k] = 0; return k; }
static int known_mac(const char *m) { return m[0] && m[0] != '-'; }
/* the controller's own address and mask now (0 = none yet) */
static u32 net_own(u32 *mask)
{
    static const u32 rq[2] = { 0x891b /* SIOCGIFNETMASK */, 0x8915 /* SIOCGIFADDR */ };
    unsigned char r[32]; u32 v = 0; int i, j; long fd = sys(SYS_socket, 2, 2, 0, 0, 0, 0);
    if (fd < 0) return 0;
    for (j = 0; j < 2; j++) {
        for (i = 0; i < 32; i++) r[i] = 0;
        r[0] = 'e'; r[1] = 't'; r[2] = 'h'; r[3] = '0'; r[16] = 2;
        v = sys(SYS_ioctl, fd, rq[j], (long)r, 0, 0, 0) < 0 ? 0 : be32(r + 20);
        if (!j && mask) *mask = v;
    }
    sys(SYS_close, fd, 0, 0, 0, 0, 0);
    return v;
}
#ifndef ARPF
#define ARPF "/proc/net/arp"
#endif
/* MAC address of a neighbour from the kernel's table; "-" = unknown, or shared by several addresses (a router) */
static void arp_mac(const char *ip, char *mac)
{
    static char b[16384]; char m[18]; int n = 0, i, k, same = 0, pass; long r;
    long f = sys(SYS_open, (long)ARPF, 0, 0, 0, 0, 0);
    mac[0] = '-'; mac[1] = 0; m[0] = 0;
    if (f < 0) return;
    while (n < (int)sizeof(b) - 1 && (r = sys(SYS_read, f, (long)b + n, sizeof(b) - 1 - n, 0, 0, 0)) > 0) n += (int)r;
    sys(SYS_close, f, 0, 0, 0, 0, 0);
    b[n] = 0;
    for (pass = 0; pass < 2; pass++)
        for (i = 0; b[i]; ) {
            char w[4][20]; int c;   /* address, type, flags, MAC */
            for (c = 0; c < 4; c++) {
                while (b[i] == ' ') i++;
                for (k = 0; b[i] && b[i] != ' ' && b[i] != '\n'; i++) if (k < 19) w[c][k++] = b[i];
                w[c][k] = 0;
            }
            while (b[i] && b[i] != '\n') i++;
            if (b[i]) i++;
            if (slen(w[3]) != 17 || w[3][2] != ':' || streq(w[2], "0x0") || streq(w[3], "00:00:00:00:00:00")) continue;
            if (!pass) { if (streq(w[0], ip)) scopy(m, w[3], 18); }
            else if (m[0] && streq(w[3], m)) same++;
        }
    if (same == 1) scopy(mac, m, 18);
}
static void cand_add(const char *ip)
{
    struct fcand *c = &cand[candn]; int i;
    if (candn >= CAND_MAX) return;
    for (i = 0; i < candn; i++) if (streq(cand[i].ip, ip)) return;
    if (name_read(ip, c->nm, sizeof(c->nm)) <= 0) return;   /* only these cameras answer it */
    scopy(c->ip, ip, 16); candn++;
}
/* every host of a /24 network that accepts a connection on `port` (about 3 s) */
static int net_sweep(u32 base, u32 port, u32 self, u32 *hit, int max)
{
    struct { int fd; short ev, rev; } pf[32];
    u32 h; int i, n, got = 0;
    base &= 0xffffff00;
#ifdef FIND_FAKE
    for (h = 1; h < 255; h++) { char p[24] = "net/"; ip_text(base + h, p + 4); if (exists(p) && got < max) hit[got++] = base + h; }
    return got;
#endif
    for (h = 1; h < 255; h += 32) {
        u32 t0 = now_ms(); int left = 0;
        for (n = 0; n < 32 && h + (u32)n < 255; n++) {
            struct sa4 sa;
            pf[n].fd = -1; pf[n].ev = 4 /* POLLOUT */; pf[n].rev = 0;
            if (base + h + (u32)n == self) continue;
            pf[n].fd = (int)sys(SYS_socket, 2, 1 | 04000 /* NONBLOCK */, 0, 0, 0, 0);
            sw_addr(&sa, base + h + (u32)n);
            sa.port = (unsigned short)(((port & 255) << 8) | (port >> 8));
            if (pf[n].fd >= 0) { sys(SYS_connect, pf[n].fd, (long)&sa, sizeof(sa), 0, 0, 0); left++; }
        }
        while (left && now_ms() - t0 < 400) {
            if (sys(SYS_poll, (long)pf, n, 60, 0, 0, 0) <= 0) continue;
            for (i = 0; i < n; i++) {
                if (pf[i].fd < 0 || !pf[i].rev) continue;
                if (pf[i].rev == 4 && got < max) hit[got++] = base + h + (u32)i;
                sys(SYS_close, pf[i].fd, 0, 0, 0, 0, 0); pf[i].fd = -1; left--;
            }
        }
        for (i = 0; i < n; i++) if (pf[i].fd >= 0) sys(SYS_close, pf[i].fd, 0, 0, 0, 0, 0);
    }
    return got;
}
static void find_scan(void)
{
    static u32 hit[64]; char ip[20], b[400]; u32 mask = 0, own = net_own(&mask), net; int n, i, k, nets;
    candn = 0;
    if (own) for (net = own & mask & 0xffffff00, nets = 0; nets < 4 && ((net ^ own) & mask & 0xffffff00) == 0; nets++, net += 256) {
        n = net_sweep(net, FIND_PORT, own, hit, 64);
        for (i = 0; i < n; i++) { ip_text(hit[i], ip); cand_add(ip); }
    }
    if (rd_text(TALLYF, b, sizeof(b)) > 0)   /* NDI addresses the mixer knows, when they are on another network */
        for (i = 0; b[i]; ) {
            long long a;
            for (k = 0; b[i] && b[i] != ' ' && b[i] != '\n'; i++) if (k < 19) ip[k++] = b[i];
            ip[k] = 0;
            while (b[i] && b[i] != '\n') i++;
            if (b[i]) i++;
            if ((a = ipv4(ip)) >= 0 && (!own || (((u32)a ^ own) & mask))) cand_add(ip);
        }
    for (i = 0; i < candn; i++) arp_mac(cand[i].ip, cand[i].mac);   /* now that the whole table is filled */
}
/* which candidate is camera i? -1 = none, or not certain */
static int find_match(int i)
{
    int c, j, hit = -1, n = 0;
    if (known_mac(fc[i].mac)) {
        for (c = 0; c < candn; c++) if (streq(cand[c].mac, fc[i].mac)) { hit = c; n++; }
        if (n == 1) return hit;
    }
    if (!fc[i].nm[0]) return -1;
    for (j = 0; j < fcn; j++) if (j != i && streq(fc[j].nm, fc[i].nm)) return -1;
    for (n = 0, c = 0; c < candn; c++) if (streq(cand[c].nm, fc[i].nm)) { hit = c; n++; }
    if (n != 1) return -1;
    if (known_mac(fc[i].mac) && known_mac(cand[hit].mac)) return -1;   /* same name, but surely another device */
    for (j = 0; j < fcn; j++) if (j != i && known_mac(fc[j].mac) && streq(fc[j].mac, cand[hit].mac)) return -1;
    return hit;
}
static void find_save(void)
{
    static char b[FIND_MAX * 84], o[FIND_MAX * 84]; int i, k = 0; char num[12];
    b[0] = 0;
    for (i = 0; i < fcn; i++) {
        if (!fc[i].nm[0] && !known_mac(fc[i].mac)) continue;
        num[utoa(fc[i].id, num)] = 0;
        k = sjoin(b, k, num, sizeof(b)); k = sjoin(b, k, " ", sizeof(b)); k = sjoin(b, k, fc[i].ip, sizeof(b)); k = sjoin(b, k, " ", sizeof(b));
        k = sjoin(b, k, known_mac(fc[i].mac) ? fc[i].mac : "-", sizeof(b)); k = sjoin(b, k, " ", sizeof(b));
        k = sjoin(b, k, fc[i].nm, sizeof(b)); k = sjoin(b, k, "\n", sizeof(b));
    }
    rd_text(FINDF, o, sizeof(o));
    if (!streq(o, b)) wr_text(FINDF, b, 0, 0);   /* flash: only when something changed */
}
/* next field of a line, up to `sep`, a line end or the end of the text */
static int field(const char *b, int i, char sep, char *d, int max)
{
    int k = 0;
    for (; b[i] && b[i] != sep && b[i] != '\n'; i++) if (k < max - 1) d[k++] = b[i];
    d[k] = 0;
    return b[i] == sep ? i + 1 : i;
}
/* first = at start: what is known from FINDF, else from the location profiles' list. Later: follow edits of the list */
static int find_list(int first)
{
    static char b[2048]; struct fcam o[FIND_MAX]; int on = fcn, i, j;
    if (cam_open_quiet()) return -1;
    for (i = 0; i < on; i++) o[i] = fc[i];
    fcn = 0;
    for (i = 0; i < cdb.n && fcn < FIND_MAX; i++) {
        struct fcam *f = &fc[fcn++];
        memset(f, 0, sizeof(*f));
        f->id = cdb.c[i].id; scopy(f->ip, cdb.c[i].ip, 16);
        for (j = 0; j < on; j++) if (o[j].id == f->id && streq(o[j].ip, f->ip)) *f = o[j];   /* edited by the user: start afresh */
    }
    if (first) {
        int p = 0;
        if (rd_text(FINDF, b, sizeof(b)) > 0) while (b[p]) {
            char id[8], ip[16], mac[18], nm[32];
            p = field(b, p, ' ', id, 8); p = field(b, p, ' ', ip, 16); p = field(b, p, ' ', mac, 18); p = field(b, p, '\n', nm, 32);
            for (i = 0; i < fcn; i++) if (fc[i].id == parse_u(id, 4)) { scopy(fc[i].mac, mac, 18); scopy(fc[i].nm, nm, 32); }
        }
        p = 0;
        if (rd_text(FIND_ETC "ptzprof/cams", b, sizeof(b)) > 0) while (b[p]) {
            char id[8], ip[16], nm[32];
            p = field(b, p, '|', id, 8); p = field(b, p, '|', ip, 16); p = field(b, p, '\n', nm, 32);
            for (i = 0; i < fcn; i++) if (!fc[i].nm[0] && !known_mac(fc[i].mac) && streq(fc[i].ip, ip)) scopy(fc[i].nm, nm, 32);
        }
    }
    return 0;
}
/* address a -> b in a small text file, whole addresses only */
static void text_swap(const char *path, const char *a, const char *b)
{
    static char s[4096], d[8192]; int n = rd_text(path, s, sizeof(s)), i, k = 0, al = slen(a), ch = 0;
    if (n <= 0 || n >= (int)sizeof(s) - 1) return;
    for (i = 0; i < n; ) {
        int j = 0; char p = i ? s[i - 1] : 0, e;
        while (j < al && s[i + j] == a[j]) j++;
        e = j == al ? s[i + al] : 0;
        if (j == al && !(p == '.' || (p >= '0' && p <= '9')) && !(e == '.' || (e >= '0' && e <= '9'))) { k = sjoin(d, k, b, sizeof(d)); i += al; ch = 1; }
        else if (k < (int)sizeof(d) - 1) d[k++] = s[i++]; else return;
    }
    d[k] = 0;
    if (ch) wr_text(path, d, 0, 0);
}
/* rename every "<a>_..." in the recordings folder to "<b>_...", or move them to FIND_OLD (b = 0) */
static void files_rename(const char *a, const char *b)
{
    static char buf[4096]; int again, pass, al = slen(a);
    for (again = 1, pass = 0; again && pass < 20; pass++) {
        long d = sys(SYS_open, (long)FIND_ETC "ptzpat", 0 | 040000 /* O_DIRECTORY */, 0, 0, 0, 0), n, pos;
        if (d < 0) return;
        again = 0;
        while ((n = sys(SYS_getdents64, d, (long)buf, sizeof(buf), 0, 0, 0)) > 0)
            for (pos = 0; pos < n; pos += *(unsigned short *)(buf + pos + 16)) {
                const char *nm = buf + pos + 19; char p[120], q[120]; int i = 0, k;
                while (i < al && nm[i] == a[i]) i++;
                if (i < al || nm[al] != '_') continue;
                k = sjoin(p, 0, FIND_ETC "ptzpat/", 120); sjoin(p, k, nm, 120);
                if (b) { k = sjoin(q, 0, FIND_ETC "ptzpat/", 120); k = sjoin(q, k, b, 120); sjoin(q, k, nm + al, 120); }
                else { k = sjoin(q, 0, FIND_OLD, 120); sjoin(q, k, nm, 120); }
                if (sys(SYS_rename, (long)p, (long)q, 0, 0, 0, 0) == 0) again = 1;
            }
        sys(SYS_close, d, 0, 0, 0, 0, 0);
    }
}
static void align_rename(const char *a, const char *b)
{
    int i;
    for (i = 0; i < 2; i++) {
        char p[80], q[80]; int k = sjoin(p, 0, FIND_ETC "ptzalign/", 80);
        k = sjoin(p, k, a, 80); if (i) sjoin(p, k, ".prev", 80);
        k = sjoin(q, 0, FIND_ETC "ptzalign/", 80); k = sjoin(q, k, b, 80); if (i) sjoin(q, k, ".prev", 80);
        sys(SYS_unlink, (long)q, 0, 0, 0, 0, 0);
        sys(SYS_rename, (long)p, (long)q, 0, 0, 0, 0);
    }
}
static void files_move(const char *a, const char *b)
{
    char j[40], o[40]; int k = sjoin(j, 0, a, 40);
    k = sjoin(j, k, " ", 40); sjoin(j, k, b, 40);
    rd_text(FINDJ, o, sizeof(o));
    if (!streq(o, j)) {   /* not a move cut short by a power loss: what is at the new address belongs to some earlier camera */
        sys(SYS_mkdir, (long)FIND_OLD, 0755, 0, 0, 0, 0);
        files_rename(b, 0);
        wr_text(FINDJ, j, 0, 0);
        sys(36 /* sync */, 0, 0, 0, 0, 0, 0);
    }
    files_rename(a, b);
    align_rename(a, b);
    text_swap(FIND_ETC "ptzpat/scenes.txt", a, b);
    text_swap(FIND_ETC "ptzwired", a, b);
    text_swap(FIND_ETC "ptzprof/cams", a, b);
}
/* the list says fc[i].ip; make it `to`. 0 = done */
static int find_move(int i, const char *to)
{
    char m[110], num[12]; int k, r;
    if (cam_open_quiet() || (k = camdb_find(fc[i].id)) < 0 || !streq(cdb.c[k].ip, fc[i].ip)) return -1;   /* edited meanwhile */
    if (camdb_put(&cdb, fc[i].id, to, cdb.c[k].port, cdb.c[k].user, 0) < 0) return -1;
    files_move(fc[i].ip, to);
    r = cam_tell(2, fc[i].id);          /* the controller program saves its list and connects at once */
    if (r && cam_commit_quiet()) { files_move(to, fc[i].ip); sys(SYS_unlink, (long)FINDJ, 0, 0, 0, 0, 0); return -1; }
    num[utoa(fc[i].id, num)] = 0;
    k = sjoin(m, 0, "camera ", 110); k = sjoin(m, k, num, 110); k = sjoin(m, k, " moved from ", 110); k = sjoin(m, k, fc[i].ip, 110);
    k = sjoin(m, k, " to ", 110); k = sjoin(m, k, to, 110); if (r) sjoin(m, k, " (after a restart)", 110);
    scopy(fc[i].ip, to, 16); fc[i].bad = fc[i].tries = 0;
    find_save();
    sys(SYS_unlink, (long)FINDJ, 0, 0, 0, 0, 0);
    sys(36 /* sync */, 0, 0, 0, 0, 0, 0);
    clog(m); k = slen(m); m[k] = '\n'; m[k + 1] = 0; logres(m);
    return 0;
}
/* tgt[i] = new address of camera i ("" = stays). Cameras can have swapped addresses: one then waits at an address that
 * exists nowhere (192.0.2.x, reserved for documentation). Returns how many cameras were changed. */
static int find_apply(char tgt[FIND_MAX][16])
{
    int guard, i, j, moved = 0;
    for (guard = 0; guard < 3 * FIND_MAX; guard++) {
        int pick = -1, block = -1;
        for (i = 0; i < fcn; i++) {
            if (!tgt[i][0]) continue;
            for (j = 0; j < fcn; j++) if (j != i && streq(fc[j].ip, tgt[i])) break;
            if (j == fcn) { pick = i; break; }
            block = j;
        }
        if (pick >= 0) { if (!find_move(pick, tgt[pick])) moved++; tgt[pick][0] = 0; continue; }
        if (block < 0) break;
        {
            char park[16]; int k = sjoin(park, 0, "192.0.2.", 16); u32 id = fc[block].id;
            if (id > 250) break;
            park[k + utoa(id, park + k)] = 0;
            if (streq(fc[block].ip, park) || find_move(block, park)) break;
            moved++;
        }
    }
    return moved;
}
static int find_busy(void)   /* something runs that a camera change would disturb */
{ return exists(PAT_PLAY) || run_any() || exists(PAT_REC) || exists(PAT_ARM) || exists(PATROL_SET) || exists("/tmp/ptzprof.pid") || exists(MENU_GO); }
/* one look at every camera; returns how many are missing */
static int find_check(void)
{
    int i, j, miss = 0;
    for (i = 0; i < fcn; i++) {
        char nm[32], mac[18]; struct fcam *f = &fc[i]; int mk;
        if (name_read(f->ip, nm, sizeof(nm)) <= 0) { f->bad++; miss++; continue; }
        arp_mac(f->ip, mac);
        mk = known_mac(f->mac) && known_mac(mac);
        if ((f->nm[0] || known_mac(f->mac)) && !streq(nm, f->nm) && !(mk && streq(mac, f->mac))) {
            /* another camera is there. One of ours: never taken for this one. Else, after 12 fruitless searches (3 min; this
             * camera may still be starting): a replacement, or it was given a new name */
            for (j = 0; j < fcn; j++) if (j != i && (streq(fc[j].nm, nm) || (known_mac(mac) && streq(fc[j].mac, mac)))) break;
            if (j < fcn || f->tries < 12) { f->bad++; miss++; continue; }
        }
        f->bad = f->tries = 0;
        scopy(f->nm, nm, 32);
        if (known_mac(mac)) scopy(f->mac, mac, 18);
    }
    return miss;
}
static void find_round(void)   /* search, and move what was found */
{
    static char tgt[FIND_MAX][16]; char sel[17]; u32 selid = 0; int i, j, c, any = 0;
    find_scan();
    for (i = 0; i < fcn; i++) {
        tgt[i][0] = 0;
        if (!fc[i].bad) continue;
        fc[i].tries++;
        c = find_match(i);
        if (c < 0 || streq(cand[c].ip, fc[i].ip)) continue;
        for (j = 0; j < fcn; j++) if (j != i && !fc[j].bad && streq(fc[j].ip, cand[c].ip)) break;
        if (j < fcn) continue;                                  /* a camera that is fine is there */
        for (j = 0; j < i; j++) if (streq(tgt[j], cand[c].ip)) break;
        if (j < i) continue;
        scopy(tgt[i], cand[c].ip, 16); any = 1;
    }
    if (!any || find_busy()) return;
    if (cur_ip(sel)) for (i = 0; i < fcn; i++) if (streq(fc[i].ip, sel)) selid = fc[i].id;
    if (find_apply(tgt) && selid) { char n[12]; n[utoa(selid, n)] = 0; wr_text(FINDSEL, n, 0, 0); }   /* a change shows that camera: back to the chosen one */
}
/* secs 0: until the banner process is gone; else a test run */
static int find_run(u32 secs)
{
    u32 t0 = uptime_s(), own = 0, next = 0; int first = 1;
    for (;;) {
        u32 now = uptime_s(), o; int i, miss, tries = 99, look = 0;
        if (secs ? now - t0 > secs : sys(SYS_getppid, 0, 0, 0, 0, 0, 0) == 1) return 0;
        if (exists(FINDOFF)) return 0;
        if (!(o = net_own(0)) || find_list(first)) { msleep(2000); continue; }
        first = 0;
        if (o != own) { own = o; next = now; for (i = 0; i < fcn; i++) fc[i].tries = 0; }   /* another network: search at once */
        miss = find_check();
        find_save();
        for (i = 0; i < fcn; i++) if (fc[i].bad >= 2 && (fc[i].nm[0] || known_mac(fc[i].mac))) { look = 1; if (fc[i].tries < tries) tries = fc[i].tries; }
        if (look && (int)(now - next) >= 0) {
            find_round();
            next = uptime_s() + (tries < 12 ? 15 : 300);        /* cameras need a while to start; later every 5 min */
        }
        msleep(miss ? 3000 : 20000);
    }
}
/* setform: what=system&language=0..2&sound=0|1 | what=network&type=0|1&ip&mask&gateway&dns | what=restart */
static int set_form(void)
{
    static char body[1024];
    char what[12], a[20], b[20], c[20], d[20], t[4];
    long n = 0, r;
    while (n < (long)sizeof(body) - 1 && (r = sys(SYS_read, 0, (long)(body + n), sizeof(body) - 1 - n, 0, 0, 0)) > 0) n += r;
    while (n > 0 && (body[n - 1] == '\n' || body[n - 1] == '\r')) n--;
    body[n] = 0;
    if (form_get(body, "what", what, sizeof(what)) < 0) { json_err("missing what"); return 1; }
    if (streq(what, "system")) {
        unsigned char sb[SYSB];
        if (form_get(body, "language", a, 4) != 1 || a[0] < '0' || a[0] > '2') { json_err("bad language"); return 1; }
        if (form_get(body, "sound", b, 4) != 1 || (b[0] != '0' && b[0] != '1')) { json_err("bad sound"); return 1; }
        if (srv_get(6, sb, SYSB)) { json_err("controller program did not answer"); return 1; }
        ((u32 *)sb)[0] = (u32)(a[0] - '0'); ((u32 *)sb)[1] = (u32)(b[0] - '0');
        if (srv_set(7, sb, SYSB)) { json_err("controller program refused the change"); return 1; }
        out("{\"ok\":true}");
        return 0;
    }
    if (streq(what, "network")) {
        unsigned char nb[NETB];
        if (form_get(body, "type", t, 4) != 1 || (t[0] != '0' && t[0] != '1')) { json_err("bad type"); return 1; }
        if (srv_get(8, nb, NETB)) { json_err("controller program did not answer"); return 1; }
        ((u32 *)nb)[0] = (u32)(t[0] - '0');
        if (t[0] == '1') {
            long long ip, mask, gw, dns; u32 inv;
            if (form_get(body, "ip", a, 20) < 0 || (ip = ipv4(a)) < 0) { json_err("IP address is not valid"); return 1; }
            if (form_get(body, "mask", b, 20) < 0 || (mask = ipv4(b)) < 0) { json_err("subnet mask is not valid"); return 1; }
            if (form_get(body, "gateway", c, 20) < 0 || (gw = ipv4(c)) < 0) { json_err("gateway is not valid"); return 1; }
            if (form_get(body, "dns", d, 20) < 0 || (dns = ipv4(d)) < 0) { json_err("DNS server is not valid"); return 1; }
            inv = ~(u32)mask;
            if (mask == 0 || ((inv + 1) & inv)) { json_err("subnet mask is not valid"); return 1; }
            if (((u32)ip >> 24) == 0 || ((u32)ip >> 24) == 127 || ((u32)ip >> 24) >= 224 || ((u32)ip & inv) == 0 || ((u32)ip & inv) == inv) { json_err("IP address cannot be used"); return 1; }
            if (((u32)gw & (u32)mask) != ((u32)ip & (u32)mask) || gw == ip) { json_err("gateway must be on the same network as the IP address"); return 1; }
            if (dns == 0) { json_err("DNS server is not valid"); return 1; }
            put_str(nb + 4, 16, a); put_str(nb + 20, 32, b); put_str(nb + 52, 32, c); put_str(nb + 84, 32, d);
        }
        if (srv_set(9, nb, NETB)) { json_err("controller program refused the change"); return 1; }
        out("{\"ok\":true}");
        return 0;
    }
    if (streq(what, "restart")) {
        if (srv_set(11, 0, 0)) { json_err("controller program refused"); return 1; }
        out("{\"ok\":true}");
        return 0;
    }
    json_err("unknown setting");
    return 1;
}

static int hexval(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }

/* ptzosd on|off <url>          show now, send url, red NO CAM if no answer
 * ptzosd on|off ok|fail [ms]   test: show a fixed badge
 * ptzosd probe */
/* whose turn it is on the screen: pid of the newest badge */
static u32 my_ticket;
static void ticket(void)
{
    char tmp[32], *p = tmp; const char *b = NEXT "."; long f;
    my_ticket = (u32)sys(SYS_getpid, 0, 0, 0, 0, 0, 0);
    while (*b) *p++ = *b++;
    p[utoa(my_ticket, p)] = 0;
    f = sys(SYS_open, (long)tmp, 01 | 0100 | 01000, 0600, 0, 0, 0);
    if (f < 0) return;
    sys(SYS_write, f, (long)&my_ticket, 4, 0, 0, 0);
    sys(SYS_close, f, 0, 0, 0, 0, 0);
    sys(SYS_rename, (long)tmp, (long)NEXT, 0, 0, 0, 0);
}
static int newer(void)   /* 1 = a newer badge wants the screen */
{
    u32 v = 0; long r, f = sys(SYS_open, (long)NEXT, 0, 0, 0, 0, 0);
    if (f < 0) return 0;
    r = sys(SYS_read, f, (long)&v, 4, 0, 0, 0);
    sys(SYS_close, f, 0, 0, 0, 0, 0);
    return r == 4 ? v != my_ticket : 0;
}
static void ticket_done(void) { if (!newer()) sys(SYS_unlink, (long)NEXT, 0, 0, 0, 0, 0); }
/* the badge on the screen stays up; what is under it goes to the next badge in a file. 0 = done */
#define UNDER "/tmp/ptzosd.under"
static int hand_over(void)
{
    u32 h[4], n = (u32)(W * H) * 4; int ok;
    long f = sys(SYS_open, (long)UNDER, 01 | 0100 | 01000, 0600, 0, 0, 0);
    if (f < 0) return 1;
    h[0] = bx; h[1] = by; h[2] = (u32)W; h[3] = (u32)H;
    ok = sys(SYS_write, f, (long)h, 16, 0, 0, 0) == 16 && sys(SYS_write, f, (long)saved, (long)n, 0, 0, 0) == (long)n &&
         sys(SYS_write, f, (long)cur, (long)n, 0, 0, 0) == (long)n;
    sys(SYS_close, f, 0, 0, 0, 0, 0);
    if (!ok) sys(SYS_unlink, (long)UNDER, 0, 0, 0, 0, 0);
    return !ok;
}
static void take_over(void)
{
    u32 h[4], n, i; int ok, w = W, hh = H; u32 x = bx, y = by;
    long f = sys(SYS_open, (long)UNDER, 0, 0, 0, 0, 0);
    if (f < 0) return;
    ok = sys(SYS_read, f, (long)h, 16, 0, 0, 0) == 16 && h[2] <= WMAX && h[3] <= HMAX;
    n = ok ? h[2] * h[3] * 4 : 0;
    ok = ok && sys(SYS_read, f, (long)saved, (long)n, 0, 0, 0) == (long)n && sys(SYS_read, f, (long)cur, (long)n, 0, 0, 0) == (long)n;
    sys(SYS_close, f, 0, 0, 0, 0, 0);
    sys(SYS_unlink, (long)UNDER, 0, 0, 0, 0, 0);
    if (!ok) { for (i = 0; i < WMAX * HMAX; i++) cur[i] = 0; return; }
    if (h[0] == bx && h[1] == by && (int)h[2] == W && (int)h[3] == H) { taken = 1; return; }
    bx = h[0]; by = h[1]; W = (int)h[2]; H = (int)h[3];   /* another size or place: take the old one away */
    unpaint();
    bx = x; by = y; W = w; H = hh;
}

int cmain(int argc, char **argv)
{
    u32 var[40], fix[17];
    int prewatch = 0; static char prekey[128];
    int fd, i, on, fail = 0, pid = 0, done = 1, holdwatch = 0, patwatch = 0, homewatch = 0, profwatch = 0;
    long playpid = 0;
    int playseen = 0;
    u32 lastsi = 0, tstart;
    u32 ms = 3000, len, t, until, tstep = 16, tlast;

    if (argc < 2) { out("usage: ptzosd on|off <url>|ok|fail [ms] | cam <n> | dot | probe\n"); return 2; }
    if (streq(argv[1], "version")) { out(BUILD " " VERSION "\n"); return 0; }
    if (streq(argv[1], "updcheck") && argc > 3) return upd_check(argv[2], argv[3]);   /* update file: genuine? then unpack its .tgz */
    if (streq(argv[1], "updtest")) { int bad = upd_selftest(); out(bad ? "FAILED\n" : "ok\n"); return bad; }
    /* camera list:  camlist | camsave <id|0> <ip> <port> <user> <pass|-> | camdel <id> */
    if (streq(argv[1], "settings")) { json_mode = 1; return settings_json(); }
    if (streq(argv[1], "search")) { json_mode = 1; return search_json(); }
    if (streq(argv[1], "setform")) { json_mode = 1; return set_form(); }
    if (streq(argv[1], "srvraw") && argc > 2) {   /* debug: srvraw <cmd> [body hex] */
        static unsigned char body[256], rep[32768];
        int bl = 0, n; u32 c = 0; const char *h;
        for (h = argv[2]; *h; h++) c = c * 10 + (u32)(*h - '0');
        if (argc > 3) for (h = argv[3]; h[0] && h[1] && bl < 256; h += 2) body[bl++] = (unsigned char)(hexval(h[0]) * 16 + hexval(h[1]));
        srv_timeout = 20;
        n = srv_call(c, body, bl, rep, sizeof(rep));
        outn("reply bytes ", (u32)n);
        if (n > 0) out_hex(rep, n);
        return n > 0 ? 0 : 1;
    }
    if (streq(argv[1], "camlist")) { if (cam_open()) return 1; cam_list(); return 0; }
    if (streq(argv[1], "camsave") && argc > 6) {
        int r;
        if (cam_open()) return 1;
        r = camdb_put(&cdb, parse_u(argv[2], 4), argv[3], parse_u(argv[4], 6), argv[5], streq(argv[6], "-") ? 0 : argv[6]);
        if (r < 0) { out(put_err(r)); return 1; }
        if (cam_commit()) return 1;
        out("ok "); outu((u32)r); out("\n"); return 0;
    }
    if (streq(argv[1], "camform")) return cam_form();
    if (streq(argv[1], "trackpoll")) return track_poll();
    if (streq(argv[1], "trackread")) {   /* debug: selected camera's tracking state as the camera reports it */
        char ip[16]; int n = cur_ip(ip), r;
        if (!n) { out("no camera\n"); return 1; }
        r = track_read(ip); out(ip); out(r == 1 ? " on\n" : r == 0 ? " off\n" : " no answer\n"); return 0;
    }
    if (streq(argv[1], "campos")) {   /* debug: selected camera's ONVIF position (pan,tilt,zoom) */
        char ip[16], key[96]; u32 port;
        if (!cam_onvif(ip, &port)) { out("no camera\n"); return 1; }
        out(ip); out(":"); outu(port); out(" ");
        if (onvif_pos(ip, port, key, sizeof(key))) { out("no answer\n"); return 1; }
        out(key); out("\n"); return 0;
    }
    if (streq(argv[1], "camdel") && argc > 2) {
        if (cam_open()) return 1;
        if (camdb_del(&cdb, parse_u(argv[2], 4))) { out("error: no such camera\n"); return 1; }
        if (cam_commit()) return 1;
        out("ok\n"); return 0;
    }
    if (streq(argv[1], "ip")) {            /* print the selected camera's IP */
        char ip[17]; int n = cur_ip(ip);
        if (!n) return 1;
        ip[n] = '\n'; ip[n + 1] = 0; out(ip); return 0;
    }
    if (streq(argv[1], "trackwarn")) {   /* joystick / zoom / CALL HOME used (ptzkeys.c): say so if the camera is tracking */
        if (!sel_tracking()) return 0;
        trkwarn = 1; presetnum = 1;
        logres("TRACKING is on: manual control does not work\n");
    }
    if (streq(argv[1], "tallytest") && argc > 3) return tally_run(argv[2], parse_u(argv[3], 3));   /* test: <file> <seconds> */
    if (streq(argv[1], "homelive")) {   /* CALL HOME while the camera is live (the hook hid it from the screen program) */
        if (sel_tracking()) { trkwarn = 1; presetnum = 1; logres("TRACKING is on: manual control does not work\n"); }
        else if (live_sel() && live_gate("home", "0")) {
            livewarn = 1; presetnum = 1; c_note = "Press CALL HOME again";
            logres("CALL HOME held back: camera is live\n");
        } else {
            long tty;
            sel_halt();
            if (corr_go(HOMEP)) {   /* Quick Align: the screen program does not see the key, so its own caption stays away */
                logres("CALL HOME (aligned)\n");
                camnum = 1; c_label = "CALL HOME"; c_big = "HOME"; c_note = "Aligned position";
                goto homegone;
            }
            tty = sys(SYS_open, (long)"/dev/ttyAMA2", 2 | 0400, 0, 0, 0, 0);
            if (tty < 0) return 3;
            type_lock(); press(tty, 0x1a); type_unlock();
            sys(SYS_close, tty, 0, 0, 0, 0, 0);
            logres("CALL HOME\n");
            return 0;
        homegone:;
        }
    }
    if (streq(argv[1], "homehold")) {
        /* SET HOME went down (the hook hid it from the screen program): show a filling bar; only if the key
         * is still held after HOME_MS is SET HOME typed through to the screen program */
        if (!exists(HOME_HOLD)) return 0;
        homemode = 1; homewatch = 1; holdbar = 0;
        ms = HOME_MS + 400;
    }
    if (streq(argv[1], "sel") && argc > 2) {   /* keypad CAM n ENTER seen: record the choice */
        u32 n = parse_u(argv[2], 3);
        if (n < 1 || !cam_missing(n)) return (n >= 1 && set_selected(n)) ? 0 : 1;
        /* (only with a button hook older than 2026-12-22 12:10, which lets CAM n ENTER through:) the screen program has
         * just closed the picture, so go back to the camera that was selected */
        nocam = (int)n;
        { char ip[16]; int back = cur_ip(ip) ? cam_number(ip) : 0;
          if (back && sys(SYS_fork, 0, 0, 0, 0, 0, 0) == 0) { msleep(300); sys(SYS_exit, select_camera(back), 0, 0, 0, 0, 0); } }
    }
    if ((streq(argv[1], "on") || streq(argv[1], "off")) && argc > 2 && streq(argv[2], "key")) {
        /* F1/F2 pressed: selected camera now; held for HOLD_MS -> every camera */
        holdwatch = 1;
        argv[2] = (char *)"sel";
    }
    if ((streq(argv[1], "on") || streq(argv[1], "off")) && argc > 2 && streq(argv[2], "sel")) {
        /* build the tracking URL for the selected camera */
        static char url[96];
        const char *path = streq(argv[1], "on") ? "/cgi-bin/param.cgi?set_overlay&autotracking&on"
                                                : "/cgi-bin/param.cgi?set_overlay&autotracking&off";
        char ip[16]; int n = cur_ip(ip), p = 0, k;
        if (!n) { logres("    FAIL (no camera selected)\n"); return 1; }
        for (k = 0; k < 7; k++) url[p++] = "http://"[k];
        for (k = 0; k < n; k++) url[p++] = ip[k];
        for (k = 0; path[k]; k++) url[p++] = path[k];
        url[p] = 0;
        logres(streq(argv[1], "on") ? "ON  " : "OFF ");
        logres(url);
        logres(argc > 3 ? " (web)\n" : "\n");
        argv[2] = url;
    }
    static char urls[CAM_MAX][96];
    static int pids[CAM_MAX];
    if ((streq(argv[1], "on") || streq(argv[1], "off")) && argc > 2 && streq(argv[2], "all")) {
        /* every camera in the list (long press on F1/F2, or the web page's All buttons) */
        const char *path = streq(argv[1], "on") ? "/cgi-bin/param.cgi?set_overlay&autotracking&on"
                                                : "/cgi-bin/param.cgi?set_overlay&autotracking&off";
        int c;
        json_mode = 1;
        logres(streq(argv[1], "on") ? "ALL ON  " : "ALL OFF ");
        if (cam_open() || cdb.n == 0) { logres("    FAIL (no cameras in the list)\n"); return 1; }
        for (c = 0; c < cdb.n; c++) {
            int p = 0, k;
            for (k = 0; k < 7; k++) urls[c][p++] = "http://"[k];
            for (k = 0; cdb.c[c].ip[k] && k < 15; k++) urls[c][p++] = cdb.c[c].ip[k];
            for (k = 0; path[k]; k++) urls[c][p++] = path[k];
            urls[c][p] = 0;
        }
        alltotal = cdb.n; allmode = 1;
        { char b[12]; utoa((u32)alltotal, b); logres(b); }
        logres(alltotal == 1 ? " camera" : " cameras");
        logres(argc > 3 ? " (web)\n" : "\n");
    }
    if (streq(argv[1], "findtest") && argc > 2) return find_run(parse_u(argv[2], 4));   /* test: <seconds> */
    if (streq(argv[1], "camname") && argc > 2) {
        /* web page: ask a camera for its own name and keep it where the name pill looks (/tmp/ptzname.<ip>) */
        char nm[32], np[40]; int nl; long f;
        if (slen(argv[2]) > 15 || ipv4(argv[2]) < 0) return 2;
        nl = name_read(argv[2], nm, sizeof(nm));
        if (nl <= 0) return 1;
        name_path(argv[2], np);
        f = sys(SYS_open, (long)np, 01 | 0100 | 01000, 0644, 0, 0, 0);
        if (f >= 0) { sys(SYS_write, f, (long)nm, nl, 0, 0, 0); sys(SYS_close, f, 0, 0, 0, 0, 0); }
        out(nm); out("\n");
        return 0;
    }
    if (streq(argv[1], "lenshold")) {
        /* CLEAR went down: if still held after 0.6 s, switch the lens display on/off (kept across restarts) */
        for (i = 0; i < 12; i++) { msleep(50); if (!exists("/tmp/ptzhold.clr")) return 0; }
        if (exists(LENS_OFF)) { sys(SYS_unlink, (long)LENS_OFF, 0, 0, 0, 0, 0); logres("LENS DISPLAY on\n"); }
        else { long f = sys(SYS_open, (long)LENS_OFF, 01 | 0100, 0644, 0, 0, 0); if (f >= 0) sys(SYS_close, f, 0, 0, 0, 0, 0); logres("LENS DISPLAY off\n"); }
        return 0;
    }
    if (streq(argv[1], "profhold")) {
        /* MENU went down (hidden from the screen program): still held after 0.7 s -> profile list.
         * On release the hook types MENU through if the list is not open. */
        for (i = 0; i < 4; i++) { msleep(50); if (!exists(MENU_HOLD)) return 0; }   /* a tap: no badge */
        profmode = 1; profwatch = 1; holdbar = 0;
        ms = PROF_MS + 300;
    }
    if (streq(argv[1], "profkey") && argc > 2) return prof_key(hexbyte(argv[2]));
    if (streq(argv[1], "scenehold")) {
        /* CALL PRESET went down: still held after 0.7 s -> scene mode (banner now; the hook switches on release) */
        for (i = 0; i < 14; i++) { msleep(50); if (!exists("/tmp/ptzhold.cp")) return 0; }
        { long f = sys(SYS_open, (long)SCENE_ARM, 01 | 0100, 0644, 0, 0, 0); if (f >= 0) sys(SYS_close, f, 0, 0, 0, 0, 0); }
        sys(SYS_unlink, (long)mode_files[0], 0, 0, 0, 0, 0);
        { long f = sys(SYS_open, (long)mode_files[3], 01 | 0100, 0644, 0, 0, 0); if (f >= 0) sys(SYS_close, f, 0, 0, 0, 0, 0); }
        return 0;
    }
    if (streq(argv[1], "scene") && argc > 2 && live_scene((int)parse_u(argv[2], 2)) && live_gate("scene", argv[2])) {
        presetnum = (int)parse_u(argv[2], 2); live_say("scene", presetnum);
        logres("SCENE "); logres(argv[2]); logres(" held back: camera is live\n");
    } else if (streq(argv[1], "scene") && argc > 2) {
        /* scene mode, number n: every camera of scene n to its preset (scenes.txt: n|name|ip:p ip:p ...) */
        static char buf[2048], name[32], note[40];
        int n = (int)parse_u(argv[2], 2), len = 0, cnt = 0, p0, trk = 0;
        long f;
        if (n < 1 || n > 12) return 2;
        slow_halt();
        f = sys(SYS_open, (long)SCENES, 0, 0, 0, 0, 0);
        if (f >= 0) { len = (int)sys(SYS_read, f, (long)buf, sizeof(buf) - 1, 0, 0, 0); sys(SYS_close, f, 0, 0, 0, 0, 0); }
        if (len < 0) len = 0;
        buf[len] = 0; name[0] = 0;
        for (p0 = 0; p0 < len; ) {   /* each line */
            int e = p0, v = 0, q;
            while (e < len && buf[e] != '\n') e++;
            buf[e] = 0;
            for (q = p0; buf[q] >= '0' && buf[q] <= '9'; q++) v = v * 10 + (buf[q] - '0');
            if (v == n && buf[q] == '|') {
                int k = 0;
                for (q++; buf[q] && buf[q] != '|' && k < 24; q++) name[k++] = buf[q];
                name[k] = 0;
                while (buf[q] && buf[q] != '|') q++;
                if (buf[q] == '|') q++;
                while (buf[q]) {   /* ip:p tokens */
                    static char url[96];
                    char ip[16]; int il = 0, u = 0, pr = 0;
                    while (buf[q] == ' ') q++;
                    while (buf[q] && buf[q] != ':' && buf[q] != ' ' && il < 15) ip[il++] = buf[q++];
                    ip[il] = 0;
                    if (buf[q] != ':') { while (buf[q] && buf[q] != ' ') q++; continue; }
                    for (q++; buf[q] >= '0' && buf[q] <= '9'; q++) pr = pr * 10 + (buf[q] - '0');
                    if (!il || pr < 1 || pr > 255) continue;
                    trk += ip_tracking(ip, il);
                    { const char *a = "http://", *b = "/cgi-bin/ptzctrl.cgi?ptzcmd&poscall&"; int t;
                      for (t = 0; a[t]; t++) url[u++] = a[t];
                      for (t = 0; ip[t]; t++) url[u++] = ip[t];
                      for (t = 0; b[t]; t++) url[u++] = b[t];
                      u += utoa((u32)pr, url + u); url[u] = 0; }
                    {   /* fire and forget: one wget per camera, all at once */
                        long c = sys(SYS_fork, 0, 0, 0, 0, 0, 0);
                        if (c == 0) {
                            char *wa[8], *env[2];
                            if (sys(SYS_fork, 0, 0, 0, 0, 0, 0) != 0) sys(SYS_exit, 0, 0, 0, 0, 0, 0);
                            if (corr_scene(ip, pr)) sys(SYS_exit, 0, 0, 0, 0, 0, 0);
                            wa[0] = (char *)"wget"; wa[1] = (char *)"-q"; wa[2] = (char *)"-T"; wa[3] = (char *)"3";
                            wa[4] = (char *)"-O"; wa[5] = (char *)"/dev/null"; wa[6] = url; wa[7] = 0;
                            env[0] = (char *)"PATH=/bin:/sbin:/usr/bin:/usr/sbin"; env[1] = 0;
                            sys(SYS_execve, (long)"/usr/bin/wget", (long)wa, (long)env, 0, 0, 0);
                            sys(SYS_exit, 127, 0, 0, 0, 0, 0);
                        }
                        if (c > 0) { int st; sys(SYS_wait4, c, (long)&st, 0, 0, 0, 0); cnt++; }
                    }
                }
                break;
            }
            p0 = e + 1;
        }
        logres("SCENE "); logres(argv[2]);
        if (name[0]) { logres(" "); logres(name); }
        { char b[12]; logres(": "); utoa((u32)cnt, b); logres(b); logres(cnt == 1 ? " camera\n" : " cameras\n"); }
        {
            int k = 0, t;
            if (cnt) { for (t = 0; name[t] && k < 22; t++) note[k++] = name[t]; }
            else { const char *m = "No such scene"; for (t = 0; m[t]; t++) note[k++] = m[t]; }
            if (trk) {   /* a tracking camera does not go to its preset */
                const char *m = trk == 1 ? " camera tracking" : " cameras tracking";
                k = utoa((u32)trk, note); for (t = 0; m[t]; t++) note[k++] = m[t];
            }
            note[k] = 0;
        }
        c_label = "SCENE"; c_note = note; c_big = argv[2];
        callkind = 6; presetnum = n; camnum = 0;
        ms = 2000;
    }
    if (streq(argv[1], "gridhold")) {
        /* the . key went down: if still held after 0.6 s, switch the framing grid on/off */
        for (i = 0; i < 12; i++) { msleep(50); if (!exists("/tmp/ptzhold.dot")) return 0; }
        if (exists(GRID)) { sys(SYS_unlink, (long)GRID, 0, 0, 0, 0, 0); logres("GRID off\n"); }
        else { long f = sys(SYS_open, (long)GRID, 01 | 0100, 0644, 0, 0, 0); if (f >= 0) sys(SYS_close, f, 0, 0, 0, 0, 0); logres("GRID on\n"); }
        sys(36 /* SYS_sync: the setting is on flash now, so it survives a power cut */, 0, 0, 0, 0, 0, 0);
        return 0;
    }
    if (streq(argv[1], "grid") && argc > 2) {   /* ptzosd grid on|off (web page) */
        if (streq(argv[2], "on")) { long f = sys(SYS_open, (long)GRID, 01 | 0100, 0644, 0, 0, 0); if (f >= 0) sys(SYS_close, f, 0, 0, 0, 0, 0); }
        else sys(SYS_unlink, (long)GRID, 0, 0, 0, 0, 0);
        sys(36 /* SYS_sync */, 0, 0, 0, 0, 0, 0);
        return 0;
    }
    if (streq(argv[1], "keyhold") && argc > 3) {   /* test: ptzosd keyhold <hex> <ms> - hold one key */
        long tty = sys(SYS_open, (long)"/dev/ttyAMA2", 2 | 0400, 0, 0, 0, 0);
        unsigned char k = (unsigned char)hexbyte(argv[2]);
        u32 hold = parse_u(argv[3], 5);
        key_tag = 0;
        if (tty < 0) return 3;
        if (hold > 10000) hold = 10000;
        inject_frame(tty, k, 1); msleep(hold); inject_frame(tty, k, 0);
        sys(SYS_close, tty, 0, 0, 0, 0, 0);
        return 0;
    }
    if (streq(argv[1], "key") && argc > 2) {   /* test: ptzosd key <hex> [plain] - type one key */
        long tty = sys(SYS_open, (long)"/dev/ttyAMA2", 2 | 0400, 0, 0, 0, 0);
        int rc;
        if (argc > 3) key_tag = 0;
        if (tty < 0) return 3;
        if (hexbyte(argv[2]) == 0x06) { long f = sys(SYS_open, (long)MENU_GO, 01 | 0100, 0644, 0, 0, 0); if (f >= 0) sys(SYS_close, f, 0, 0, 0, 0, 0); }
        rc = press(tty, (unsigned char)hexbyte(argv[2]));
        sys(SYS_close, tty, 0, 0, 0, 0, 0);
        return rc ? 4 : 0;
    }
    if ((streq(argv[1], "preset") || streq(argv[1], "patrol") || streq(argv[1], "pattern")) && argc > 3) {
        /* call mode: type CALL PRESET|PATROL|PATTERN, n, ENTER in a child; show a badge meanwhile */
        int n = (int)parse_u(argv[2], 2);
        long c;
        if (n < 1 || n > 10) return 2;
        callkind = streq(argv[1], "patrol") ? 1 : streq(argv[1], "pattern") ? 2 : 0;
        logres(kind_label[callkind]); logres(" "); logres(argv[2]);
        trkwarn = sel_tracking();
        if (argc <= 5 && !trkwarn && live_sel()) {   /* argc 6: asked by the web page, which has its own question */
            char lp[64];
            if ((!callkind || ((callkind == 2 ? pat_path(n, lp) : patrol_path(n, lp)) && exists(lp))) && live_gate(argv[1], argv[2])) live_say(argv[1], n);
        }
        if (livewarn) { logres(" held back: camera is live\n"); c = 0; }
        else if (trkwarn && callkind) { logres(" not started: tracking is on\n"); c = 0; }   /* patrol / pattern: do not start one that cannot move */
        else {
            char pp[64], cipx[17];
            int own;
            force_ip = callkind && cur_ip(cipx) ? cam_copy(cipx) : 0;   /* the camera of this moment, for the player too */
            own = (callkind == 2 && pat_path(n, pp) && exists(pp)) || (callkind == 1 && patrol_path(n, pp) && exists(pp));
            if (own) { run_slot = cur_ip(cipx) ? slot_of(cipx) : 0; loop_set(0); sys(SYS_unlink, (long)PAT_PROG, 0, 0, 0, 0, 0); sys(SYS_unlink, (long)rf(run_slot, ".prog"), 0, 0, 0, 0, 0); patwatch = 1; progmode = 1; progstart = callkind == 2; progpx = 0; }
            notset = callkind && !own && cur_ip(cipx) > 0;   /* a camera is selected and has none with this number */
            if (own && callkind == 2 && !pat_has_sta(n)) { nosta = 1; logres(" (no start position)"); }
            logres(notset ? " is not set\n" : own ? " (recorded)\n" : trkwarn ? " (tracking is on)\n" : "\n");
            /* preset mode, number key: tap = normal, held = slow move; decided below while the badge shows */
            if (!callkind && !trkwarn && argc <= 5 && exists(PAT_HOLD) && slow_secs() && prepos_go(n, prekey)) prewatch = 1;
            c = notset || prewatch ? 0x7fffffff : sys(SYS_fork, 0, 0, 0, 0, 0, 0);   /* not set: nothing to play */
            if (c > 0 && !notset && !prewatch) playpid = c;
            if (c) force_ip = 0;
            if (c == 0) {
                if (own) { sys(SYS_setsid, 0, 0, 0, 0, 0, 0); sys(SYS_exit, callkind == 1 ? patrol_play(n, pp) : pat_play(n, pp), 0, 0, 0, 0, 0); }
                {
                    int rc;
                    if (!callkind) sel_halt();
                    if (!callkind && !trkwarn) { sys(SYS_setsid, 0, 0, 0, 0, 0, 0); if (corr_go(n)) sys(SYS_exit, 0, 0, 0, 0, 0, 0); }
                    rc = type_preset(n, (unsigned char)hexbyte(argv[3]), argc > 4 ? (unsigned char)hexbyte(argv[4]) : 0);
                    if (!rc && !callkind && !trkwarn) preset_moved(n);
                    sys(SYS_exit, rc, 0, 0, 0, 0, 0);
                }
            }
        }
        if (c < 0) return 3;
        presetnum = n; camnum = 0;
        ms = 1500;
    }
    if (streq(argv[1], "raw") && argc > 2) {   /* test: raw <12 hex digits> injects one panel/joystick frame as is */
        unsigned char f[6]; int k;
        long tty = sys(SYS_open, (long)"/dev/ttyAMA2", 2 | 0400, 0, 0, 0, 0);
        if (tty < 0) return 3;
        for (k = 0; k < 6; k++) f[k] = (unsigned char)hexbyte(argv[2] + 2 * k);
        for (k = 0; k < 6; k++) sys(SYS_ioctl, tty, TIOCSTI, (long)&f[k], 0, 0, 0);
        sys(SYS_close, tty, 0, 0, 0, 0, 0);
        return 0;
    }
    if (streq(argv[1], "presetidle") && argc > 2) {   /* from preset_moved() */
        int n = (int)parse_u(argv[2], 2);
        if (n < 1 || n > 10) return 2;
        logres("PRESET "); logres(argv[2]); logres(" recalled, the camera did not move\n");
        callkind = 0; presetnum = n; camnum = 0; notset = 2;
    }
    if (streq(argv[1], "patresume")) {   /* back on the camera whose pattern / patrol went on meanwhile: its badge again */
        char rp[12]; int rk, rn, rs = run_of(0, rp, &rk, &rn);
        if (rs < 0) return 0;
        run_slot = rs;
        callkind = rk; presetnum = rn; camnum = 0;
        playpid = (long)parse_u(rp, 9); progmode = playseen = 1; progpx = 0;
        patloop = exists(rf(rs, ".loop"));
        ms = 1500;
    }
    if (streq(argv[1], "patend") && argc > 3) {   /* pattern / patrol playback ended: done | stop [patrol] */
        int n = (int)parse_u(argv[2], 2);
        if (n < 1 || n > 10) return 2;
        callkind = argc > 4 && streq(argv[4], "patrol") ? 1 : argc > 4 && streq(argv[4], "preset") ? 0 : 2;
        logres(kind_label[callkind]); logres(" "); logres(argv[2]); logres(argv[3][0] == 'd' ? " finished\n" : " stopped\n");
        presetnum = n; camnum = 0;
        badge_note = argv[3][0] == 'd' ? (callkind ? "Finished" : "Arrived") : "Stopped";
        if (argc > 5) {   /* it ran on a camera that is not selected */
            static char w[32]; int k = 0; const char *c = badge_note;
            while (*c) w[k++] = *c++;
            for (c = " on CAM "; *c; c++) w[k++] = *c;
            for (c = argv[5]; *c && k < 30; c++) w[k++] = *c;
            w[k] = 0; badge_note = w;
        }
        ms = 2000;
    }
    if (streq(argv[1], "focusfar") || streq(argv[1], "focusnear") || streq(argv[1], "focusauto")) {
        /* FOCUS+ / FOCUS- / AUTO FOCUS: the camera's own focus commands in a child; a FOCUS badge meanwhile */
        char ip[16];
        int dir = streq(argv[1], "focusfar") ? 1 : streq(argv[1], "focusnear") ? -1 : 0;
        long c;
        if (!cur_ip(ip)) return 1;
        c = sys(SYS_fork, 0, 0, 0, 0, 0, 0);
        if (c == 0) sys(SYS_exit, focus_run(ip, dir), 0, 0, 0, 0, 0);
        if (c < 0) return focus_run(ip, dir);
        c_label = "FOCUS";
        c_big = dir > 0 ? "+" : dir < 0 ? "-" : "AUTO";
        c_note = dir > 0 ? "Farther" : dir < 0 ? "Nearer" : "Auto focus on";
        focuswatch = dir != 0;
        logres("FOCUS "); logres(c_big); logres("\n");
        camnum = 1; presetnum = 0;
        ms = 1500;
    }
    if (streq(argv[1], "irisopen") || streq(argv[1], "irisclose") || streq(argv[1], "irisauto")) {
        /* IRIS+ / IRIS- / AUTO IRIS (see ptzkeys.c). The screen program's iris keys put the camera in full
         * Manual exposure (shutter and gain fixed: the picture went nearly black) and ran the wrong way.
         * Instead the camera stays in Auto exposure and IRIS+/- step its exposure compensation
         * (level 0..14 = -7..+7, 7 = 0); AUTO IRIS sets it back to 0 and off. Shows an EXPOSURE badge. */
        static char big[4], rep[2048];
        const char *pre = "/cgi-bin/ptzctrl.cgi?post_image_value&";
        char ip[16], path[96];
        int em = 0, cm = 3, lv = 7, d = streq(argv[1], "irisopen") ? 1 : streq(argv[1], "irisclose") ? -1 : 0, k, j, ok = 0;
        if (!cur_ip(ip)) return 1;
        type_lock();   /* quick presses: one step at a time */
        if (http_req(0, ip, 80, "/cgi-bin/param.cgi?get_advance_image_conf", "", "", rep, sizeof(rep)) > 0) {
            const char *keys[3] = { " exposure_mode=\"", " expcomp_mode=\"", " expcomp_level=\"" };
            int *dst[3] = { &em, &cm, &lv };
            for (k = 0; k < 3; k++) {
                const char *p = rep;
                int kl = slen(keys[k]);
                for (; *p; p++) {
                    for (j = 0; j < kl && p[j] == keys[k][j]; j++) ;
                    if (j == kl) { int v = 0; p += kl; while (*p >= '0' && *p <= '9') v = v * 10 + (*p++ - '0'); *dst[k] = v; break; }
                }
            }
            ok = 1;
        }
        {   /* the camera reports a new level only seconds later: within a minute, trust our own last value */
            char lp[40], lb[8]; int q = 0, r; long f;
            const char *pp = "/tmp/ptzexp."; for (r = 0; pp[r]; r++) lp[q++] = pp[r]; for (r = 0; ip[r]; r++) lp[q++] = ip[r]; lp[q] = 0;
            if (ok && now_s() - mtime_of(lp) < 60) {
                f = sys(SYS_open, (long)lp, 0, 0, 0, 0, 0);
                if (f >= 0) { r = (int)sys(SYS_read, f, (long)lb, 3, 0, 0, 0); sys(SYS_close, f, 0, 0, 0, 0, 0); if (r > 0 && lb[0] >= '0' && lb[0] <= '9') { lv = lb[0] - '0'; if (r > 1 && lb[1] >= '0' && lb[1] <= '9') lv = lv * 10 + lb[1] - '0'; } }
            }
            if (ok) {
                int nl = lv + d; if (!d) nl = 7; if (nl < 0) nl = 0; if (nl > 14) nl = 14;
                f = sys(SYS_open, (long)lp, 01 | 0100 | 01000, 0644, 0, 0, 0);
                if (f >= 0) { q = utoa((u32)nl, lb); sys(SYS_write, f, (long)lb, q, 0, 0, 0); sys(SYS_close, f, 0, 0, 0, 0, 0); }
            }
        }
        if (ok) {
            lv += d;
            if (!d) lv = 7;
            if (lv < 0) lv = 0;
            if (lv > 14) lv = 14;
            #define PV(name, val) do { int q = 0, r; for (r = 0; pre[r]; r++) path[q++] = pre[r]; \
                for (r = 0; name[r]; r++) path[q++] = name[r]; path[q++] = '&'; q += utoa((u32)(val), path + q); path[q] = 0; \
                http_req(0, ip, 80, path, "", "", rep, sizeof(rep)); } while (0)
            if (em != 0) PV("aemode", 0);
            if (d) PV("expcomp_mode", 2);
            PV("expcomp_level", lv);
            if (!d) PV("expcomp_mode", 3);
            #undef PV
        }
        type_unlock();
        k = 0;
        if (!ok) big[k++] = '?';
        else if (lv == 7) big[k++] = '0';
        else { big[k++] = lv > 7 ? '+' : '-'; big[k++] = (char)('0' + (lv > 7 ? lv - 7 : 7 - lv)); }
        big[k] = 0;
        c_label = "EXPOSURE"; c_big = big;
        c_note = !ok ? "No answer from camera" : !d ? "Auto, no compensation" : d > 0 ? "Brighter" : "Darker";
        logres("EXPOSURE "); logres(big); logres("\n");
        camnum = 1; presetnum = 0;
        ms = 1500;
    }
    if (streq(argv[1], "patrolset") && argc > 2) {
        /* SET PATROL screen: patrolset <n> [steps "1 2 1"] [typed digits] */
        static char lab[16], note[40];
        const char *st = argc > 3 ? argv[3] : "";
        int n = (int)parse_u(argv[2], 2), k = 0, j, len = 0;
        if (n < 1 || n > 10) return 2;
        { const char *t = "SET PATROL "; for (j = 0; t[j]; j++) lab[k++] = t[j]; k += utoa((u32)n, lab + k); lab[k] = 0; }
        while (st[len]) len++;
        k = 0;
        if (!len) { const char *t = "Preset no., ENTER"; for (j = 0; t[j]; j++) note[k++] = t[j]; }
        else {
            j = len > 30 ? len - 27 : 0;      /* keep the end of a long list */
            if (j) { while (st[j] && st[j] != ' ') j++; note[k++] = '.'; note[k++] = '.'; note[k++] = '.'; }
            for (; st[j]; j++) { if (st[j] == ' ') { if (k) { note[k++] = ' '; note[k++] = '>'; note[k++] = ' '; } } else note[k++] = st[j]; }
        }
        note[k] = 0;
        c_label = lab; c_note = note; c_big = argc > 4 ? argv[4] : "";
        if (streq(st, "-cancel")) { c_note = "Cancelled"; c_big = ""; logres("PATROL "); logres(argv[2]); logres(" set cancelled\n"); }
        callkind = 1; presetnum = n; camnum = 0;
        ms = c_note[0] == 'C' ? 1500 : 10000;
    }
    if (streq(argv[1], "patrolsave") && argc > 2) {
        int n = (int)parse_u(argv[2], 2), r;
        if (n < 1 || n > 10) return 2;
        r = patrol_save(n);
        logres("PATROL "); logres(argv[2]); logres(r ? " NOT saved\n" : " saved\n");
        callkind = r ? 5 : 4; presetnum = n; camnum = 0;
        ms = nosta ? 4000 : 1500;
    }
    if (streq(argv[1], "align")) return align_cmd(argc, argv);
    if (streq(argv[1], "corrscene") && argc > 3) {   /* web page scenes; 1 = the camera's own preset is right */
        if (slen(argv[2]) > 15 || ipv4(argv[2]) < 0) return 2;
        return corr_scene(argv[2], (int)parse_u(argv[3], 3)) ? 0 : 1;
    }
    if (streq(argv[1], "goto") && argc > 2) {   /* web page: CALL PRESET n on the selected camera */
        int n = (int)parse_u(argv[2], 3);
        if (n < 1 || n > 255) return 2;
        slow_halt(); sel_halt();
        logres("PRESET "); logres(argv[2]); logres(" (web)\n");
        if (!sel_tracking() && corr_go(n)) return 0;
        return type_key_num(0x02, n);
    }
    if (streq(argv[1], "playstop")) {   /* web page: stop a playing patrol / pattern (like any key) */
        if (argc > 2) {   /* playstop <camera ip>: only what runs on that one */
            if (sel_is(argv[2])) sys(SYS_unlink, (long)PAT_PLAY, 0, 0, 0, 0, 0);
            run_halt(argv[2]);
            return 0;
        }
        sys(SYS_unlink, (long)PAT_PLAY, 0, 0, 0, 0, 0);
        { int s; for (s = 0; s < RUN_N; s++) sys(SYS_unlink, (long)rf(s, ""), 0, 0, 0, 0, 0); }
        return 0;
    }
    if (streq(argv[1], "focusring")) return ring_run();
    if (streq(argv[1], "loopon")) {   /* web page: keep repeating what was just started on the selected camera */
        char lip[17];
        run_slot = cur_ip(lip) ? slot_of(lip) : 0; loop_set(1);
        return 0;
    }
    if (streq(argv[1], "runkey") && argc > 3) {   /* a key: runkey <key> <pid>...: all that ran when it was pressed (ptzkeys.c) */
        char rp[12]; int k1, k2, i, rs = run_of(0, rp, &k1, &k2);   /* on the selected camera */
        for (i = 3; rs >= 0 && i < argc; i++) if (streq(rp, argv[i])) {   /* not one that this key has just started */
            if (hexbyte(argv[2]) == 0x1a && !exists(LIVEF) && !exists(HOMEF)) wr_text(rf(rs, ".by"), "m", 0, 0);   /* CALL HOME takes over */
            if (owns(rf(rs, ""), rp)) sys(SYS_unlink, (long)rf(rs, ""), 0, 0, 0, 0, 0);
            break;
        }
        return 0;
    }
    if (streq(argv[1], "presetlearnall") && argc > 3) {
        /* web page: visit presets a..b on the selected camera and note each exact position (for slow patrol
         * moves and the backup). A preset the camera does not move to is skipped (never saved, or already
         * there: those are tried again at the end). Progress in /tmp/ptzlearn.state. */
        int a = (int)parse_u(argv[2], 3), b = (int)parse_u(argv[3], 3), p, pass, got = 0, k;
        char cip[16], st[64], path[48]; u32 cport;
        static char pend[256];
        if (a < 1 || b > 255 || a > b || !cam_onvif(cip, &cport)) return 2;
        for (p = a; p <= b; p++) { char k9[96]; pend[p] = !(prepos_read(p, k9, sizeof(k9)) && prepos_own(k9)); }   /* the camera's own copy is shifted there */
        for (pass = 0; pass < 2; pass++)
            for (p = a; p <= b; p++) {
                int moved = 0;
                if (!pend[p]) continue;
                k = 0; { const char *t = "learning "; while (*t) st[k++] = *t++; } k += utoa((u32)p, st + k);
                st[k++] = ' '; k += utoa((u32)b, st + k); st[k++] = ' '; k += utoa((u32)got, st + k); st[k++] = '\n'; st[k] = 0;
                { long f = sys(SYS_open, (long)"/tmp/ptzlearn.state", 01 | 0100 | 01000, 0644, 0, 0, 0); if (f >= 0) { sys(SYS_write, f, (long)st, k, 0, 0, 0); sys(SYS_close, f, 0, 0, 0, 0, 0); } }
                k = 0; { const char *t = "/cgi-bin/ptzctrl.cgi?ptzcmd&poscall&"; while (*t) path[k++] = *t++; } k += utoa((u32)p, path + k); path[k] = 0;
                { static char rep[600]; http_req(0, cip, 80, path, "", "", rep, sizeof(rep)); }
                if (!wait_arrive_free(cip, cport, 15000, &moved)) break;
                if (moved) { prepos_learn(p, cip, cport, 0); pend[p] = 0; got++; }
            }
        k = 0; { const char *t = "done "; while (*t) st[k++] = *t++; } k += utoa((u32)got, st + k); st[k++] = '\n'; st[k] = 0;
        { long f = sys(SYS_open, (long)"/tmp/ptzlearn.state", 01 | 0100 | 01000, 0644, 0, 0, 0); if (f >= 0) { sys(SYS_write, f, (long)st, k, 0, 0, 0); sys(SYS_close, f, 0, 0, 0, 0, 0); } }
        logres("PRESETS learnt: "); { char nb[8]; utoa((u32)got, nb); logres(nb); } logres("\n");
        return 0;
    }
    if (streq(argv[1], "presetrestore") || (streq(argv[1], "presetwrite") && argc > 2)) {
        /* write the learnt preset positions into a camera as its presets: move there, make sure it really got
         * there, then the camera's own "save preset". Tracking is switched off first (it would move the camera).
         * presetrestore: the selected camera. presetwrite <ip> [p q]: that camera; with p q only position p, saved
         * as preset q. Prints "<written> <failed>"; progress in /tmp/ptzprof.state: "writing <ip> <preset>". */
        int p, got = 0, bad = 0, k, one = 0, as = 0;
        char cip[16], key[96], now[96], path[64], url[40]; u32 cport;
        static char rep[600];
        if (argv[1][6] == 'w') {
            if (slen(argv[2]) > 15 || ipv4(argv[2]) < 0) return 2;
            force_ip = argv[2];
            if (argc > 4) { one = (int)parse_u(argv[3], 3); as = (int)parse_u(argv[4], 3); if (one < 1 || one > 255 || as < 1 || as > 255) return 2; }
        }
        if (!cam_onvif(cip, &cport)) return 2;
        k = 0; { const char *t = "http://"; while (*t) url[k++] = *t++; } for (p = 0; cip[p]; p++) url[k++] = cip[p]; url[k++] = '/'; url[k] = 0;
        for (p = 1; p <= 255; p++) {
            int moved = 0, q = one ? as : p, t;
            if (one && p != one) continue;
            if (!prepos_read(p, key, sizeof(key))) continue;
            if (!got && !bad && visca_track(url, 0) && visca_track(url, 0)) {
                out("0 0\n"); logres("PRESETS not written: tracking could not be switched off\n"); return 3;
            }
            k = 0; { const char *w = "writing "; while (*w) path[k++] = *w++; } for (t = 0; cip[t]; t++) path[k++] = cip[t];
            path[k++] = ' '; k += utoa((u32)q, path + k); path[k++] = '\n';
            { long f = sys(SYS_open, (long)"/tmp/ptzprof.state", 01 | 0100 | 01000, 0644, 0, 0, 0); if (f >= 0) { sys(SYS_write, f, (long)path, k, 0, 0, 0); sys(SYS_close, f, 0, 0, 0, 0, 0); } }
            if (onvif_absmove(cip, cport, key, 0)) { bad++; continue; }
            wait_arrive_free(cip, cport, 15000, &moved);
            msleep(300);
            if (onvif_pos(cip, cport, now, sizeof(now)) || !pos_near(key, now)) { bad++; continue; }   /* not there: keep the camera's preset */
            k = 0; { const char *w = "/cgi-bin/ptzctrl.cgi?ptzcmd&posset&"; while (*w) path[k++] = *w++; } k += utoa((u32)q, path + k); path[k] = 0;
            if (http_req(0, cip, 80, path, "", "", rep, sizeof(rep)) > 12 && rep[9] == '2') {
                got++;
                if (q == p && prepos_own(key)) {   /* the camera's own copy is right again */
                    char pp[72]; for (k = slen(key); k && key[k - 1] != 'a'; k--) ;
                    if (k) key[k - 1] = 0;
                    if (prepos_path(p, pp)) wr_text(pp, key, 0, 0);
                }
            } else bad++;
        }
        k = utoa((u32)got, path); path[k++] = ' '; k += utoa((u32)bad, path + k); path[k++] = '\n'; path[k] = 0;
        out(path);
        logres("PRESETS written to "); logres(cip); logres(" (ok failed): "); logres(path);
        return bad ? 1 : 0;
    }
    if (streq(argv[1], "presetlearn") && argc > 2) {
        /* SET PRESET n ENTER was typed (ptzkeys.c): the camera stands at preset n now; note its exact position */
        static char lab[16]; const char *t = "PRESET "; int n = (int)parse_u(argv[2], 3), k = 0;
        while (*t) lab[k++] = *t++;
        lab[k + utoa((u32)n, lab + k)] = 0;
        c_label = lab;
        logres("SET PRESET "); logres(argv[2]); logres("\n");
        if (n < 1 || n > 255) { camnum = 1; save_state(3, "Use 1 to 255"); }
        else save_ask(n, 700);
    }
    if (streq(argv[1], "presetnone")) {   /* SET PRESET, then ENTER without a number */
        logres("SET PRESET without a number\n");
        camnum = 1; c_label = "SET PRESET"; save_state(3, "Type a number first");
    }
    if (streq(argv[1], "patcancel") && argc > 2) {   /* SET PATTERN left without saving; 0 = before a number was typed */
        static char lab[16]; const char *t = "PATTERN "; int n = (int)parse_u(argv[2], 2), k = 0;
        while (*t) lab[k++] = *t++;
        lab[k + utoa((u32)n, lab + k)] = 0;
        c_label = n ? lab : "SET PATTERN"; c_big = ""; c_note = "Cancelled";
        callkind = 2; presetnum = 1; camnum = 0;
    }
    if ((streq(argv[1], "patstart") || streq(argv[1], "patsave")) && argc > 2) {
        /* patstart n: save the start point as preset 90+n, RECORD n badge; patsave n: keep the recording */
        int n = (int)parse_u(argv[2], 2);
        long c;
        if (n < 1 || n > 10) return 2;
        if (streq(argv[1], "patstart")) {
            logres("PATTERN "); logres(argv[2]); logres(" record start\n");
            { char sp[8]; pat_spd_note(rd_text(SPEEDS, sp, sizeof(sp)) >= 2 && two_speeds(sp) ? sp : "44", 1); }
            c = sys(SYS_fork, 0, 0, 0, 0, 0, 0);
            if (c == 0) {   /* note where the camera is: the pattern's start point (kept by patsave) */
                char cip[16], key[128]; u32 cport; long f;
                sys(SYS_unlink, (long)PAT_STA_TMP, 0, 0, 0, 0, 0);
                if (!cam_onvif(cip, &cport) || onvif_pos(cip, cport, key, 96)) sys(SYS_exit, 1, 0, 0, 0, 0, 0);
                align_shift(cip, key, 1);
                f = sys(SYS_open, (long)PAT_STA_TMP, 01 | 0100 | 01000, 0644, 0, 0, 0);
                if (f >= 0) { sys(SYS_write, f, (long)key, slen(key), 0, 0, 0); sys(SYS_close, f, 0, 0, 0, 0, 0); }
                sys(SYS_exit, 0, 0, 0, 0, 0, 0);
            }
            if (c < 0) return 3;
            callkind = 3;
        } else {
            int r = pat_save(n);
            logres("PATTERN "); logres(argv[2]); logres(r ? " NOT saved\n" : " saved\n");
            callkind = r ? 5 : 4;
            if (!r && !pat_has_sta(n)) { nosta = 1; badge_note = "No start position"; logres("    no start position: the camera did not answer, record it again\n"); }
        }
        presetnum = n; camnum = 0;
        ms = 1500;
    }
    if (streq(argv[1], "cam") && argc > 2) {
        /* type CAM n ENTER in a child; show a "CAMERA n" badge meanwhile */
        int n = (int)parse_u(argv[2], 2);
        long c;
        if (n < 1 || n > 99) return 2;
        if (cam_missing((u32)n)) nocam = n;   /* nothing is typed: the picture stays on the camera it is on */
        else {
            c = sys(SYS_fork, 0, 0, 0, 0, 0, 0);   /* the badge does not wait for the check */
            if (c <= 0) {
                int rc = 0;
                if (on_screen((u32)n)) logres("    already selected, not reloaded\n");
                else { set_selected((u32)n); rc = select_camera(n); }
                if (c == 0) sys(SYS_exit, rc, 0, 0, 0, 0, 0);
                if (rc) return rc;
            }
            camnum = n;
            if (n > 9) { static char big[4]; big[utoa((u32)n, big)] = 0; c_label = "CAMERA"; c_big = big; }
        }
    }
    if (notset) {
        static char lab[16], note[24];
        int k = 0, j; const char *t = kind_label[callkind];
        for (j = 0; t[j]; j++) lab[k++] = t[j];
        lab[k++] = ' '; lab[k + utoa((u32)presetnum, lab + k)] = 0;
        t = callkind == 1 ? "To set: SET PATROL" : callkind == 2 ? "To set: SET PATTERN" : "To set: SET PRESET";
        for (k = 0; t[k]; k++) note[k] = t[k];
        note[k] = 0;
        c_label = lab; c_big = notset == 2 ? "Did not move" : "Not set yet"; c_note = note;
        if (CENTRED) {   /* "PATTERN 3 NOT SET", "To set it: SET PATTERN, then 3" */
            static char head[24], how[40];
            for (k = 0; lab[k]; k++) head[k] = lab[k];
            for (t = " NOT SET"; *t; t++) head[k++] = *t;
            head[k] = 0; k = 0;
            for (t = callkind == 1 ? "To set it: SET PATROL, then " : "To set it: SET PATTERN, then "; *t; t++) how[k++] = *t;
            utoa(presetnum == 10 ? 0 : (u32)presetnum, how + k);   /* the key: 0 means 10 */
            c_big = head; c_note = how;
        }
    }
    if (nocam) {
        static char big[4];
        big[utoa((u32)nocam, big)] = 0;
        camnum = nocam; presetnum = 0;
        c_label = "CAMERA"; c_big = big; c_note = "Not in the list";
        logres("CAM "); logres(big); logres(" is not in the camera list\n");
    }

    fd = (int)sys(SYS_open, (long)"/dev/fb0", 2 /* O_RDWR */, 0, 0, 0, 0);
    if (fd < 0) { out("open fb failed\n"); return 3; }
    if (sys(SYS_ioctl, fd, FBIOGET_VSCREENINFO, (long)var, 0, 0, 0) < 0 ||
        sys(SYS_ioctl, fd, FBIOGET_FSCREENINFO, (long)fix, 0, 0, 0) < 0) {
        out("ioctl get failed\n"); return 4;
    }
    pitch = fix[11]; len = fix[5];
    if (streq(argv[1], "probe")) {
        outn("xres ", var[0]); outn("yres ", var[1]); outn("yoff ", var[5]);
        outn("bpp ", var[6]); outn("line_length ", pitch); outn("smem_len ", len);
        return 0;
    }
    if (var[6] != 32 || var[0] < W + 48 || var[1] < H + 72) { out("unexpected fb format\n"); return 5; }

    if (streq(argv[1], "dot")) {
        if (already_running()) return 0;
        fb = (unsigned char *)sys(SYS_mmap2, 0, (long)len, 3, 1, fd, 0);
        if ((unsigned long)fb > 0xfffff000UL) { out("mmap failed\n"); return 6; }
        dot_daemon(var[0], var[5], var[1]);
        return 0;
    }

    on = streq(argv[1], "on");
    if (camnum || presetnum) ms = savemode == 3 ? 3500 : livewarn ? LIVE_MS : trkwarn || notset || (nosta && !progmode) ? 3500 : nocam ? 2500 : 1500;
    else if (!presetnum && argc > 2 && streq(argv[2], "fail")) fail = 1;
    if (!camnum && !presetnum && argc > 3) { ms = 0; for (i = 0; argv[3][i] >= '0' && argv[3][i] <= '9'; i++) ms = ms * 10 + (u32)(argv[3][i] - '0'); }

    /* Send the camera request in the background right away. */
    if (!camnum && !presetnum && argc > 2 && argv[2][0] == 'h') {
        char *wa[8], *env[2];
        wa[0] = (char *)"wget"; wa[1] = (char *)"-q"; wa[2] = (char *)"-T"; wa[3] = (char *)"3";
        wa[4] = (char *)"-O"; wa[5] = (char *)"/dev/null"; wa[6] = argv[2]; wa[7] = 0;
        env[0] = (char *)"PATH=/bin:/sbin:/usr/bin:/usr/sbin"; env[1] = 0;
        pid = (int)sys(SYS_fork, 0, 0, 0, 0, 0, 0);
        if (pid == 0) { if (visca_track(argv[2], on) == 0) sys(SYS_exit, 0, 0, 0, 0, 0, 0); logres("    VISCA no answer, trying HTTP\n"); sys(SYS_execve, (long)"/usr/bin/wget", (long)wa, (long)env, 0, 0, 0); sys(SYS_exit, 127, 0, 0, 0, 0, 0); }
        if (pid > 0) done = 0; else { fail = 1; logres("    FAIL (fork)\n"); }
        ms = 2000;
    }

    if (allmode) {
        char *wa[8], *env[2];
        int c;
        env[0] = (char *)"PATH=/bin:/sbin:/usr/bin:/usr/sbin"; env[1] = 0;
        for (c = 0; c < alltotal; c++) {
            wa[0] = (char *)"wget"; wa[1] = (char *)"-q"; wa[2] = (char *)"-T"; wa[3] = (char *)"3";
            wa[4] = (char *)"-O"; wa[5] = (char *)"/dev/null"; wa[6] = urls[c]; wa[7] = 0;
            pids[c] = (int)sys(SYS_fork, 0, 0, 0, 0, 0, 0);
            if (pids[c] == 0) { if (visca_track(urls[c], on) == 0) sys(SYS_exit, 0, 0, 0, 0, 0, 0); logres("    VISCA no answer, trying HTTP\n"); sys(SYS_execve, (long)"/usr/bin/wget", (long)wa, (long)env, 0, 0, 0); sys(SYS_exit, 127, 0, 0, 0, 0, 0); }
            if (pids[c] < 0) { pids[c] = 0; logres("    FAIL "); logres(urls[c] + 7); logres(" (fork)\n"); }
        }
        done = 0; ms = 2000;
    }

    /* The newest badge wins: /tmp/ptzosd.next names it. A badge still showing hands the screen over, one still waiting
     * gives up (it only does its work). The badge is drawn in memory first, so it is ready when its turn comes. */
    ticket();
    if (CENTRED && var[0] >= WMAX && var[1] >= HMAX) { W = WMAX; H = HMAX; }
    paint(on, fail, 2);
    handed = 1;
    for (i = 0; i < 400; i++) {
        long lf = sys(SYS_open, (long)LOCK, 01 | 0100 | 0200 /* WRONLY|CREAT|EXCL */, 0600, 0, 0, 0);
        if (lf >= 0) { sys(SYS_close, lf, 0, 0, 0, 0, 0); handed = 0; break; }
        if (newer()) break;
        msleep(4);
    }

    fb = (unsigned char *)sys(SYS_mmap2, 0, (long)len, 3 /* RW */, 1 /* SHARED */, fd, 0);
    if ((unsigned long)fb > 0xfffff000UL) { out("mmap failed\n"); sys(SYS_unlink, (long)LOCK, 0, 0, 0, 0, 0); return 6; }
    bx = var[0] - W - 24;
    by = var[5] + 76;   /* visible page, below the tracking panel */
    if (CENTRED && W == WMAX) {   /* centred; beside the scene / profile list (x 24..524) while one is shown */
        bx = (exists(mode_files[3]) || exists(PROF_MODE)) && var[0] >= 528 + WMAX ? 528 : (var[0] - WMAX) >> 1;
        by = var[5] + ((var[1] - HMAX) >> 1);
    }

    if (!handed) take_over();
    if ((profwatch || CENTRED) && menu_open(var[5])) {   /* a menu is on the screen: MENU is the menu's */
        if (!handed) { if (taken) unpaint(); sys(SYS_unlink, (long)LOCK, 0, 0, 0, 0, 0); }
        return 0;
    }
    if (!handed) { if (taken) blit(255, 0); else fade_in(); }

    /* Poll about every 15 ms (50 ms off screen): camera answer, newer badge, timeout. A newer badge takes the screen at once,
     * but this one keeps waiting (off screen) so every camera's result still reaches the log. */
    until = ms;
    tstart = tlast = now_ms();
    for (t = 0; t < until && (t < 10000 || progmode); t += tstep) {
        if (!handed && newer()) {
            if (hand_over()) unpaint();
            sys(SYS_unlink, (long)LOCK, 0, 0, 0, 0, 0);
            handed = 1;
        }
        if (handed && done && !homewatch && !profwatch && !prewatch) break;
        if (progmode && !handed) {   /* follow the player: badge stays while it plays */
            char want[12], got[40]; const char *pf = rf(run_slot, ".prog");
            int k, mine, npx = progpx, nst = progstart, force = 0;
            long f, r;
            want[utoa((u32)playpid, want)] = 0;
            mine = owns(rf(run_slot, ""), want);
            if (!mine) { mine = owns(PAT_PLAY, want); pf = PAT_PROG; }
            if (mine) {
                playseen = 1;
                if (until < t + 300) until = t + 300;
                f = sys(SYS_open, (long)pf, 0, 0, 0, 0, 0);
                if (f >= 0) {
                    r = sys(SYS_read, f, (long)got, sizeof(got) - 1, 0, 0, 0);
                    sys(SYS_close, f, 0, 0, 0, 0, 0);
                    if (r > 0 && got[0] == 'S') { nst = 1; npx = 0; }
                    else if (r > 2 && got[0] == 'P') {
                        u32 t0 = 0, pl = 0, el;
                        got[r] = 0;
                        for (k = 2; got[k] >= '0' && got[k] <= '9'; k++) t0 = t0 * 10 + (u32)(got[k] - '0');
                        for (k++; got[k] >= '0' && got[k] <= '9'; k++) pl = pl * 10 + (u32)(got[k] - '0');
                        if (got[k] == ' ') {   /* patrol: step i of n */
                            u32 si = 0, sn = 0; int q = 0;
                            const char *tx = patloop ? "Loop: " : "Step ";
                            for (k++; got[k] >= '0' && got[k] <= '9'; k++) si = si * 10 + (u32)(got[k] - '0');
                            for (k++; got[k] >= '0' && got[k] <= '9'; k++) sn = sn * 10 + (u32)(got[k] - '0');
                            while (*tx) prognote[q++] = *tx++;
                            q += utoa(si, prognote + q); prognote[q++] = ' '; prognote[q++] = 'o'; prognote[q++] = 'f'; prognote[q++] = ' ';
                            q += utoa(sn, prognote + q); prognote[q] = 0;
                            if (si != lastsi) { lastsi = si; force = 1; }   /* repaint for the new step */
                        }
                        el = now_ms() - t0;
                        if (el > pl) el = pl;
                        nst = 0; npx = (int)udiv(el * 168, pl ? pl : 1);
                    }
                }
            } else if (playseen || t >= 2000) { progmode = 0; until = t; }   /* playback over: Finished/Stopped badge follows */
            if (force || npx != progpx || nst != progstart) { progpx = npx; progstart = nst; paint(on, fail, 0); }
        }
        if (livewarn && !handed) { int w = 520 - (int)(((now_ms() - tstart) * 177) >> 10); live_bar(w < 0 ? 0 : w & ~3); }
        if (prewatch) {   /* runs even off screen: a preset must never be lost */
            u32 tr = now_ms() - tstart; int slow = tr >= PRE_MS && exists(PAT_HOLD);
            if (slow || !exists(PAT_HOLD)) {
                prewatch = 0; holdbar = -1;
                if (slow) {
                    static const char *w = "Slow move "; int k = 0; u32 s = slow_secs();
                    while (w[k]) { prognote[k] = w[k]; k++; }
                    k += utoa(s, prognote + k); prognote[k++] = ' '; prognote[k++] = 's'; prognote[k] = 0;
                    logres("    slow move\n");
                    sys(SYS_unlink, (long)PAT_PROG, 0, 0, 0, 0, 0);
                    progmode = 1; progstart = 0; progpx = 0; playseen = 0;
                }
                playpid = sys(SYS_fork, 0, 0, 0, 0, 0, 0);
                if (playpid == 0) {
                    int rc = 0;
                    sys(SYS_setsid, 0, 0, 0, 0, 0, 0);
                    sel_halt();
                    if (slow) rc = slow_play(presetnum, prekey, slow_secs() * 1000);
                    if (slow && rc) logres("    camera did not answer, normal move\n");
                    if ((!slow || rc) && corr_go(presetnum)) rc = 0;
                    else if (!slow || rc) rc = type_preset(presetnum, (unsigned char)hexbyte(argv[3]), argc > 4 ? (unsigned char)hexbyte(argv[4]) : 0);
                    sys(SYS_exit, rc, 0, 0, 0, 0, 0);
                }
                if (until < t + 1500) until = t + 1500;
                if (!handed) paint(on, fail, 0);
            } else {
                if (tr >= 180) { int nb = (int)(((tr - 180) * 488) >> 10); if (nb > 200) nb = 200; if (nb != holdbar) { holdbar = nb; if (!handed) paint(on, fail, 0); } }
                if (until < t + 300) until = t + 300;
            }
        }
        if (patwatch && !handed) {   /* pattern/patrol number key: tap = once, hold = loop (real time: redraws slow the loop) */
            u32 tr = now_ms() - tstart;
            if (!exists(PAT_HOLD)) {
                patwatch = 0;
                if (holdbar >= 0) { holdbar = -1; paint(on, fail, 0); }
            } else if (tr >= HOLD_MS) {
                loop_set(1);
                logres("    loop\n");
                patwatch = 0; patloop = 1; holdbar = -1;
                if (until < t + 1500) until = t + 1500;
                paint(on, fail, 0);
            } else if (tr >= 150) {
                holdbar = (int)(((tr - 150) * 315) >> 10);
                paint(on, fail, 0);
            }
        }
        if (focuswatch && !handed) {   /* FOCUS+/- badge: while held, then "Manual focus" */
            if (exists(FOCUS_HOLD)) { if (until < t + 600) until = t + 600; }
            else { focuswatch = 0; c_note = "Manual focus"; paint(on, fail, 0); until = t + 1500; }
        }
        if (profwatch) {   /* 0.2 s have passed already */
            u32 tr = now_ms() - tstart;
            if (!exists(MENU_HOLD)) { profwatch = 0; until = t; }
            else if (tr >= PROF_MS) { wr_text(PROF_MODE, "L\n", 0, 0); profwatch = 0; until = t; }
            else {
                int nb = (int)((tr * 410) >> 10);   /* 500 ms -> 200 px */
                if (nb != holdbar) { holdbar = nb; if (!handed) paint(on, fail, 0); }
                if (until < t + 300) until = t + 300;
            }
        }
        if (homewatch) {   /* runs even off screen: the decision must not depend on the badge being shown */
            u32 tr = now_ms() - tstart;
            if (!exists(HOME_HOLD)) {
                homewatch = 0; homemode = 3; holdbar = -1;
                logres("SET HOME not changed (let go early)\n");
                if (!handed) paint(on, fail, 0);
                until = t + 1500;
            } else if (tr >= HOME_MS) {
                long tty = sys(SYS_open, (long)"/dev/ttyAMA2", 2 | 0400, 0, 0, 0, 0);
                homewatch = 0; holdbar = -1; c_label = "SET HOME";
                if (tty >= 0) {
                    type_lock(); press(tty, 0x19); type_unlock();
                    sys(SYS_close, tty, 0, 0, 0, 0, 0);
                    logres("SET HOME (held)\n");
                    save_ask(HOMEP, 300);   /* also notes where home is, for Quick Align */
                } else { homemode = 0; camnum = 1; save_state(3, "Try again"); logres("SET HOME failed (panel)\n"); }
                if (!handed) paint(on, fail, 0);
                until = t + 1500;
            } else {
                int nb = (int)((tr * 205) >> 10);   /* 1000 ms -> 200 px */
                if (nb != holdbar) { holdbar = nb; if (!handed) paint(on, fail, 0); }
                if (until < t + 300) until = t + 300;
            }
        }
        if (savepid > 0) {   /* saving: the camera's answer decides */
            int st = 0; long r = sys(SYS_wait4, savepid, (long)&st, 1 /* WNOHANG */, 0, 0, 0);
            if (r == savepid || r < 0) {
                int rc = r < 0 ? 1 : (st & 0x7f) ? 1 : (st >> 8) & 0xff;
                savepid = 0;
                if (!rc) save_state(2, c_label[0] == 'S' ? "Home position set" : "Position stored");
                else save_state(3, rc == 2 ? "No camera selected" : "No answer from camera");
                if (!handed) paint(on, fail, 0);
                until = t + (rc ? 3500 : 1500);
            } else if (until < t + 300) until = t + 300;
        }
        if (holdwatch && !handed) {
            if (!exists(HOLD)) {
                holdwatch = 0;
                if (holdbar >= 0) { holdbar = -1; paint(on, fail, 0); }
            } else if (t >= HOLD_MS) {
                /* held long enough: hand over to an all-cameras badge */
                char *aa[4], *env[2];
                long c;
                holdwatch = 0;
                holdbar = 200; paint(on, fail, 0);
                aa[0] = (char *)"ptzosd"; aa[1] = (char *)(on ? "on" : "off"); aa[2] = (char *)"all"; aa[3] = 0;
                env[0] = (char *)"PATH=/bin:/sbin:/usr/bin:/usr/sbin"; env[1] = 0;
                c = sys(SYS_fork, 0, 0, 0, 0, 0, 0);
                if (c == 0) { sys(SYS_execve, (long)"/mnt/mtd/oem/bin/ptzosd", (long)aa, (long)env, 0, 0, 0); sys(SYS_exit, 127, 0, 0, 0, 0, 0); }
            } else if (t >= 150) {
                holdbar = (int)(((t - 150) * 315) >> 10);   /* 650 ms -> 200 px, no division */
                paint(on, fail, 0);
            }
        }
        if (allmode && !done) {
            int c, pending = 0;
            for (c = 0; c < alltotal; c++) {
                int st = 0; long r;
                if (pids[c] <= 0) continue;
                r = sys(SYS_wait4, pids[c], (long)&st, 1 /* WNOHANG */, 0, 0, 0);
                if (r == pids[c] || r < 0) {
                    char ip[16]; int k;
                    for (k = 0; k < 15 && urls[c][7 + k] && urls[c][7 + k] != '/'; k++) ip[k] = urls[c][7 + k];
                    ip[k] = 0;
                    pids[c] = 0;
                    if (r > 0 && (st & 0xffff) == 0) { allok++; remember(urls[c], on); logres("    ok "); }
                    else logres("    FAIL ");
                    logres(ip); logres(on ? " (on)\n" : " (off)\n");
                } else pending++;
            }
            if (!pending) {
                done = 1; alldone = 1; fail = allok < alltotal;
                if (!handed) paint(on, fail, 0);
                until = t + (fail ? 3000 : 1500);
            } else if (t + 100 >= until) until = t + 150;
        } else if (!done) {
            int st = 0;
            long r = sys(SYS_wait4, pid, (long)&st, 1 /* WNOHANG */, 0, 0, 0);
            if (r == pid || r < 0) {
                done = 1;
                if (r == pid && (st & 0xffff) == 0) {
                    logres("    ok\n");
                    remember(argv[2], on);
                    until = t + 1500;
                } else {
                    logres("    FAIL (camera did not answer)\n");
                    if (!handed) paint(on, 1, 0);
                    until = t + 3000;
                }
            } else if (t + 100 >= until) {
                until = t + 150;   /* keep waiting for wget (it times out at 3 s) */
            }
        }
        msleep(handed ? 50 : 6);
        tstep = now_ms() - tlast; tlast += tstep;
        if (tstep > 300) tstep = 16;      /* the clock was set meanwhile */
    }

    if (!handed) { if (newer()) { if (hand_over()) unpaint(); } else fade_out(); }
    sys(SYS_munmap, (long)fb, (long)len, 0, 0, 0, 0);
    sys(SYS_close, fd, 0, 0, 0, 0, 0);
    if (!handed) sys(SYS_unlink, (long)LOCK, 0, 0, 0, 0, 0);
    ticket_done();
    return 0;
}

__attribute__((naked, noreturn)) void _start(void)
{
    __asm__ volatile(
        "ldr r0, [sp]\n"
        "add r1, sp, #4\n"
        "bl cmain\n"
        "mov r7, #1\n"
        "svc 0\n");
}
