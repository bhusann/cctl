#ifndef CCTL_MONITOR_COMMON_H
#define CCTL_MONITOR_COMMON_H

/*
 * Shared terminal UI primitives for cpumon and gpumon.
 *
 * CCTL_MON_W and CCTL_MON_H must be defined before including this header.
 * The canvas size differs between the two monitors, so the framebuffer is
 * instantiated from those per-translation-unit dimensions.
 */

#ifndef CCTL_MON_W
#error "Define CCTL_MON_W before including cctl_monitor_common.h"
#endif
#ifndef CCTL_MON_H
#error "Define CCTL_MON_H before including cctl_monitor_common.h"
#endif

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include "cctl_shared.h"

#define PI 3.14159265358979323846
#define NSTOP(a) ((int)(sizeof(a) / sizeof((a)[0])))

#if defined(__GNUC__)
#define PRINTF_LIKE(a, b) __attribute__((format(printf, a, b)))
#else
#define PRINTF_LIKE(a, b)
#endif

/* ------------------------------------------------------------------ math */

static inline double clampd(double v, double lo, double hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static inline double clamp01(double v)
{
    return clampd(v, 0.0, 1.0);
}

static inline uint8_t u8(double v)
{
    return (uint8_t)(clampd(v, 0, 255) + 0.5);
}

static inline double now_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static inline void sleep_s(double s)
{
    if (s <= 0) return;
    struct timespec ts = { (time_t)s, (long)((s - (double)(time_t)s) * 1e9) };
    nanosleep(&ts, NULL);
}

static inline void ease(double *cur, double target, double dt, double rate)
{
    *cur += (target - *cur) * (1.0 - exp(-dt * rate));
}

static inline bool read_first_line(const char *path, char *out, size_t n)
{
    FILE *f = fopen(path, "r");
    if (!f) return false;
    bool ok = fgets(out, (int)n, f) != NULL;
    fclose(f);
    if (ok) {
        size_t len = strlen(out);
        while (len && (out[len - 1] == '\n' || out[len - 1] == '\r' || out[len - 1] == ' '))
            out[--len] = '\0';
    }
    return ok;
}

static inline void write_all(const char *p, size_t n)
{
    while (n) {
        ssize_t written = write(STDOUT_FILENO, p, n);
        if (written < 0) {
            if (errno == EINTR) continue;
            return;
        }
        if (written == 0) return;
        p += written;
        n -= (size_t)written;
    }
}

static inline void term_size(int *cols, int *rows)
{
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0) {
        *cols = ws.ws_col;
        *rows = ws.ws_row;
    } else {
        *cols = 80;
        *rows = 24;
    }
}

/* ---------------------------------------------------------------- colour */

typedef struct { uint8_t r, g, b; } RGB;
#define RGBc(r, g, b) ((RGB){(r), (g), (b)})

static const RGB C_DIM   = {88, 96, 112};
static const RGB C_LABEL = {128, 138, 156};
static const RGB C_TEXT  = {226, 232, 240};
static const RGB C_CYAN  = {64, 200, 230};
static const RGB C_MAG   = {236, 92, 200};
static const RGB C_AMBER = {255, 184, 48};
static const RGB C_RED   = {255, 84, 72};
static const RGB C_GOLD  = {226, 184, 64};
static const RGB C_FRAME = {70, 100, 125};
static const RGB BG_PANEL = {13, 16, 22};
static const RGB BG_BAR   = {8, 10, 14};
static const RGB BG_CARD  = {17, 21, 28};

static const RGB G_TEMP[] = {{50,120,255},{0,215,215},{90,225,90},{250,215,50},{255,125,30},{255,55,55}};

static RGB mix(RGB a, RGB b, double t)
{
    t = clamp01(t);
    return RGBc(u8(a.r + (b.r - a.r) * t), u8(a.g + (b.g - a.g) * t), u8(a.b + (b.b - a.b) * t));
}

