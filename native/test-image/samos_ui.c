/*
 * SAMOS guest system UI ("One UI 9.0" style) — original implementation, GPL-3.0.
 *
 * This is the bundled SAMOS guest OS userspace. It is a self-contained
 * software-rendered phone system:
 *
 *   - renders its own framebuffer into a shared memory file (/dev/fb0),
 *     which the SAMOS host app maps and displays on a SurfaceView;
 *   - reads touch input events from /dev/input/touch, written by the host;
 *   - boots with a Samsung-style animation, then runs a full One UI 9.0
 *     style home screen, app drawer, dock, gesture bar and a set of
 *     Samsung-style system apps (Phone, Messages, Camera, Gallery,
 *     Calculator, Clock, Notes, Settings) — all interactive.
 *
 * Runs inside the SAMOS guest-runner ptrace container (paths like /dev/fb0
 * are transparently redirected into the guest rootfs) and also standalone
 * for testing (env vars SAMOS_FB / SAMOS_TOUCH override the paths).
 *
 * NOTE: the guest-runner ptrace container only translates syscalls of the
 * main thread, so ALL path-based syscalls (open of fb + touch) happen on
 * the main thread before the input thread is spawned; the thread only
 * reads from the inherited fd.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <time.h>
#include <math.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/utsname.h>

#define FB_W 1440
#define FB_H 2304
#define FB_HDR 64          /* header bytes before pixel data */
#define FB_MAGIC 0x53414D46u /* "SAMF" */

/* shared framebuffer header (all u32, little endian) */
enum {
    FH_MAGIC = 0, FH_VERSION, FH_WIDTH, FH_HEIGHT, FH_FORMAT, FH_SEQ,
    FH_STATE, FH_TOUCHES, /* 8 used, 8 reserved */
};

/* guest states reported in the header */
#define GS_BOOT  0
#define GS_HOME  1
#define GS_DRAWER 2
#define GS_APP   3

/* input event types */
#define EV_DOWN 0
#define EV_MOVE 1
#define EV_UP   2

#ifndef FB_PATH_DEFAULT
#define FB_PATH_DEFAULT "/dev/fb0"
#endif
#ifndef TOUCH_PATH_DEFAULT
#define TOUCH_PATH_DEFAULT "/dev/input/touch"
#endif

static const char *fb_path_env(void) {
    const char *p = getenv("SAMOS_FB");
    return (p && p[0]) ? p : FB_PATH_DEFAULT;
}
static const char *touch_path_env(void) {
    const char *p = getenv("SAMOS_TOUCH");
    return (p && p[0]) ? p : TOUCH_PATH_DEFAULT;
}

/* ------------------------------------------------------------------ */
/* framebuffer                                                        */
/* ------------------------------------------------------------------ */

static uint32_t *fb_mem;        /* mapped file: header + pixels        */
static uint32_t *fb_hdr;        /* = fb_mem (header is u32 words)      */
static unsigned char *fb_px;    /* = fb_mem + FB_HDR (RGBA bytes)      */
static uint32_t *back;          /* offscreen render buffer, RGBA words */

/* pixel word with memory byte order R,G,B,A on little endian:
 * value = A<<24 | B<<16 | G<<8 | R */
static inline uint32_t rgba(int r, int g, int b, int a) {
    if (r < 0) r = 0; if (r > 255) r = 255;
    if (g < 0) g = 0; if (g > 255) g = 255;
    if (b < 0) b = 0; if (b > 255) b = 255;
    if (a < 0) a = 0; if (a > 255) a = 255;
    return ((uint32_t)a << 24) | ((uint32_t)b << 16) | ((uint32_t)g << 8) | (uint32_t)r;
}
/* constant-expression version so static theme initializers work:
 * hex 0xRRGGBB -> word A<<24 | B<<16 | G<<8 | R */
#define RGB(hex) (0xFF000000u | (((uint32_t)(hex) & 0xFFu) << 16) \
                  | ((uint32_t)(hex) & 0xFF00u) | (((uint32_t)(hex) >> 16) & 0xFFu))

static int clipx0, clipy0, clipx1, clipy1;

static void clip_reset(void) { clipx0 = 0; clipy0 = 0; clipx1 = FB_W; clipy1 = FB_H; }
static void clip_set(int x, int y, int w, int h) {
    if (x < 0) x = 0; if (y < 0) y = 0;
    if (x + w > FB_W) w = FB_W - x;
    if (y + h > FB_H) h = FB_H - y;
    clipx0 = x; clipy0 = y; clipx1 = x + w; clipy1 = y + h;
    if (clipx1 < clipx0) clipx1 = clipx0;
    if (clipy1 < clipy0) clipy1 = clipy0;
}

static inline void put_px(int x, int y, uint32_t c) {
    if (x < clipx0 || x >= clipx1 || y < clipy0 || y >= clipy1) return;
    back[(size_t)y * FB_W + x] = c;
}

static inline void blend_px(int x, int y, uint32_t c, int alpha) {
    if (x < clipx0 || x >= clipx1 || y < clipy0 || y >= clipy1) return;
    uint32_t *p = back + (size_t)y * FB_W + x;
    uint32_t d = *p;
    int dr = d & 0xFF, dg = (d >> 8) & 0xFF, db = (d >> 16) & 0xFF;
    int sr = c & 0xFF, sg = (c >> 8) & 0xFF, sb = (c >> 16) & 0xFF;
    int r = sr * alpha + dr * (255 - alpha);
    int g = sg * alpha + dg * (255 - alpha);
    int b = sb * alpha + db * (255 - alpha);
    *p = rgba(r >> 8, g >> 8, b >> 8, 255);
}

static void fill_rect(int x, int y, int w, int h, uint32_t c) {
    if (x < clipx0) { w -= clipx0 - x; x = clipx0; }
    if (y < clipy0) { h -= clipy0 - y; y = clipy0; }
    if (x + w > clipx1) w = clipx1 - x;
    if (y + h > clipy1) h = clipy1 - y;
    if (w <= 0 || h <= 0) return;
    for (int row = y; row < y + h; row++) {
        uint32_t *p = back + (size_t)row * FB_W + x;
        for (int i = 0; i < w; i++) p[i] = c;
    }
}

static void blend_rect(int x, int y, int w, int h, uint32_t c, int alpha) {
    if (x < clipx0) { w -= clipx0 - x; x = clipx0; }
    if (y < clipy0) { h -= clipy0 - y; y = clipy0; }
    if (x + w > clipx1) w = clipx1 - x;
    if (y + h > clipy1) h = clipy1 - y;
    if (w <= 0 || h <= 0 || alpha <= 0) return;
    if (alpha > 255) alpha = 255;
    for (int row = y; row < y + h; row++)
        for (int i = 0; i < w; i++)
            blend_px(x + i, row, c, alpha);
}

static void fill_circle(int cx, int cy, int r, uint32_t c) {
    if (r <= 0) return;
    int y0 = cy - r, y1 = cy + r;
    if (y0 < clipy0) y0 = clipy0;
    if (y1 > clipy1) y1 = clipy1;
    for (int y = y0; y < y1; y++) {
        int dy = y - cy;
        long dx2 = (long)r * r - (long)dy * dy;
        if (dx2 < 0) continue;
        int dx = (int)sqrt((double)dx2);
        int xa = cx - dx, xb = cx + dx + 1;
        if (xa < clipx0) xa = clipx0;
        if (xb > clipx1) xb = clipx1;
        for (int x = xa; x < xb; x++) put_px(x, y, c);
    }
}

static void blend_circle(int cx, int cy, int r, uint32_t c, int alpha) {
    if (r <= 0 || alpha <= 0) return;
    if (alpha > 255) alpha = 255;
    int y0 = cy - r, y1 = cy + r;
    if (y0 < clipy0) y0 = clipy0;
    if (y1 > clipy1) y1 = clipy1;
    for (int y = y0; y < y1; y++) {
        int dy = y - cy;
        long dx2 = (long)r * r - (long)dy * dy;
        if (dx2 < 0) continue;
        int dx = (int)sqrt((double)dx2);
        int xa = cx - dx, xb = cx + dx + 1;
        if (xa < clipx0) xa = clipx0;
        if (xb > clipx1) xb = clipx1;
        for (int x = xa; x < xb; x++) blend_px(x, y, c, alpha);
    }
}

static void fill_circle_sector(int cx, int cy, int r, int quadrant, uint32_t c) {
    /* quadrant: 0=TL 1=TR 2=BR 3=BL — for round-rect corners */
    int y0 = (quadrant < 2) ? cy - r : cy;
    int y1 = (quadrant < 2) ? cy + 1 : cy + r + 1;
    if (y0 < clipy0) y0 = clipy0;
    if (y1 > clipy1) y1 = clipy1;
    for (int y = y0; y < y1; y++) {
        int dy = y - cy;
        if (quadrant < 2 && dy > 0) continue;
        if (quadrant >= 2 && dy < 0) continue;
        long dx2 = (long)r * r - (long)dy * dy;
        if (dx2 < 0) continue;
        int dx = (int)sqrt((double)dx2);
        int xa = (quadrant == 0 || quadrant == 3) ? cx - dx : cx;
        int xb = (quadrant == 0 || quadrant == 3) ? cx + 1 : cx + dx + 1;
        if (xa < clipx0) xa = clipx0;
        if (xb > clipx1) xb = clipx1;
        for (int x = xa; x < xb; x++) put_px(x, y, c);
    }
}

static void fill_round_rect(int x, int y, int w, int h, int r, uint32_t c) {
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    fill_rect(x + r, y, w - 2 * r, h, c);
    fill_rect(x, y + r, w, h - 2 * r, c);
    fill_circle_sector(x + r, y + r, r, 0, c);
    fill_circle_sector(x + w - r - 1, y + r, r, 1, c);
    fill_circle_sector(x + w - r - 1, y + h - r - 1, r, 2, c);
    fill_circle_sector(x + r, y + h - r - 1, r, 3, c);
}

static void blend_round_rect(int x, int y, int w, int h, int r, uint32_t c, int alpha) {
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    blend_rect(x + r, y, w - 2 * r, h, c, alpha);
    blend_rect(x, y + r, w, h - 2 * r, c, alpha);
    for (int q = 0; q < 4; q++) {
        int cx = (q == 0 || q == 3) ? x + r : x + w - r - 1;
        int cy = (q < 2) ? y + r : y + h - r - 1;
        int y0 = (q < 2) ? cy - r : cy;
        int y1 = (q < 2) ? cy + 1 : cy + r + 1;
        for (int yy = y0; yy < y1; yy++) {
            int dy = yy - cy;
            if (q < 2 && dy > 0) continue;
            if (q >= 2 && dy < 0) continue;
            long dx2 = (long)r * r - (long)dy * dy;
            if (dx2 < 0) continue;
            int dx = (int)sqrt((double)dx2);
            int xa = (q == 0 || q == 3) ? cx - dx : cx;
            int xb = (q == 0 || q == 3) ? cx + 1 : cx + dx + 1;
            for (int xx = xa; xx < xb; xx++) blend_px(xx, yy, c, alpha);
        }
    }
}

/* thick line with round caps: distance-to-segment rasterization */
static void draw_line(float x0, float y0, float x1, float y1, float w, uint32_t c) {
    float dx = x1 - x0, dy = y1 - y0;
    float len2 = dx * dx + dy * dy;
    float hw = w / 2.0f;
    int minx = (int)(fminf(x0, x1) - hw - 1), maxx = (int)(fmaxf(x0, x1) + hw + 1);
    int miny = (int)(fminf(y0, y1) - hw - 1), maxy = (int)(fmaxf(y0, y1) + hw + 1);
    if (minx < clipx0) minx = clipx0;
    if (miny < clipy0) miny = clipy0;
    if (maxx > clipx1) maxx = clipx1;
    if (maxy > clipy1) maxy = clipy1;
    for (int y = miny; y < maxy; y++) {
        for (int x = minx; x < maxx; x++) {
            float px = x + 0.5f - x0, py = y + 0.5f - y0;
            float t = len2 > 0 ? (px * dx + py * dy) / len2 : 0;
            if (t < 0) t = 0;
            if (t > 1) t = 1;
            float cx = px - t * dx, cy = py - t * dy;
            if (cx * cx + cy * cy <= hw * hw) put_px(x, y, c);
        }
    }
}

