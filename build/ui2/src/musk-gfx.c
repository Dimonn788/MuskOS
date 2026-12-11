/* musk-gfx.c - framebuffer + bitmap font + primitives for musk-live. */
#define _GNU_SOURCE
#include "musk-gfx.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <linux/fb.h>
#include <linux/kd.h>

#define VW 1280
#define VH 800

static int fb_fd = -1;
static uint8_t *fb_mem = NULL;
static size_t fb_len = 0;
static struct fb_var_screeninfo vinfo;
static struct fb_fix_screeninfo finfo;
static int scr_w = 0, scr_h = 0;
static uint32_t *canvas = NULL;
static uint32_t *bg = NULL;
static double scale = 1.0;
static int off_x = 0, off_y = 0;
static int tty_fd = -1;
static float alpha_mul = 1.0f;

/* ---------------------------------------------------------------- fonts */

typedef struct {
    uint32_t cp;
    int32_t  bx, by;
    uint32_t w, h, adv, off;
} Glyph;

typedef struct {
    int px, ascent, descent, line;
    int n;
    Glyph *g;
    const uint8_t *bmp;
} Font;

static Font fonts[16];
static int nfonts = 0;
static uint8_t *font_data = NULL;

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

int font_load(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "musk-live: cannot open font %s: %s\n", path, strerror(errno));
        return -1;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 16) { fclose(f); return -1; }
    font_data = malloc((size_t)sz);
    if (!font_data) { fclose(f); return -1; }
    if (fread(font_data, 1, (size_t)sz, f) != (size_t)sz) { fclose(f); return -1; }
    fclose(f);
    if (memcmp(font_data, "MUSKFN01", 8) != 0) {
        fprintf(stderr, "musk-live: bad font file %s\n", path);
        return -1;
    }
    uint8_t *p = font_data + 8;
    uint32_t cnt = rd32(p); p += 8;
    if (cnt > 16) cnt = 16;
    nfonts = 0;
    for (uint32_t i = 0; i < cnt; i++) {
        Font *fo = &fonts[nfonts];
        fo->px      = (int)rd32(p); p += 4;
        fo->ascent  = (int)rd32(p); p += 4;
        fo->descent = (int)rd32(p); p += 4;
        fo->line    = (int)rd32(p); p += 4;
        uint32_t ng = rd32(p); p += 4;
        if (ng > 4096) return -1;
        fo->n = (int)ng;
        fo->g = calloc(ng ? ng : 1, sizeof(Glyph));
        if (!fo->g) return -1;
        for (uint32_t j = 0; j < ng; j++) {
            fo->g[j].cp  = rd32(p); p += 4;
            fo->g[j].bx  = (int32_t)rd32(p); p += 4;
            fo->g[j].by  = (int32_t)rd32(p); p += 4;
            fo->g[j].w   = rd32(p); p += 4;
            fo->g[j].h   = rd32(p); p += 4;
            fo->g[j].adv = rd32(p); p += 4;
            fo->g[j].off = rd32(p); p += 4;
        }
        uint32_t blen = rd32(p); p += 4;
        fo->bmp = p;
        p += blen;
        while (((uintptr_t)p - (uintptr_t)font_data) & 3) p++;
        nfonts++;
    }
    return nfonts > 0 ? 0 : -1;
}

static Font *font_for(int px)
{
    if (nfonts == 0) return NULL;
    Font *best = &fonts[0];
    int bd = abs(fonts[0].px - px);
    for (int i = 1; i < nfonts; i++) {
        int d = abs(fonts[i].px - px);
        if (d < bd) { bd = d; best = &fonts[i]; }
    }
    return best;
}

static const Glyph *glyph_find(Font *f, uint32_t cp)
{
    int lo = 0, hi = f->n - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (f->g[mid].cp == cp) return &f->g[mid];
        if (f->g[mid].cp < cp) lo = mid + 1; else hi = mid - 1;
    }
    return NULL;
}