static RGB grad(const RGB *st, int n, double t)
{
    t = clamp01(t);
    if (n == 1) return st[0];
    double p = t * (n - 1);
    int i = (int)p;
    if (i >= n - 1) return st[n - 1];
    return mix(st[i], st[i + 1], p - i);
}

static RGB hsv(double h, double s, double v)
{
    h = fmod(h, 360.0); if (h < 0) h += 360.0;
    double c = v * s, x = c * (1 - fabs(fmod(h / 60.0, 2) - 1)), m = v - c, r = 0, g = 0, b = 0;
    if      (h < 60)  { r = c; g = x; }
    else if (h < 120) { r = x; g = c; }
    else if (h < 180) { g = c; b = x; }
    else if (h < 240) { g = x; b = c; }
    else if (h < 300) { r = x; b = c; }
    else              { r = c; b = x; }
    return RGBc(u8((r + m) * 255), u8((g + m) * 255), u8((b + m) * 255));
}

static float g_amt = 1.0f;          /* 0 = dull/grey, 1 = full colour */

/* Every colour goes through here: g_amt blends between "dull grey" and the
 * real colour, which gives the monitor's fade-in. */
static RGB tint(RGB c)
{
    double lum = 0.299 * c.r + 0.587 * c.g + 0.114 * c.b;
    double d = lum * 0.5 + 22.0;
    RGB dull = RGBc(u8(d), u8(d), u8(d * 1.08));
    return mix(dull, c, g_amt);
}

/* ------------------------------------------------------------ framebuffer */

typedef struct { uint32_t cp; RGB fg, bg; uint8_t bold, hasbg; } Cell;
static Cell g_fb[CCTL_MON_H][CCTL_MON_W];

static void fb_clear(void)
{
    Cell c = { ' ', {0,0,0}, {0,0,0}, 0, 0 };
    for (int y = 0; y < CCTL_MON_H; y++)
        for (int x = 0; x < CCTL_MON_W; x++)
            g_fb[y][x] = c;
}

static void put(int x, int y, uint32_t cp, RGB fg, int bold)
{
    if (x < 0 || x >= CCTL_MON_W || y < 0 || y >= CCTL_MON_H) return;
    Cell *c = &g_fb[y][x];
    c->cp = cp; c->fg = tint(fg); c->bold = (uint8_t)bold;
}

static void put_bg(int x, int y, RGB bg)
{
    if (x < 0 || x >= CCTL_MON_W || y < 0 || y >= CCTL_MON_H) return;
    g_fb[y][x].bg = tint(bg); g_fb[y][x].hasbg = 1;
}

static void fill_bg(int x, int y, int w, int h, RGB bg)
{
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++)
            put_bg(x + i, y + j, bg);
}

static uint32_t utf8_next(const char **ps)
{
    const unsigned char *s = (const unsigned char *)*ps;
    uint32_t cp; int n;
    if (s[0] < 0x80)                { cp = s[0];        n = 1; }
    else if ((s[0] & 0xE0) == 0xC0) { cp = s[0] & 0x1F; n = 2; }
    else if ((s[0] & 0xF0) == 0xE0) { cp = s[0] & 0x0F; n = 3; }
    else                            { cp = s[0] & 0x07; n = 4; }
    for (int i = 1; i < n; i++) {
        if ((s[i] & 0xC0) != 0x80) { n = i; break; }
        cp = (cp << 6) | (s[i] & 0x3F);
    }
    *ps += n;
    return cp;
}

static int utf8_len(const char *s)
{
    int n = 0;
    while (*s) { utf8_next(&s); n++; }
    return n;
}

static int textv(int x, int y, int align, RGB c, int bold, const char *fmt, va_list ap)
{
    char b[256];
    vsnprintf(b, sizeof b, fmt, ap);
    int len = utf8_len(b);
    int sx = align == 1 ? x - len / 2 : (align == 2 ? x - len + 1 : x);
    const char *p = b;
    for (int i = 0; i < len; i++) put(sx + i, y, utf8_next(&p), c, bold);
    return len;
}