/* ------------------------------------------------------------------ */
/* stroke font                                                        */
/* ------------------------------------------------------------------ */

/* Each glyph: polylines in a 3x5 cell (y down, cap height 5), descenders
 * may reach 6.5. '|' separates subpaths, points are "x,y" floats. */
typedef struct { char ch; float w; const char *strokes; } Glyph;

static const Glyph glyphs[] = {
    {'0', 3.0f, "1,0 2,0 3,1 3,4 2,5 1,5 0,4 0,1 1,0"},
    {'1', 2.2f, "0.6,1.2 1.7,0 1.7,5"},
    {'2', 3.0f, "0.4,1.3 1.2,0 2.2,0 2.8,0.8 2.8,1.8 0.4,5 3,5"},
    {'3', 3.0f, "0.4,0.8 1.2,0 2.3,0 2.8,0.6 2.8,1.7 2.1,2.5 1.2,2.5|1.2,2.5 2.2,2.6 2.9,3.3 2.8,4.3 2,5 0.9,5 0.2,4.3"},
    {'4', 3.0f, "2.3,5 2.3,0 0.3,3.4 3,3.4"},
    {'5', 3.0f, "2.8,0 0.5,0 0.4,2.4|0.4,2.4 1.3,2 2.2,2.2 2.8,3 2.8,4 2.1,5 1,5 0.2,4.4"},
    {'6', 3.0f, "2.6,0.8 1.8,0 1,0.5 0.4,2 0.4,3.8 1.2,5 2.2,5 2.8,4.2 2.8,3.2 2.1,2.5 1.1,2.5 0.4,3.1"},
    {'7', 3.0f, "0.3,0 3,0 1.4,5"},
    {'8', 3.0f, "1,0 2,0 2.8,0.7 2.8,1.8 2,2.5 2.8,3.2 2.8,4.3 2,5 1,5 0.3,4.3 0.3,3.2 1,2.5 0.3,1.8 0.3,0.7 1,0"},
    {'9', 3.0f, "0.4,4.2 1.2,5 2,4.5 2.6,3 2.6,1.2 1.8,0 0.8,0 0.2,0.8 0.2,1.8 0.9,2.5 1.9,2.5 2.6,1.9"},
    {'A', 3.0f, "0,5 1.5,0 3,5|0.6,3.4 2.4,3.4"},
    {'B', 2.9f, "0.5,0 0.5,5|0.5,0 1.8,0 2.6,0.6 2.6,1.7 2,2.4 0.5,2.4|2,2.4 2.8,3 2.8,4.2 2,5 0.5,5"},
    {'C', 3.0f, "2.7,0.9 2,0 1.1,0 0.3,1 0.3,4 1.1,5 2,5 2.7,4.1"},
    {'D', 3.0f, "0.5,0 0.5,5|0.5,0 1.9,0 2.8,1.2 2.8,3.8 1.9,5 0.5,5"},
    {'E', 2.7f, "2.8,0 0.5,0 0.5,5 2.8,5|0.5,2.4 2.2,2.4"},
    {'F', 2.6f, "2.8,0 0.5,0 0.5,5|0.5,2.4 2.1,2.4"},
    {'G', 3.1f, "2.7,0.9 2,0 1.1,0 0.3,1 0.3,4 1.1,5 2,5 2.7,4.1 2.7,2.7|1.6,2.7 2.7,2.7"},
    {'H', 3.0f, "0.4,0 0.4,5|2.6,0 2.6,5|0.4,2.5 2.6,2.5"},
    {'I', 1.4f, "1.2,0 1.2,5|0.3,0 2.1,0|0.3,5 2.1,5"},
    {'J', 2.4f, "2.2,0 2.2,4 1.5,5 0.7,5 0.2,4.3"},
    {'K', 2.9f, "0.4,0 0.4,5|2.8,0 0.4,2.6|1.3,1.8 2.9,5"},
    {'L', 2.5f, "0.5,0 0.5,5 2.8,5"},
    {'M', 3.4f, "0.3,5 0.3,0 1.7,2.6 3.1,0 3.1,5"},
    {'N', 3.0f, "0.3,5 0.3,0 2.7,5 2.7,0"},
    {'O', 3.1f, "1,0 2,0 3,1 3,4 2,5 1,5 0,4 0,1 1,0"},
    {'P', 2.8f, "0.5,5 0.5,0 2,0 2.8,0.8 2.8,1.8 2,2.6 0.5,2.6"},
    {'Q', 3.2f, "1,0 2,0 3,1 3,4 2,5 1,5 0,4 0,1 1,0|1.9,3.6 3.1,5.4"},
    {'R', 2.9f, "0.5,5 0.5,0 2,0 2.8,0.8 2.8,1.8 2,2.6 0.5,2.6|1.5,2.6 2.9,5"},
    {'S', 2.9f, "2.7,0.8 2,0 1,0 0.3,0.7 0.3,1.6 1,2.3 2,2.5 2.7,3.2 2.7,4.3 2,5 1,5 0.3,4.2"},
    {'T', 2.8f, "0.3,0 2.7,0|1.5,0 1.5,5"},
    {'U', 3.0f, "0.3,0 0.3,4 1,5 2,5 2.7,4 2.7,0"},
    {'V', 3.0f, "0.2,0 1.5,5 2.8,0"},
    {'W', 3.6f, "0.2,0 1,5 1.8,2.4 2.6,5 3.4,0"},
    {'X', 3.0f, "0.3,0 2.7,5|2.7,0 0.3,5"},
    {'Y', 3.0f, "0.3,0 1.5,2.4 2.7,0|1.5,2.4 1.5,5"},
    {'Z', 2.9f, "0.3,0 2.7,0 0.3,5 2.7,5"},
    {'a', 2.5f, "2.3,2 2.3,5|2.3,2.6 1.7,2 0.7,2 0.2,2.6 0.2,4.4 0.7,5 1.7,5 2.3,4.4"},
    {'b', 2.5f, "0.3,0 0.3,5|0.3,2.6 0.9,2 1.9,2 2.4,2.6 2.4,4.4 1.9,5 0.9,5 0.3,4.4"},
    {'c', 2.4f, "2.2,2.4 1.6,2 0.7,2 0.2,2.6 0.2,4.4 0.7,5 1.6,5 2.2,4.6"},
    {'d', 2.5f, "2.2,0 2.2,5|2.2,2.6 1.6,2 0.6,2 0.1,2.6 0.1,4.4 0.6,5 1.6,5 2.2,4.4"},
    {'e', 2.5f, "0.2,3.4 2.3,3.4 2.3,2.8 1.7,2 0.7,2 0.2,2.6 0.2,4.4 0.7,5 1.7,5 2.3,4.5"},
    {'f', 1.9f, "2.0,0.6 1.5,0 0.9,0 0.6,0.6 0.6,5|0.2,2.2 1.4,2.2"},
    {'g', 2.5f, "2.3,2 2.3,6.4|2.3,2.6 1.7,2 0.7,2 0.2,2.6 0.2,4.4 0.7,5 1.7,5 2.3,4.4"},
    {'h', 2.5f, "0.3,0 0.3,5|0.3,2.6 0.9,2 1.9,2 2.4,2.6 2.4,5"},
    {'i', 1.0f, "0.5,0 0.6,0.1|0.5,1.7 0.5,5"},
    {'j', 1.4f, "0.9,0 1.0,0.1|1.0,1.7 1.0,5.4 0.5,6.3 0,6.1"},
    {'k', 2.3f, "0.3,0 0.3,5|2.0,2 0.3,3.8|1.0,3 2.1,5"},
    {'l', 1.0f, "0.5,0 0.5,5"},
    {'m', 3.6f, "0.3,2 0.3,5|0.3,2.6 0.7,2 1.2,2 1.5,2.4 1.5,5|1.5,2.6 1.9,2 2.4,2 2.7,2.4 2.7,5"},
    {'n', 2.5f, "0.3,2 0.3,5|0.3,2.6 0.9,2 1.9,2 2.3,2.6 2.3,5"},
    {'o', 2.5f, "0.7,2 1.7,2 2.2,2.6 2.2,4.4 1.7,5 0.7,5 0.2,4.4 0.2,2.6 0.7,2"},
    {'p', 2.5f, "0.3,2 0.3,6.4|0.3,2.6 0.9,2 1.9,2 2.4,2.6 2.4,4.4 1.9,5 0.9,5 0.3,4.4"},
    {'q', 2.5f, "2.2,2 2.2,6.4|2.2,2.6 1.6,2 0.6,2 0.1,2.6 0.1,4.4 0.6,5 1.6,5 2.2,4.4"},
    {'r', 1.9f, "0.4,2 0.4,5|0.4,2.6 1.0,2 1.8,2"},
    {'s', 2.3f, "2.1,2.4 1.5,2 0.7,2 0.2,2.6 0.8,3.4 1.7,3.7 2.2,4.4 1.6,5 0.7,5 0.2,4.6"},
    {'t', 1.9f, "0.4,2.2 1.9,2.2|1.4,0.5 1.4,4.2 1.8,5 2.4,4.7"},
    {'u', 2.5f, "0.3,2 0.3,4.4 0.8,5 1.8,5 2.3,4.4|2.3,2 2.3,5"},
    {'v', 2.4f, "0.2,2 1.3,5 2.4,2"},
    {'w', 3.4f, "0.2,2 0.9,5 1.7,3 2.5,5 3.2,2"},
    {'x', 2.4f, "0.3,2 2.3,5|2.3,2 0.3,5"},
    {'y', 2.4f, "0.2,2 1.3,6.2|2.4,2 1.3,6.2"},
    {'z', 2.3f, "0.3,2 2.1,2 0.3,5 2.1,5"},
    {' ', 1.5f, ""},
    {'.', 1.1f, "0.4,4.8 0.5,4.9"},
    {',', 1.2f, "0.7,4.8 0.4,6.2"},
    {':', 1.0f, "0.5,1.4 0.6,1.5|0.5,4.4 0.6,4.5"},
    {';', 1.2f, "0.6,1.4 0.7,1.5|0.6,4.6 0.3,6"},
    {'!', 1.0f, "1.0,0 1.1,3.4|1.0,4.8 1.1,4.9"},
    {'?', 2.4f, "0.3,1 1,0 2.2,0 2.7,0.9 2.7,1.9 1.5,2.9 1.5,3.6|1.5,4.8 1.6,4.9"},
    {'\'', 0.9f, "0.8,0 0.6,1.4"},
    {'"', 1.6f, "0.5,0 0.3,1.4|1.5,0 1.3,1.4"},
    {'-', 1.8f, "0.3,2.9 2.1,2.9"},
    {'+', 2.4f, "1.2,1.3 1.2,4.3|0,2.8 2.4,2.8"},
    {'/', 2.2f, "2.5,0 0.3,5.5"},
    {'%', 3.0f, "2.7,0 0.3,5|0.9,1.5 0.8,0.9|2.3,4.4 2.2,3.8"},
    {'(', 1.6f, "2.1,0 0.9,1.4 0.9,3.6 2.1,5"},
    {')', 1.6f, "0.9,0 2.1,1.4 2.1,3.6 0.9,5"},
    {'<', 2.6f, "2.3,0.8 0.6,2.8 2.3,4.8"},
    {'>', 2.6f, "0.7,0.8 2.4,2.8 0.7,4.8"},
    {'=', 2.4f, "0.4,1.9 2.4,1.9|0.4,3.7 2.4,3.7"},
    {'*', 2.2f, "1.1,1 1.1,4|0.3,1.7 1.9,3.3|1.9,1.7 0.3,3.3"},
    {'#', 2.8f, "1.0,0.6 0.7,4.8|2.3,0.6 2.0,4.8|0.2,1.9 2.7,1.9|0.1,3.5 2.6,3.5"},
    {'_', 2.4f, "0.3,5.7 2.4,5.7"},
};

