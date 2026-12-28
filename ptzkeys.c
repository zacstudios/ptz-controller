/*
 * Button-to-auto-tracking bridge for the Zowietek/SMTAV YCS-31DP (S3) controller.
 * Loaded into the controller's Qt UI with LD_PRELOAD. It only watches the
 * button-panel serial port (/dev/ttyAMA2); every byte is passed through unchanged.
 *
 *   F1  -> http://<selected camera>/cgi-bin/param.cgi?set_overlay&autotracking&on
 *   F2  -> http://<selected camera>/cgi-bin/param.cgi?set_overlay&autotracking&off
 *   F1/F2 held 0.8 s -> the same for every camera in the list. The press itself switches the
 *         selected camera at once; ptzosd fills a bar on the badge while the key is held
 *         (/tmp/ptzhold exists) and switches to all cameras when it is full.
 *   M1  -> select camera 1 (types CAM, 1, ENTER);  M2 -> select camera 2
 *
 * Selected camera: worked out by ptzosd (/tmp/ptzsel from M1/M2/keypad, or LastConnectDev).
 * Each press is logged to /tmp/ptzkeys.log (RAM, cleared on reboot), then
 * /mnt/mtd/oem/bin/ptzosd shows a green ON / grey OFF badge, or red NO CAM
 * when the camera did not answer.
 */

typedef unsigned long size_t;
typedef long ssize_t;
typedef int pid_t;

extern void *dlsym(void *, const char *);
extern pid_t fork(void);
extern pid_t waitpid(pid_t, int *, int);
extern int open(const char *, int, ...);
extern int close(int);
extern ssize_t write(int, const void *, size_t);
extern ssize_t readlink(const char *, char *, size_t);
extern int execve(const char *, char *const[], char *const[]);
extern void _exit(int);
extern int unlink(const char *);
extern int gettimeofday(void *, void *);
static void corner_num(const char *label, int v);
static void corner_end(void);
#define HOLD_FILE "/tmp/ptzhold"   /* exists while F1/F2 is down; ptzosd watches it */

#define RTLD_NEXT ((void *)-1L)
#define RTLD_DEFAULT ((void *)0)
#define O_RDONLY 0
#define O_WRONLY 01
#define O_CREAT 0100
#define O_APPEND 02000
#define O_TRUNC 01000

static ssize_t (*real_read_fn)(int, void *, size_t);
static unsigned char key_down[256];
static unsigned char win[6];
static int win_len;
static int cam_entry = -1;   /* digits typed after CAM, -1 = not in a CAM entry */
static unsigned int cam_t;   /* when the last key of that entry went down (ms) */
static int set_entry = -1;   /* digits typed after SET PRESET, -1 = not in one */

/* ---- preset mode: CALL PRESET locks in, then each number key recalls that preset ----
 * Key codes come from /mnt/mtd/oem/etc/ptzkeys.map (read at each press, so it can be changed
 * without a restart), lines of hex codes:
 *   callpreset 05          the key that turns preset mode on/off
 *   zero 24                the 0 key
 *   stay 21 22 27 28 ...   keys that work normally without leaving preset mode
 * Any other key leaves preset mode and does its normal job. Without the file the defaults below apply. */
#define MAP_FILE    "/mnt/mtd/oem/etc/ptzkeys.map"
/* call modes: 1 preset, 2 patrol, 3 pattern; the file of the active one exists (ptzosd shows its banner) */
static const char *const mode_file[5] = { 0, "/tmp/ptzpreset", "/tmp/ptzpatrol", "/tmp/ptzpattern", "/tmp/ptzscene" };
static const char *const mode_name[5] = { 0, "preset", "patrol", "pattern", "scene" };   /* 4: hold CALL PRESET */
#define KEY_TAG 0x5a   /* byte 4 of keys typed by ptzosd (the panel sends 0): pass them through */
static int call_mode;   /* 0 = off, else 1..3 as above */
static int key_callpreset = -1, key_zero = -1;
#define KEY_CALLPATROL  0x0a
#define KEY_CALLPATTERN 0x12
static unsigned char key_stay[256];
static unsigned char blocked[256];   /* press was hidden from the screen program: hide its release too */

static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }

static void log_line(const char *a, const char *b)
{
    int fd = open("/tmp/ptzkeys.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd < 0)
        return;
    write(fd, a, slen(a));
    write(fd, b, slen(b));
    write(fd, "\n", 1);
    close(fd);
}

static int is_panel_fd(int fd)
{
    char path[32] = "/proc/self/fd/";
    char target[32];
    const char want[] = "/dev/ttyAMA2";
    static const int pow10[4] = { 1000, 100, 10, 1 };
    int p = 14, k, started = 0, i, v = fd;
    ssize_t n;

    if (fd < 0 || fd > 9999)
        return 0;
    for (k = 0; k < 4; k++) {
        int digit = 0;
        while (v >= pow10[k]) { v -= pow10[k]; digit++; }
        if (digit || started || k == 3) { path[p++] = (char)('0' + digit); started = 1; }
    }
    path[p] = 0;
    n = readlink(path, target, sizeof(target) - 1);
    if (n != (ssize_t)(sizeof(want) - 1))
        return 0;
    for (i = 0; i < n; i++)
        if (target[i] != want[i])
            return 0;
    return 1;
}

/* ptzosd works out the selected camera, logs the request, shows the badge and sends it. */
static void run_request(int turn_on, int all)
{
    char *argv[4];
    char *envp[2];
    argv[0] = (char *)"ptzosd";
    argv[1] = (char *)(turn_on ? "on" : "off");
    argv[2] = (char *)(all ? "all" : "key");   /* key: selected camera, all if held */
    argv[3] = 0;
    envp[0] = (char *)"PATH=/bin:/sbin:/usr/bin:/usr/sbin";
    envp[1] = 0;
    execve("/mnt/mtd/oem/bin/ptzosd", argv, envp);
    _exit(24);
}

/* Keypad CAM <digits> ENTER: tell ptzosd which camera was chosen. */

/* When the UI starts, launch the tracking-dot helper (it exits if one already runs). */
__attribute__((constructor)) static void start_dot(void)
{
    { int i; for (i = 1; i <= 4; i++) unlink(mode_file[i]); }   /* no mode is on after a restart: no old label */
    pid_t first = fork();
    if (first == 0) {
        if (fork() == 0) {
            char *argv[3];
            char *envp[2];
            argv[0] = (char *)"ptzosd";
            argv[1] = (char *)"dot";
            argv[2] = 0;
            envp[0] = (char *)"PATH=/bin:/sbin:/usr/bin:/usr/sbin";
            envp[1] = 0;
            execve("/mnt/mtd/oem/bin/ptzosd", argv, envp);
        }
        _exit(0);
    }
    if (first > 0)
        waitpid(first, 0, 0);
}

/* M1/M2: select camera 1/2 by typing CAM, <n>, ENTER (done by ptzosd). */
static void select_camera(int n)
{
    pid_t first = fork();
    if (first == 0) {
        if (fork() == 0) {
            char *argv[4];
            char *envp[2];
            argv[0] = (char *)"ptzosd";
            argv[1] = (char *)"cam";
            argv[2] = (char *)(n == 1 ? "1" : "2");
            argv[3] = 0;
            envp[0] = (char *)"PATH=/bin:/sbin:/usr/bin:/usr/sbin";
            envp[1] = 0;
            log_line(n == 1 ? "M1 " : "M2 ", n == 1 ? "select camera 1" : "select camera 2");
            execve("/mnt/mtd/oem/bin/ptzosd", argv, envp);
        }
        _exit(0);
    }
    if (first > 0)
        waitpid(first, 0, 0);
}

/* run "ptzosd <arg>" in the background (double fork) */
static void run_simple(const char *arg)
{
    pid_t first = fork();
    if (first == 0) {
        if (fork() == 0) {
            char *argv[3];
            char *envp[2];
            argv[0] = (char *)"ptzosd"; argv[1] = (char *)arg; argv[2] = 0;
            envp[0] = (char *)"PATH=/bin:/sbin:/usr/bin:/usr/sbin"; envp[1] = 0;
            execve("/mnt/mtd/oem/bin/ptzosd", argv, envp);
        }
        _exit(0);
    }
    if (first > 0)
        waitpid(first, 0, 0);
}

static void trigger_request(int turn_on, int all)
{
    /* Double fork so the UI never waits on the network and leaves no zombies. */
    pid_t first = fork();
    if (first == 0) {
        pid_t worker = fork();
        if (worker == 0)
            run_request(turn_on, all);
        _exit(0);
    }
    if (first > 0)
        waitpid(first, 0, 0);
}

/* Panel key codes run row by row, 8 per row (captured 2026-12-21):
 *   01 SET PRESET  02 CALL PRESET  03 EXIT     04 SEARCH  05 LIST  06 MENU      07 ZOOM+  08 ZOOM-
 *   09 SET PATROL  0a CALL PATROL  0b 1        0c 2       0d 3     0e PREVIOUS  0f FOCUS+ 10 FOCUS-
 *   11 SET PATTERN 12 CALL PATTERN 13 4        14 5       15 6     16 NEXT      17 IRIS+  18 IRIS-
 *   19 SET HOME    1a CALL HOME    1b 7        1c 8       1d 9     1e CLEAR     1f AUTO FOCUS 20 AUTO IRIS
 *   21 M1          22 M2           23 CAM      24 0       25 .     26 ENTER     27 F1     28 F2
 * Returns 0..9 for a number key, -1 otherwise. */
static int key_digit(int k)
{
    switch (k) {
    case 0x0b: return 1; case 0x0c: return 2; case 0x0d: return 3;
    case 0x13: return 4; case 0x14: return 5; case 0x15: return 6;
    case 0x1b: return 7; case 0x1c: return 8; case 0x1d: return 9;
    case 0x24: return 0;
    }
    return -1;
}
static int hexd(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
static void load_map(void)
{
    static char m[512];
    int fd = open(MAP_FILE, O_RDONLY), n, i, word = 0, v = -1, w;
    /* defaults: CALL PRESET; zoom, focus, iris, auto focus/iris, previous/next keep preset mode */
    static const unsigned char stay_def[] = { 0x07, 0x08, 0x0f, 0x10, 0x17, 0x18, 0x1f, 0x20, 0x0e, 0x16, 0x25 /* . (grid) */ };
    key_callpreset = 0x02; key_zero = 0x24;
    for (i = 0; i < 256; i++) key_stay[i] = 0;
    for (i = 0; i < (int)sizeof(stay_def); i++) key_stay[stay_def[i]] = 1;
    if (fd < 0) return;   /* the map file only overrides these */
    n = (int)real_read_fn(fd, m, sizeof(m) - 1);
    close(fd);
    if (n <= 0) return;
    m[n] = 0;
    /* word: 1 callpreset, 2 zero, 3 stay; a hex number after it is a key code */
    for (i = 0; i < n; i++) {
        char c = m[i];
        if (c == 'c' && m[i + 1] == 'a') { word = 1; while (i < n && m[i] != ' ') i++; continue; }
        if (c == 'z' && m[i + 1] == 'e') { word = 2; while (i < n && m[i] != ' ') i++; continue; }
        if (c == 's' && m[i + 1] == 't') { word = 3; while (i < n && m[i] != ' ') i++; continue; }
        if (c == '#') { while (i < n && m[i] != '\n') i++; word = 0; continue; }
        if (c == '\n') { word = 0; continue; }
        if ((w = hexd(c)) >= 0 && (i + 1 >= n || hexd(m[i + 1]) < 0) && i > 0 && hexd(m[i - 1]) >= 0) {
            v = hexd(m[i - 1]) * 16 + w;
            if (word == 1) key_callpreset = v;
            else if (word == 2) key_zero = v;
            else if (word == 3) key_stay[v] = 1;
        }
    }
}
static void set_call_mode(int m)
{
    int i;
    call_mode = m;
    for (i = 1; i <= 4; i++) if (i != m) unlink(mode_file[i]);
    unlink("/tmp/ptzscene.arm");
    if (m) { int fd = open(mode_file[m], O_WRONLY | O_CREAT, 0644); if (fd >= 0) close(fd); }
    log_line("CALL MODE ", m ? mode_name[m] : "off");
}
static int call_key(int m) { return m == 1 ? key_callpreset : m == 2 ? KEY_CALLPATROL : KEY_CALLPATTERN; }
/* ptzosd types CALL PRESET|PATROL|PATTERN, n, ENTER and shows the badge */
static void recall_number(int n)
{
    int m = call_mode;
    pid_t first = fork();
    if (first == 0) {
        if (fork() == 0) {
            static char num[4], code[4], zcode[4];
            const char hx[] = "0123456789abcdef";
            char *argv[6];
            char *envp[2];
            int ck = call_key(m);
            num[0] = (char)('0' + (n >= 10 ? 1 : n)); num[1] = n >= 10 ? '0' : 0; num[2] = 0;
            code[0] = hx[(ck >> 4) & 15]; code[1] = hx[ck & 15]; code[2] = 0;
            zcode[0] = hx[(key_zero >> 4) & 15]; zcode[1] = hx[key_zero & 15]; zcode[2] = 0;
            argv[0] = (char *)"ptzosd"; argv[1] = (char *)mode_name[m]; argv[2] = num; argv[3] = code;
            argv[4] = n >= 10 ? zcode : 0; argv[5] = 0;
            envp[0] = (char *)"PATH=/bin:/sbin:/usr/bin:/usr/sbin"; envp[1] = 0;
            execve("/mnt/mtd/oem/bin/ptzosd", argv, envp);
        }
        _exit(0);
    }
    if (first > 0)
        waitpid(first, 0, 0);
}

/* ---- controller-side pattern recording (any camera; ptzosd does the rest) ----
 * SET PATTERN -> "SET PATTERN #" banner; a number n -> ptzosd patstart n saves the start point
 * (preset 90+n) and recording begins: joystick frames (FF 02 pan/tilt, FF 03 zoom twist) and
 * ZOOM/FOCUS key frames are kept with their times. ENTER or SET PATTERN saves (ptzosd patsave n),
 * EXIT cancels; other keys are ignored meanwhile. Any key press stops a pattern that is playing. */
#define PAT_ARM  "/tmp/ptzpatarm"
#define PAT_REC  "/tmp/ptzrec"
#define PAT_PLAY "/tmp/ptzplay"
#define PAT_TMP  "/tmp/ptzpat.rec"
#define PAT_HOLD "/tmp/ptzhold.pat"   /* number key held in pattern mode (hold 0.8 s = loop) */
#define PAT_MAX  3000
static int pat_state;   /* 0 idle, 1 waiting for the number, 2 recording */
static int pat_n, pat_cnt;
static unsigned long pat_t0;
static unsigned char pat_buf[PAT_MAX * 10];
static unsigned char pat_kdown[256];
static unsigned long ms_now(void)
{
    long tv[2];
    gettimeofday(tv, 0);
    return (unsigned long)tv[0] * 1000UL + (unsigned long)(((unsigned long long)(unsigned long)tv[1] * 4294968ULL) >> 32);
}
static void slow_by(const char *c) { int fd = open("/tmp/ptzslowby", O_WRONLY | O_CREAT | O_TRUNC, 0644); if (fd >= 0) { write(fd, c, 1); close(fd); } }
static void touch(const char *p) { int fd = open(p, O_WRONLY | O_CREAT, 0644); if (fd >= 0) close(fd); }
static void run_num(const char *cmd, int n)   /* ptzosd <cmd> <n>, in the background */
{
    pid_t first = fork();
    if (first == 0) {
        if (fork() == 0) {
            static char num[5];
            char *argv[4];
            char *envp[2];
            {   /* 1..999 without division */
                int hu = 0, te = 0, k = 0;
                while (n >= 100) { n -= 100; hu++; }
                while (n >= 10) { n -= 10; te++; }
                if (hu) num[k++] = (char)('0' + hu);
                if (hu || te) num[k++] = (char)('0' + te);
                num[k++] = (char)('0' + n); num[k] = 0;
            }
            argv[0] = (char *)"ptzosd"; argv[1] = (char *)cmd; argv[2] = num; argv[3] = 0;
            envp[0] = (char *)"PATH=/bin:/sbin:/usr/bin:/usr/sbin"; envp[1] = 0;
            execve("/mnt/mtd/oem/bin/ptzosd", argv, envp);
        }
        _exit(0);
    }
    if (first > 0)
        waitpid(first, 0, 0);
}
static void pat_add(const unsigned char *f)
{
    unsigned long t = ms_now() - pat_t0;
    unsigned char *r;
    int i;
    if (pat_cnt >= PAT_MAX) return;
    r = pat_buf + pat_cnt * 10;
    r[0] = (unsigned char)t; r[1] = (unsigned char)(t >> 8); r[2] = (unsigned char)(t >> 16); r[3] = (unsigned char)(t >> 24);
    for (i = 0; i < 6; i++) r[4 + i] = f[i];
    if (f[1] == 0x01) pat_kdown[f[2]] = f[3];
    pat_cnt++;
}
static void pat_finish(int keep)
{
    unlink(PAT_REC);
    unlink(PAT_ARM);
    if (pat_state == 2 && keep) {
        static const unsigned char s2[6] = { 0xff, 0x02, 0x01, 0x00, 0x00, 0x03 }, s3[6] = { 0xff, 0x03, 0x01, 0x00, 0x00, 0x04 };
        int fd, k;
        if (pat_cnt >= PAT_MAX) pat_cnt = PAT_MAX - 6;
        for (k = 0; k < 256; k++)
            if (pat_kdown[k]) { unsigned char f[6]; f[0] = 0xff; f[1] = 1; f[2] = (unsigned char)k; f[3] = 0; f[4] = 0; f[5] = (unsigned char)(1 + k); pat_add(f); }
        pat_add(s2); pat_add(s3);
        unlink(PAT_TMP);   /* never an older recording under this number */
        fd = open(PAT_TMP, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) {
            write(fd, "PTZPAT2\n", 8);
            write(fd, pat_buf, (size_t)(pat_cnt * 10));
            close(fd);
        }
        run_num("patsave", pat_n);   /* also without a file: it then says NOT SAVED */
    } else {
        log_line("PATTERN ", pat_state == 2 ? "record cancelled" : "set cancelled");
        run_num("patcancel", pat_state == 2 ? pat_n : 0);
    }
    pat_state = 0;
}
/* ---- profile list on the screen: MENU held 0.7 s ----
 * MENU is hidden on the press; ptzosd profhold creates PROF_MODE if it is still down after 0.7 s. Released without
 * that: MENU is typed through (menus open on the release). While PROF_MODE exists, numbers, ENTER, EXIT and CLEAR go to
 * "ptzosd profkey <code>"; any other key closes the list and does its normal job. */
#define PROF_MODE "/tmp/ptzprofmode"
#define PROF_HOLD "/tmp/ptzhold.prof"
#define MENU_HOLD "/tmp/ptzhold.menu"
#define KEY_MENU  0x06
#define MENU_GO "/tmp/ptzmenu.go"   /* LIST / SEARCH: a menu screen is coming, ptzosd clears its overlays at once */
static int menu_tap;   /* MENU is down and its tap still belongs to the screen program */
static int is_there(const char *p) { int fd = open(p, O_RDONLY); if (fd < 0) return 0; close(fd); return 1; }
static int is_zoomfocus(int k) { return k == 0x07 || k == 0x08 || k == 0x0f || k == 0x10; }

/* ---- controller-run patrol setup ----
 * SET PATROL -> "SET PATROL" banner; a number n (1-9, 0 = 10) -> type preset numbers, ENTER after each;
 * SET PATROL (or ENTER with nothing typed) saves via "ptzosd patrolsave n"; CLEAR deletes the last digit
 * or step; EXIT cancels. ptzosd shows the steps so far on a SET PATROL n badge. */
#define PATROL_SET "/tmp/ptzpatrolset"
#define PATROL_TMP "/tmp/ptzpatrol.new"
#define PATROL_MAX 16
static int prl_state, prl_n, prl_cnt, prl_tl;
static int prl_steps[PATROL_MAX];
static char prl_td[3];
static int num_str(int v, char *b)   /* 0..255 -> text, no division */
{
    int h = 0, t = 0, k = 0;
    while (v >= 100) { v -= 100; h++; }
    while (v >= 10) { v -= 10; t++; }
    if (h) b[k++] = (char)('0' + h);
    if (h || t) b[k++] = (char)('0' + t);
    b[k++] = (char)('0' + v);
    b[k] = 0;
    return k;
}
static void run_argv(char **argv)   /* ptzosd <argv...> in the background */
{
    pid_t first = fork();
    if (first == 0) {
        if (fork() == 0) {
            char *envp[2];
            envp[0] = (char *)"PATH=/bin:/sbin:/usr/bin:/usr/sbin"; envp[1] = 0;
            execve("/mnt/mtd/oem/bin/ptzosd", argv, envp);
        }
        _exit(0);
    }
    if (first > 0)
        waitpid(first, 0, 0);
}
static void run_code(const char *cmd, int key)   /* ptzosd <cmd> <hex key code> */
{
    static char code[3];
    const char hx[] = "0123456789abcdef";
    char *argv[4];
    code[0] = hx[(key >> 4) & 15]; code[1] = hx[key & 15]; code[2] = 0;
    argv[0] = (char *)"ptzosd"; argv[1] = (char *)cmd; argv[2] = code; argv[3] = 0;
    run_argv(argv);
}
static int prl_list(char *b)   /* "1 2 1" */
{
    int i, k = 0;
    for (i = 0; i < prl_cnt; i++) { if (i) b[k++] = ' '; k += num_str(prl_steps[i], b + k); }
    b[k] = 0;
    return k;
}
static void prl_show(int cancelled)
{
    static char num[4], list[80], typed[4];
    char *argv[6];
    num_str(prl_n, num);
    prl_list(list);
    typed[0] = prl_tl > 0 ? prl_td[0] : 0; typed[1] = prl_tl > 1 ? prl_td[1] : 0; typed[2] = 0;
    argv[0] = (char *)"ptzosd"; argv[1] = (char *)"patrolset"; argv[2] = num;
    argv[3] = cancelled ? (char *)"-cancel" : list; argv[4] = typed; argv[5] = 0;
    run_argv(argv);
}
static int prl_typed(void) { int v = 0, i; for (i = 0; i < prl_tl; i++) v = v * 10 + (prl_td[i] - '0'); return v; }
static void prl_add(void)
{
    int v = prl_typed();
    if (prl_tl && v >= 1 && v <= 255 && prl_cnt < PATROL_MAX) prl_steps[prl_cnt++] = v;
    prl_tl = 0;
}
static void prl_finish(int keep)
{
    unlink(PATROL_SET);
    if (keep && prl_cnt) {
        static char list[80], num[4];
        char *argv[4];
        int fd, k = prl_list(list);
        list[k] = '\n';
        fd = open(PATROL_TMP, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) { write(fd, list, (size_t)(k + 1)); close(fd); }
        num_str(prl_n, num);
        argv[0] = (char *)"ptzosd"; argv[1] = (char *)"patrolsave"; argv[2] = num; argv[3] = 0;
        run_argv(argv);
    } else {
        log_line("PATROL ", "set cancelled");
        if (prl_state == 2) prl_show(1);
    }
    prl_state = 0;
}
/* a key pressed while setting up a patrol; returns 1 if it was used/ignored here */
static int prl_key(int key, int digit)
{
    int d = key_digit(key);
    if (key == 0x09 && prl_state == 0) {
        set_call_mode(0);
        prl_state = 1; touch(PATROL_SET);
        log_line("PATROL ", "set: waiting for number");
        return 1;
    }
    if (prl_state == 1) {
        if (digit > 0) {
            prl_n = digit; prl_cnt = 0; prl_tl = 0; prl_state = 2;
            log_line("PATROL ", "set: entering presets");
            prl_show(0);
        } else prl_finish(0);
        return 1;
    }
    /* prl_state == 2 */
    if (d >= 0) {
        if (prl_tl >= 2) prl_tl = 0;              /* presets go up to 99: a third digit starts over */
        if (!(prl_tl == 0 && d == 0)) prl_td[prl_tl++] = (char)('0' + d);
        prl_show(0);
    } else if (key == 0x26) {                      /* ENTER: add the step, or save when nothing typed */
        if (prl_tl) { prl_add(); prl_show(0); }
        else prl_finish(1);
    } else if (key == 0x09) {                      /* SET PATROL again: save */
        prl_add();
        prl_finish(1);
    } else if (key == 0x1e) {                      /* CLEAR: last digit, else last step */
        if (prl_tl) prl_tl--;
        else if (prl_cnt) prl_cnt--;
        prl_show(0);
    } else if (key == 0x03) prl_finish(0);         /* EXIT: cancel */
    return 1;                                      /* other keys are ignored meanwhile */
}

/* Panel frame: FF 01 <key> <state> <x> <sum>, sum = low byte of bytes 1..4;
 * state 1 = pressed, 0 = released. */
/* Joystick speed scaled by zoom: ptzosd's lens poller writes /tmp/ptzspeed (100 at wide .. 30 at full tele,
 * 100 if switched off). Pan speed is the high nibble of the speed byte, tilt the low nibble (seen in
 * recorded frames: left 10..50, up 01..03). Read at most every 0.3 s. */
#define HOME_FIX "/tmp/ptzhomefix"   /* made by ptzosd while CALL HOME must go to the corrected position (Quick Align) */
#define LIVE_FILE "/tmp/ptzlive"   /* made by ptzosd while the selected camera is live */
static int speed_pct = 100;
static unsigned int speed_t;
static unsigned char js_dir, js_spd;   /* the last pan/tilt frame as the stick sent it (0 = let go) */
static unsigned char tw_dir, tw_spd, zk_down;   /* the same for the zoom twist; the ZOOM key that is down (0 = none) */
static unsigned char js_new;   /* replacement speed byte for the frame just completed */
static void speed_load(void)
{
    unsigned int t = ms_now();
    char b[8]; int fd, n, v = 0, i;
    if (t - speed_t < 300) return;
    speed_t = t;
    fd = open("/tmp/ptzspeed", O_RDONLY);
    if (fd < 0) { speed_pct = 100; return; }
    n = (int)real_read_fn(fd, b, sizeof(b) - 1);
    close(fd);
    for (i = 0; i < n && b[i] >= '0' && b[i] <= '9'; i++) v = v * 10 + (b[i] - '0');
    speed_pct = (v >= 10 && v <= 100) ? v : 100;
    /* live on the vision mixer: at most 60 % of that. Never while a pattern plays or is recorded, it would end elsewhere */
    if (pat_state != 2 && is_there(LIVE_FILE) && !is_there(PAT_PLAY)) speed_pct = (speed_pct * 154) >> 8;
}
/* The screen program (v0.1.9) compares the wrong values: in the same direction it ignores a frame whose pan speed equals
 * the direction's number (left 2: speed 2, right 1: speed 1, diagonals 5-8) if the tilt speed is the same as before.
 * The camera then kept its old, faster speed. Another tilt speed makes it take the frame: pan alone does not use it,
 * on a diagonal it differs by one step. Patterns recorded before this fix play without it, as they were recorded
 * (ptzosd makes PLAY_FIX for "PTZPAT2" files). */
#define PLAY_FIX "/tmp/ptzplay.fix"
static unsigned char jo_dir, jo_tilt;   /* direction and tilt speed the screen program has */
static unsigned char js_out(unsigned char dir, unsigned char v)
{
    unsigned char p = v >> 4, t = v & 15;
    if (dir && v && dir == jo_dir && p == dir && t == jo_tilt && (!is_there(PAT_PLAY) || is_there(PLAY_FIX)))
        t = dir <= 2 ? (t ? 0 : 1) : t > 1 ? (unsigned char)(t - 1) : (unsigned char)(t + 1);
    jo_dir = dir; jo_tilt = t;
    return (unsigned char)((p << 4) | t);
}
static unsigned char scale_nib(unsigned char n)
{
    unsigned int v;
    if (!n) return 0;
    v = ((unsigned int)n * (unsigned int)speed_pct * 41u + 2048u) >> 12;   /* n * pct / 100, no division */
    return (unsigned char)(v < 1 ? 1 : v > 15 ? 15 : v);
}
/* The selected camera ignores moves and presets while it is tracking: "ptzosd trackwarn" says so on the
 * screen. It is only started when some camera is tracking (or F1 was just pressed), at most every 3 s. */
static unsigned int trk_warn_t, trk_on_t;
static void track_note(void)
{
    unsigned int t = (unsigned int)ms_now();
    char b[160]; int fd, n = 0, i, any = 0;
    if (t - trk_warn_t < 3000) return;
    fd = open("/tmp/ptztrackall", O_RDONLY);
    if (fd >= 0) { n = (int)real_read_fn(fd, b, sizeof(b)); close(fd); }
    for (i = 0; i + 2 < n; i++) if (b[i] == ' ' && b[i + 1] == '1' && b[i + 2] == '\n') any = 1;
    if (!any && t - trk_on_t > 4000) return;
    trk_warn_t = t;
    run_simple("trackwarn");
}
/* Patterns and patrols that talk to their cameras themselves (PAT_RUN ".0" to ".9", one per camera, see ptzosd.c) go on while
 * cameras are switched. Every other key ends the one of the selected camera: "ptzosd runkey" looks that up; it gets all that
 * run now, so that one started by this very key is left alone. Just after a camera was chosen the selection is still
 * changing, so keys do not count for a moment. */
#define PAT_RUN "/tmp/ptzrun"   /* exists once there has been one */
static void run_key(int key)
{
    static char pid[10][12], code[3], path[] = PAT_RUN ".0"; static unsigned int sw_t;
    const char hx[] = "0123456789abcdef";
    char *argv[14]; unsigned int t = (unsigned int)ms_now(); int s, k, fd, n = 3;
    if (!is_there(PAT_RUN)) return;
    for (s = 0; s < 10; s++) {
        path[sizeof(path) - 2] = (char)('0' + s);
        fd = open(path, O_RDONLY);
        if (fd < 0) continue;
        k = (int)real_read_fn(fd, pid[s], sizeof(pid[s]) - 1);
        close(fd);
        pid[s][k < 0 ? 0 : k] = 0;
        for (k = 0; pid[s][k] >= '0' && pid[s][k] <= '9'; k++) ;
        pid[s][k] = 0;
        if (k) argv[n++] = pid[s];
    }
    if (n == 3) return;
    if (key == 0x21 || key == 0x22 || key == 0x23 || key == 0x0e || key == 0x16 ||   /* M1, M2, CAM, PREVIOUS, NEXT */
        (cam_entry >= 0 && t - cam_t <= 10000 && (key_digit(key) >= 0 || key == 0x26))) { sw_t = t; return; }   /* CAM <n> ENTER */
    if (sw_t && t - sw_t < 800) return;
    code[0] = hx[(key >> 4) & 15]; code[1] = hx[key & 15]; code[2] = 0;
    argv[0] = (char *)"ptzosd"; argv[1] = (char *)"runkey"; argv[2] = code; argv[n] = 0;
    run_argv(argv);
}
/* The ZOOM SPEED dial is a focus ring: its clicks are kept from the screen program and noted in RING, the faster the turn the
 * bigger the step; "ptzosd focusring" moves the lens. While ZOOM+ or ZOOM- is held it sets the zoom speed as before.
 * RING_OFF brings the old dial back. */
#define RING "/tmp/ptzring"
#define RING_OFF "/mnt/mtd/oem/etc/ptzring.off"
static int ring_click(int dir)   /* 1 = taken */
{
    static unsigned int last; static int ldir; unsigned int t = (unsigned int)ms_now(), gap = t - last; char c; int fd;
    if (dir != 1 && dir != 2) return 0;
    if (zk_down || is_there(RING_OFF)) return 0;
    c = (char)((dir == 1 ? 'A' : 'a') + (dir != ldir || gap > 150 ? 0 : gap > 80 ? 1 : gap > 40 ? 2 : 3));
    ldir = dir;
    fd = open(RING, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd >= 0) { write(fd, &c, 1); close(fd); }
    if (!last || gap > 1000) run_simple("focusring");   /* it stays for 2.5 s after the last click */
    last = t;
    return 1;
}
/* Returns the key of a frame completed by this byte, -2 for a pan/tilt frame whose speed byte should
 * become js_new, or -1. */
static int feed(unsigned char c)
{
    win[win_len++] = c;
    for (;;) {
        if (win_len > 0 && win[0] != 0xff) {
            int i; for (i = 1; i < win_len; i++) win[i - 1] = win[i]; win_len--;
            continue;
        }
        if (win_len >= 2 && win[1] != 0x01 && win[1] != 0x02 && win[1] != 0x03 && win[1] != 0x07) {
            int i; for (i = 1; i < win_len; i++) win[i - 1] = win[i]; win_len--;
            continue;
        }
        if (win_len < 6)
            return -1;
        if ((unsigned char)(win[1] + win[2] + win[3] + win[4]) != win[5]) {
            int i; for (i = 1; i < win_len; i++) win[i - 1] = win[i]; win_len--;
            continue;
        }
        {
            unsigned char key = win[2], state = win[3], tag = win[4];
            win_len = 0;
            if (win[1] == 0x07)   /* speed dials: 01 pan/tilt, 02 zoom; state 1 up, 2 down */
                return key == 0x02 && ring_click(state) ? 0x107 : -1;
            if (win[1] != 0x01) {   /* joystick: FF 02 pan/tilt, FF 03 zoom */
                if (win[1] == 0x02) { js_dir = win[3]; js_spd = win[4]; }
                if (win[1] == 0x03) { tw_dir = win[3]; tw_spd = win[4]; }
                if (win[3]) track_note();
                if (win[3] && is_there("/tmp/ptzslowrun") && is_there(PAT_PLAY)) {   /* joystick ends a slow preset move */
                    unlink(PAT_PLAY);
                }
                if (pat_state == 2) pat_add(win);   /* recorded as moved; scaled again when played */
                if (win[1] == 0x02) {
                    js_new = win[4];
                    if (win[4]) {
                        speed_load();
                        if (speed_pct < 100) js_new = (unsigned char)((scale_nib(win[4] >> 4) << 4) | scale_nib(win[4] & 15));
                    }
                    js_new = js_out(win[3], js_new);
                    if (js_new != win[4]) return -2;
                }
                return -1;
            }
            if (tag == KEY_TAG)
                return -1;   /* typed by ptzosd (M1/M2, preset recall): leave it alone */
            if (key == 0x19) {
                /* SET HOME: hidden from the screen program; ptzosd shows a filling bar and types SET HOME
                 * through itself only if the key is still down after 1 s (no accidental home change) */
                if (state == 1 && !key_down[key]) {
                    int hf = open("/tmp/ptzhold.home", O_WRONLY | O_CREAT, 0600);
                    if (hf >= 0) close(hf);
                    run_simple("homehold");
                    key_down[key] = 1;
                } else if (state == 0) {
                    unlink("/tmp/ptzhold.home");
                    key_down[key] = 0;
                }
                return key | 0x100;
            }
            if (state == 0 && blocked[key]) {   /* release of a key we hid: hide it too */
                if (key_digit(key) >= 0) unlink(PAT_HOLD);
                if (key_digit(key) >= 0 || key == 0x26) unlink(PROF_HOLD);
                if (key == KEY_MENU) {
                    unlink(MENU_HOLD);
                    if (menu_tap && !is_there(PROF_MODE)) run_code("key", KEY_MENU);
                    menu_tap = 0;
                }
                if (key_callpreset >= 0 && key == key_callpreset) {   /* held 0.7 s (ptzosd armed it): scene mode */
                    int af = open("/tmp/ptzscene.arm", O_RDONLY);
                    unlink("/tmp/ptzhold.cp");
                    if (af >= 0) { close(af); set_call_mode(4); }
                }
                blocked[key] = 0;
                key_down[key] = 0;
                return key | 0x100;
            }
            if (pat_state == 2 && is_zoomfocus(key)) pat_add(win);   /* zoom/focus keys are part of a pattern */
            if (key == 0x07 || key == 0x08) {   /* ZOOM+/-: still the screen program's; flag the hold so ptzosd
                                                  * reads the lens fast and the zoom bar moves smoothly */
                zk_down = state == 1 ? key : 0;
                if (state == 1) { int hz = open("/tmp/ptzzoom.hold", O_WRONLY | O_CREAT, 0600); if (hz >= 0) close(hz); }
                else if (state == 0) unlink("/tmp/ptzzoom.hold");
            }
            if (key == 0x17 || key == 0x18 || key == 0x20) {
                /* IRIS+ / IRIS- / AUTO IRIS: the screen program's iris keys switched the camera to full Manual
                 * exposure (nearly black picture) and ran the wrong way. ptzosd keeps the camera in Auto
                 * exposure and steps its exposure compensation instead; AUTO IRIS resets it. */
                if (state == 1 && !key_down[key]) { run_simple(key == 0x17 ? "irisopen" : key == 0x18 ? "irisclose" : "irisauto"); key_down[key] = 1; }
                else if (state == 0) key_down[key] = 0;
                return key | 0x100;
            }
            if (key == 0x1f) {
                /* AUTO FOCUS: the screen program's ONVIF auto-focus does not undo the manual focus left by the
                 * camera's own focus moves (FOCUS+/-), so ptzosd sends the camera's own auto-focus command */
                if (state == 1 && !key_down[key]) { run_simple("focusauto"); key_down[key] = 1; }
                else if (state == 0) key_down[key] = 0;
                return key | 0x100;
            }
            if (key == 0x0f || key == 0x10) {
                /* FOCUS+/FOCUS-: the cameras accept the screen program's ONVIF focus move but never move the
                 * lens, so ptzosd drives focus with the camera's own HTTP command while the key is held
                 * (FOCUS+ = far, FOCUS- = near); the frames are hidden from the screen program. */
                if (state == 1 && !key_down[key]) {
                    int hf = open("/tmp/ptzfocus.hold", O_WRONLY | O_CREAT, 0600);
                    if (hf >= 0) close(hf);
                    run_simple(key == 0x0f ? "focusfar" : "focusnear");
                    key_down[key] = 1;
                } else if (state == 0) {
                    unlink("/tmp/ptzfocus.hold");
                    key_down[key] = 0;
                }
                return key | 0x100;
            }
            if (state == 1 && !key_down[key]) {
                int digit = -1;
                load_map();
                digit = key_digit(key);
                if (digit == 0) digit = 10;   /* 0 key = preset 10 */
                if (key == 0x1a && is_there(PAT_PLAY) && !is_there(LIVE_FILE) && !is_there(HOME_FIX)) slow_by("m");   /* CALL HOME takes over */
                unlink(PAT_PLAY);   /* any key stops a slow preset move, or a pattern played through the panel */
                run_key(key);       /* a pattern or patrol that talks to its camera itself */
                if (!pat_state && !prl_state && is_there(PROF_MODE)) {   /* the profile list is open */
                    if (digit > 0 || key == 0x26 || key == 0x03 || key == 0x1e) {
                        if (digit > 0 || key == 0x26) touch(PROF_HOLD);
                        run_code("profkey", key);
                        key_down[key] = 1; blocked[key] = 1;
                        return key | 0x100;
                    }
                    if (!key_stay[key]) unlink(PROF_MODE);
                    if (key == KEY_MENU) { key_down[key] = 1; blocked[key] = 1; return key | 0x100; }   /* MENU again: just close */
                } else if (!pat_state && !prl_state && key == KEY_MENU) {
                    if (call_mode) set_call_mode(0);
                    set_entry = -1; cam_entry = -1;
                    menu_tap = 1; touch(MENU_HOLD);
                    run_simple("profhold");
                    key_down[key] = 1; blocked[key] = 1;
                    return key | 0x100;
                }
                if (key == 0x1a && !pat_state && !prl_state && (is_there(LIVE_FILE) || is_there(HOME_FIX))) {   /* live: ptzosd asks first; aligned: ptzosd moves the camera */
                    if (call_mode) set_call_mode(0);
                    if (cam_entry >= 0) corner_end();
                    set_entry = -1; cam_entry = -1;
                    run_simple("homelive");
                    key_down[key] = 1; blocked[key] = 1;
                    return key | 0x100;
                }
                if ((key == 0x09 && !pat_state) || prl_state) {   /* SET PATROL, and everything while setting one */
                    prl_key(key, digit);
                    key_down[key] = 1; blocked[key] = 1;
                    return key | 0x100;
                }
                if (key == 0x11 || pat_state) {   /* SET PATTERN, and everything while setting one */
                    if (pat_state == 2 && is_zoomfocus(key)) { key_down[key] = 1; return key; }
                    if (key == 0x11 && pat_state == 0) {
                        set_call_mode(0);
                        pat_state = 1; touch(PAT_ARM);
                        log_line("PATTERN ", "set: waiting for number");
                    } else if (pat_state == 1 && digit > 0) {
                        pat_n = digit; pat_cnt = 0;
                        for (digit = 0; digit < 256; digit++) pat_kdown[digit] = 0;
                        unlink(PAT_ARM); touch(PAT_REC);
                        run_num("patstart", pat_n);   /* start point = preset 90+n */
                        pat_t0 = ms_now();
                        pat_state = 2;
                    } else if (pat_state == 2 && (key == 0x26 || key == 0x11))
                        pat_finish(1);   /* ENTER / SET PATTERN: save */
                    else if (key == 0x03 || pat_state == 1)
                        pat_finish(0);   /* EXIT (or a non-number while waiting): cancel */
                    /* while recording, other keys are ignored */
                    key_down[key] = 1; blocked[key] = 1;
                    return key | 0x100;
                }
                {
                    int m = (key_callpreset >= 0 && key == key_callpreset) ? 1 : key == KEY_CALLPATROL ? 2 : key == KEY_CALLPATTERN ? 3 : 0;
                    if (m) {
                        set_call_mode(call_mode == m || (m == 1 && call_mode == 4) ? 0 : m);   /* same key again: off; another CALL key: switch */
                        if (m == 1) { touch("/tmp/ptzhold.cp"); run_simple("scenehold"); }   /* held 0.7 s: scene mode */
                        key_down[key] = 1; blocked[key] = 1;
                        return key | 0x100;
                    }
                }
                if (call_mode && digit > 0) {
                    if (call_mode != 4) touch(PAT_HOLD);   /* still held: patrol/pattern loop (0.8 s), preset slow move (0.6 s) */
                    recall_number(digit);   /* at once, on the press */
                    key_down[key] = 1; blocked[key] = 1;
                    return key | 0x100;
                }
                if (call_mode && !key_stay[key] && key != 0x21 && key != 0x22 && key != 0x27 && key != 0x28)
                    set_call_mode(0);   /* any other key: back to normal, and the key does its job */
            }
            if (state == 0) {
                /* F1/F2 released: ptzosd stops the hold-for-all countdown */
                if (key == 0x27 || key == 0x28) unlink(HOLD_FILE);
                if (key == 0x25) unlink("/tmp/ptzhold.dot");
                if (key == 0x1e) unlink("/tmp/ptzhold.clr");
                key_down[key] = 0;
            } else if (state == 1 && !key_down[key]) {
                key_down[key] = 1;
                if (key == 0x04 || key == 0x05) touch(MENU_GO);
                if (key == 0x07 || key == 0x08 || key == 0x1a) track_note();   /* ZOOM+/-, CALL HOME */
                if (key == 0x25) {   /* . : held 0.6 s toggles the framing grid; a tap still types . */
                    int hf = open("/tmp/ptzhold.dot", O_WRONLY | O_CREAT, 0600);
                    if (hf >= 0) close(hf);
                    run_simple("gridhold");
                }
                if (key == 0x1e) {   /* CLEAR: held 0.6 s switches the lens display (focus/zoom/exposure scales) */
                    int hf = open("/tmp/ptzhold.clr", O_WRONLY | O_CREAT, 0600);
                    if (hf >= 0) close(hf);
                    run_simple("lenshold");
                }
                /* follow CAM <digits> ENTER typed on the keypad (or injected for M1/M2) */
                /* follow SET PRESET <digits> ENTER: ptzosd notes the camera's exact position for that preset
                 * (patrol stops with a move speed glide there) */
                if (key == 0x01) set_entry = 0;
                else if (set_entry >= 0 && key_digit(key) >= 0 && set_entry < 100) set_entry = set_entry * 10 + key_digit(key);
                else if (set_entry > 0 && key == 0x26) { run_num("presetlearn", set_entry); set_entry = -1; }
                else if (set_entry == 0 && key == 0x26) { run_simple("presetnone"); set_entry = -1; }
                else set_entry = -1;
                /* CAM <digits> ENTER: hidden from the screen program, "ptzosd cam n" types it. A number that is not in
                 * the camera list then never reaches the screen program, which would close the picture. */
                if (cam_entry >= 0 && (unsigned int)ms_now() - cam_t > 10000) cam_entry = -1;   /* CAM long ago */
                if (key == 0x23 || (cam_entry >= 0 && (key_digit(key) >= 0 || key == 0x26))) {
                    cam_t = (unsigned int)ms_now();
                    if (key == 0x23) cam_entry = 0;
                    else if (key == 0x26) { if (cam_entry > 0) run_num("cam", cam_entry); cam_entry = -1; }
                    else if (cam_entry < 10) cam_entry = cam_entry * 10 + key_digit(key);
                    if (cam_entry >= 0) corner_num("CAMERA", cam_entry); else corner_end();   /* show what is typed */
                    blocked[key] = 1;
                    return key | 0x100;
                }
                if (cam_entry >= 0) corner_end();
                cam_entry = -1;
                if (key == 0x27 || key == 0x28) {
                    int hf = open(HOLD_FILE, O_WRONLY | O_CREAT, 0600);   /* held; removed on release */
                    if (hf >= 0) close(hf);
                    if (key == 0x27) { trk_on_t = (unsigned int)ms_now(); trk_warn_t = trk_on_t - 3000; }
                    trigger_request(key == 0x27, 0);   /* F1: tracking on, F2: off (selected camera) */
                }
                else if (key == 0x21)
                    select_camera(1);     /* M1: CAM 1 ENTER */
                else if (key == 0x22)
                    select_camera(2);     /* M2: CAM 2 ENTER */
            }
            return key;
        }
    }
}

/* Debug: while /tmp/ptzkeys.debug exists, log every panel read as hex. */
static void debug_log(size_t count, const unsigned char *b, ssize_t got)
{
    char line[600];
    const char hx[] = "0123456789abcdef";
    int p = 0, fd, i;
    size_t c = count;
    char num[12]; int nn = 0;
    fd = open("/tmp/ptzkeys.debug", O_RDONLY);
    if (fd < 0)
        return;
    close(fd);
    line[p++] = 'r'; line[p++] = 'e'; line[p++] = 'q'; line[p++] = ' ';
    if (c > 99999) c = 99999;
    do { size_t q = 0, r = c; while (r >= 10) { r -= 10; q++; } num[nn++] = (char)('0' + r); c = q; } while (c);
    while (nn) line[p++] = num[--nn];
    line[p++] = ':';
    for (i = 0; i < got && p < (int)sizeof(line) - 4; i++) {
        line[p++] = ' ';
        line[p++] = hx[b[i] >> 4];
        line[p++] = hx[b[i] & 15];
    }
    line[p] = 0;
    log_line("RAW ", line);
}

/* A stick or zoom key held still sends no new frames, so a camera that goes live meanwhile would keep its speed.
 * ptzosd then puts single bytes 0xFE into the panel's input (JS_AGAIN), some time apart. They are taken out here;
 * one that came alone is replaced by one frame: the held pan/tilt (at the speed that applies now), the held zoom
 * twist or the held ZOOM key, in turn. Nothing held: a frame with a wrong checksum, which the screen program ignores
 * (0 bytes would look like the end of the input).
 * Never more than one frame per read: the screen program handles 6 bytes per read and keeps the rest for the next
 * one, so an extra frame would make every later one, also "stop", one step late. */
#define JS_AGAIN 0xfe
static void js_again(unsigned char *o)
{
    static int turn; int k, go = 0;
    o[0] = 0xff; o[1] = 0x02; o[2] = 0x01; o[3] = o[4] = 0;
    if (pat_state != 2 && !is_there(PAT_PLAY))
        for (k = 0; k < 3 && !go; k++) {
            turn = turn >= 2 ? 0 : turn + 1;
            if (turn == 0 && js_dir && js_spd) {
                unsigned char v = js_spd;
                speed_t = ms_now() - 1000;   /* read the limit now */
                speed_load();
                if (speed_pct < 100) v = (unsigned char)((scale_nib(v >> 4) << 4) | scale_nib(v & 15));
                o[1] = 0x02; o[2] = 0x01; o[3] = js_dir; o[4] = js_out(js_dir, v); go = 1;
            } else if (turn == 1 && tw_dir) { o[1] = 0x03; o[2] = 0x01; o[3] = tw_dir; o[4] = tw_spd; go = 1; }
            else if (turn == 2 && zk_down) { o[1] = 0x01; o[2] = zk_down; o[3] = 1; o[4] = 0; go = 1; }
        }
    o[5] = (unsigned char)(o[1] + o[2] + o[3] + o[4]);
    if (!go) o[5] ^= 0xff;
}

ssize_t read(int fd, void *buf, size_t count)
{
    ssize_t got, i, m;
    int again = 0;

    if (!real_read_fn)
        real_read_fn = (ssize_t (*)(int, void *, size_t))dlsym(RTLD_NEXT, "read");
    if (!real_read_fn)
        return -1;

    got = real_read_fn(fd, buf, count);
    if (got > 0 && is_panel_fd(fd)) {
        debug_log(count, (const unsigned char *)buf, got);
        unsigned char *b = (unsigned char *)buf;
        for (i = 0; i < got; i++) {
            int key;
            while (i < got && b[i] == JS_AGAIN && !(win_len == 5 && (unsigned char)(win[1] + win[2] + win[3] + win[4]) == JS_AGAIN)) {
                for (m = i + 1; m < got; m++) b[m - 1] = b[m];
                got--; again = 1;
            }
            if (i >= got) break;
            key = feed(b[i]);
            if (key == -2) {   /* slower pan/tilt when zoomed in: new speed byte, new checksum */
                if (i >= 5 && b[i - 5] == 0xff && b[i - 4] == 0x02) {
                    b[i - 1] = js_new;
                    b[i] = (unsigned char)(b[i - 4] + b[i - 3] + b[i - 2] + b[i - 1]);
                }
                continue;
            }
            /* F1/F2 belong to auto-tracking only, and keys used by preset mode are handled
             * here: break the checksum of their frames (press and release) so the screen
             * program discards them (no factory Auto Iris on F1/F2). */
            if (key >= 0 && (key == 0x27 || key == 0x28 || (key & 0x100)))
                b[i] ^= 0xff;
        }
        if (got == 0 && again) {   /* nothing else came with it */
            if (count < 6) { b[0] = 0; return 1; }
            js_again(b);
            got = 6;
        }
    }
    return got;
}

/* ---- the live screen's own "ID:n" / "IP:x.x.x.x" status labels ----
 * The screen program (RealtimeDialog) sets these with QLabel::setText. While ptzosd's banner process
 * runs (it shows the camera name pill with the connection state instead), the labels are kept empty,
 * so the old status line never flashes up during a camera switch.
 * qt loads libQt5Widgets before this library, so its setText calls are redirected by pointing qt's own
 * jump slot for QLabel::setText at status_settext below (qt has no RELRO; lazy binding). The slot is
 * only changed when this is the expected qt (v0.1.9) and the slot still holds its unresolved value.
 * QString (Qt 5, 32-bit): d -> QArrayData { int ref; int size; uint alloc; int offset; },
 * UTF-16 text at (char *)d + offset. */
typedef void (*label_fn)(void *, const void *);
typedef void (*label_clear_fn)(void *);
static label_fn real_settext;
static label_clear_fn real_clear;
static void *status_label[4];
static struct { void *d; } empty_qs;   /* a QString holding QArrayData::shared_null (empty, static) */
#define QT_SETTEXT_SLOT  0x000bd408UL   /* R_ARM_JUMP_SLOT _ZN6QLabel7setTextERK7QString in qt v0.1.9 */
#define QT_PLT0          0x0001e374UL   /* .plt start: the slot's value before it is resolved */
/* 1 = "ID:..." text, 2 = exactly "IP:" (the live screen's caption; other screens use "IP address"),
 * 3 = starts with "Connect" (the value label's connection message), else 0 */
static int status_text(const void *qs)
{
    const char *d = *(const char *const *)qs;
    const unsigned short *u;
    int size;
    if (!d) return 0;
    size = *(const int *)(d + 4);
    if (size < 3) return 0;
    u = (const unsigned short *)(d + *(const int *)(d + 12));
    if (u[0] == 'I' && u[1] == 'D' && u[2] == ':') return 1;
    if (size == 3 && u[0] == 'I' && u[1] == 'P' && u[2] == ':') return 2;
    if (size >= 7 && u[0] == 'C' && u[1] == 'o' && u[2] == 'n' && u[3] == 'n' && u[4] == 'e' && u[5] == 'c' && u[6] == 't') return 3;
    return 0;
}
static void mark_label(void *self)
{
    int i;
    for (i = 0; i < 4 && status_label[i] && status_label[i] != self; i++) ;
    if (i < 4) status_label[i] = self;
}
static void label_debug(void *self, const void *qs)   /* only while /tmp/ptzlabel.debug exists */
{
    static const char hx[] = "0123456789abcdef";
    char line[120];
    const char *d = *(const char *const *)qs;
    const unsigned short *u;
    unsigned long p = (unsigned long)self;
    int f, n = 0, i, size;
    f = open("/tmp/ptzlabel.debug", O_RDONLY);
    if (f < 0) return;
    close(f);
    for (i = 28; i >= 0; i -= 4) line[n++] = hx[(p >> i) & 15];
    line[n++] = ' ';
    if (d) {
        size = *(const int *)(d + 4);
        u = (const unsigned short *)(d + *(const int *)(d + 12));
        for (i = 0; i < size && n < 116; i++) line[n++] = (u[i] >= 32 && u[i] < 127) ? (char)u[i] : '?';
    }
    line[n++] = '\n';
    f = open("/tmp/ptzlabel.log", 01 | 0100 | 02000, 0644);
    if (f >= 0) { write(f, line, n); close(f); }
}
/* An empty label still wipes its own strip each time the program restyles it (several times during a camera switch), which
 * made the name panel over it blink. So the labels also stand outside the window while ptzosd's banner process runs. */
static void (*place)(void *, const int *);   /* QWidget::move */
static void status_place(void *self, int mine)
{
    static const int out[2] = { -3000, 0 };
    static void *moved[4];
    int i, f;
    if (!mine || !place) return;
    f = open("/tmp/ptzdot.pid", O_RDONLY);
    if (f < 0) return;
    close(f);
    for (i = 0; i < 4 && moved[i]; i++) if (moved[i] == self) return;
    if (i < 4) { moved[i] = self; place(self, out); }
}
static void status_settext(void *self, const void *qs)
{
    static int value_next;   /* the label set right after the "IP:" caption is the IP / message value */
    int i, k, mine = 0;
    label_debug(self, qs);
    k = status_text(qs);
    if (k || value_next) { mark_label(self); mine = 1; }
    value_next = (k == 2);
    for (i = 0; i < 4; i++) if (status_label[i] == self) mine = 1;
    status_place(self, mine);
    if (mine) {
        int f = open("/tmp/ptzdot.pid", O_RDONLY);
        if (f >= 0) {
            /* set an empty text rather than clear(): QLabel::setText returns at once when the text is
             * unchanged, so an already-empty label is not repainted over the name pill */
            close(f);
            if (empty_qs.d) real_settext(self, &empty_qs); else real_clear(self);
            return;
        }
    }
    real_settext(self, qs);
}
static void label_note(const char *m)   /* /tmp/ptzlabel.state: how the status-label hook went */
{
    int f = open("/tmp/ptzlabel.state", 01 | 0100 | 01000, 0644), n = 0;
    if (f < 0) return;
    while (m[n]) n++;
    write(f, m, n); write(f, "\n", 1); close(f);
}
/* ---- the live screen's own corner text (bottom right: "PT SPEED 5", "CAMERA 2", "SET PRESET 12", "ZOOM +" ...) ----
 * RealtimeDialog shows a caption (QLabel, ui + 0x0c) and a number (QLineEdit, ui + 0x14) there for about a second. The
 * number field must stay alive (typed digits are inserted into it), so both are moved out of view instead of hidden,
 * and what they say is written to CORNER for ptzosd, which draws it as a panel. Captions that ptzosd already shows in
 * another way are dropped. Without ptzosd's banner process, or with another language than English, the program's own
 * text stays where it was. The two widgets are recognised by the instruction before the call: "ldr r0, [r3, #0x0c]" /
 * "[r3, #0x14]" inside RealtimeDialog's code. */
#define CORNER "/tmp/ptzcorner"      /* "<label>\t<number>" */
typedef void (*wid_fn)(void *);
typedef void (*move_fn)(void *, const int *);
typedef void (*text_fn)(void *ret, const void *self);
static wid_fn real_show, real_hide, real_eclear, real_edel;
static label_fn real_einsert, real_esettext;
static move_fn real_move;
static text_fn label_text, edit_text;
static void (*array_free)(void *, unsigned int, unsigned int);
static void *cor_cap, *cor_val;
static int cor_on;       /* the caption is showing, and it is ours to draw */
static void corner_put(const char *label, const char *val)
{
    char b[64]; int n = 0, f;
    while (*label && n < 40) b[n++] = *label++;
    b[n++] = '\t';
    while (*val && n < 60) b[n++] = *val++;
    f = open(CORNER, 01 | 0100 | 01000, 0644);
    if (f >= 0) { write(f, b, n); close(f); }
}
static void corner_num(const char *label, int v)   /* v 0: nothing typed yet */
{
    char d[12], r[12]; int n = 0, k = 0;
    while (v > 0 && n < 10) { r[n++] = (char)('0' + v % 10); v /= 10; }
    while (n) d[k++] = r[--n];
    d[k] = 0;
    corner_put(label, d);
}
/* widget text as plain ASCII; -1 = contains other letters */
static int corner_text(text_fn get, void *self, char *out, int max)
{
    struct { char *d; } qs = { 0 };
    const unsigned short *u;
    int i, n, rc = 0;
    get(&qs, self);
    out[0] = 0;
    if (!qs.d) return 0;
    n = *(const int *)(qs.d + 4);
    u = (const unsigned short *)(qs.d + *(const int *)(qs.d + 12));
    for (i = 0; i < n && i < max - 1; i++) { if (u[i] < 32 || u[i] > 126) { rc = -1; break; } out[i] = (char)u[i]; }
    out[i] = 0;
    if (*(int *)qs.d != -1 && __atomic_sub_fetch((int *)qs.d, 1, __ATOMIC_ACQ_REL) == 0) array_free(qs.d, 2, 4);
    return rc < 0 ? -1 : i;
}
static int corner_known(const char *t)   /* shown by ptzosd in another way */
{
    static const char *const k[] = { "CAMERA", "CALL PRESET", "CALL PATROL", "CALL PATTERN", "ZOOM +", "ZOOM -", "FOCUS +", "FOCUS -",
        "IRIS +", "IRIS -", "AUTO IRIS", "AUTO FOCUS", "PREVIOUS", "NEXT", "SET HOME" };
    unsigned int i; int j;
    for (i = 0; i < sizeof(k) / sizeof(k[0]); i++) {
        for (j = 0; k[i][j] && k[i][j] == t[j]; j++) ;
        if (!k[i][j] && !t[j]) return 1;
    }
    return 0;
}
static char cor_l[40], cor_v[16];   /* what the caption and number field say now */
static void corner_end(void)   /* a typed camera number is finished: show what the screen program still waits for, if anything */
{
    if (cor_on) corner_put(cor_l, cor_v); else unlink(CORNER);
}
static void corner_update(void)
{
    char c[40], v[16]; int i;
    if (!cor_on || !cor_cap) return;
    if (corner_text(label_text, cor_cap, c, sizeof(c)) <= 0) return;
    v[0] = 0;
    if (cor_val) corner_text(edit_text, cor_val, v, sizeof(v));
    corner_put(c, v);
    for (i = 0; i < 40; i++) cor_l[i] = c[i];
    for (i = 0; i < 16; i++) cor_v[i] = v[i];
}
static void corner_show(void *self)
{
    unsigned long lr = (unsigned long)__builtin_return_address(0), ins = 0;
    if (lr >= 0x000687e8UL && lr < 0x00074000UL) ins = *(const unsigned long *)(lr - 8);
    if (ins == 0xe593000cUL || ins == 0xe5930014UL) {
        static const int out[2] = { -3000, 0 }, cap[2] = { 905, 0 }, val[2] = { 1095, 0 };
        static int moved;
        char c[40];
        int r, own = 0, f;
        if (ins == 0xe593000cUL) cor_cap = self; else cor_val = self;
        r = cor_cap ? corner_text(label_text, cor_cap, c, sizeof(c)) : 0;
        f = open("/tmp/ptzdot.pid", O_RDONLY);
        if (f >= 0) { close(f); own = r >= 0; }
        if (own || moved) {
            if (cor_cap) real_move(cor_cap, own ? out : cap);
            if (cor_val) real_move(cor_val, own ? out : val);
            moved = own;
        }
        if (ins == 0xe593000cUL) {
            cor_on = own && r > 0 && !corner_known(c);
            if (!cor_on) unlink(CORNER);
        }
        corner_update();
    }
    real_show(self);
}
static void corner_hide(void *self)
{
    if (self && self == cor_cap && cor_on) { cor_on = 0; unlink(CORNER); }
    real_hide(self);
}
static void corner_insert(void *self, const void *qs) { real_einsert(self, qs); if (self == cor_val) corner_update(); }
static void corner_esettext(void *self, const void *qs) { real_esettext(self, qs); if (self == cor_val) corner_update(); }
static void corner_eclear(void *self) { real_eclear(self); if (self == cor_val) corner_update(); }
static void corner_edel(void *self) { real_edel(self); if (self == cor_val) corner_update(); }
static int corner_hook(void)   /* 1 = on; all or nothing */
{
    static const struct { unsigned long slot; const char *sym; void **real; void *mine; } h[] = {
        { 0x000bd8a8UL, "_ZN7QWidget4showEv", (void **)&real_show, (void *)corner_show },
        { 0x000bd578UL, "_ZN7QWidget4hideEv", (void **)&real_hide, (void *)corner_hide },
        { 0x000bd3ccUL, "_ZN9QLineEdit6insertERK7QString", (void **)&real_einsert, (void *)corner_insert },
        { 0x000bd514UL, "_ZN9QLineEdit7setTextERK7QString", (void **)&real_esettext, (void *)corner_esettext },
        { 0x000bd7b8UL, "_ZN9QLineEdit5clearEv", (void **)&real_eclear, (void *)corner_eclear },
        { 0x000bd4a8UL, "_ZN9QLineEdit3delEv", (void **)&real_edel, (void *)corner_edel },
    };
    unsigned int i;
    real_move = (move_fn)dlsym(RTLD_DEFAULT, "_ZN7QWidget4moveERK6QPoint");
    label_text = (text_fn)dlsym(RTLD_DEFAULT, "_ZNK6QLabel4textEv");
    edit_text = (text_fn)dlsym(RTLD_DEFAULT, "_ZNK9QLineEdit4textEv");
    array_free = (void (*)(void *, unsigned int, unsigned int))dlsym(RTLD_DEFAULT, "_ZN10QArrayData10deallocateEPS_jj");
    if (!real_move || !label_text || !edit_text || !array_free) return 0;
    for (i = 0; i < sizeof(h) / sizeof(h[0]); i++) {
        unsigned long v = *(volatile unsigned long *)h[i].slot;
        *h[i].real = dlsym(RTLD_DEFAULT, h[i].sym);
        if (!*h[i].real || (v != QT_PLT0 && v != (unsigned long)*h[i].real)) return 0;
    }
    for (i = 0; i < sizeof(h) / sizeof(h[0]); i++) *(volatile unsigned long *)h[i].slot = (unsigned long)h[i].mine;
    return 1;
}
__attribute__((constructor)) static void hook_status_labels(void)
{
    char exe[64];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    volatile unsigned long *slot = (volatile unsigned long *)QT_SETTEXT_SLOT;
    if (n != 19) return;
    exe[n] = 0;
    { const char *w = "/mnt/mtd/oem/bin/qt"; int k; for (k = 0; k < 19; k++) if (exe[k] != w[k]) return; }
    /* libQt5Widgets is loaded before this library, so look it up globally (RTLD_NEXT would miss it) */
    real_settext = (label_fn)dlsym(RTLD_DEFAULT, "_ZN6QLabel7setTextERK7QString");
    real_clear = (label_clear_fn)dlsym(RTLD_DEFAULT, "_ZN6QLabel5clearEv");
    if (!real_settext || !real_clear) { label_note("no-symbols"); return; }
    empty_qs.d = dlsym(RTLD_DEFAULT, "_ZN10QArrayData11shared_nullE");
    if (*slot == QT_PLT0 || *slot == (unsigned long)real_settext) {
        *slot = (unsigned long)status_settext;
        unlink(CORNER);
        place = (void (*)(void *, const int *))dlsym(RTLD_DEFAULT, "_ZN7QWidget4moveERK6QPoint");
        label_note(corner_hook() ? "on corner" : "on");
    } else label_note("slot-mismatch");
}