#define DEFINE_TEXT(NAME, ALIGN)                                                        \
    static int NAME(int x, int y, RGB c, int bold, const char *fmt, ...) PRINTF_LIKE(5, 6); \
    static int NAME(int x, int y, RGB c, int bold, const char *fmt, ...)                \
    { va_list ap; va_start(ap, fmt); int n = textv(x, y, ALIGN, c, bold, fmt, ap); va_end(ap); return n; }
DEFINE_TEXT(text_l, 0)   /* x = first column   */
DEFINE_TEXT(text_c, 1)   /* x = centre column  */
DEFINE_TEXT(text_r, 2)   /* x = last column    */

static void box(int x, int y, int w, int h, RGB c, int heavy)
{
    uint32_t tl = heavy ? 0x250F : 0x256D, tr = heavy ? 0x2513 : 0x256E;
    uint32_t bl = heavy ? 0x2517 : 0x2570, br = heavy ? 0x251B : 0x256F;
    uint32_t hz = heavy ? 0x2501 : 0x2500, vt = heavy ? 0x2503 : 0x2502;
    for (int i = 1; i < w - 1; i++) {
        put(x + i, y, hz, c, 0);
        put(x + i, y + h - 1, hz, c, 0);
    }
    for (int j = 1; j < h - 1; j++) {
        put(x, y + j, vt, c, 0);
        put(x + w - 1, y + j, vt, c, 0);
    }
    put(x, y, tl, c, 0); put(x + w - 1, y, tr, c, 0);
    put(x, y + h - 1, bl, c, 0); put(x + w - 1, y + h - 1, br, c, 0);
}

static void module(int x, int y, int w, int h, const char *title, RGB c)
{
    fill_bg(x + 1, y + 1, w - 2, h - 2, BG_PANEL);
    box(x, y, w, h, c, 0);
    text_l(x + 2, y, C_TEXT, 1, " %s ", title);
}

/* Horizontal gauge, 1/8-cell resolution, gradient follows position. */
static void hbar(int x, int y, int w, double frac, const RGB *st, int ns)
{
    double lvl = clamp01(frac) * w;
    for (int i = 0; i < w; i++) {
        put_bg(x + i, y, BG_BAR);
        int e = (int)lround(clampd(lvl - i, 0, 1) * 8);
        if (e <= 0) continue;
        put(x + i, y, (uint32_t)(0x2590 - e), grad(st, ns, (i + 0.5) / w), 0);
    }
}

static void hist_push(double *h, int n, double v)
{
    memmove(h, h + 1, (size_t)(n - 1) * sizeof *h);
    h[n - 1] = v;
}

/* ----------------------------------------------------------- frame emitter */

typedef struct { char *p; size_t n, cap; } Buf;

static void bput(Buf *b, const char *s, size_t n)
{
    if (b->n + n > b->cap) return;
    memcpy(b->p + b->n, s, n);
    b->n += n;
}

PRINTF_LIKE(2, 3)
static void bprintf(Buf *b, const char *fmt, ...)
{
    char t[96];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(t, sizeof t, fmt, ap);
    va_end(ap);
    if (n > 0) bput(b, t, (size_t)(n < (int)sizeof t ? n : (int)sizeof t - 1));
}

static void bcp(Buf *b, uint32_t cp)
{
    char t[4]; int n;
    if (cp < 0x80)         { t[0] = (char)cp; n = 1; }
    else if (cp < 0x800)   { t[0] = (char)(0xC0 | (cp >> 6)); t[1] = (char)(0x80 | (cp & 0x3F)); n = 2; }
    else if (cp < 0x10000) { t[0] = (char)(0xE0 | (cp >> 12)); t[1] = (char)(0x80 | ((cp >> 6) & 0x3F)); t[2] = (char)(0x80 | (cp & 0x3F)); n = 3; }
    else { t[0] = (char)(0xF0 | (cp >> 18)); t[1] = (char)(0x80 | ((cp >> 12) & 0x3F)); t[2] = (char)(0x80 | ((cp >> 6) & 0x3F)); t[3] = (char)(0x80 | (cp & 0x3F)); n = 4; }
    bput(b, t, (size_t)n);
}