static const Glyph *find_glyph(char ch) {
    for (size_t i = 0; i < sizeof(glyphs) / sizeof(glyphs[0]); i++)
        if (glyphs[i].ch == ch) return &glyphs[i];
    if (ch >= 'a' && ch <= 'z') ch = (char)(ch - 'a' + 'A'); /* fallback */
    for (size_t i = 0; i < sizeof(glyphs) / sizeof(glyphs[0]); i++)
        if (glyphs[i].ch == ch) return &glyphs[i];
    return NULL;
}

static void draw_glyph(char ch, float x, float y, float cap_px, uint32_t color, float weight) {
    const Glyph *g = find_glyph(ch);
    if (!g || !g->strokes[0]) return;
    float s = cap_px / 5.0f;
    float lw = cap_px * weight;
    if (lw < 2) lw = 2;
    const char *p = g->strokes;
    float px = 0, py = 0;
    int have = 0;
    while (*p) {
        if (*p == '|') { have = 0; p++; continue; }
        if (*p == ' ') { p++; continue; }
        char buf[32]; int bi = 0;
        while (*p && *p != ' ' && *p != '|' && bi < 31) buf[bi++] = *p++;
        buf[bi] = 0;
        char *comma = strchr(buf, ',');
        if (!comma) continue;
        float gx = (float)atof(buf), gy = (float)atof(comma + 1);
        float wx = x + gx * s, wy = y + gy * s;
        if (have) draw_line(px, py, wx, wy, lw, color);
        px = wx; py = wy; have = 1;
    }
}

static float measure_text(const char *s, float cap_px) {
    float s_ = cap_px / 5.0f;
    float w = 0;
    for (; *s; s++) {
        const Glyph *g = find_glyph(*s);
        w += (g ? g->w : 2.5f) * s_ + s_ * 0.55f;
    }
    return w > s_ * 0.55f ? w - s_ * 0.55f : 0;
}

static void draw_text_w(float x, float y, const char *s, float cap_px, uint32_t color, float weight) {
    float s_ = cap_px / 5.0f;
    for (; *s; s++) {
        const Glyph *g = find_glyph(*s);
        draw_glyph(*s, x, y, cap_px, color, weight);
        x += (g ? g->w : 2.5f) * s_ + s_ * 0.55f;
    }
}
static void draw_text(float x, float y, const char *s, float cap_px, uint32_t color) {
    draw_text_w(x, y, s, cap_px, color, 0.13f);
}
static void draw_text_centered(float cx, float y, const char *s, float cap, uint32_t c) {
    draw_text(cx - measure_text(s, cap) / 2, y, s, cap, c);
}

/* forward decls */
static void render_keyboard(void);
static void render_photo(int idx, int x, int y, int w, int h);
static void draw_switch(int x, int y, int on);
static void draw_status_bar(void);
static void app_header(const char *title);

/* ------------------------------------------------------------------ */
/* theme                                                              */
/* ------------------------------------------------------------------ */

typedef struct {
    uint32_t bg, surface, text, sub, accent, accent_soft, divider, danger, success;
} Theme;

static Theme theme_light = {
    .bg = RGB(0xF5F6F8), .surface = RGB(0xFFFFFF), .text = RGB(0x17181C),
    .sub = RGB(0x7C8087), .accent = RGB(0x1E6BFF), .accent_soft = RGB(0xE3EDFF),
    .divider = RGB(0xE8EAED), .danger = RGB(0xF26380), .success = RGB(0x2FB893),
};
static Theme theme_dark = {
    .bg = RGB(0x121316), .surface = RGB(0x1E1F23), .text = RGB(0xF2F3F5),
    .sub = RGB(0x9EA2A8), .accent = RGB(0x6FA8FF), .accent_soft = RGB(0x1D3357),
    .divider = RGB(0x38393E), .danger = RGB(0xF27F97), .success = RGB(0x3FC6A2),
};
static Theme *T = &theme_light;
static int dark_mode = 0;
static float brightness = 1.0f;   /* 0.15 .. 1.0 */
static int wifi_on = 1, bt_on = 0, dnd_on = 0;

static void apply_theme(void) {
    T = dark_mode ? &theme_dark : &theme_light;
}

/* ------------------------------------------------------------------ */
/* input                                                              */
/* ------------------------------------------------------------------ */

typedef struct { int type; int x; int y; } TouchEvent;
static TouchEvent evq[64];
static int evq_head, evq_tail;
static pthread_mutex_t evq_mu = PTHREAD_MUTEX_INITIALIZER;
static volatile int input_running = 1;
static volatile uint32_t total_touches = 0;

static void push_event(int type, int x, int y) {
    pthread_mutex_lock(&evq_mu);
    int next = (evq_tail + 1) % 64;
    if (next != evq_head) {
        evq[evq_tail].type = type; evq[evq_tail].x = x; evq[evq_tail].y = y;
        evq_tail = next;
    }
    pthread_mutex_unlock(&evq_mu);
}

static int pop_event(TouchEvent *out) {
    pthread_mutex_lock(&evq_mu);
    if (evq_head == evq_tail) { pthread_mutex_unlock(&evq_mu); return 0; }
    *out = evq[evq_head];
    evq_head = (evq_head + 1) % 64;
    pthread_mutex_unlock(&evq_mu);
    return 1;
}

/* Runs on the input thread: only reads from the fd opened by main(). */
static void *input_thread(void *arg) {
    int fd = (int)(long)arg;
    unsigned char buf[256];
    unsigned char rem[16];
    int rem_len = 0;
    while (input_running) {
        int n = (int)read(fd, buf, sizeof(buf));
        if (n <= 0) {
            struct timespec ts = {0, 8 * 1000 * 1000};
            nanosleep(&ts, NULL);
            continue;
        }
        int i = 0;
        /* finish a partial event from the previous read */
        if (rem_len > 0) {
            while (rem_len < 16 && i < n) rem[rem_len++] = buf[i++];
            if (rem_len == 16) {
                int type, x, y;
                memcpy(&type, rem, 4); memcpy(&x, rem + 4, 4); memcpy(&y, rem + 8, 4);
                if (type >= EV_DOWN && type <= EV_UP) { push_event(type, x, y); total_touches++; }
                rem_len = 0;
            }
        }
        while (i + 16 <= n) {
            int type, x, y;
            memcpy(&type, buf + i, 4); memcpy(&x, buf + i + 4, 4); memcpy(&y, buf + i + 8, 4);
            if (type >= EV_DOWN && type <= EV_UP) { push_event(type, x, y); total_touches++; }
            i += 16;
        }
        while (i < n) rem[rem_len++] = buf[i++];
    }
    close(fd);
    return NULL;
}

/* ------------------------------------------------------------------ */
/* app model                                                          */
/* ------------------------------------------------------------------ */

enum { AP_PHONE, AP_MESSAGES, AP_CAMERA, AP_GALLERY, AP_CALC, AP_CLOCK, AP_NOTES, AP_SETTINGS };
static const char *app_names[8] = {
    "Phone", "Messages", "Camera", "Gallery", "Calculator", "Clock", "Notes", "Settings"
};
static const uint32_t app_colors[8] = {
    0x2FB893, 0x1E6BFF, 0x54C7D9, 0xFFB08A, 0x7C5CE8, 0x3E8DF3, 0xF5B93E, 0x8B5CD6
};
static int cur_app = AP_SETTINGS;
static int guest_state = GS_BOOT;

/* Phone */
static char dial_digits[24];
static int calling = 0;
static long call_start = 0;

/* Messages */
typedef struct { const char *name; const char **msgs; int nmsgs; int color; } Chat;
static const char *msgs_mom[] = {"Did you eat?", "Call me when you land", "Love you!"};
static const char *msgs_alex[] = {"Game tonight?", "I'll bring the controller"};
static const char *msgs_bank[] = {"Your OTP is 4821. Do not share it."};
static Chat chats[3] = {
    {"Mom", msgs_mom, 3, 0xF26380},
    {"Alex Kim", msgs_alex, 2, 0x1E6BFF},
    {"Bank", msgs_bank, 1, 0x2FB893},
};
static int open_chat = -1;
static char chat_input[64];
static char chat_extra[3][6][64];
static int chat_extra_n[3];
static int kb_visible = 0;

/* Gallery */
#define GALLERY_BASE 12
#define GALLERY_MAX 20
static int gallery_count = GALLERY_BASE;
static int photo_view = -1;
static int last_capture = -1;

/* Calculator */
static char calc_expr[32];
static double calc_acc = 0;
static char calc_op = 0;
static int calc_fresh = 1;
static char calc_display[32];

/* Clock */
static int alarm1_on = 1, alarm2_on = 0;

/* Notes */
typedef struct { char title[40]; char body[160]; } Note;
static Note notes[8] = {
    {"Groceries", "Milk, eggs, dates, coffee"},
    {"Ideas", "SAMOS guest OS shipped in an APK"},
    {"Flight", "Check in Thursday 9:40 PM"},
};
static int notes_count = 3;
static int note_edit = -1;
static char note_buf[160];

/* Settings */
static int settings_page = 0; /* 0 list, 1 display, 2 connections, 3 sounds, 4 battery, 5 about */

/* Camera */
static int cam_front = 0;
static int cam_flash = 0; /* flash frames remaining */

/* navigation gesture state */
static float touch_start_x, touch_start_y;
static int touch_down = 0;
static int moved_far = 0;

/* ------------------------------------------------------------------ */
/* time helpers                                                       */
/* ------------------------------------------------------------------ */

static const char *wdays[7] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
static const char *months[12] = {"January", "February", "March", "April", "May", "June",
                                 "July", "August", "September", "October", "November", "December"};

static void now_breakdown(struct tm *tm_out) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    time_t t = ts.tv_sec;
    localtime_r(&t, tm_out);
}
static long mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

static void fmt_time(char *buf, size_t n, struct tm *tm) {
    snprintf(buf, n, "%d:%02d", tm->tm_hour % 12 == 0 ? 12 : tm->tm_hour % 12, tm->tm_min);
}

/* ------------------------------------------------------------------ */
/* status bar / nav bar                                               */
/* ------------------------------------------------------------------ */

#define STATUS_H 96
#define NAV_H 108

static void draw_signal_battery(struct tm *tm) {
    char tbuf[16];
    fmt_time(tbuf, sizeof(tbuf), tm);
    uint32_t txt = (guest_state == GS_HOME || guest_state == GS_DRAWER) ? RGB(0xFFFFFF) : T->text;
    draw_text(52, 26, tbuf, 42, txt);
    /* signal bars */
    int bx = FB_W - 470;
    for (int i = 0; i < 4; i++)
        fill_rect(bx + i * 22, 62 - 12 - i * 9, 14, 12 + i * 9, txt);
    /* wifi dome */
    fill_circle_sector(FB_W - 360, 74, 26, 2, txt);
    fill_circle_sector(FB_W - 360, 74, 26, 3, txt);
    /* battery */
    draw_text(FB_W - 300, 26, "78%", 42, txt);
    fill_round_rect(FB_W - 190, 40, 64, 32, 10, txt);
    fill_rect(FB_W - 122, 50, 8, 12, txt);
    fill_round_rect(FB_W - 184, 46, 40, 20, 6, RGB(0x000000));
}