static uint32_t utf8_next(const char **ps)
{
    const unsigned char *s = (const unsigned char *)*ps;
    uint32_t cp;
    int len;
    if (s[0] < 0x80) { cp = s[0]; len = 1; }
    else if ((s[0] & 0xE0) == 0xC0) { cp = s[0] & 0x1F; len = 2; }
    else if ((s[0] & 0xF0) == 0xE0) { cp = s[0] & 0x0F; len = 3; }
    else if ((s[0] & 0xF8) == 0xF0) { cp = s[0] & 0x07; len = 4; }
    else { *ps += 1; return '?'; }
    for (int i = 1; i < len; i++) {
        if ((s[i] & 0xC0) != 0x80) { *ps += i; return '?'; }
        cp = (cp << 6) | (s[i] & 0x3F);
    }
    *ps += len;
    return cp;
}

int text_w(int px, const char *s)
{
    Font *f = font_for(px);
    if (!f || !s) return 0;
    int w = 0;
    while (*s) {
        uint32_t cp = utf8_next(&s);
        const Glyph *g = glyph_find(f, cp);
        if (g) w += (int)g->adv;
        else w += f->px / 2;
    }
    return w;
}

int text_line_h(int px) { Font *f = font_for(px); return f ? f->line : px; }
int text_ascent(int px) { Font *f = font_for(px); return f ? f->ascent : px; }

static void blit_glyph(const uint8_t *m, int mw, int mh, int x, int y, uint32_t c)
{
    for (int yy = 0; yy < mh; yy++) {
        int py = y + yy;
        if (py < 0 || py >= scr_h) continue;
        const uint8_t *row = m + (size_t)yy * mw;
        uint32_t *dst = canvas + (size_t)py * scr_w;
        for (int xx = 0; xx < mw; xx++) {
            int pxx = x + xx;
            if (pxx < 0 || pxx >= scr_w) continue;
            unsigned a = row[xx];
            if (!a) continue;
            if (a == 255) { dst[pxx] = c; continue; }
            uint32_t d = dst[pxx];
            unsigned ia = 255 - a;
            unsigned r = (((c >> 16) & 255) * a + ((d >> 16) & 255) * ia) / 255;
            unsigned g = (((c >> 8) & 255) * a + ((d >> 8) & 255) * ia) / 255;
            unsigned b = ((c & 255) * a + (d & 255) * ia) / 255;
            dst[pxx] = (r << 16) | (g << 8) | b;
        }
    }
}

static void text_run(int px, int x, int baseline, uint32_t color, const char *s,
                     int maxw, int clip)
{
    Font *f = font_for(px);
    if (!f || !s) return;
    int pen = x;
    while (*s) {
        uint32_t cp = utf8_next(&s);
        const Glyph *g = glyph_find(f, cp);
        if (!g) { pen += f->px / 2; continue; }
        if (clip && maxw > 0 && pen - x > maxw) return;
        if (g->w && g->h)
            blit_glyph(f->bmp + g->off, (int)g->w, (int)g->h,
                       pen + g->bx, baseline + g->by, color);
        pen += (int)g->adv;
    }
}

void text(int px, int x, int baseline, uint32_t color, const char *s)
{
    text_run(px, x, baseline, color, s, 0, 0);
}

void text_c(int px, int cx, int baseline, uint32_t color, const char *s)
{
    text(px, cx - text_w(px, s) / 2, baseline, color, s);
}

void text_r(int px, int right, int baseline, uint32_t color, const char *s)
{
    text(px, right - text_w(px, s), baseline, color, s);
}

void text_clip(int px, int x, int baseline, int maxw, uint32_t color, const char *s)
{
    text_run(px, x, baseline, color, s, maxw, 1);
}

int text_wrap(int px, int x, int baseline, int maxw, int lineh,
              uint32_t color, const char *s)
{
    char line[1024];
    char word[256];
    int bl = baseline;
    size_t n = 0;
    const char *p = s;
    line[0] = 0;
    while (*p) {
        while (*p == ' ') p++;
        if (!*p) break;
        size_t wl = 0;
        while (p[wl] && p[wl] != ' ' && wl < sizeof(word) - 1) {
            word[wl] = p[wl];
            wl++;
        }
        word[wl] = 0;
        p += wl;
        char cand[1024];
        if (n == 0) snprintf(cand, sizeof(cand), "%s", word);
        else snprintf(cand, sizeof(cand), "%s %s", line, word);
        if (n > 0 && text_w(px, cand) > maxw) {
            text(px, x, bl, color, line);
            bl += lineh;
            snprintf(line, sizeof(line), "%s", word);
            n = wl;
        } else {
            snprintf(line, sizeof(line), "%s", cand);
            n = strlen(line);
        }
    }
    if (n) { text(px, x, bl, color, line); bl += lineh; }
    return bl;
}