static bool same(RGB a, RGB b)
{
    return a.r == b.r && a.g == b.g && a.b == b.b;
}

/* Emit the top-left w x h part of the framebuffer (clamped to the canvas). */
static void emit_frame_rect(Buf *b, int ox, int oy, int w, int h, bool absolute)
{
    if (w > CCTL_MON_W) w = CCTL_MON_W;
    if (h > CCTL_MON_H) h = CCTL_MON_H;
    for (int y = 0; y < h; y++) {
        if (absolute) bprintf(b, "\x1b[%d;%dH", oy + y + 1, ox + 1);
        bput(b, "\x1b[0m", 4);
        int bold = 0, hasbg = 0, fgset = 0;
        RGB fg = {0,0,0}, bg = {0,0,0};
        for (int x = 0; x < w; x++) {
            const Cell *c = &g_fb[y][x];
            if (c->cp == 0) continue;           /* wide-char continuation cell */
            if (c->bold != bold) {
                bput(b, c->bold ? "\x1b[1m" : "\x1b[22m", c->bold ? 4 : 5);
                bold = c->bold;
            }
            if (c->hasbg) {
                if (!hasbg || !same(bg, c->bg)) {
                    bprintf(b, "\x1b[48;2;%d;%d;%dm", c->bg.r, c->bg.g, c->bg.b);
                    bg = c->bg; hasbg = 1;
                }
            } else if (hasbg) {
                bput(b, "\x1b[49m", 5); hasbg = 0;
            }
            if (c->cp != ' ' || c->hasbg) {
                if (!fgset || !same(fg, c->fg)) {
                    bprintf(b, "\x1b[38;2;%d;%d;%dm", c->fg.r, c->fg.g, c->fg.b);
                    fg = c->fg; fgset = 1;
                }
            }
            bcp(b, c->cp);
        }
        bput(b, "\x1b[0m", 4);
        if (!absolute) bput(b, "\n", 1);
    }
}

static void emit_frame(Buf *b, int ox, int oy, bool absolute)
{
    emit_frame_rect(b, ox, oy, CCTL_MON_W, CCTL_MON_H, absolute);
}

/* ===================================================== adaptive layout ====
 *
 * The monitors always DRAW onto the fixed CCTL_MON_W x CCTL_MON_H canvas
 * (g_fb).  What reaches the terminal depends on the window:
 *
 *   VIEW_FULL       window >= canvas size.  The finished canvas is scaled up
 *                   as one picture (same proportions, centred) to fill the
 *                   window.  At exactly the canvas size nothing is scaled.
 *   VIEW_COMPACT    window smaller than the canvas but at least the monitor's
 *                   minimum.  The monitor draws a reduced layout into a
 *                   cw x ch part of the canvas.
 *   VIEW_TOO_SMALL  below the minimum.
 *
 * Scaling rules (view_scale_compose):
 *   - fills, shades, bars and shapes are stretched cell for cell; vertical
 *     and horizontal 1/8 blocks are re-quantised so bar ends stay accurate;
 *   - box-drawing lines keep a single-cell stroke and stay connected;
 *   - text is never smeared: each run of text is re-laid out as ordinary
 *     characters (letter-spaced on big windows) and centred in the space the
 *     run occupied at design size.
 * Only cells that changed are re-sent when scaled, so big windows stay cheap.
 */

typedef enum { VIEW_TOO_SMALL = 0, VIEW_COMPACT, VIEW_FULL } ViewMode;

typedef struct {
    ViewMode mode;
    int ox, oy;                 /* top-left of the picture on the terminal */
    int cw, ch;                 /* VIEW_COMPACT: canvas area to draw into   */
    int tw, th;                 /* VIEW_FULL: size of the (scaled) picture  */
    double scale;               /* VIEW_FULL: 1.0 = design size             */
} ViewLayout;