static void draw_status_bar(void) {
    struct tm tm;
    now_breakdown(&tm);
    draw_signal_battery(&tm);
}

static void draw_nav_bar(void) {
    /* One UI portrait gesture bar */
    int w = 380;
    uint32_t c = (guest_state == GS_HOME) ? RGB(0xFFFFFF) : T->sub;
    blend_round_rect(FB_W / 2 - w / 2, FB_H - NAV_H / 2 - 6, w, 12, 6, c, 220);
}

/* ------------------------------------------------------------------ */
/* icons (procedural squircle app icons)                              */
/* ------------------------------------------------------------------ */

static void icon_squircle(int x, int y, int size, uint32_t color) {
    fill_round_rect(x, y, size, size, size * 38 / 100, color);
    blend_round_rect(x, y, size, size / 2, size * 38 / 100, RGB(0xFFFFFF), 28);
}

/* white glyph drawings inside a squircle of given size */
static void draw_app_glyph(int kind, int x, int y, int size) {
    float u = size / 100.0f;   /* unit */
    uint32_t w = RGB(0xFFFFFF);
    switch (kind) {
    case AP_PHONE: /* handset */
        fill_circle(x + 30 * u, y + 34 * u, (int)(15 * u), w);
        draw_line(x + 24 * u, y + 44 * u, x + 40 * u, y + 28 * u, 9 * u, app_colors[AP_PHONE]);
        draw_line(x + 48 * u, y + 22 * u, x + 62 * u, y + 40 * u, 9 * u, w);
        draw_line(x + 40 * u, y + 66 * u, x + 62 * u, y + 76 * u, 9 * u, w);
        break;
    case AP_MESSAGES: /* bubble */
        fill_round_rect(x + 16 * u, y + 20 * u, 68 * u, 48 * u, 20 * u, w);
        fill_circle_sector(x + 32 * u, y + 66 * u, 14 * u, 2, w);
        fill_rect(x + 28 * u, y + 34 * u, 44 * u, 6 * u, app_colors[AP_MESSAGES]);
        fill_rect(x + 28 * u, y + 48 * u, 30 * u, 6 * u, app_colors[AP_MESSAGES]);
        break;
    case AP_CAMERA: /* body + lens */
        fill_round_rect(x + 14 * u, y + 26 * u, 72 * u, 50 * u, 12 * u, w);
        fill_rect(x + 30 * u, y + 18 * u, 24 * u, 12 * u, w);
        fill_circle(x + 50 * u, y + 51 * u, (int)(17 * u), app_colors[AP_CAMERA]);
        fill_circle(x + 50 * u, y + 51 * u, (int)(10 * u), w);
        break;
    case AP_GALLERY: /* mountain photo */
        fill_round_rect(x + 14 * u, y + 20 * u, 72 * u, 60 * u, 10 * u, w);
        fill_circle(x + 32 * u, y + 38 * u, (int)(8 * u), RGB(0xFFD66B));
        clip_set(x + (int)(14 * u), y + (int)(20 * u), (int)(72 * u), (int)(60 * u));
        draw_line(x + 16 * u, y + 76 * u, x + 40 * u, y + 42 * u, 10 * u, RGB(0x3E8DF3));
        draw_line(x + 36 * u, y + 52 * u, x + 56 * u, y + 30 * u, 10 * u, RGB(0x67B7FF));
        draw_line(x + 52 * u, y + 62 * u, x + 80 * u, y + 34 * u, 10 * u, RGB(0x2FB893));
        clip_reset();
        break;
    case AP_CALC: /* grid */
        fill_round_rect(x + 22 * u, y + 18 * u, 56 * u, 16 * u, 6 * u, w);
        for (int r = 0; r < 2; r++)
            for (int c = 0; c < 3; c++)
                fill_circle(x + (30 + c * 20) * u, y + (52 + r * 18) * u, (int)(6 * u), w);
        break;
    case AP_CLOCK: /* dial */
        fill_circle(x + 50 * u, y + 50 * u, (int)(30 * u), w);
        draw_line(x + 50 * u, y + 50 * u, x + 50 * u, y + 30 * u, 5 * u, app_colors[AP_CLOCK]);
        draw_line(x + 50 * u, y + 50 * u, x + 64 * u, y + 56 * u, 5 * u, app_colors[AP_CLOCK]);
        break;
    case AP_NOTES: /* lines page */
        fill_round_rect(x + 24 * u, y + 16 * u, 52 * u, 68 * u, 8 * u, w);
        for (int i = 0; i < 4; i++)
            fill_rect(x + 32 * u, y + (28 + i * 14) * u, 36 * u, 5 * u, RGB(0xF5B93E));
        break;
    case AP_SETTINGS: /* gear */
        fill_circle(x + 50 * u, y + 50 * u, (int)(26 * u), w);
        for (int i = 0; i < 8; i++) {
            float a = i * 3.14159f / 4;
            fill_circle(x + 50 * u + (int)(34 * u * cosf(a)), y + 50 * u + (int)(34 * u * sinf(a)), (int)(9 * u), w);
        }
        blend_circle(x + 50 * u, y + 50 * u, (int)(12 * u), app_colors[AP_SETTINGS], 255);
        break;
    }
}

static void draw_app_icon(int kind, int x, int y, int size, int with_label, uint32_t label_color) {
    icon_squircle(x, y, size, RGB(app_colors[kind]));
    draw_app_glyph(kind, x, y, size);
    if (with_label) {
        const char *nm = app_names[kind];
        float cap = size * 0.20f;
        draw_text_centered(x + size / 2.0f, y + size + size * 0.12f, nm, cap, label_color);
    }
}

/* ------------------------------------------------------------------ */
/* wallpaper                                                          */
/* ------------------------------------------------------------------ */

static uint32_t *wallpaper; /* cached gradient */

static void build_wallpaper(void) {
    if (!wallpaper) wallpaper = malloc((size_t)FB_W * FB_H * 4);
    uint32_t top = RGB(0x67B7FF), bot = RGB(0x7C5CE8);
    for (int y = 0; y < FB_H; y++) {
        int t = y * 255 / FB_H;
        uint32_t c = rgba(
            (((top & 0xFF) * (255 - t) + (bot & 0xFF) * t) >> 8),
            ((((top >> 8) & 0xFF) * (255 - t) + ((bot >> 8) & 0xFF) * t) >> 8),
            ((((top >> 16) & 0xFF) * (255 - t) + ((bot >> 16) & 0xFF) * t) >> 8), 255);
        uint32_t *row = wallpaper + (size_t)y * FB_W;
        for (int x = 0; x < FB_W; x++) row[x] = c;
    }
    /* soft pastel blobs */
    blend_circle(FB_W / 5, FB_H / 4, 420, RGB(0xFFFFFF), 26);
    blend_circle(FB_W * 4 / 5, FB_H / 2, 520, RGB(0xFFB08A), 30);
    blend_circle(FB_W / 2, FB_H * 4 / 5, 460, RGB(0x5FD6B4), 30);
}

static void draw_wallpaper(void) {
    memcpy(back, wallpaper, (size_t)FB_W * FB_H * 4);
    if (dark_mode) blend_rect(0, 0, FB_W, FB_H, RGB(0x000000), 102);
}

/* ------------------------------------------------------------------ */
/* screens                                                            */
/* ------------------------------------------------------------------ */

static void render_boot(void) {
    fill_rect(0, 0, FB_W, FB_H, RGB(0x0A0A0C));
    long ms = mono_ms();
    /* squircle logo plate with "S" */
    int ls = 200, lx = FB_W / 2 - ls / 2, ly = 760;
    fill_round_rect(lx, ly, ls, ls, 76, RGB(0x67B7FF));
    blend_round_rect(lx, ly, ls, ls / 2, 76, RGB(0x7C5CE8), 120);
    draw_text_centered(FB_W / 2, ly + 40, "S", 120, RGB(0xFFFFFF));
    draw_text_centered(FB_W / 2, ly + 300, "SAMOS", 74, RGB(0xE8EAED));
    draw_text_centered(FB_W / 2, ly + 420, "One UI 9.0", 40, RGB(0x7C8087));
    /* progress bar */
    int bw = 560, bx = FB_W / 2 - bw / 2, by = ly + 560;
    fill_round_rect(bx, by, bw, 12, 6, RGB(0x26272C));
    float p = (ms % 2400) / 2400.0f;
    if (p > 1) p = 1;
    fill_round_rect(bx, by, (int)(bw * p), 12, 6, RGB(0x1E6BFF));
}

static int home_icon_x(int col, int size) {
    int cell = FB_W / 4;
    return col * cell + (cell - size) / 2;
}

static void render_home(void) {
    draw_wallpaper();
    draw_status_bar();

    /* One UI clock widget (top-left, white with soft shadow) */
    struct tm tm; now_breakdown(&tm);
    char tbuf[16]; fmt_time(tbuf, sizeof(tbuf), &tm);
    float tx = 96, ty = 240;
    draw_text_w(tx + 2, ty + 4, tbuf, 168, rgba(0, 0, 0, 70), 0.10f);
    draw_text_w(tx, ty, tbuf, 168, RGB(0xFFFFFF), 0.10f);
    char dbuf[48];
    snprintf(dbuf, sizeof(dbuf), "%s, %s %d", wdays[tm.tm_wday], months[tm.tm_mon], tm.tm_mday);
    draw_text_w(tx + 2, ty + 216, dbuf, 46, rgba(0, 0, 0, 70), 0.13f);
    draw_text(tx, ty + 212, dbuf, 46, RGB(0xFFFFFF));

    /* app grid (4 cols x 2 rows) */
    int size = 132;
    int grid_y = 780;
    int order[6] = {AP_SETTINGS, AP_CALC, AP_CLOCK, AP_NOTES, AP_GALLERY, AP_CAMERA};
    for (int i = 0; i < 6; i++) {
        int col = i % 4, row = i / 4;
        draw_app_icon(order[i], home_icon_x(col, size), grid_y + row * 260, size, 1, RGB(0xFFFFFF));
    }

    /* dock pill */
    int dock_w = 4 * size + 3 * 100 + 100;
    int dock_h = size + 80;
    int dock_x = FB_W / 2 - dock_w / 2;
    int dock_y = FB_H - NAV_H - dock_h - 60;
    blend_round_rect(dock_x, dock_y, dock_w, dock_h, dock_h / 2, RGB(0xFFFFFF), 150);
    int dock_apps[4] = {AP_PHONE, AP_MESSAGES, AP_CAMERA, AP_GALLERY};
    int ix = dock_x + 50;
    for (int i = 0; i < 4; i++) {
        draw_app_icon(dock_apps[i], ix, dock_y + 40, size, 0, 0);
        ix += size + 100;
    }

    draw_nav_bar();
}

static void render_drawer(void) {
    draw_wallpaper();
    blend_rect(0, 0, FB_W, FB_H, RGB(0x000000), 120);
    draw_status_bar();
    draw_text_centered(FB_W / 2, 220, "Apps", 64, RGB(0xFFFFFF));
    int size = 150;
    for (int i = 0; i < 8; i++) {
        int col = i % 4, row = i / 4;
        draw_app_icon(i, home_icon_x(col, size), 480 + row * 330, size, 1, RGB(0xFFFFFF));
    }
    draw_nav_bar();
}

/* --- shared app chrome --- */
static void app_header(const char *title) {
    fill_rect(0, 0, FB_W, FB_H, T->bg);
    draw_status_bar();
    draw_line(96, 148, 64, 182, 10, T->text);
    draw_line(64, 182, 96, 216, 10, T->text);
    draw_text(150, 150, title, 56, T->text);
}