/* ------------------------------------------------------------- drawing */

void blend(int x, int y, uint32_t c, unsigned a)
{
    if ((unsigned)x >= (unsigned)scr_w || (unsigned)y >= (unsigned)scr_h || !a)
        return;
    if (alpha_mul < 0.999f)
        a = (unsigned)((float)a * alpha_mul);
    if (!a)
        return;
    uint32_t *p = canvas + (size_t)y * scr_w + x;
    if (a >= 255) { *p = c; return; }
    uint32_t d = *p;
    unsigned ia = 255 - a;
    unsigned r = (((c >> 16) & 255) * a + ((d >> 16) & 255) * ia) / 255;
    unsigned g = (((c >> 8) & 255) * a + ((d >> 8) & 255) * ia) / 255;
    unsigned b = ((c & 255) * a + (d & 255) * ia) / 255;
    *p = (r << 16) | (g << 8) | b;
}

void fill(int x, int y, int w, int h, uint32_t c)
{
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = x + w, y1 = y + h;
    if (x1 > scr_w) x1 = scr_w;
    if (y1 > scr_h) y1 = scr_h;
    if (alpha_mul < 0.999f) {
        for (int yy = y0; yy < y1; yy++)
            for (int xx = x0; xx < x1; xx++)
                blend(xx, yy, c, 255);
        return;
    }
    for (int yy = y0; yy < y1; yy++) {
        uint32_t *row = canvas + (size_t)yy * scr_w;
        for (int xx = x0; xx < x1; xx++) row[xx] = c;
    }
}

void gfx_set_alpha(float a)
{
    if (a < 0.0f) a = 0.0f;
    if (a > 1.0f) a = 1.0f;
    alpha_mul = a;
}

float gfx_get_alpha(void)
{
    return alpha_mul;
}

void fill_round(int x, int y, int w, int h, int r, uint32_t c)
{
    if (w <= 0 || h <= 0) return;
    if (r <= 0) { fill(x, y, w, h, c); return; }
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    fill(x + r, y, w - 2 * r, h, c);
    fill(x, y + r, r, h - 2 * r, c);
    fill(x + w - r, y + r, r, h - 2 * r, c);
    for (int j = 0; j < r; j++) {
        for (int i = 0; i < r; i++) {
            float dx = (float)(r - i) - 0.5f;
            float dy = (float)(r - j) - 0.5f;
            float d = sqrtf(dx * dx + dy * dy) - (float)r;
            float a = 0.5f - d;
            if (a <= 0.0f) continue;
            if (a > 1.0f) a = 1.0f;
            unsigned al = (unsigned)(a * 255.0f);
            blend(x + i, y + j, c, al);
            blend(x + w - 1 - i, y + j, c, al);
            blend(x + i, y + h - 1 - j, c, al);
            blend(x + w - 1 - i, y + h - 1 - j, c, al);
        }
    }
}

void panel(int x, int y, int w, int h, int r, uint32_t bgc, uint32_t border)
{
    if (border) fill_round(x, y, w, h, r, border);
    if (border) fill_round(x + 1, y + 1, w - 2, h - 2, r > 1 ? r - 1 : 0, bgc);
    else fill_round(x, y, w, h, r, bgc);
}