#define VIEW_MAX_SCALE 8.0

static ViewLayout view_pick(int cols, int rows, int min_w, int min_h)
{
    ViewLayout v;
    memset(&v, 0, sizeof v);
    v.scale = 1.0;
    if (cols < min_w || rows < min_h) { v.mode = VIEW_TOO_SMALL; return v; }
    if (cols >= CCTL_MON_W && rows >= CCTL_MON_H) {
        double s = fmin((double)cols / CCTL_MON_W, (double)rows / CCTL_MON_H);
        s = floor(s * 8.0 + 1e-9) / 8.0;                 /* 1/8 steps: no jitter while resizing */
        if (s < 1.0) s = 1.0;
        if (s > VIEW_MAX_SCALE) s = VIEW_MAX_SCALE;
        v.mode = VIEW_FULL;
        v.scale = s;
        v.tw = (int)(CCTL_MON_W * s); if (v.tw > cols) v.tw = cols;
        v.th = (int)(CCTL_MON_H * s); if (v.th > rows) v.th = rows;
        v.ox = (cols - v.tw) / 2;
        v.oy = (rows - v.th) / 2;
        return v;
    }
    v.mode = VIEW_COMPACT;
    v.cw = cols < CCTL_MON_W ? cols : CCTL_MON_W;
    v.ch = rows < CCTL_MON_H ? rows : CCTL_MON_H;
    v.ox = (cols - v.cw) / 2;
    v.oy = (rows - v.ch) / 2;
    return v;
}

static void write_str(const char *s) { write_all(s, strlen(s)); }

/* ---- scaler ---- */
#define ARM_L 1
#define ARM_R 2
#define ARM_U 4
#define ARM_D 8

/* Which sides a box-drawing glyph connects to; *weight: 0 light, 1 heavy, 2 double. */
static int line_arms(uint32_t cp, int *weight)
{
    *weight = 0;
    switch (cp) {
    case 0x2500: return ARM_L | ARM_R;
    case 0x2502: return ARM_U | ARM_D;
    case 0x250C: case 0x256D: return ARM_R | ARM_D;
    case 0x2510: case 0x256E: return ARM_L | ARM_D;
    case 0x2514: case 0x2570: return ARM_R | ARM_U;
    case 0x2518: case 0x256F: return ARM_L | ARM_U;
    case 0x251C: return ARM_R | ARM_U | ARM_D;
    case 0x2524: return ARM_L | ARM_U | ARM_D;
    case 0x252C: return ARM_L | ARM_R | ARM_D;
    case 0x2534: return ARM_L | ARM_R | ARM_U;
    case 0x253C: return ARM_L | ARM_R | ARM_U | ARM_D;
    default: break;
    }
    *weight = 1;
    switch (cp) {
    case 0x2501: return ARM_L | ARM_R;
    case 0x2503: return ARM_U | ARM_D;
    case 0x250F: return ARM_R | ARM_D;
    case 0x2513: return ARM_L | ARM_D;
    case 0x2517: return ARM_R | ARM_U;
    case 0x251B: return ARM_L | ARM_U;
    case 0x2523: return ARM_R | ARM_U | ARM_D;
    case 0x252B: return ARM_L | ARM_U | ARM_D;
    case 0x2533: return ARM_L | ARM_R | ARM_D;
    case 0x253B: return ARM_L | ARM_R | ARM_U;
    case 0x254B: return ARM_L | ARM_R | ARM_U | ARM_D;
    default: break;
    }
    *weight = 2;
    switch (cp) {
    case 0x2550: return ARM_L | ARM_R;
    case 0x2551: return ARM_U | ARM_D;
    case 0x2554: return ARM_R | ARM_D;
    case 0x2557: return ARM_L | ARM_D;
    case 0x255A: return ARM_R | ARM_U;
    case 0x255D: return ARM_L | ARM_U;
    default: break;
    }
    *weight = 0;
    return 0;
}