static int in_rect(float x, float y, float rx, float ry, float rw, float rh) {
    return x >= rx && x <= rx + rw && y >= ry && y <= ry + rh;
}

/* --- Phone --- */
static const char *dial_letters[12] = {"", "ABC", "DEF", "GHI", "JKL", "MNO", "PQRS", "TUV", "WXYZ", "", "+", ""};
static void render_phone(void) {
    if (calling) {
        fill_rect(0, 0, FB_W, FB_H, RGB(0x0A0A0C));
        draw_status_bar();
        draw_text_centered(FB_W / 2, 500, dial_digits[0] ? dial_digits : "Voicemail", 64, RGB(0xFFFFFF));
        long secs = (mono_ms() - call_start) / 1000;
        char tb[16]; snprintf(tb, sizeof(tb), "%02ld:%02ld", secs / 60, secs % 60);
        draw_text_centered(FB_W / 2, 640, tb, 40, RGB(0x9EA2A8));
        fill_circle(FB_W / 2, 1180, 170, RGB(0x38393E));
        draw_text_centered(FB_W / 2, 1150, "Mobile", 44, RGB(0xFFFFFF));
        /* end call */
        fill_circle(FB_W / 2, FB_H - 420, 130, RGB(0xF26380));
        draw_line(FB_W / 2 - 60, FB_H - 390, FB_W / 2 + 60, FB_H - 450, 26, RGB(0xFFFFFF));
        draw_nav_bar();
        return;
    }
    fill_rect(0, 0, FB_W, FB_H, T->bg);
    draw_status_bar();
    /* number display */
    draw_text_centered(FB_W / 2, 240, dial_digits[0] ? dial_digits : "Enter number", 84,
                       dial_digits[0] ? T->text : T->sub);
    /* dialpad 3x4 */
    char keys[12] = {'1', '2', '3', '4', '5', '6', '7', '8', '9', '*', '0', '#'};
    int cw = 420, ch = 300;
    int gx = (FB_W - 3 * cw) / 2, gy = 480;
    for (int i = 0; i < 12; i++) {
        int cx = gx + (i % 3) * cw + cw / 2;
        int cy = gy + (i / 3) * ch;
        char k[2] = {keys[i], 0};
        draw_text_centered(cx, cy, k, 72, T->text);
        if (dial_letters[i][0])
            draw_text_centered(cx, cy + 96, dial_letters[i], 26, T->sub);
    }
    /* call button */
    fill_circle(FB_W / 2, gy + 4 * ch + 140, 110, RGB(0x2FB893));
    draw_line(FB_W / 2 - 50, gy + 4 * ch + 160, FB_W / 2 + 50, gy + 4 * ch + 120, 22, RGB(0xFFFFFF));
    if (dial_digits[0]) {
        draw_line(FB_W / 2 + 400, gy + 4 * ch + 130, FB_W / 2 + 450, gy + 4 * ch + 140, 12, T->sub);
        draw_line(FB_W / 2 + 450, gy + 4 * ch + 140, FB_W / 2 + 400, gy + 4 * ch + 150, 12, T->sub);
    }
    draw_nav_bar();
}

static void phone_delete(void) {
    int l = (int)strlen(dial_digits);
    if (l > 0) dial_digits[l - 1] = 0;
}

/* --- Messages --- */
static void render_messages(void) {
    if (open_chat < 0) {
        fill_rect(0, 0, FB_W, FB_H, T->bg);
        draw_status_bar();
        draw_text(64, 150, "Messages", 62, T->text);
        for (int i = 0; i < 3; i++) {
            int ry = 330 + i * 220;
            if (i) fill_rect(48, ry - 14, FB_W - 96, 2, T->divider);
            fill_circle(140, ry + 80, 80, RGB(chats[i].color));
            char ini[2] = {chats[i].name[0], 0};
            draw_text_centered(140, ry + 52, ini, 64, RGB(0xFFFFFF));
            draw_text(280, ry + 20, chats[i].name, 44, T->text);
            const char *prev = chats[i].msgs[chats[i].nmsgs - 1];
            draw_text(280, ry + 100, prev, 30, T->sub);
        }
        draw_nav_bar();
        return;
    }
    /* chat view */
    fill_rect(0, 0, FB_W, FB_H, T->bg);
    draw_status_bar();
    draw_line(96, 148, 64, 182, 10, T->text);
    draw_line(64, 182, 96, 216, 10, T->text);
    draw_text(150, 150, chats[open_chat].name, 56, T->text);
    /* bubbles */
    Chat *c = &chats[open_chat];
    int total = c->nmsgs + chat_extra_n[open_chat];
    int by = 300;
    for (int i = 0; i < total; i++) {
        const char *m;
        int mine;
        if (i < c->nmsgs) { m = c->msgs[i]; mine = 0; }
        else { m = (const char *)(chat_extra[open_chat] + (i - c->nmsgs)); mine = 1; }
        float w = measure_text(m, 30) + 70;
        if (w > FB_W - 300) w = FB_W - 300;
        float bx = mine ? FB_W - 80 - w : 80;
        fill_round_rect((int)bx, by, (int)w, 100, 40, mine ? T->accent : T->surface);
        draw_text(bx + 35, by + 28, m, 30, mine ? RGB(0xFFFFFF) : T->text);
        by += 140;
    }
    /* input bar */
    int iby = kb_visible ? FB_H - NAV_H - 620 : FB_H - NAV_H - 160;
    fill_round_rect(60, iby, FB_W - 260, 110, 55, T->surface);
    draw_text(110, iby + 30, chat_input[0] ? chat_input : "Enter message", 32,
              chat_input[0] ? T->text : T->sub);
    fill_circle(FB_W - 140, iby + 55, 62, T->accent);
    draw_line(FB_W - 165, iby + 55, FB_W - 115, iby + 55, 12, RGB(0xFFFFFF));
    draw_line(FB_W - 140, iby + 30, FB_W - 140, iby + 80, 12, RGB(0xFFFFFF));
    if (kb_visible) render_keyboard();
    draw_nav_bar();
}

/* --- keyboard --- */
static void render_keyboard(void) {
    int ky = FB_H - NAV_H - 500;
    fill_rect(0, ky - 24, FB_W, 524 + 24, RGB(0xE8EAED));
    const char *r1 = "qwertyuiop", *r2 = "asdfghjkl", *r3 = "zxcvbnm";
    int kw = 118, kh = 120, gap = 10;
    int rw1 = 10 * kw + 9 * gap;
    int x0 = (FB_W - rw1) / 2;
    uint32_t keybg = RGB(0xFFFFFF), keytx = RGB(0x17181C);
    for (int i = 0; i < 10; i++) {
        int kx = x0 + i * (kw + gap);
        fill_round_rect(kx, ky, kw, kh, 18, keybg);
        char k[2] = {r1[i], 0};
        draw_text_centered(kx + kw / 2.0f, ky + 30, k, 42, keytx);
    }
    int rw2 = 9 * kw + 8 * gap;
    x0 = (FB_W - rw2) / 2;
    ky += kh + gap;
    for (int i = 0; i < 9; i++) {
        int kx = x0 + i * (kw + gap);
        fill_round_rect(kx, ky, kw, kh, 18, keybg);
        char k[2] = {r2[i], 0};
        draw_text_centered(kx + kw / 2.0f, ky + 30, k, 42, keytx);
    }
    int rw3 = 7 * kw + 6 * gap;
    x0 = (FB_W - rw3) / 2;
    ky += kh + gap;
    for (int i = 0; i < 7; i++) {
        int kx = x0 + i * (kw + gap);
        fill_round_rect(kx, ky, kw, kh, 18, keybg);
        char k[2] = {r3[i], 0};
        draw_text_centered(kx + kw / 2.0f, ky + 30, k, 42, keytx);
    }
    /* bottom row: backspace, space, send */
    ky += kh + gap;
    fill_round_rect(60, ky, 240, kh, 18, RGB(0xD5D8DC));
    draw_text_centered(180, ky + 30, "<-", 42, keytx);
    fill_round_rect(FB_W / 2 - 250, ky, 500, kh, 18, keybg);
    draw_text_centered(FB_W / 2, ky + 30, "space", 36, keytx);
    fill_round_rect(FB_W - 300, ky, 240, kh, 18, T->accent);
    draw_text_centered(FB_W - 180, ky + 30, "Send", 40, RGB(0xFFFFFF));
}

static void kb_tap(int x, int y) {
    int ky = FB_H - NAV_H - 500;
    int kw = 118, kh = 120, gap = 10;
    const char *rows[3] = {"qwertyuiop", "asdfghjkl", "zxcvbnm"};
    int counts[3] = {10, 9, 7};
    for (int r = 0; r < 3; r++) {
        int rw = counts[r] * kw + (counts[r] - 1) * gap;
        int x0 = (FB_W - rw) / 2;
        int ry = ky + r * (kh + gap);
        if (y >= ry && y < ry + kh) {
            for (int i = 0; i < counts[r]; i++)
                if (x >= x0 + i * (kw + gap) && x < x0 + i * (kw + gap) + kw) {
                    int l = (int)strlen(chat_input);
                    if (l < 60) { chat_input[l] = rows[r][i]; chat_input[l + 1] = 0; }
                    return;
                }
            return;
        }
    }
    int ry = ky + 3 * (kh + gap);
    if (y >= ry && y < ry + kh) {
        if (x >= 60 && x < 300) { /* backspace */
            int l = (int)strlen(chat_input);
            if (l > 0) chat_input[l - 1] = 0;
        } else if (x >= FB_W / 2 - 250 && x < FB_W / 2 + 250) { /* space */
            int l = (int)strlen(chat_input);
            if (l < 60) { chat_input[l] = ' '; chat_input[l + 1] = 0; }
        } else if (x >= FB_W - 300) { /* send */
            int c = open_chat >= 0 ? open_chat : 0;
            if (chat_input[0] && chat_extra_n[c] < 6) {
                snprintf((char *)(chat_extra[c] + chat_extra_n[c]), 64, "%s", chat_input);
                chat_extra_n[c]++;
                chat_input[0] = 0;
            }
        }
    }
}

/* --- Camera --- */
static void render_camera(void) {
    fill_rect(0, 0, FB_W, FB_H, RGB(0x05070C));
    draw_status_bar();
    /* viewfinder: animated rings */
    long ms = mono_ms();
    int cx = FB_W / 2, cy = 950;
    for (int i = 6; i >= 0; i--) {
        int r = 130 + i * 90 + (int)(40 * sinf((ms + i * 400) / 900.0f));
        uint32_t c = rgba(30 + i * 28, 80 + i * 20, 140 + i * 15, 255);
        blend_circle(cx, cy, r, c, 60);
    }
    fill_circle(cx, cy, 150, rgba(255, 255, 255, 240));
    /* rule of thirds */
    for (int i = 1; i < 3; i++) {
        blend_rect(FB_W * i / 3, 300, 2, 1300, RGB(0xFFFFFF), 40);
        blend_rect(120, 300 + (1300 * i) / 3, FB_W - 240, 2, RGB(0xFFFFFF), 40);
    }
    if (cam_front)
        draw_text_centered(FB_W / 2, 320, "Front camera", 36, RGB(0xFFFFFF));
    /* shutter */
    fill_circle(FB_W / 2, FB_H - 360, 150, RGB(0xFFFFFF));
    blend_circle(FB_W / 2, FB_H - 360, 122, RGB(0x1E1F23), 255);
    /* last capture thumbnail */
    if (last_capture >= 0)
        render_photo(last_capture, 90, FB_H - 470, 220, 220);
    /* switch camera */
    draw_text_centered(FB_W - 160, FB_H - 400, "<->", 44, RGB(0xFFFFFF));
    if (cam_flash > 0) blend_rect(0, 0, FB_W, FB_H, RGB(0xFFFFFF), 230);
    draw_nav_bar();
}