void thick_line(float x1, float y1, float x2, float y2, float th, uint32_t c)
{
    float dx = x2 - x1, dy = y2 - y1;
    float len2 = dx * dx + dy * dy;
    float rad = th / 2.0f;
    int bx0 = (int)floorf((x1 < x2 ? x1 : x2) - rad - 1);
    int bx1 = (int)ceilf((x1 > x2 ? x1 : x2) + rad + 1);
    int by0 = (int)floorf((y1 < y2 ? y1 : y2) - rad - 1);
    int by1 = (int)ceilf((y1 > y2 ? y1 : y2) + rad + 1);
    if (bx0 < 0) bx0 = 0;
    if (by0 < 0) by0 = 0;
    if (bx1 > scr_w) bx1 = scr_w;
    if (by1 > scr_h) by1 = scr_h;
    for (int py = by0; py < by1; py++) {
        for (int pxx = bx0; pxx < bx1; pxx++) {
            float px = (float)pxx + 0.5f, pyy = (float)py + 0.5f;
            float t = 0.0f;
            if (len2 > 0.0001f) {
                t = ((px - x1) * dx + (pyy - y1) * dy) / len2;
                if (t < 0) t = 0;
                if (t > 1) t = 1;
            }
            float ex = x1 + t * dx - px;
            float ey = y1 + t * dy - pyy;
            float d = sqrtf(ex * ex + ey * ey);
            float a = rad + 0.5f - d;
            if (a <= 0) continue;
            if (a > 1) a = 1;
            blend(pxx, py, c, (unsigned)(a * 255.0f));
        }
    }
}

void arc(float cx, float cy, float r, float a0, float a1, float th, uint32_t c)
{
    int steps = (int)(fabsf(a1 - a0) * 2.0f) + 2;
    if (steps > 180) steps = 180;
    float px = cx + r * cosf(a0), py = cy + r * sinf(a0);
    for (int i = 1; i <= steps; i++) {
        float a = a0 + (a1 - a0) * (float)i / (float)steps;
        float nx = cx + r * cosf(a), ny = cy + r * sinf(a);
        thick_line(px, py, nx, ny, th, c);
        px = nx; py = ny;
    }
}

void tri(float x1, float y1, float x2, float y2, float x3, float y3, uint32_t c)
{
    int y0 = (int)floorf(fminf(y1, fminf(y2, y3)));
    int y1i = (int)ceilf(fmaxf(y1, fmaxf(y2, y3)));
    if (y0 < 0) y0 = 0;
    if (y1i > scr_h) y1i = scr_h;
    float xs[3] = { x1, x2, x3 };
    float ys[3] = { y1, y2, y3 };
    for (int py = y0; py < y1i; py++) {
        float fy = (float)py + 0.5f;
        float inter[3];
        int n = 0;
        for (int i = 0; i < 3; i++) {
            int j = (i + 1) % 3;
            if ((ys[i] <= fy && ys[j] > fy) || (ys[j] <= fy && ys[i] > fy)) {
                float t = (fy - ys[i]) / (ys[j] - ys[i]);
                inter[n++] = xs[i] + t * (xs[j] - xs[i]);
            }
        }
        if (n < 2) continue;
        float lo = inter[0], hi = inter[0];
        for (int i = 1; i < n; i++) {
            if (inter[i] < lo) lo = inter[i];
            if (inter[i] > hi) hi = inter[i];
        }
        int xa = (int)ceilf(lo - 0.5f), xb = (int)floorf(hi - 0.5f);
        if (xa < 0) xa = 0;
        if (xb >= scr_w) xb = scr_w - 1;
        for (int px = xa; px <= xb; px++) {
            float cov = 1.0f;
            float l = lo - (float)px, rr = (float)px + 1.0f - hi;
            if (l > 0.0f) cov -= l;
            if (rr > 0.0f) cov -= rr;
            if (cov > 1.0f) cov = 1.0f;
            if (cov > 0.0f) blend(px, py, c, (unsigned)(cov * 255.0f));
        }
    }
}

/* --------------------------------------------------------- framebuffer */