static bool sc_is_gfx(uint32_t cp)  { return cp >= 0x2500 && cp <= 0x25FF; }
static bool sc_is_text(uint32_t cp) { return cp > ' ' && !sc_is_gfx(cp); }
static bool sc_is_wide(uint32_t cp) { return cp == 0x26A1 || cp >= 0x1F300; }

/* One destination cell (i, j) of the kx x ky block that source cell s grows into. */
static void sc_gfx(Cell *d, const Cell *s, int i, int j, int kx, int ky)
{
    static const uint32_t hz[3] = { 0x2500, 0x2501, 0x2550 };
    static const uint32_t vt[3] = { 0x2502, 0x2503, 0x2551 };
    uint32_t cp = s->cp;
    int wgt, arms = line_arms(cp, &wgt);
    if (arms) {                                   /* thin stroke through the block centre */
        int ci = (kx - 1) / 2, cj = ky / 2;                /* same row text uses, so icons/lines line up */
        if (i == ci && j == cj) d->cp = cp;
        else if (j == cj && ((i < ci && (arms & ARM_L)) || (i > ci && (arms & ARM_R)))) d->cp = hz[wgt];
        else if (i == ci && ((j < cj && (arms & ARM_U)) || (j > cj && (arms & ARM_D)))) d->cp = vt[wgt];
        return;
    }
    if (cp >= 0x2581 && cp <= 0x2587) {           /* fills from the bottom, 1/8 steps */
        int fill = (int)(cp - 0x2580) * ky - (ky - 1 - j) * 8;
        if (fill >= 8) d->cp = 0x2588; else if (fill > 0) d->cp = 0x2580 + (uint32_t)fill;
        return;
    }
    if (cp >= 0x2589 && cp <= 0x258F) {           /* fills from the left, 1/8 steps */
        int fill = (int)(0x2590 - cp) * kx - i * 8;
        if (fill >= 8) d->cp = 0x2588; else if (fill > 0) d->cp = 0x2590 - (uint32_t)fill;
        return;
    }
    if (cp == 0x2580) {                           /* upper half */
        int fill = 4 * ky - j * 8;
        if (fill >= 7) d->cp = 0x2588; else if (fill >= 3) d->cp = 0x2580; else if (fill > 0) d->cp = 0x2594;
        return;
    }
    if (cp == 0x2590) {                           /* right half */
        int fill = 4 * kx - (kx - 1 - i) * 8;
        if (fill >= 7) d->cp = 0x2588; else if (fill >= 3) d->cp = 0x2590; else if (fill > 0) d->cp = 0x2595;
        return;
    }
    if (cp >= 0x25A0 && cp <= 0x25FF) {           /* shapes / dots: one row only, so they never stack */
        if (j == ky / 2) d->cp = cp;
        return;
    }
    d->cp = cp;                                   /* shades and the rest: replicate */
}

static Cell  *g_sc_cur, *g_sc_prev;
static size_t g_sc_cap;
static int    g_sc_w, g_sc_h, g_sc_ox, g_sc_oy;
static bool   g_sc_valid;

/* Call whenever the screen was cleared / the window changed. */
static void view_invalidate(void) { g_sc_valid = false; }