/* --- Gallery --- */
static void render_gallery(void) {
    fill_rect(0, 0, FB_W, FB_H, T->bg);
    draw_status_bar();
    if (photo_view >= 0) {
        render_photo(photo_view, 0, 0, FB_W, FB_H - NAV_H);
        draw_line(96, 148, 64, 182, 12, RGB(0xFFFFFF));
        draw_line(64, 182, 96, 216, 12, RGB(0xFFFFFF));
        draw_nav_bar();
        return;
    }
    draw_text(64, 150, "Gallery", 62, T->text);
    int cols = 3, cell = (FB_W - 4 * 16) / 3;
    for (int i = 0; i < gallery_count && i < GALLERY_MAX; i++) {
        int col = i % cols, row = i / cols;
        int px = 16 + col * (cell + 16), py = 330 + row * (cell + 16);
        render_photo(i, px, py, cell, cell);
    }
    draw_nav_bar();
}

/* procedural photo renderer: draws image idx into rect (also used by camera) */
static void render_photo(int idx, int x, int y, int w, int h) {
    if (w <= 0 || h <= 0) return;
    clip_set(x, y, w, h);
    int kind = idx % 6;
    if (kind == 0) { /* sunset over sea */
        for (int row = 0; row < h; row++) {
            int t = row * 255 / h;
            uint32_t c = row < h / 2
                ? rgba(255, 120 + t / 3, 60 + t / 2, 255)
                : rgba(20 + t / 6, 40 + t / 5, 90 + t / 3, 255);
            fill_rect(x, y + row, w, 1, c);
        }
        fill_circle(x + w * 3 / 4, y + h / 2, w / 7, RGB(0xFFD66B));
        blend_rect(x, y + h / 2, w, h / 2, RGB(0x1E1F23), 30);
    } else if (kind == 1) { /* mountains */
        for (int row = 0; row < h; row++) {
            int t = row * 255 / h;
            fill_rect(x, y + row, w, 1, rgba(140 - t / 3, 190 - t / 3, 255 - t / 6, 255));
        }
        draw_line(x + w * 0.1f, y + h * 0.85f, x + w * 0.45f, y + h * 0.25f, w * 0.16f, RGB(0x3E5C8F));
        draw_line(x + w * 0.4f, y + h * 0.4f, x + w * 0.75f, y + h * 0.15f, w * 0.16f, RGB(0x54749F));
        draw_line(x + w * 0.6f, y + h * 0.9f, x + w * 0.95f, y + h * 0.35f, w * 0.16f, RGB(0x2FB893));
        fill_circle(x + w * 0.8f, y + h * 0.18f, w / 10, RGB(0xFFE9A8));
    } else if (kind == 2) { /* night sky */
        for (int row = 0; row < h; row++) {
            int t = row * 255 / h;
            fill_rect(x, y + row, w, 1, rgba(8 + t / 8, 10 + t / 8, 30 + t / 5, 255));
        }
        unsigned int seed = (unsigned int)(idx * 2654435761u);
        for (int i = 0; i < 40; i++) {
            seed = seed * 1103515245 + 12345;
            int sx = x + (int)((seed >> 8) % (unsigned)w);
            seed = seed * 1103515245 + 12345;
            int sy = y + (int)((seed >> 8) % (unsigned)(h * 3 / 4));
            fill_circle(sx, sy, 2 + (int)(seed % 3), RGB(0xFFFFFF));
        }
        fill_circle(x + w * 0.25f, y + h * 0.2f, w / 9, RGB(0xE8EAED));
    } else if (kind == 3) { /* forest */
        for (int row = 0; row < h; row++) {
            int t = row * 255 / h;
            fill_rect(x, y + row, w, 1, rgba(200 - t / 3, 235 - t / 4, 210 - t / 4, 255));
        }
        for (int i = 0; i < 5; i++) {
            int tx = x + w * (i + 1) / 6;
            draw_line(tx, y + h * 0.95f, tx, y + h * 0.3f, w * 0.05f, RGB(0x2E6FD0));
            for (int k = 0; k < 3; k++)
                draw_line(tx - w * 0.12f, y + h * (0.45f + k * 0.18f),
                          tx + w * 0.12f, y + h * (0.45f + k * 0.18f), w * 0.04f, RGB(0x1E9077));
        }
    } else if (kind == 4) { /* abstract pastel */
        for (int row = 0; row < h; row++) {
            int t = row * 255 / h;
            fill_rect(x, y + row, w, 1, rgba(255 - t / 3, 200 - t / 4, 220 - t / 5, 255));
        }
        fill_circle(x + w / 2, y + h / 2, w / 4, RGB(0x7C5CE8));
        blend_circle(x + w / 2, y + h / 2, w / 4, RGB(0xFFFFFF), 60);
        fill_circle(x + w * 0.3f, y + h * 0.35f, w / 8, RGB(0x5FD6B4));
    } else { /* dunes */
        for (int row = 0; row < h; row++) {
            int t = row * 255 / h;
            fill_rect(x, y + row, w, 1, rgba(250 - t / 5, 210 - t / 4, 150 - t / 4, 255));
        }
        draw_line(x, y + h * 0.7f, x + w, y + h * 0.55f, h * 0.25f, RGB(0xE8A85C));
        draw_line(x, y + h * 0.9f, x + w, y + h * 0.8f, h * 0.2f, RGB(0xC78840));
        fill_circle(x + w * 0.2f, y + h * 0.2f, w / 12, RGB(0xFFF2C8));
    }
    clip_reset();
}

/* --- Calculator --- */
static void calc_press(char k) {
    if (k >= '0' && k <= '9') {
        if (calc_fresh) { calc_expr[0] = 0; calc_fresh = 0; }
        int l = (int)strlen(calc_expr);
        if (l < 24) { calc_expr[l] = k; calc_expr[l + 1] = 0; }
        snprintf(calc_display, sizeof(calc_display), "%s", calc_expr);
    } else if (k == '.') {
        int l = (int)strlen(calc_expr);
        if (calc_fresh) { calc_expr[0] = 0; calc_fresh = 0; }
        if (l < 24 && !strchr(calc_expr, '.')) { calc_expr[l] = '.'; calc_expr[l + 1] = 0; }
        snprintf(calc_display, sizeof(calc_display), "%s", calc_expr);
    } else if (k == 'C') {
        calc_expr[0] = 0; calc_acc = 0; calc_op = 0; calc_fresh = 1;
        calc_display[0] = 0;
    } else if (k == 'N') { /* negate */
        if (calc_expr[0] == '-') memmove(calc_expr, calc_expr + 1, strlen(calc_expr));
        else if (calc_expr[0]) {
            memmove(calc_expr + 1, calc_expr, strlen(calc_expr) + 1);
            calc_expr[0] = '-';
        }
        snprintf(calc_display, sizeof(calc_display), "%s", calc_expr);
    } else if (k == '%') {
        if (calc_expr[0]) {
            double v = atof(calc_expr) / 100.0;
            snprintf(calc_expr, sizeof(calc_expr), "%g", v);
            snprintf(calc_display, sizeof(calc_display), "%s", calc_expr);
        }
    } else if (k == '+' || k == '-' || k == '*' || k == '/') {
        double cur = atof(calc_expr);
        if (calc_op && !calc_fresh) {
            if (calc_op == '+') calc_acc += cur;
            else if (calc_op == '-') calc_acc -= cur;
            else if (calc_op == '*') calc_acc *= cur;
            else if (calc_op == '/') calc_acc = cur != 0 ? calc_acc / cur : 0;
        } else calc_acc = cur;
        calc_op = k;
        calc_fresh = 1;
        snprintf(calc_display, sizeof(calc_display), "%g", calc_acc);
    } else if (k == '=') {
        double cur = atof(calc_expr);
        if (calc_op) {
            if (calc_op == '+') calc_acc += cur;
            else if (calc_op == '-') calc_acc -= cur;
            else if (calc_op == '*') calc_acc *= cur;
            else if (calc_op == '/') calc_acc = cur != 0 ? calc_acc / cur : 0;
            calc_op = 0;
        } else calc_acc = cur;
        calc_fresh = 1;
        snprintf(calc_display, sizeof(calc_display), "%g", calc_acc);
    }
}

static void render_calculator(void) {
    fill_rect(0, 0, FB_W, FB_H, T->bg);
    draw_status_bar();
    draw_text(64, 150, "Calculator", 62, T->text);
    /* display */
    char opstr[40];
    snprintf(opstr, sizeof(opstr), "%g %s", calc_acc,
             calc_op == '+' ? "+" : calc_op == '-' ? "-" : calc_op == '*' ? "x" : calc_op == '/' ? "/" : "");
    draw_text(FB_W - 100 - measure_text(calc_expr, 40), 330, calc_expr, 40, T->sub);
    draw_text(FB_W - 100 - measure_text(opstr, 36), 410, opstr, 36, T->sub);
    draw_text(FB_W - 100 - measure_text(calc_display, 110), 480, calc_display[0] ? calc_display : "0", 110, T->accent);
    /* keypad rows: C N % / | 7 8 9 * | 4 5 6 - | 1 2 3 + | N . 0 = */
    const char *rows[5] = {"CN%/", "789*", "456-", "123+", "N.0="};
    int bw = 330, bh = 240, gap = 18;
    int gx = (FB_W - 4 * bw - 3 * gap) / 2, gy = 760;
    for (int r = 0; r < 5; r++)
        for (int c = 0; c < 4; c++) {
            char k = rows[r][c];
            int kx = gx + c * (bw + gap), ky2 = gy + r * (bh + gap);
            int is_op = (k == '*' || k == '-' || k == '+' || k == '/' || k == '%');
            int is_eq = k == '=';
            if (is_eq) {
                fill_circle(kx + bw / 2, ky2 + bh / 2, bh / 2 - 6, T->accent);
            } else {
                fill_round_rect(kx, ky2, bw, bh, bh / 2, is_op ? T->accent_soft : T->surface);
            }
            if (k == 'N') {
                draw_text_centered(kx + bw / 2.0f, ky2 + 84, "<->", 48, T->text);
            } else {
                char ks[2] = {k, 0};
                draw_text_centered(kx + bw / 2.0f, ky2 + 76, ks, 60,
                                   is_eq ? RGB(0xFFFFFF) : (is_op ? T->accent : T->text));
            }
        }
    draw_nav_bar();
}

static void calc_tap(float x, float y) {
    const char *rows[5] = {"CN%/", "789*", "456-", "123+", "N.0="};
    int bw = 330, bh = 240, gap = 18;
    int gx = (FB_W - 4 * bw - 3 * gap) / 2, gy = 760;
    for (int r = 0; r < 5; r++)
        for (int c = 0; c < 4; c++) {
            int kx = gx + c * (bw + gap), ky2 = gy + r * (bh + gap);
            if (in_rect(x, y, kx, ky2, bw, bh)) {
                char k = rows[r][c];
                calc_press(k == 0 ? 'N' : k);
                return;
            }
        }
}