static int fb_open(void)
{
    fb_fd = open("/dev/fb0", O_RDWR);
    if (fb_fd < 0) {
        fprintf(stderr, "musk-live: /dev/fb0: %s\n", strerror(errno));
        return -1;
    }
    if (ioctl(fb_fd, FBIOGET_VSCREENINFO, &vinfo) ||
        ioctl(fb_fd, FBIOGET_FSCREENINFO, &finfo)) {
        close(fb_fd); fb_fd = -1;
        return -1;
    }
    scr_w = (int)vinfo.xres;
    scr_h = (int)vinfo.yres;
    if (scr_w <= 0 || scr_h <= 0) { close(fb_fd); fb_fd = -1; return -1; }
    fb_len = finfo.smem_len ? finfo.smem_len
                            : (size_t)finfo.line_length * (size_t)scr_h;
    fb_mem = mmap(NULL, fb_len, PROT_READ | PROT_WRITE, MAP_SHARED, fb_fd, 0);
    if (fb_mem == MAP_FAILED) {
        fprintf(stderr, "musk-live: mmap fb: %s\n", strerror(errno));
        close(fb_fd); fb_fd = -1; fb_mem = NULL;
        return -1;
    }
    canvas = malloc((size_t)scr_w * (size_t)scr_h * 4);
    bg = malloc((size_t)scr_w * (size_t)scr_h * 4);
    if (!canvas || !bg) return -1;
    scale = (double)scr_w / VW;
    double sy = (double)scr_h / VH;
    if (sy < scale) scale = sy;
    off_x = (int)(((double)scr_w - VW * scale) / 2.0);
    off_y = (int)(((double)scr_h - VH * scale) / 2.0);
    return 0;
}

static void build_bg(void)
{
    for (int y = 0; y < scr_h; y++) {
        float t = (float)y / (float)(scr_h > 1 ? scr_h - 1 : 1);
        int r = (int)(0x0C + (0x05 - 0x0C) * t);
        int g = (int)(0x10 + (0x08 - 0x10) * t);
        int b = (int)(0x17 + (0x0C - 0x17) * t);
        uint32_t c = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
        uint32_t *row = bg + (size_t)y * scr_w;
        for (int x = 0; x < scr_w; x++) row[x] = c;
    }
    /* Warm champagne light from the top-left and a cool rim at the bottom
     * right: the background stays almost black, the light only lifts the
     * surfaces around it.  Computed once, then blitted - cheap on old CPUs. */
    const struct { float cx, cy, rad, amp, r, g, b; } glows[] = {
        { 0.10f, -0.05f, 0.95f, 0.26f, 92, 66, 30 },
        { 0.95f,  1.02f, 0.75f, 0.15f, 24, 66, 78 },
        { 0.55f,  0.30f, 0.70f, 0.07f, 40, 42, 54 },
    };
    for (unsigned k = 0; k < sizeof(glows) / sizeof(glows[0]); k++) {
        float gx = (float)scr_w * glows[k].cx;
        float gy = (float)scr_h * glows[k].cy;
        float rad = (float)scr_h * glows[k].rad;
        for (int y = 0; y < scr_h; y++) {
            uint32_t *row = bg + (size_t)y * scr_w;
            for (int x = 0; x < scr_w; x++) {
                float dx = ((float)x - gx) / rad;
                float dy = ((float)y - gy) / rad;
                float d2 = dx * dx + dy * dy;
                if (d2 >= 1.0f) continue;
                float f = (1.0f - d2);
                f = f * f * glows[k].amp;
                uint32_t c = row[x];
                unsigned r = (unsigned)(((c >> 16) & 255) + glows[k].r * f);
                unsigned g = (unsigned)(((c >> 8) & 255) + glows[k].g * f);
                unsigned b = (unsigned)((c & 255) + glows[k].b * f);
                if (r > 255) r = 255;
                if (g > 255) g = 255;
                if (b > 255) b = 255;
                row[x] = (r << 16) | (g << 8) | b;
            }
        }
    }
}

int gfx_init(void)
{
    if (fb_open() != 0) return -1;
    build_bg();
    tty_fd = open("/dev/tty0", O_RDWR);
    if (tty_fd >= 0) {
        ioctl(tty_fd, KDSETMODE, KD_GRAPHICS);
        /* KD_GRAPHICS makes fbcon power the display down on some drivers
         * (vesafb/vga=...): force the panel back on, otherwise the UI is
         * drawn into the framebuffer but the screen stays black. */
        ioctl(fb_fd, FBIOBLANK, FB_BLANK_UNBLANK);
        /* hide the text cursor: move it off screen */
        write(tty_fd, "\033[?25l", 6);
    }
    return 0;
}