/* Build the scaled picture (tw x th cells) from g_fb into g_sc_cur. */
static void view_scale_compose(int tw, int th, double s)
{
    int bx[CCTL_MON_W + 1], by[CCTL_MON_H + 1];
    for (int x = 0; x <= CCTL_MON_W; x++) bx[x] = x * tw / CCTL_MON_W;
    for (int y = 0; y <= CCTL_MON_H; y++) by[y] = y * th / CCTL_MON_H;

    /* pass 1: everything except text; text cells leave only their background */
    for (int sy = 0; sy < CCTL_MON_H; sy++) {
        for (int sx = 0; sx < CCTL_MON_W; sx++) {
            const Cell *c = &g_fb[sy][sx];
            int kx = bx[sx + 1] - bx[sx], ky = by[sy + 1] - by[sy];
            bool gfx = sc_is_gfx(c->cp);
            for (int j = 0; j < ky; j++) for (int i = 0; i < kx; i++) {
                Cell *d = &g_sc_cur[(size_t)(by[sy] + j) * (size_t)tw + (size_t)(bx[sx] + i)];
                d->cp = ' '; d->fg = c->fg; d->bg = c->bg; d->bold = c->bold; d->hasbg = c->hasbg;
                if (gfx) sc_gfx(d, c, i, j, kx, ky);
            }
        }
    }

    /* pass 2: text runs, laid out as real characters */
    int desired = (int)floor(s + 0.5); if (desired < 1) desired = 1;
    for (int sy = 0; sy < CCTL_MON_H; sy++) {
        int sx = 0;
        while (sx < CCTL_MON_W) {
            if (!sc_is_text(g_fb[sy][sx].cp)) { sx++; continue; }
            int a = sx, e = sx, k = sx + 1;
            while (k < CCTL_MON_W) {
                uint32_t cp = g_fb[sy][k].cp;
                if (sc_is_text(cp) || cp == 0) { e = k; k++; }
                else if (cp == ' ' && k + 1 < CCTL_MON_W && sc_is_text(g_fb[sy][k + 1].cp)) k++;
                else break;                                 /* gap of 2+ blanks or a graphic ends the run */
            }
            const Cell *rc[CCTL_MON_W];
            int n = 0;
            for (int q = a; q <= e; q++) if (g_fb[sy][q].cp != 0) rc[n++] = &g_fb[sy][q];
            int wd = bx[e + 1] - bx[a];
            int maxstep = n > 1 ? (wd - 1) / (n - 1) : 1;
            int step = desired < maxstep ? desired : maxstep; if (step < 1) step = 1;
            int width = (n - 1) * step + 1;
            int off = (wd - width) / 2; if (off < 0) off = 0;
            int dy = by[sy] + (by[sy + 1] - by[sy]) / 2;
            for (int q = 0; q < n; q++) {
                int dx = bx[a] + off + q * step;
                if (dx >= tw) break;
                const Cell *c = rc[q];
                if (c->cp == ' ') continue;
                Cell *d = &g_sc_cur[(size_t)dy * (size_t)tw + (size_t)dx];
                d->cp = c->cp; d->fg = c->fg; d->bg = c->bg; d->bold = c->bold; d->hasbg = c->hasbg;
                if (sc_is_wide(c->cp) && dx + 1 < tw) g_sc_cur[(size_t)dy * (size_t)tw + (size_t)dx + 1].cp = 0;
            }
            sx = e + 1;
        }
    }
}

static bool cell_eq(const Cell *a, const Cell *b)
{
    if (a->cp != b->cp || a->hasbg != b->hasbg || a->bold != b->bold) return false;
    if (a->hasbg && !same(a->bg, b->bg)) return false;
    if ((a->cp != ' ' || a->hasbg) && !same(a->fg, b->fg)) return false;
    return true;
}