/* --- Clock --- */
static void render_clock(void) {
    fill_rect(0, 0, FB_W, FB_H, T->bg);
    draw_status_bar();
    draw_text(64, 150, "Clock", 62, T->text);
    struct tm tm; now_breakdown(&tm);
    int cx = FB_W / 2, cy = 860, r = 380;
    fill_circle(cx, cy, r, T->surface);
    for (int i = 0; i < 60; i++) {
        float a = i * 3.14159f / 30;
        int big = i % 5 == 0;
        int r0 = r - (big ? 44 : 26);
        draw_line(cx + r0 * sinf(a), cy - r0 * cosf(a), cx + (r - 16) * sinf(a), cy - (r - 16) * cosf(a),
                  big ? 8 : 3, big ? T->text : T->divider);
    }
    float ha = (tm.tm_hour % 12 + tm.tm_min / 60.0f) * 3.14159f / 6;
    float ma = tm.tm_min * 3.14159f / 30;
    float sa = tm.tm_sec * 3.14159f / 30;
    draw_line(cx, cy, cx + r * 0.5f * sinf(ha), cy - r * 0.5f * cosf(ha), 20, T->text);
    draw_line(cx, cy, cx + r * 0.75f * sinf(ma), cy - r * 0.75f * cosf(ma), 14, T->text);
    draw_line(cx, cy, cx + r * 0.82f * sinf(sa), cy - r * 0.82f * cosf(sa), 6, T->danger);
    fill_circle(cx, cy, 18, T->accent);
    char tbuf[16]; fmt_time(tbuf, sizeof(tbuf), &tm);
    draw_text_centered(cx, 1420, tbuf, 110, T->text);
    char dbuf[48];
    snprintf(dbuf, sizeof(dbuf), "%s, %s %d", wdays[tm.tm_wday], months[tm.tm_mon], tm.tm_mday);
    draw_text_centered(cx, 1580, dbuf, 40, T->sub);
    /* alarms */
    draw_text(100, 1800, "Alarms", 44, T->text);
    const char *al[2] = {"6:30 AM  Weekdays", "8:00 PM  Reminders"};
    int states[2] = {alarm1_on, alarm2_on};
    for (int i = 0; i < 2; i++) {
        int ry = 1900 + i * 170;
        fill_round_rect(70, ry, FB_W - 140, 140, 40, T->surface);
        draw_text(130, ry + 40, al[i], 40, T->text);
        draw_switch(FB_W - 260, ry + 38, states[i]);
    }
    draw_nav_bar();
}

static void draw_switch(int x, int y, int on) {
    fill_round_rect(x, y, 128, 64, 32, on ? T->accent : T->divider);
    fill_circle(on ? x + 128 - 36 : x + 36, y + 32, 26, RGB(0xFFFFFF));
}

/* --- Notes --- */
static void render_notes(void) {
    fill_rect(0, 0, FB_W, FB_H, T->bg);
    draw_status_bar();
    if (note_edit >= 0) {
        draw_line(96, 148, 64, 182, 10, T->text);
        draw_line(64, 182, 96, 216, 10, T->text);
        draw_text(150, 150, "Note", 56, T->text);
        fill_round_rect(60, 280, FB_W - 120, 170, 30, T->surface);
        draw_text(100, 310, note_buf[0] ? note_buf : "Tap keys to type", 34,
                  note_buf[0] ? T->text : T->sub);
        render_keyboard();
        draw_nav_bar();
        return;
    }
    draw_text(64, 150, "Notes", 62, T->text);
    for (int i = 0; i < notes_count; i++) {
        int ry = 330 + i * 230;
        fill_round_rect(60, ry, FB_W - 120, 200, 40, T->surface);
        draw_text(110, ry + 30, notes[i].title, 42, T->text);
        draw_text(110, ry + 110, notes[i].body, 30, T->sub);
    }
    /* FAB */
    fill_circle(FB_W - 200, FB_H - 380, 110, T->accent);
    draw_line(FB_W - 200 - 44, FB_H - 380, FB_W - 200 + 44, FB_H - 380, 16, RGB(0xFFFFFF));
    draw_line(FB_W - 200, FB_H - 380 - 44, FB_W - 200, FB_H - 380 + 44, 16, RGB(0xFFFFFF));
    draw_nav_bar();
}

/* --- Settings --- */
static void settings_row(int y, const char *title, const char *sub, uint32_t plate, const char *glyph) {
    fill_round_rect(60, y, FB_W - 120, 190, 40, T->surface);
    icon_squircle(110, y + 40, 110, plate);
    draw_text_centered(165, y + 62, glyph, 66, RGB(0xFFFFFF));
    draw_text(280, y + 42, title, 44, T->text);
    if (sub) draw_text(280, y + 116, sub, 30, T->sub);
    draw_text(FB_W - 150, y + 62, ">", 44, T->sub);
}

static void render_settings(void) {
    fill_rect(0, 0, FB_W, FB_H, T->bg);
    draw_status_bar();
    if (settings_page == 0) {
        draw_text(64, 150, "Settings", 62, T->text);
        fill_round_rect(60, 300, FB_W - 120, 130, 65, T->surface);
        draw_text(140, 336, "Search settings", 38, T->sub);
        settings_row(480, "Connections", "Wi-Fi, Bluetooth", RGB(0x3E8DF3), "C");
        settings_row(700, "Sounds and vibration", "Volume, ringtone", RGB(0xF98D5C), "S");
        settings_row(920, "Display", "Dark mode, brightness", RGB(0x7C5CE8), "D");
        settings_row(1140, "Battery", "78% - about 9 hr left", RGB(0x2FB893), "B");
        settings_row(1360, "About phone", "SAMOS One UI 9.0", RGB(0x8B5CD6), "A");
    } else if (settings_page == 1) { /* Display */
        app_header("Display");
        fill_round_rect(60, 300, FB_W - 120, 190, 40, T->surface);
        draw_text(110, 340, "Dark mode", 44, T->text);
        draw_text(110, 410, "Darker theme across the system", 28, T->sub);
        draw_switch(FB_W - 260, 368, dark_mode);
        fill_round_rect(60, 520, FB_W - 120, 190, 40, T->surface);
        draw_text(110, 560, "Brightness", 44, T->text);
        /* slider */
        int sx = 110, sw = FB_W - 340, sy = 650;
        fill_round_rect(sx, sy, sw, 20, 10, T->divider);
        int fw = (int)(sw * brightness);
        fill_round_rect(sx, sy, fw, 20, 10, T->accent);
        fill_circle(sx + fw, sy + 10, 34, RGB(0xFFFFFF));
    } else if (settings_page == 2) { /* Connections */
        app_header("Connections");
        const char *names[3] = {"Wi-Fi", "Bluetooth", "Airplane mode"};
        int vals[3] = {wifi_on, bt_on, dnd_on};
        for (int i = 0; i < 3; i++) {
            int y = 300 + i * 220;
            fill_round_rect(60, y, FB_W - 120, 190, 40, T->surface);
            draw_text(110, y + 60, names[i], 44, T->text);
            draw_switch(FB_W - 260, y + 62, vals[i]);
        }
    } else if (settings_page == 3) { /* Sounds */
        app_header("Sounds and vibration");
        fill_round_rect(60, 300, FB_W - 120, 190, 40, T->surface);
        draw_text(110, 340, "Media volume", 44, T->text);
        int sx = 110, sw = FB_W - 340, sy = 430;
        fill_round_rect(sx, sy, sw, 20, 10, T->divider);
        fill_round_rect(sx, sy, sw * 7 / 10, 20, 10, T->accent);
        fill_circle(sx + sw * 7 / 10, sy + 10, 34, RGB(0xFFFFFF));
        fill_round_rect(60, 520, FB_W - 120, 190, 40, T->surface);
        draw_text(110, 580, "Do not disturb", 44, T->text);
        draw_switch(FB_W - 260, 588, dnd_on);
    } else if (settings_page == 4) { /* Battery */
        app_header("Battery");
        draw_text_centered(FB_W / 2, 340, "78%", 130, T->text);
        draw_text_centered(FB_W / 2, 520, "About 9 hr 20 min left", 36, T->sub);
        const char *lbl[3] = {"Screen", "System", "One UI Home"};
        int pct[3] = {62, 18, 12};
        for (int i = 0; i < 3; i++) {
            int y = 660 + i * 190;
            fill_round_rect(60, y, FB_W - 120, 160, 40, T->surface);
            draw_text(110, y + 30, lbl[i], 40, T->text);
            char pb[8]; snprintf(pb, sizeof(pb), "%d%%", pct[i]);
            draw_text(FB_W - 200, y + 30, pb, 40, T->sub);
            fill_round_rect(110, y + 100, FB_W - 260, 16, 8, T->divider);
            fill_round_rect(110, y + 100, (FB_W - 260) * pct[i] / 100, 16, 8, T->accent);
        }
    } else { /* About */
        app_header("About phone");
        struct utsname un;
        uname(&un);
        const char *rows[6][2] = {
            {"Model", "SM-S911B (Galaxy S23 style)"},
            {"One UI version", "9.0"},
            {"Android version", "16"},
            {"Kernel version", un.release},
            {"Build number", "SAMOS.0111.2412"},
            {"Status", "Running in SAMOS container"},
        };
        for (int i = 0; i < 6; i++) {
            int y = 300 + i * 190;
            fill_round_rect(60, y, FB_W - 120, 160, 40, T->surface);
            draw_text(110, y + 30, rows[i][0], 40, T->sub);
            draw_text(110, y + 86, rows[i][1], 40, T->text);
        }
    }
    draw_nav_bar();
}

/* ------------------------------------------------------------------ */
/* touch dispatch                                                     */
/* ------------------------------------------------------------------ */

static void open_app(int app) {
    cur_app = app;
    guest_state = GS_APP;
    settings_page = 0;
    open_chat = -1;
    photo_view = -1;
    note_edit = -1;
    kb_visible = 0;
    chat_input[0] = 0;
}

static void go_home(void) {
    guest_state = GS_HOME;
    kb_visible = 0;
    calling = 0;
    open_chat = -1;
    photo_view = -1;
    note_edit = -1;
    settings_page = 0;
}

