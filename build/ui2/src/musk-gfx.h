/* musk-gfx.h - tiny software renderer for the MuskOS live installer.
 * Framebuffer output, embedded bitmap font, no external dependencies. */
#ifndef MUSK_GFX_H
#define MUSK_GFX_H

#include <stdint.h>

int  gfx_init(void);
void gfx_close(void);
int  gfx_reopen(void);

int    gfx_w(void);
int    gfx_h(void);
double gfx_scale(void);
int    gfx_x(int v);   /* virtual x -> screen x */
int    gfx_y(int v);   /* virtual y -> screen y */
int    gfx_u(int v);   /* virtual size -> screen size */

int  font_load(const char *path);

int  text_w(int px, const char *s);
int  text_line_h(int px);
int  text_ascent(int px);
void text(int px, int x, int baseline, uint32_t color, const char *s);
void text_c(int px, int cx, int baseline, uint32_t color, const char *s);
void text_r(int px, int right, int baseline, uint32_t color, const char *s);
void text_clip(int px, int x, int baseline, int maxw, uint32_t color, const char *s);
int  text_wrap(int px, int x, int baseline, int maxw, int lineh,
               uint32_t color, const char *s);

void clear_bg(void);
void fill(int x, int y, int w, int h, uint32_t c);
void fill_round(int x, int y, int w, int h, int r, uint32_t c);
void panel(int x, int y, int w, int h, int r, uint32_t bg, uint32_t border);
void thick_line(float x1, float y1, float x2, float y2, float th, uint32_t c);
void arc(float cx, float cy, float r, float a0, float a1, float th, uint32_t c);
void tri(float x1, float y1, float x2, float y2, float x3, float y3, uint32_t c);
void blend(int x, int y, uint32_t c, unsigned a);

/* Global opacity for fade-in transitions.  1.0 = fully opaque.  Cheap:
 * only the fade itself pays for the per-pixel blend, normal drawing keeps
 * the fast paths. */
void  gfx_set_alpha(float a);
float gfx_get_alpha(void);

void present(void);
void draw_cursor(int mx, int my);

#endif