void gfx_close(void)
{
    if (tty_fd >= 0) {
        write(tty_fd, "\033[?25h", 6);
        ioctl(tty_fd, KDSETMODE, KD_TEXT);
        close(tty_fd);
        tty_fd = -1;
    }
    if (fb_mem && fb_mem != MAP_FAILED) munmap(fb_mem, fb_len);
    fb_mem = NULL;
    if (fb_fd >= 0) close(fb_fd);
    fb_fd = -1;
    free(canvas); canvas = NULL;
    free(bg); bg = NULL;
}

int gfx_reopen(void)
{
    free(canvas); canvas = NULL;
    free(bg); bg = NULL;
    if (fb_mem && fb_mem != MAP_FAILED) munmap(fb_mem, fb_len);
    fb_mem = NULL;
    if (fb_fd >= 0) close(fb_fd);
    fb_fd = -1;
    if (fb_open() != 0) return -1;
    build_bg();
    return 0;
}

int gfx_w(void) { return scr_w; }
int gfx_h(void) { return scr_h; }
double gfx_scale(void) { return scale; }
int gfx_x(int v) { return off_x + (int)lround((double)v * scale); }
int gfx_y(int v) { return off_y + (int)lround((double)v * scale); }
int gfx_u(int v) { return (int)lround((double)v * scale); }

void clear_bg(void)
{
    if (canvas && bg)
        memcpy(canvas, bg, (size_t)scr_w * (size_t)scr_h * 4);
}

void present(void)
{
    if (!fb_mem || !canvas) return;
    int bpp = (int)vinfo.bits_per_pixel;
    if (bpp == 32) {
        for (int y = 0; y < scr_h; y++)
            memcpy(fb_mem + (size_t)y * finfo.line_length,
                   canvas + (size_t)y * scr_w, (size_t)scr_w * 4);
    } else if (bpp == 16) {
        for (int y = 0; y < scr_h; y++) {
            uint16_t *dst = (uint16_t *)(fb_mem + (size_t)y * finfo.line_length);
            uint32_t *src = canvas + (size_t)y * scr_w;
            for (int x = 0; x < scr_w; x++) {
                uint32_t c = src[x];
                unsigned r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
                unsigned v = ((r >> (8 - vinfo.red.length)) << vinfo.red.offset) |
                             ((g >> (8 - vinfo.green.length)) << vinfo.green.offset) |
                             ((b >> (8 - vinfo.blue.length)) << vinfo.blue.offset);
                dst[x] = (uint16_t)v;
            }
        }
    } else if (bpp == 24) {
        for (int y = 0; y < scr_h; y++) {
            uint8_t *dst = fb_mem + (size_t)y * finfo.line_length;
            uint32_t *src = canvas + (size_t)y * scr_w;
            for (int x = 0; x < scr_w; x++) {
                uint32_t c = src[x];
                dst[x * 3 + 0] = (uint8_t)(c & 255);
                dst[x * 3 + 1] = (uint8_t)((c >> 8) & 255);
                dst[x * 3 + 2] = (uint8_t)((c >> 16) & 255);
            }
        }
    }
}

void draw_cursor(int mx, int my)
{
    float s = (float)(scale * 1.25);
    if (s < 1.0f) s = 1.0f;
    float pts_x[7] = { 0, 0, 4, 7, 10, 7, 12 };
    float pts_y[7] = { 0, 17, 13, 20, 19, 12, 12 };
    float xs[7], ys[7];
    for (int i = 0; i < 7; i++) {
        xs[i] = (float)mx + pts_x[i] * s;
        ys[i] = (float)my + pts_y[i] * s;
    }
    tri(xs[0], ys[0], xs[1], ys[1], xs[2], ys[2], 0xFFFFFF);
    tri(xs[0], ys[0], xs[2], ys[2], xs[5], ys[5], 0xFFFFFF);
    tri(xs[2], ys[2], xs[3], ys[3], xs[4], ys[4], 0xFFFFFF);
    tri(xs[2], ys[2], xs[4], ys[4], xs[5], ys[5], 0xFFFFFF);
    for (int i = 0; i < 7; i++) {
        int j = (i + 1) % 7;
        thick_line(xs[i], ys[i], xs[j], ys[j], 1.6f, 0x101418);
    }
}