static void handle_up(float x, float y) {
    switch (guest_state) {
    case GS_BOOT:
        break;
    case GS_HOME: {
        if (!moved_far) {
            /* app grid */
            int size = 132, grid_y = 780;
            int order[6] = {AP_SETTINGS, AP_CALC, AP_CLOCK, AP_NOTES, AP_GALLERY, AP_CAMERA};
            for (int i = 0; i < 6; i++) {
                int col = i % 4, row = i / 4;
                int ix = home_icon_x(col, size), iy = grid_y + row * 260;
                if (in_rect(x, y, ix, iy, size, size + 80)) { open_app(order[i]); return; }
            }
            /* dock */
            int dock_w = 4 * size + 3 * 100, dock_h = size + 80;
            int dock_x = FB_W / 2 - dock_w / 2;
            int dock_y = FB_H - NAV_H - dock_h - 60;
            int dock_apps[4] = {AP_PHONE, AP_MESSAGES, AP_CAMERA, AP_GALLERY};
            int ix = dock_x + 50;
            for (int i = 0; i < 4; i++) {
                if (in_rect(x, y, ix, dock_y + 40, size, size)) { open_app(dock_apps[i]); return; }
                ix += size + 100;
            }
        } else if (touch_start_y > FB_H * 0.35f && touch_start_y - y > 150) {
            guest_state = GS_DRAWER; /* swipe up opens the app drawer */
        }
        break;
    }
    case GS_DRAWER: {
        if (!moved_far) {
            int size = 150;
            for (int i = 0; i < 8; i++) {
                int col = i % 4, row = i / 4;
                int ix = home_icon_x(col, size), iy = 480 + row * 330;
                if (in_rect(x, y, ix, iy, size, size + 90)) { open_app(i); return; }
            }
        } else if (y - touch_start_y > 120) {
            guest_state = GS_HOME; /* swipe down closes */
        }
        break;
    }
    case GS_APP: {
        /* gesture bar: tap or swipe up = home */
        if (touch_start_y > FB_H - NAV_H && y > FB_H - NAV_H - 40) {
            go_home();
            return;
        }
        if (moved_far) break;
        switch (cur_app) {
        case AP_PHONE:
            if (calling) {
                if (in_rect(x, y, FB_W / 2 - 130, FB_H - 550, 260, 260)) { calling = 0; go_home(); }
                break;
            }
            {
                char keys[12] = {'1', '2', '3', '4', '5', '6', '7', '8', '9', '*', '0', '#'};
                int cw = 420, chh = 300;
                int gx = (FB_W - 3 * cw) / 2, gy = 480;
                for (int i = 0; i < 12; i++) {
                    int cx = gx + (i % 3) * cw, cy = gy + (i / 3) * chh;
                    if (in_rect(x, y, cx, cy, cw, chh)) {
                        int l = (int)strlen(dial_digits);
                        if (l < 20) { dial_digits[l] = keys[i]; dial_digits[l + 1] = 0; }
                        return;
                    }
                }
                if (in_rect(x, y, FB_W / 2 - 110, gy + 4 * chh + 30, 220, 220)) {
                    calling = 1;
                    call_start = mono_ms();
                } else if (dial_digits[0] && in_rect(x, y, FB_W / 2 + 310, gy + 4 * chh + 60, 220, 160)) {
                    phone_delete();
                }
            }
            break;
        case AP_MESSAGES:
            if (open_chat < 0) {
                for (int i = 0; i < 3; i++) {
                    int ry = 330 + i * 220;
                    if (in_rect(x, y, 0, ry - 20, FB_W, 220)) { open_chat = i; chat_input[0] = 0; return; }
                }
            } else {
                int iby = kb_visible ? FB_H - NAV_H - 620 : FB_H - NAV_H - 160;
                if (kb_visible) { kb_tap((int)x, (int)y); return; }
                if (in_rect(x, y, FB_W - 202, iby - 7, 124, 124)) {
                    int c = open_chat;
                    if (chat_input[0] && chat_extra_n[c] < 6) {
                        snprintf((char *)(chat_extra[c] + chat_extra_n[c]), 64, "%s", chat_input);
                        chat_extra_n[c]++;
                        chat_input[0] = 0;
                    }
                    return;
                }
                if (in_rect(x, y, 60, iby, FB_W - 260, 110)) { kb_visible = 1; return; }
                if (in_rect(x, y, 40, 120, 120, 120)) { open_chat = -1; return; }
            }
            break;
        case AP_CAMERA:
            if (in_rect(x, y, FB_W / 2 - 150, FB_H - 510, 300, 300)) {
                cam_flash = 6;
                if (gallery_count < GALLERY_MAX) {
                    last_capture = gallery_count++;
                } else {
                    last_capture = (last_capture + 1) % GALLERY_MAX;
                }
            } else if (in_rect(x, y, FB_W - 260, FB_H - 460, 200, 130)) {
                cam_front = !cam_front;
            }
            break;
        case AP_GALLERY:
            if (photo_view >= 0) {
                if (in_rect(x, y, 40, 120, 120, 120)) photo_view = -1;
                break;
            }
            {
                int cols = 3, cell = (FB_W - 4 * 16) / 3;
                for (int i = 0; i < gallery_count && i < GALLERY_MAX; i++) {
                    int col = i % cols, row = i / cols;
                    int px = 16 + col * (cell + 16), py = 330 + row * (cell + 16);
                    if (in_rect(x, y, px, py, cell, cell)) { photo_view = i; return; }
                }
            }
            break;
        case AP_CALC:
            calc_tap(x, y);
            break;
        case AP_CLOCK:
            for (int i = 0; i < 2; i++) {
                int ry = 1900 + i * 170;
                if (in_rect(x, y, FB_W - 260, ry + 38, 128, 64)) {
                    if (i == 0) alarm1_on = !alarm1_on; else alarm2_on = !alarm2_on;
                }
            }
            break;
        case AP_NOTES:
            if (note_edit >= 0) {
                if (kb_visible) { kb_tap((int)x, (int)y); return; }
                if (in_rect(x, y, 40, 120, 120, 120)) {
                    if (note_edit < notes_count)
                        snprintf(notes[note_edit].title, 40, "%.39s", note_buf);
                    else if (notes_count < 8) {
                        snprintf(notes[notes_count].title, 40, "%.39s", note_buf);
                        snprintf(notes[notes_count].body, 160, "New note");
                        notes_count++;
                    }
                    note_edit = -1;
                    kb_visible = 0;
                    return;
                }
                if (in_rect(x, y, 60, 280, FB_W - 120, 170)) kb_visible = 1;
                break;
            }
            for (int i = 0; i < notes_count; i++) {
                int ry = 330 + i * 230;
                if (in_rect(x, y, 60, ry, FB_W - 120, 200)) {
                    note_edit = i;
                    snprintf(note_buf, sizeof(note_buf), "%s", notes[i].title);
                    kb_visible = 1;
                    return;
                }
            }
            if (in_rect(x, y, FB_W - 310, FB_H - 490, 220, 220)) {
                note_edit = notes_count; /* new */
                note_buf[0] = 0;
                kb_visible = 1;
            }
            break;
        case AP_SETTINGS:
            if (settings_page == 0) {
                if (in_rect(x, y, 40, 120, 120, 120)) { go_home(); return; }
                int ys[5] = {480, 700, 920, 1140, 1360};
                int pages[5] = {2, 3, 1, 4, 5};
                for (int i = 0; i < 5; i++)
                    if (in_rect(x, y, 60, ys[i], FB_W - 120, 190)) { settings_page = pages[i]; return; }
            } else if (settings_page == 1) {
                if (in_rect(x, y, 40, 120, 120, 120)) { settings_page = 0; return; }
                if (in_rect(x, y, FB_W - 260, 368, 128, 64)) { dark_mode = !dark_mode; apply_theme(); return; }
            } else if (settings_page == 2) {
                if (in_rect(x, y, 40, 120, 120, 120)) { settings_page = 0; return; }
                for (int i = 0; i < 3; i++) {
                    int y0 = 300 + i * 220;
                    if (in_rect(x, y, FB_W - 260, y0 + 62, 128, 64)) {
                        if (i == 0) wifi_on = !wifi_on;
                        else if (i == 1) bt_on = !bt_on;
                        else dnd_on = !dnd_on;
                    }
                }
            } else if (settings_page == 3) {
                if (in_rect(x, y, 40, 120, 120, 120)) { settings_page = 0; return; }
                if (in_rect(x, y, FB_W - 260, 588, 128, 64)) dnd_on = !dnd_on;
            } else {
                if (in_rect(x, y, 40, 120, 120, 120)) { settings_page = 0; return; }
            }
            break;
        }
        break;
    }
    }
}

static void handle_move(float x, float y) {
    if (guest_state == GS_APP && cur_app == AP_SETTINGS && settings_page == 1) {
        int sx = 110, sw = FB_W - 340, sy = 650;
        if (touch_down && fabsf(y - (sy + 10)) < 140 && x >= sx - 60 && x <= sx + sw + 60) {
            float t = (x - sx) / sw;
            if (t < 0.15f) t = 0.15f;
            if (t > 1) t = 1;
            brightness = t;
        }
    }
}

/* ------------------------------------------------------------------ */
/* main loop                                                          */
/* ------------------------------------------------------------------ */

static void render_frame(void) {
    clip_reset();
    switch (guest_state) {
    case GS_BOOT: render_boot(); break;
    case GS_HOME: render_home(); break;
    case GS_DRAWER: render_drawer(); break;
    default:
        switch (cur_app) {
        case AP_PHONE: render_phone(); break;
        case AP_MESSAGES: render_messages(); break;
        case AP_CAMERA: render_camera(); break;
        case AP_GALLERY: render_gallery(); break;
        case AP_CALC: render_calculator(); break;
        case AP_CLOCK: render_clock(); break;
        case AP_NOTES: render_notes(); break;
        default: render_settings(); break;
        }
        break;
    }
    /* brightness dim */
    if (brightness < 0.999f && guest_state != GS_BOOT)
        blend_rect(0, 0, FB_W, FB_H, RGB(0x000000), (int)((1.0f - brightness) * 200));
    /* post */
    memcpy(fb_px, back, (size_t)FB_W * FB_H * 4);
    fb_hdr[FH_SEQ]++;
}

int main(void) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    printf("samos-ui: SAMOS guest system UI starting\n");

    const char *fp = fb_path_env();
    int fbfd = open(fp, O_RDWR | O_CREAT, 0644);
    if (fbfd < 0) {
        fprintf(stderr, "samos-ui: cannot open framebuffer %s: %s\n", fp, strerror(errno));
        return 1;
    }
    size_t fsize = FB_HDR + (size_t)FB_W * FB_H * 4;
    if (ftruncate(fbfd, (off_t)fsize) != 0) {
        fprintf(stderr, "samos-ui: ftruncate failed: %s\n", strerror(errno));
        return 1;
    }
    fb_mem = mmap(NULL, fsize, PROT_READ | PROT_WRITE, MAP_SHARED, fbfd, 0);
    if (fb_mem == MAP_FAILED) {
        fprintf(stderr, "samos-ui: mmap failed: %s\n", strerror(errno));
        return 1;
    }
    close(fbfd);
    fb_hdr = fb_mem;
    fb_px = (unsigned char *)fb_mem + FB_HDR;
    memset(fb_hdr, 0, FB_HDR);
    fb_hdr[FH_MAGIC] = FB_MAGIC;
    fb_hdr[FH_VERSION] = 1;
    fb_hdr[FH_WIDTH] = FB_W;
    fb_hdr[FH_HEIGHT] = FB_H;
    fb_hdr[FH_FORMAT] = 1; /* RGBA bytes */
    printf("samos-ui: framebuffer %dx%d shared at %s\n", FB_W, FB_H, fp);

    back = malloc((size_t)FB_W * FB_H * 4);
    if (!back) { fprintf(stderr, "samos-ui: back buffer alloc failed\n"); return 1; }
    build_wallpaper();

    /* touch input file must be opened on the MAIN thread: the ptrace
     * container only translates syscalls of the main thread. */
    const char *tp = touch_path_env();
    int tfd = open(tp, O_RDONLY | O_CREAT, 0644);
    if (tfd < 0) {
        fprintf(stderr, "samos-ui: cannot open touch input %s: %s\n", tp, strerror(errno));
        return 1;
    }
    pthread_t th;
    if (pthread_create(&th, NULL, input_thread, (void *)(long)tfd) != 0) {
        fprintf(stderr, "samos-ui: input thread failed\n");
        return 1;
    }
    printf("samos-ui: touch input listening on %s\n", tp);
    printf("samos-ui: One UI 9.0 guest system ready\n");

    long last_sec = -1;
    long boot_end = mono_ms() + 2400;
    while (1) {
        int dirty = 0;
        TouchEvent ev;
        while (pop_event(&ev)) {
            if (guest_state == GS_BOOT) continue;
            float x = ev.x, y = ev.y;
            if (ev.type == EV_DOWN) {
                touch_down = 1; moved_far = 0;
                touch_start_x = x; touch_start_y = y;
            } else if (ev.type == EV_MOVE) {
                if (fabsf(x - touch_start_x) > 24 || fabsf(y - touch_start_y) > 24) moved_far = 1;
                handle_move(x, y);
            } else if (ev.type == EV_UP) {
                touch_down = 0;
                handle_up(x, y);
            }
            dirty = 1;
        }
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        if (ts.tv_sec != last_sec) { last_sec = ts.tv_sec; dirty = 1; }
        if (guest_state == GS_BOOT && mono_ms() > boot_end) {
            guest_state = GS_HOME;
            dirty = 1;
            printf("samos-ui: boot complete, home screen up\n");
        }
        if (cam_flash > 0) { cam_flash--; dirty = 1; }
        if (dirty) render_frame();
        fb_hdr[FH_STATE] = (uint32_t)guest_state;
        fb_hdr[FH_TOUCHES] = total_touches;
        struct timespec slp = {0, 16 * 1000 * 1000};
        nanosleep(&slp, NULL);
    }
    return 0;
}