/* Scale g_fb to tw x th and emit only what changed since the last frame. */
static void view_emit_scaled(Buf *b, int ox, int oy, int tw, int th, double s)
{
    size_t need = (size_t)tw * (size_t)th;
    if (need > g_sc_cap) {
        Cell *c = realloc(g_sc_cur, need * sizeof(Cell));
        if (c) g_sc_cur = c;
        Cell *p = realloc(g_sc_prev, need * sizeof(Cell));
        if (p) g_sc_prev = p;
        if (!c || !p) return;
        g_sc_cap = need;
        g_sc_valid = false;
    }
    bool full = !g_sc_valid || tw != g_sc_w || th != g_sc_h || ox != g_sc_ox || oy != g_sc_oy;
    view_scale_compose(tw, th, s);
    if (full) bput(b, "\x1b[0m\x1b[2J", 8);

    int bold = 0, hasbg = 0, fgset = 0;
    RGB fg = {0,0,0}, bg = {0,0,0};
    bput(b, "\x1b[0m", 4);
    for (int y = 0; y < th; y++) {
        int cx = -1;                                        /* where the terminal cursor is, -1 = unknown */
        for (int x = 0; x < tw; x++) {
            const Cell *c = &g_sc_cur[(size_t)y * (size_t)tw + (size_t)x];
            if (c->cp == 0) continue;                       /* wide-char continuation cell */
            if (!full && cell_eq(c, &g_sc_prev[(size_t)y * (size_t)tw + (size_t)x])) continue;
            if (cx != x) bprintf(b, "\x1b[%d;%dH", oy + y + 1, ox + x + 1);
            if (c->bold != bold) {
                bput(b, c->bold ? "\x1b[1m" : "\x1b[22m", c->bold ? 4 : 5);
                bold = c->bold;
            }
            if (c->hasbg) {
                if (!hasbg || !same(bg, c->bg)) {
                    bprintf(b, "\x1b[48;2;%d;%d;%dm", c->bg.r, c->bg.g, c->bg.b);
                    bg = c->bg; hasbg = 1;
                }
            } else if (hasbg) {
                bput(b, "\x1b[49m", 5); hasbg = 0;
            }
            if (c->cp != ' ' || c->hasbg) {
                if (!fgset || !same(fg, c->fg)) {
                    bprintf(b, "\x1b[38;2;%d;%d;%dm", c->fg.r, c->fg.g, c->fg.b);
                    fg = c->fg; fgset = 1;
                }
            }
            bcp(b, c->cp);
            cx = x + (sc_is_wide(c->cp) ? 2 : 1);
        }
        if (b->n > b->cap / 2) { write_all(b->p, b->n); b->n = 0; }   /* big windows: stream, don't truncate */
    }
    bput(b, "\x1b[0m", 4);

    Cell *tmp = g_sc_cur; g_sc_cur = g_sc_prev; g_sc_prev = tmp;
    g_sc_w = tw; g_sc_h = th; g_sc_ox = ox; g_sc_oy = oy; g_sc_valid = true;
}

/* Send the finished frame for whichever view was picked. */
static void view_emit(Buf *b, const ViewLayout *v)
{
    if (v->mode == VIEW_COMPACT)
        emit_frame_rect(b, v->ox, v->oy, v->cw, v->ch, true);
    else if (v->mode == VIEW_FULL && v->scale <= 1.0)
        emit_frame(b, v->ox, v->oy, true);
    else if (v->mode == VIEW_FULL)
        view_emit_scaled(b, v->ox, v->oy, v->tw, v->th, v->scale);
}

/* "Terminal too small" notice, clipped so it never wraps. */
static void view_too_small(int cols, int rows, int min_w, int min_h)
{
    char m[160];
    int n = snprintf(m, sizeof m, "Too small: need %dx%d, have %dx%d", min_w, min_h, cols, rows);
    if (n > cols) n = cols > 0 ? cols : 0;
    write_str("\x1b[H\x1b[0m");
    write_all(m, (size_t)n);
    write_str("\x1b[K");
}

/* ---------------------------------------------------------------- terminal */

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static volatile sig_atomic_t g_quit = 0;
static double g_t0 = 0;
static struct termios g_old;
static bool g_raw = false;

static void term_enter(void)
{
    if (isatty(STDIN_FILENO) && tcgetattr(STDIN_FILENO, &g_old) == 0) {
        struct termios r = g_old;
        r.c_lflag &= ~(tcflag_t)(ICANON | ECHO);
        r.c_cc[VMIN] = 0; r.c_cc[VTIME] = 0;
        tcsetattr(STDIN_FILENO, TCSANOW, &r);
        g_raw = true;
    }
    write_str("\x1b[?1049h\x1b[?25l\x1b[2J");
}

static void term_leave(void)
{
    write_str("\x1b[0m\x1b[?25h\x1b[?1049l");
    if (g_raw) {
        tcsetattr(STDIN_FILENO, TCSANOW, &g_old);
        g_raw = false;
    }
}

static void on_signal(int sig) { (void)sig; g_quit = 1; }

#endif
