/* musk-live.c - MuskOS live welcome screen and graphical installer.
 *
 * The live image has no X11 and no GTK, so this program draws directly on
 * /dev/fb0 and reads the input devices - exactly like the legacy desktop.
 *
 *   musk-live            welcome screen: "install" or "try"
 *   musk-live --install  go straight to the installer
 */
#define _GNU_SOURCE
#include "musk-gfx.h"
#include "musk-input.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/wait.h>

#include <linux/input.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* ------------------------------------------------------------- colours
 * "Aurum" - the MuskOS 0.5.6 design language: near-black ink, graphite
 * surfaces and a warm champagne accent.  Kept as plain 0xRRGGBB values so
 * the whole UI is drawn by the small software renderer below. */
#define C_TEXT    0xF5F7FA
#define C_DIM     0xAAB4C4
#define C_MUTED   0x74808F
#define C_CARD    0x12161D
#define C_CARD2   0x171C25
#define C_CARD3   0x1C222C
#define C_PANEL   0x0A0D12
#define C_BORDER  0x242B36
#define C_BORDER2 0x333E4D
#define C_ACCENT  0xD9AE63
#define C_ACCENT2 0xF2D49B
#define C_ACCENT3 0xB98F49
#define C_ONACC   0x181206
#define C_RING    0x4A3A1D
#define C_OK      0x5FD0A0
#define C_OK_DARK 0x123A2C
#define C_WARN    0xE7B15A
#define C_ERR     0xE46969
#define C_ERR_DARK 0x3A171A
#define C_ERR_SOFT 0xF3A7A7

/* -------------------------------------------------------------- actions */
enum {
    A_NONE = 0,
    A_POWEROFF,
    A_REBOOT_NOW,
    A_BACK,
    A_NEXT,
    A_GO,
    A_REFRESH,
    A_HOST,
    A_CONF,
    A_TZ,
    A_CONFOK,
    A_MODAL_YES = 20,
    A_MODAL_NO,
    A_DISK0 = 100,
    A_ED0 = 200,
    A_AI0 = 300
};

enum { SCR_DISK = 0, SCR_OPT, SCR_CONF, SCR_PROG, SCR_DONE, SCR_ERR };

#define MAX_DISKS 24
typedef struct {
    char dev[40];
    char name[24];
    char model[64];
    long long mb;
    int ssd;
} Disk;

static int W, H;
static double S;
static int mx, my, mleft;
static int screen = SCR_DISK;
static int dirty = 1;
static int running = 1;
static int modal = 0;                 /* 1 = power-off confirmation */
static int anim_on = 1;               /* /etc/muskos/theme.conf ANIMATIONS=0 */

/* Fade/slide bookkeeping: the screen is redrawn when it changes; progress
 * and modal transitions are time based and capped by the main loop. */
static long long modal_t0 = 0;
static long long done_t0 = 0;
static char toast[160];
static long long toast_t0 = 0;

#define RAIL_W 292
#define CONTENT_X (RAIL_W + 48)
#define CONTENT_W (1280 - CONTENT_X - 64)

static int focus_id = A_NONE;
static int focus_ids[64];
static int nfocus = 0;

typedef struct { int x, y, w, h, id, key; } Hit;
static Hit hits[128];
static int nhits = 0;

static Disk disks[MAX_DISKS];
static int ndisks = 0, disk_sel = -1;
static char hostname[64] = "muskos";
static char tz_zone[64] = "Europe/Moscow";
static char conf_host[64];
static int conf_check = 0;            /* mouse confirmation of the data wipe */
static int ed_sel = 0;                /* 0 standard, 1 white, 2 stream, 3 console */
static int ai_sel = 0;                /* 0 cloud, 1 local, 2 none */

static const char *ED_NAME[5] = { "standard", "white", "stream", "console", "live" };
static const char *ED_TITLE[5] = { "Standard", "White", "Stream", "Console", "Live" };
static const char *ED_DESC[5] = {
    "Рабочий стол и повседневные программы",
    "Только рабочий стол, без лишнего",
    "Для записи и монтажа видео",
    "Без графики, только терминал",
    "Копия с носителя, без интернета"
};
static const char *AI_NAME[3] = { "cloud", "local", "none" };
static const char *AI_TITLE[3] = { "Облачный", "Локальный", "Без ассистента" };
static const char *AI_DESC[3] = {
    "Умнее, нужен интернет",
    "Работает на этом ПК",
    "Самый лёгкий вариант"
};

static void draw_disk(void);
static void draw_options(void);
static void draw_confirm(void);
static void draw_progress(void);
static void draw_done(void);
static void draw_error(void);
static void do_action(int id);
static void scan_disks(void);
static void start_install(void);
static void on_key(int code, int value);
static void on_mouse(int x, int y, int left);
static void set_toast(const char *msg);
static void save_invert_y(int on);

static int fp(int v) { int r = gfx_u(v); return r < 9 ? 9 : r; }

static int inside(int x, int y, int w, int h)
{
    return mx >= x && mx < x + w && my >= y && my < y + h;
}

static void hit_add(int x, int y, int w, int h, int id, int key)
{
    if (nhits >= (int)(sizeof(hits) / sizeof(hits[0]))) return;
    hits[nhits].x = x; hits[nhits].y = y;
    hits[nhits].w = w; hits[nhits].h = h;
    hits[nhits].id = id; hits[nhits].key = key;
    nhits++;
    if (key && nfocus < (int)(sizeof(focus_ids) / sizeof(focus_ids[0])))
        focus_ids[nfocus++] = id;
}

static int is_focused(int id)
{
    return focus_id == id;
}

static void focus_ring(int x, int y, int w, int h, int r)
{
    fill_round(x - gfx_u(2), y - gfx_u(2), w + gfx_u(4), h + gfx_u(4),
               r + gfx_u(2), C_RING);
}

/* --------------------------------------------------------------- timing */

static long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static double ease_out(double t)
{
    if (t <= 0.0) return 0.0;
    if (t >= 1.0) return 1.0;
    double u = 1.0 - t;
    return 1.0 - u * u * u;
}

static int anim_active(void)
{
    if (toast[0] && now_ms() - toast_t0 < 3200) return 1;
    if (!anim_on) return 0;
    if (screen == SCR_PROG) return 1;
    if (modal && (double)(now_ms() - modal_t0) < 170.0) return 1;
    if (screen == SCR_DONE && (double)(now_ms() - done_t0) < 520.0) return 1;
    return 0;
}

static int rail_step_for(int s)
{
    if (s == SCR_OPT) return 1;
    if (s == SCR_DISK) return 0;
    if (s == SCR_DONE) return 3;
    return 2;
}

static int rail_power_for(int s)
{
    return s == SCR_DISK || s == SCR_OPT || s == SCR_DONE;
}

static void go_screen(int s)
{
    screen = s;
    if (s == SCR_DONE) done_t0 = now_ms();
    dirty = 1;
}

/* --------------------------------------------------------------- widgets */

static void button(int x, int y, int w, int h, const char *label, int kind, int id)
{
    int r = gfx_u(10);
    int hov = inside(x, y, w, h);
    int foc = is_focused(id);
    if (foc) focus_ring(x, y, w, h, r);

    uint32_t bg, fg, border;
    if (kind == 1) {
        bg = hov ? C_ACCENT2 : C_ACCENT;
        fg = C_ONACC;
        border = hov ? C_ACCENT2 : C_ACCENT3;
    } else if (kind == 2) {
        bg = hov ? 0xF07D7D : C_ERR;
        fg = 0x1D0B0B;
        border = bg;
    } else if (kind == 3) {
        bg = hov ? C_CARD3 : C_CARD;
        fg = hov ? C_TEXT : C_DIM;
        border = hov ? C_BORDER2 : C_BORDER;
    } else if (kind == 4) {
        bg = 0x10141A;
        fg = 0x4C5665;
        border = 0x1D2430;
    } else {
        bg = hov ? C_CARD3 : C_CARD;
        fg = C_TEXT;
        border = hov ? C_ACCENT3 : C_BORDER;
    }

    panel(x, y, w, h, r, bg, border);
    text_c(fp(16), x + w / 2, y + h / 2 + gfx_u(6), fg, label);
    hit_add(x, y, w, h, id, 1);
}

static void icon_disk(int cx, int cy, int sz, uint32_t col, uint32_t bgc)
{
    int w = sz, h = (int)(sz * 0.62), r = sz / 10;
    int t = sz / 14; if (t < 2) t = 2;
    fill_round(cx - w / 2, cy - h / 2, w, h, r, col);
    fill_round(cx - w / 2 + t, cy - h / 2 + t, w - 2 * t, h - 2 * t, r, bgc);
    fill_round(cx - w / 6, cy - h / 5, w / 3, h / 3, w / 8, col);
    fill(cx - w / 2 + 3 * t, cy + h / 2 - 3 * t, w - 6 * t, t, col);
}

static void icon_power(int cx, int cy, int sz, uint32_t col)
{
    float r = sz * 0.36f;
    arc((float)cx, (float)cy, r, -M_PI * 0.30f, M_PI * 1.30f, sz * 0.12f, col);
    thick_line((float)cx, (float)cy - r * 1.15f, (float)cx, (float)cy - r * 0.10f,
               sz * 0.12f, col);
}

static void icon_check(int cx, int cy, int sz, uint32_t col)
{
    thick_line((float)(cx - sz * 0.32), (float)cy,
               (float)(cx - sz * 0.08), (float)(cy + sz * 0.24), sz * 0.16f, col);
    thick_line((float)(cx - sz * 0.08), (float)(cy + sz * 0.24),
               (float)(cx + sz * 0.34), (float)(cy - sz * 0.26), sz * 0.16f, col);
}

static void icon_warn(int cx, int cy, int sz, uint32_t col, uint32_t bgc)
{
    tri((float)cx, (float)(cy - sz / 2),
        (float)(cx - sz / 2), (float)(cy + sz / 2),
        (float)(cx + sz / 2), (float)(cy + sz / 2), col);
    tri((float)cx, (float)(cy - sz / 2 + sz / 6),
        (float)(cx - sz / 2 + sz / 7), (float)(cy + sz / 2 - sz / 10),
        (float)(cx + sz / 2 - sz / 7), (float)(cy + sz / 2 - sz / 10), bgc);
    thick_line((float)cx, (float)(cy - sz * 0.06), (float)cx, (float)(cy + sz * 0.16),
               sz * 0.09f, col);
    fill_round(cx - sz / 20, cy + sz / 4, sz / 10, sz / 10, sz / 20, col);
}

static void chip(int x, int y, const char *label, uint32_t fg, uint32_t bg, uint32_t border)
{
    int w = text_w(fp(10), label) + gfx_u(18);
    int h = gfx_u(22);
    panel(x, y, w, h, h / 2, bg, border);
    text_c(fp(10), x + w / 2, y + h / 2 + gfx_u(4), fg, label);
}

static void hline(int x, int y, int w, uint32_t c)
{
    fill(x, y, w, gfx_u(1), c);
}

static void icon_logo(int cx, int cy, int sz, uint32_t col)
{
    float th = (float)sz * 0.14f;
    float l = (float)cx - sz * 0.36f, r = (float)cx + sz * 0.36f;
    float t = (float)cy - sz * 0.30f, b = (float)cy + sz * 0.32f;
    float mid = (float)cy + sz * 0.06f;
    thick_line(l, b, l, t, th, col);
    thick_line(l, t, l + sz * 0.20f, t, th, col);
    thick_line(l + sz * 0.20f, t, (float)cx, mid, th, col);
    thick_line(r, b, r, t, th, col);
    thick_line(r, t, r - sz * 0.20f, t, th, col);
    thick_line(r - sz * 0.20f, t, (float)cx, mid, th, col);
    thick_line((float)cx, mid, (float)cx, b, th, col);
}

/* ------------------------------------------------------------ side rail */

static void rail_step(int i, int state, const char *title, const char *sub)
{
    int cx = gfx_x(46);
    int cy = gfx_y(180) + gfx_u(i * 68) + gfx_u(14);
    int r = gfx_u(13);
    if (i < 2)
        fill(cx, cy + r + gfx_u(2), gfx_u(1), gfx_u(38),
             state >= 1 ? 0x3A2F1A : C_BORDER);

    if (state == 0) {
        fill_round(cx - r, cy - r, r * 2, r * 2, r, C_CARD);
        fill_round(cx - r + 1, cy - r + 1, r * 2 - 2, r * 2 - 2, r - 1, C_CARD);
        text_c(fp(12), cx, cy + gfx_u(4), C_MUTED, i == 0 ? "1" : (i == 1 ? "2" : "3"));
    } else if (state == 1) {
        fill_round(cx - r, cy - r, r * 2, r * 2, r, C_OK_DARK);
        icon_check(cx, cy, gfx_u(15), C_OK);
    } else {
        fill_round(cx - r, cy - r, r * 2, r * 2, r, C_ACCENT);
        text_c(fp(12), cx, cy + gfx_u(4), C_ONACC, i == 0 ? "1" : (i == 1 ? "2" : "3"));
    }

    text(fp(14), gfx_x(72), cy + gfx_u(1), state == 2 ? C_TEXT : (state == 1 ? C_DIM : C_MUTED), title);
    text(fp(10), gfx_x(72), cy + gfx_u(19), C_MUTED, sub);
}

static void rail(int step, int allow_power)
{
    fill(0, 0, gfx_x(RAIL_W), H, C_PANEL);
    hline(gfx_x(RAIL_W), 0, gfx_u(1), 0x1B222C);

    icon_logo(gfx_x(44), gfx_y(52), gfx_u(26), C_ACCENT);
    text(fp(21), gfx_x(72), gfx_y(60), C_TEXT, "MuskOS");
    text(fp(9), gfx_x(73), gfx_y(78), C_ACCENT, "RENEW / 0.5.6");
    hline(gfx_x(32), gfx_y(108), gfx_u(228), C_BORDER);

    text(fp(9), gfx_x(32), gfx_y(140), C_MUTED, "УСТАНОВКА");
    rail_step(0, step > 0 ? 1 : (step == 0 ? 2 : 0), "Диск", "куда установить");
    rail_step(1, step > 1 ? 1 : (step == 1 ? 2 : 0), "Параметры", "имя и редакция");
    rail_step(2, step > 2 ? 1 : (step == 2 ? 2 : 0), "Установка", "подтверждение и запись");

    int by = H - gfx_y(196);
    hline(gfx_x(32), by, gfx_u(228), C_BORDER);
    chip(gfx_x(32), by + gfx_u(18), "LIVE / USB", C_ACCENT2, 0x18140B, 0x3A2F1A);
    text(fp(9), gfx_x(32), by + gfx_u(68), C_MUTED, "ЗАГРУЗКА С НОСИТЕЛЯ");

    time_t t = time(NULL);
    struct tm *tm = localtime(&t);
    char clk[16], dat[32];
    strftime(clk, sizeof(clk), "%H:%M", tm);
    strftime(dat, sizeof(dat), "%d.%m.%Y", tm);
    text(fp(26), gfx_x(32), by + gfx_u(112), C_TEXT, clk);
    text(fp(10), gfx_x(32), by + gfx_u(130), C_MUTED, dat);

    if (allow_power) {
        int bx = gfx_x(32), byy = by + gfx_u(146), bw = gfx_u(228), bh = gfx_u(38);
        int hov = inside(bx, byy, bw, bh);
        panel(bx, byy, bw, bh, gfx_u(8), hov ? 0x241417 : 0x10141A,
              hov ? 0x7A343A : 0x222A35);
        icon_power(bx + gfx_u(18), byy + bh / 2, gfx_u(14), hov ? C_ERR : C_MUTED);
        text(fp(11), bx + gfx_u(34), byy + bh / 2 + gfx_u(4),
             hov ? C_ERR_SOFT : C_MUTED, "Выключить");
        hit_add(bx, byy, bw, bh, A_POWEROFF, 1);
    }
}

static void content_head(const char *eyebrow, const char *title, const char *sub)
{
    int x = gfx_x(CONTENT_X);
    text(fp(10), x, gfx_y(68), C_ACCENT, eyebrow);
    text(fp(33), x, gfx_y(114), C_TEXT, title);
    if (sub) text(fp(13), x, gfx_y(148), C_DIM, sub);
}

/* --------------------------------------------------------------- topbar */

/* (the old full-width top bar was replaced by the side rail + content head) */

/* ---------------------------------------------------------------- disks */

static void size_text(long long mb, char *buf, size_t n)
{
    if (mb >= 1024) snprintf(buf, n, "%.0f ГиБ", (double)mb / 1024.0);
    else snprintf(buf, n, "%lld МиБ", mb);
}

static void draw_disk(void)
{
    content_head("ШАГ 1 / НОСИТЕЛЬ", "Куда установить MuskOS?",
                 "Выберите диск из списка — установка займёт весь диск.");

    if (ndisks == 0) {
        int x = gfx_x(CONTENT_X), y = gfx_y(200), w = gfx_u(CONTENT_W), h = gfx_u(168);
        panel(x, y, w, h, gfx_u(14), C_CARD, C_BORDER);
        icon_warn(x + gfx_u(52), y + h / 2, gfx_u(36), C_WARN, C_CARD);
        text(fp(19), x + gfx_u(100), y + gfx_u(58), C_TEXT, "Диски не найдены");
        text(fp(13), x + gfx_u(100), y + gfx_u(86), C_DIM,
             "Проверьте, что диск подключён. Можно обновить список.");
        int bw = gfx_u(180), bh = gfx_u(44);
        button(x + w - bw - gfx_u(24), y + h - bh - gfx_u(22), bw, bh,
               "Обновить", 1, A_REFRESH);
    } else {
        int x = gfx_x(CONTENT_X), y = gfx_y(194), w = gfx_u(CONTENT_W);
        int h = gfx_u(70), gap = gfx_u(10);
        int shown = ndisks > 6 ? 6 : ndisks;
        for (int i = 0; i < shown; i++) {
            int yy = y + i * (h + gap);
            int sel = (disk_sel == i);
            int hov = inside(x, yy, w, h);
            int r = gfx_u(11);
            if (is_focused(A_DISK0 + i)) focus_ring(x, yy, w, h, r);
            panel(x, yy, w, h, r, sel ? C_CARD2 : (hov ? 0x191F28 : C_CARD),
                  sel ? C_ACCENT3 : C_BORDER);
            if (sel)
                fill_round(x, yy + gfx_u(16), gfx_u(3), h - gfx_u(32), gfx_u(2),
                           C_ACCENT);

            icon_disk(x + gfx_u(36), yy + h / 2, gfx_u(26),
                      sel ? C_ACCENT2 : C_DIM, sel ? C_CARD2 : C_CARD);

            text(fp(17), x + gfx_u(66), yy + gfx_u(29), C_TEXT, disks[i].dev);
            char sub[128];
            snprintf(sub, sizeof(sub), "%s / %s",
                     disks[i].model[0] ? disks[i].model : "диск",
                     disks[i].ssd ? "SSD" : "HDD");
            text_clip(fp(11), x + gfx_u(66), yy + gfx_u(50), w - gfx_u(260),
                      C_MUTED, sub);

            char sz[32];
            size_text(disks[i].mb, sz, sizeof(sz));
            int rcx = x + w - gfx_u(34), rcy = yy + h / 2;
            int rr = gfx_u(9);
            fill_round(rcx - rr, rcy - rr, rr * 2, rr * 2, rr,
                       sel ? C_ACCENT : 0x2A3240);
            if (sel) icon_check(rcx, rcy, gfx_u(11), C_ONACC);
            text_r(fp(16), x + w - gfx_u(60), yy + gfx_u(40), sel ? C_ACCENT2 : C_TEXT, sz);

            hit_add(x, yy, w, h, A_DISK0 + i, 1);
        }
        if (ndisks > shown) {
            char more[96];
            snprintf(more, sizeof(more), "и ещё %d — список обновится по кнопке",
                     ndisks - shown);
            text(fp(10), x, y + shown * (h + gap) + gfx_u(4), C_MUTED, more);
        }
    }

    /* footer: destructive-action reminder on the left, actions on the right */
    int fy = gfx_y(714), fh = gfx_u(52);
    int wx = gfx_x(CONTENT_X);
    icon_warn(wx + gfx_u(10), fy + fh / 2, gfx_u(18), C_WARN, 0x0B0E13);
    text(fp(12), wx + gfx_u(30), fy + gfx_u(21), 0xE7C68C,
         "Выбранный диск будет полностью очищен.");
    text(fp(10), wx + gfx_u(30), fy + gfx_u(40), C_MUTED,
         "Все разделы и файлы на нём будут удалены.");

    int bw1 = gfx_u(190);
    button(W - gfx_x(64) - bw1, fy, bw1, fh, "Далее", disk_sel >= 0 ? 1 : 4, A_NEXT);
}

/* ===== PART2 ===== */

static void radio_dot(int cx, int cy, int r, int on, uint32_t col)
{
    fill_round(cx - r, cy - r, r * 2, r * 2, r, on ? col : 0x394456);
    if (on) fill_round(cx - r / 2, cy - r / 2, r, r, r / 2, 0xFFFFFF);
}

static void draw_options(void)
{
    content_head("ШАГ 2 / ПАРАМЕТРЫ", "Настройте систему",
                 "Имя и редакцию можно изменить позже в «Настройках».");

    /* --- computer name */
    text(fp(10), gfx_x(CONTENT_X), gfx_y(186), C_MUTED, "ИМЯ КОМПЬЮТЕРА");
    int fx = gfx_x(CONTENT_X), fy = gfx_y(198), fw = gfx_u(430), fh = gfx_u(46);
    int fhov = inside(fx, fy, fw, fh);
    int ffoc = is_focused(A_HOST);
    if (ffoc) focus_ring(fx, fy, fw, fh, gfx_u(9));
    panel(fx, fy, fw, fh, gfx_u(9), 0x0D1117,
          ffoc ? C_ACCENT : (fhov ? C_BORDER2 : C_BORDER));
    text(fp(16), fx + gfx_u(16), fy + fh / 2 + gfx_u(6), C_TEXT, hostname);
    if (ffoc) {
        int cw = text_w(fp(16), hostname);
        int blink = (int)(now_ms() / 530 % 2);
        if (blink) fill(fx + gfx_u(16) + cw + gfx_u(1), fy + gfx_u(11),
                        gfx_u(2), fh - gfx_u(22), C_ACCENT2);
    }
    text(fp(11), fx + fw + gfx_u(16), fy + fh / 2 + gfx_u(4), C_MUTED,
         "латиница, цифры и дефис");
    hit_add(fx, fy, fw, fh, A_HOST, 1);

    /* --- timezone */
    int tx = fx + fw + gfx_u(18), tw = gfx_u(430);
    text(fp(10), tx, gfx_y(186), C_MUTED, "ЧАСОВОЙ ПОЯС");
    int thov = inside(tx, fy, tw, fh);
    int tfoc = is_focused(A_TZ);
    if (tfoc) focus_ring(tx, fy, tw, fh, gfx_u(9));
    panel(tx, fy, tw, fh, gfx_u(9), 0x0D1117,
          tfoc ? C_ACCENT : (thov ? C_BORDER2 : C_BORDER));
    text(fp(15), tx + gfx_u(16), fy + fh / 2 + gfx_u(6), C_TEXT, tz_zone);
    if (tfoc) {
        int cw2 = text_w(fp(15), tz_zone);
        int blink = (int)(now_ms() / 530 % 2);
        if (blink) fill(tx + gfx_u(16) + cw2 + gfx_u(1), fy + gfx_u(11),
                        gfx_u(2), fh - gfx_u(22), C_ACCENT2);
    }
    hit_add(tx, fy, tw, fh, A_TZ, 1);

    /* --- edition */
    text(fp(10), gfx_x(CONTENT_X), gfx_y(268), C_MUTED, "РЕДАКЦИЯ");
    int cw = gfx_u(284), chh = gfx_u(86), gap = gfx_u(12);
    int cy0 = gfx_y(280);
    for (int i = 0; i < 5; i++) {
        int col = i % 3, row = i / 3;
        int x = gfx_x(CONTENT_X) + col * (cw + gap);
        int y = cy0 + row * (chh + gap);
        int sel = (ed_sel == i);
        int hov = inside(x, y, cw, chh);
        int r = gfx_u(10);
        if (is_focused(A_ED0 + i)) focus_ring(x, y, cw, chh, r);
        panel(x, y, cw, chh, r, sel ? C_CARD2 : (hov ? 0x191F28 : C_CARD),
              sel ? C_ACCENT3 : C_BORDER);
        if (sel)
            fill_round(x + gfx_u(1), y + gfx_u(14), gfx_u(3), chh - gfx_u(28),
                       gfx_u(2), C_ACCENT);
        radio_dot(x + gfx_u(24), y + chh / 2, gfx_u(8), sel, C_ACCENT);
        text(fp(15), x + gfx_u(44), y + gfx_u(35), C_TEXT, ED_TITLE[i]);
        text_clip(fp(10), x + gfx_u(44), y + gfx_u(58), cw - gfx_u(56),
                  C_MUTED, ED_DESC[i]);
        hit_add(x, y, cw, chh, A_ED0 + i, 1);
    }

    /* --- AI assistant */
    text(fp(10), gfx_x(CONTENT_X), gfx_y(492), C_MUTED, "ИИ-АССИСТЕНТ");
    int aw = gfx_u(284), ah = gfx_u(72), agap = gfx_u(12);
    int ay = gfx_y(504);
    for (int i = 0; i < 3; i++) {
        int x = gfx_x(CONTENT_X) + i * (aw + agap);
        int sel = (ai_sel == i);
        int hov = inside(x, ay, aw, ah);
        int r = gfx_u(10);
        if (is_focused(A_AI0 + i)) focus_ring(x, ay, aw, ah, r);
        panel(x, ay, aw, ah, r, sel ? C_CARD2 : (hov ? 0x191F28 : C_CARD),
              sel ? C_ACCENT3 : C_BORDER);
        radio_dot(x + gfx_u(24), ay + ah / 2, gfx_u(8), sel, C_ACCENT);
        text(fp(14), x + gfx_u(44), ay + gfx_u(31), C_TEXT, AI_TITLE[i]);
        text_clip(fp(10), x + gfx_u(44), ay + gfx_u(52), aw - gfx_u(54),
                  C_MUTED, AI_DESC[i]);
        hit_add(x, ay, aw, ah, A_AI0 + i, 1);
    }

    text(fp(10), gfx_x(CONTENT_X), gfx_y(610), C_MUTED,
         "Рабочий стол ставится с носителя. Standard и Stream дополнительно");
    text(fp(10), gfx_x(CONTENT_X), gfx_y(626), C_MUTED,
         "скачивают приложения из Alpine — для них нужен интернет.");

    int by = gfx_y(714), bh = gfx_u(52);
    int bw2 = gfx_u(150), bw1 = gfx_u(190);
    button(W - gfx_x(64) - bw1, by, bw1, bh, "Далее", 1, A_NEXT);
    button(W - gfx_x(64) - bw1 - gfx_u(12) - bw2, by, bw2, bh, "Назад", 3, A_BACK);
}

static void draw_confirm(void)
{
    content_head("ШАГ 3 / ПОДТВЕРЖДЕНИЕ", "Всё готово к установке",
                 "Проверьте параметры — после начала установку нельзя отменить.");

    char sz[32];
    size_text(disks[disk_sel].mb, sz, sizeof(sz));

    int wx = gfx_x(CONTENT_X), wy = gfx_y(178), ww = gfx_u(CONTENT_W), wh = gfx_u(78);
    panel(wx, wy, ww, wh, gfx_u(12), C_ERR_DARK, 0x6E2A30);
    icon_warn(wx + gfx_u(34), wy + wh / 2, gfx_u(26), C_ERR, C_ERR_DARK);
    char line[256];
    snprintf(line, sizeof(line), "Диск %s (%s) будет полностью очищен", disks[disk_sel].dev, sz);
    text(fp(16), wx + gfx_u(64), wy + gfx_u(34), 0xF6C3C3, line);
    text(fp(10), wx + gfx_u(64), wy + gfx_u(56), 0xC98F93,
         "Все разделы и файлы на этом диске будут удалены без возможности восстановления.");

    int px = gfx_x(CONTENT_X), py = gfx_y(270), pw = gfx_u(CONTENT_W), ph = gfx_u(280);
    panel(px, py, pw, ph, gfx_u(12), C_CARD, C_BORDER);

    const char *labels[5] = { "Диск", "Имя компьютера", "Редакция", "ИИ-ассистент", "Загрузчик" };
    char vals[5][160];
    snprintf(vals[0], sizeof(vals[0]), "%s — %s", disks[disk_sel].dev, sz);
    snprintf(vals[1], sizeof(vals[1]), "%s", hostname);
    snprintf(vals[2], sizeof(vals[2]), "%s", ED_TITLE[ed_sel]);
    snprintf(vals[3], sizeof(vals[3]), "%s", AI_TITLE[ai_sel]);
    snprintf(vals[4], sizeof(vals[4]), "BIOS и UEFI");
    for (int i = 0; i < 5; i++) {
        int ry = py + gfx_u(38) + i * gfx_u(50);
        text(fp(11), px + gfx_u(28), ry, C_MUTED, labels[i]);
        text(fp(15), px + gfx_u(210), ry, C_TEXT, vals[i]);
        if (i < 4)
            fill(px + gfx_u(28), ry + gfx_u(18), pw - gfx_u(56), gfx_u(1), 0x1E2530);
    }

    int okc = (conf_host[0] && !strcmp(conf_host, hostname));
    text(fp(10), gfx_x(CONTENT_X), gfx_y(574), C_MUTED,
         okc ? "ИМЯ ПОДТВЕРЖДЕНО" : "ВВЕДИТЕ ИМЯ КОМПЬЮТЕРА ИЛИ ОТМЕТЬТЕ ПОДТВЕРЖДЕНИЕ");
    int fx = gfx_x(CONTENT_X), fy = gfx_y(586), fw = gfx_u(520), fh = gfx_u(46);
    int fhov = inside(fx, fy, fw, fh);
    if (is_focused(A_CONF)) focus_ring(fx, fy, fw, fh, gfx_u(9));
    panel(fx, fy, fw, fh, gfx_u(9), 0x0D1117,
          okc ? C_OK : (fhov ? C_BORDER2 : C_BORDER));
    if (conf_host[0])
        text(fp(16), fx + gfx_u(16), fy + fh / 2 + gfx_u(6), C_TEXT, conf_host);
    else
        text(fp(13), fx + gfx_u(16), fy + fh / 2 + gfx_u(6), C_MUTED,
             "например, muskos");
    if (okc) icon_check(fx + fw - gfx_u(24), fy + fh / 2, gfx_u(16), C_OK);
    hit_add(fx, fy, fw, fh, A_CONF, 1);

    /* Mouse-only confirmation: a broken or missing keyboard must never make
     * the installer unusable. */
    int cy = gfx_y(648), cs = gfx_u(22);
    int chov = inside(gfx_x(CONTENT_X), cy - gfx_u(4), gfx_u(CONTENT_W), gfx_u(30));
    if (is_focused(A_CONFOK)) focus_ring(gfx_x(CONTENT_X) - gfx_u(3), cy - gfx_u(3),
                                         cs + gfx_u(6), cs + gfx_u(6), gfx_u(5));
    panel(gfx_x(CONTENT_X), cy, cs, cs, gfx_u(5),
          conf_check ? C_ACCENT : (chov ? 0x1A2029 : 0x0D1117),
          conf_check ? C_ACCENT : (chov ? C_BORDER2 : C_BORDER));
    if (conf_check)
        icon_check(gfx_x(CONTENT_X) + cs / 2, cy + cs / 2, gfx_u(14), C_ONACC);
    text(fp(12), gfx_x(CONTENT_X) + cs + gfx_u(14), cy + gfx_u(16),
         conf_check ? C_TEXT : C_DIM,
         "Я понимаю, что все данные на выбранном диске будут удалены");
    hit_add(gfx_x(CONTENT_X), cy - gfx_u(6), gfx_u(CONTENT_W), gfx_u(34),
            A_CONFOK, 1);

    int ready = okc || conf_check;
    int by = gfx_y(714), bh = gfx_u(52);
    int bw2 = gfx_u(150), bw1 = gfx_u(210);
    button(W - gfx_x(64) - bw1, by, bw1, bh, "Установить", ready ? 1 : 4, A_GO);
    button(W - gfx_x(64) - bw1 - gfx_u(12) - bw2, by, bw2, bh, "Назад", 3, A_BACK);
}

static void draw_modal(void)
{
    double f = 1.0;
    if (anim_on) {
        f = (double)(now_ms() - modal_t0) / 150.0;
        f = ease_out(f);
    }
    unsigned a = (unsigned)(196.0 * f);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
            blend(x, y, 0x05070A, a);
    nhits = 0;
    nfocus = 0;

    int w = gfx_u(460), h = gfx_u(224);
    int x = (W - w) / 2, y = (H - h) / 2 + (int)((1.0 - f) * gfx_u(8));
    fill_round(x - gfx_u(2), y - gfx_u(2), w + gfx_u(4), h + gfx_u(4),
               gfx_u(16), 0x2A2115);
    panel(x, y, w, h, gfx_u(15), 0x141922, C_BORDER2);
    fill_round(x + gfx_u(1), y + gfx_u(1), w - gfx_u(2), gfx_u(2), gfx_u(1), C_ACCENT3);
    icon_power(x + w / 2, y + gfx_u(52), gfx_u(28), C_WARN);
    text_c(fp(20), x + w / 2, y + gfx_u(104), C_TEXT, "Выключить компьютер?");
    text_c(fp(11), x + w / 2, y + gfx_u(128), C_MUTED,
           "Несохранённые изменения будут потеряны.");

    int bh = gfx_u(44);
    int bw2 = gfx_u(150), bw1 = gfx_u(170);
    int gap = gfx_u(12);
    int bx = x + (w - bw1 - bw2 - gap) / 2;
    button(bx, y + h - bh - gfx_u(22), bw2, bh, "Отмена", 3, A_MODAL_NO);
    button(bx + bw2 + gap, y + h - bh - gfx_u(22), bw1, bh, "Выключить", 2, A_MODAL_YES);
}

/* ===== PART3 ===== */
/* ===== PART3 ===== */

/* --------------------------------------------------------- install state */

static pid_t inst_pid = -1;
static int inst_fd = -1;
static char inst_buf[16384];
static size_t inst_buf_len = 0;
static int inst_stage = 0;
static int inst_done = 0;
static int inst_failed = 0;
static char inst_err[256] = "";
static char log_ring[8][256];
static int log_count = 0;
static time_t inst_start = 0;
static time_t stage_start = 0;
static double pkg_frac = 0.0;
static int apk_runs = 0;

static const char *STAGE_NAME[7] = {
    "Подготовка диска",
    "Загрузочные файлы",
    "Файловая система",
    "Копирование системы",
    "Настройка",
    "Рабочий стол и программы",
    "Завершение"
};
static const int STAGE_W[7] = { 5, 5, 5, 25, 6, 48, 6 };
static const int STAGE_EST[7] = { 4, 4, 6, 20, 8, 240, 6 };

static void do_reboot(void)
{
    sync();
    execl("/sbin/reboot", "reboot", "-f", (char *)NULL);
    reboot(RB_AUTOBOOT);
    _exit(0);
}

static void do_poweroff(void)
{
    sync();
    execl("/sbin/poweroff", "poweroff", "-f", (char *)NULL);
    reboot(RB_POWER_OFF);
    _exit(0);
}

static void add_log(const char *s)
{
    if (!s[0]) return;
    if (log_count < 8) {
        snprintf(log_ring[log_count], sizeof(log_ring[0]), "%s", s);
        log_count++;
    } else {
        memmove(log_ring[0], log_ring[1], sizeof(log_ring[0]) * 7);
        snprintf(log_ring[7], sizeof(log_ring[0]), "%s", s);
    }
}

static void strip_ansi(char *s)
{
    char *d = s;
    char *p = s;
    while (*p) {
        if ((unsigned char)*p == 0x1B) {
            p++;
            if (*p == '[') {
                p++;
                while (*p && (*p < 0x40 || *p > 0x7E)) p++;
                if (*p) p++;
            } else if (*p == ']') {
                p++;
                while (*p && *p != 7) p++;
                if (*p) p++;
            }
            continue;
        }
        if (*p == '\r') { p++; continue; }
        *d++ = *p++;
    }
    *d = 0;
}

static void set_stage(int k)
{
    if (k < 0) k = 0;
    if (k > 6) k = 6;
    inst_stage = k;
    stage_start = time(NULL);
    if (k == 5) { pkg_frac = 0.0; apk_runs = 0; }
}

static void handle_line(char *line)
{
    strip_ansi(line);
    char *b = line;
    while (*b == ' ' || *b == '\t') b++;
    size_t l = strlen(b);
    while (l && (b[l - 1] == ' ' || b[l - 1] == '\t')) b[--l] = 0;
    if (!b[0]) return;
    add_log(b);

    if (strstr(b, "Writing partition table")) set_stage(0);
    else if (strstr(b, "Installing boot files")) set_stage(1);
    else if (strstr(b, "Creating root filesystem")) set_stage(2);
    else if (strstr(b, "Copying system files")) set_stage(3);
    else if (strstr(b, "Configuring")) set_stage(4);
    else if (strstr(b, "Installing the graphical desktop")) set_stage(5);
    else if (strstr(b, "MuskOS is installed")) { inst_done = 1; set_stage(6); }

    if (strstr(b, "error:") || strstr(b, "ERROR:")) {
        inst_failed = 1;
        snprintf(inst_err, sizeof(inst_err), "%s", b);
    }
    if (strncmp(b, "OK: ", 4) == 0 && strstr(b, "packages")) apk_runs++;

    const char *par = strchr(b, '(');
    if (par) {
        int n = 0, m = 0;
        if (sscanf(par, "(%d/%d)", &n, &m) == 2 && m > 0 && n >= 0 && n <= m)
            pkg_frac = (double)n / (double)m;
    }
}

static void pump_install(void)
{
    if (inst_fd < 0) return;
    char tmp[4096];
    for (;;) {
        ssize_t n = read(inst_fd, tmp, sizeof(tmp));
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            close(inst_fd); inst_fd = -1; break;
        }
        if (n == 0) { close(inst_fd); inst_fd = -1; break; }
        for (ssize_t i = 0; i < n; i++) {
            char c = tmp[i];
            if (c == '\n') {
                inst_buf[inst_buf_len] = 0;
                handle_line(inst_buf);
                inst_buf_len = 0;
            } else if (inst_buf_len < sizeof(inst_buf) - 1) {
                inst_buf[inst_buf_len++] = c;
            } else {
                inst_buf[inst_buf_len] = 0;
                handle_line(inst_buf);
                inst_buf_len = 0;
            }
        }
    }
}

static void start_install(void)
{
    if (disk_sel < 0 || disk_sel >= ndisks) return;
    inst_stage = 0; inst_done = 0; inst_failed = 0;
    inst_err[0] = 0; log_count = 0; inst_buf_len = 0;
    pkg_frac = 0.0; apk_runs = 0;
    inst_start = stage_start = time(NULL);

    int p[2];
    if (pipe(p) != 0) return;
    pid_t pid = fork();
    if (pid == 0) {
        close(p[0]);
        dup2(p[1], 1);
        dup2(p[1], 2);
        close(p[1]);
        execl("/usr/sbin/musk-install", "musk-install",
              "--disk", disks[disk_sel].dev,
              "--hostname", hostname,
              "--edition", ED_NAME[ed_sel],
              "--ai", AI_NAME[ai_sel],
              "--timezone", tz_zone,
              "--confirm-hostname", hostname,
              "--yes", (char *)NULL);
        _exit(127);
    }
    close(p[1]);
    if (pid < 0) { close(p[0]); return; }
    fcntl(p[0], F_SETFL, O_NONBLOCK);
    inst_pid = pid;
    inst_fd = p[0];
    go_screen(SCR_PROG);
}

static void tick(void)
{
    if (screen != SCR_PROG) return;
    pump_install();
    if (inst_pid > 0) {
        int st = 0;
        pid_t r = waitpid(inst_pid, &st, WNOHANG);
        if (r == inst_pid) {
            inst_pid = -1;
            pump_install();
            if (WIFEXITED(st) && WEXITSTATUS(st) == 0 && inst_done) {
                go_screen(SCR_DONE);
            } else {
                if (!inst_failed) {
                    if (WIFEXITED(st))
                        snprintf(inst_err, sizeof(inst_err),
                                 "Установщик завершился с кодом %d.", WEXITSTATUS(st));
                    else
                        snprintf(inst_err, sizeof(inst_err),
                                 "Установщик был прерван.");
                }
                go_screen(SCR_ERR);
            }
            dirty = 1;
        }
    }
    dirty = 1;
}

/* ------------------------------------------------------------- progress */

static double stage_fraction(int stage, time_t now)
{
    if (stage >= 6) return 1.0;
    double t = difftime(now, stage_start);
    double est = (double)STAGE_EST[stage];
    double tf = est > 0 ? t / est : 0.5;
    if (tf > 0.90) tf = 0.90;
    if (tf < 0.02) tf = 0.02;
    if (stage == 5) {
        double af = ((double)apk_runs + pkg_frac) / 3.0;
        if (af > 0.97) af = 0.97;
        return af > tf ? af : tf;
    }
    return tf;
}

static double overall_pct(time_t now)
{
    double sum = 0.0, total = 0.0;
    for (int i = 0; i < 7; i++) {
        total += STAGE_W[i];
        if (i < inst_stage) sum += STAGE_W[i];
        else if (i == inst_stage) sum += STAGE_W[i] * stage_fraction(i, now);
    }
    double p = sum * 100.0 / total;
    if (!inst_done && p > 99.0) p = 99.0;
    return p;
}

static void draw_progress(void)
{
    time_t now = time(NULL);

    text(fp(10), gfx_x(CONTENT_X), gfx_y(68), C_ACCENT,
         "УСТАНОВКА / НЕ ВЫКЛЮЧАЙТЕ ПИТАНИЕ");
    text(fp(31), gfx_x(CONTENT_X), gfx_y(112), C_TEXT, "Установка MuskOS");

    char sub[192];
    snprintf(sub, sizeof(sub), "%s / %s / %s",
             disks[disk_sel].dev, ED_TITLE[ed_sel], hostname);
    text(fp(12), gfx_x(CONTENT_X), gfx_y(144), C_DIM, sub);

    double pct = overall_pct(now);
    char pb[16];
    snprintf(pb, sizeof(pb), "%d%%", (int)pct);
    text_r(fp(34), W - gfx_x(64), gfx_y(120), C_ACCENT2, pb);

    int bx = gfx_x(CONTENT_X), by = gfx_y(176), bw = gfx_u(CONTENT_W), bh = gfx_u(12);
    fill_round(bx, by, bw, bh, bh / 2, 0x1A202A);
    int fw = (int)(bw * pct / 100.0);
    if (fw > 2) {
        if (fw < bh) fw = bh;
        fill_round(bx, by, fw, bh, bh / 2, C_ACCENT3);
        fill_round(bx + gfx_u(1), by + gfx_u(1), fw - gfx_u(2), bh - gfx_u(2),
                   (bh - gfx_u(2)) / 2, C_ACCENT);
        /* a soft highlight travelling along the filled part - one cheap
         * rounded rectangle, no per-pixel animation */
        int sx = bx + (int)fmod((double)(now_ms() % 2600) / 2600.0 * (double)(bw + 160), (double)(bw + 160)) - gfx_u(80);
        int sx2 = sx + gfx_u(54);
        if (sx2 > bx && sx < bx + fw) {
            int x0 = sx < bx ? bx : sx;
            int x1 = sx2 > bx + fw ? bx + fw : sx2;
            if (x1 - x0 > gfx_u(4))
                fill_round(x0, by + gfx_u(2), x1 - x0, bh - gfx_u(4),
                           (bh - gfx_u(4)) / 2, C_ACCENT2);
        }
    }

    /* stage list */
    int sy = gfx_y(226), row = gfx_u(32);
    for (int i = 0; i < 7; i++) {
        int y = sy + i * row;
        int cx = gfx_x(CONTENT_X) + gfx_u(9);
        int cy = y + gfx_u(9);
        int done = (i < inst_stage) || (i == 6 && inst_done);
        int active = (i == inst_stage) && !done;
        if (done) {
            fill_round(cx - gfx_u(9), cy - gfx_u(9), gfx_u(18), gfx_u(18), gfx_u(9), C_OK_DARK);
            icon_check(cx, cy, gfx_u(14), C_OK);
        } else if (active) {
            fill_round(cx - gfx_u(10), cy - gfx_u(10), gfx_u(20), gfx_u(20), gfx_u(10), 0x241F13);
            double a = fmod((double)now_ms() / 520.0, 1.0) * 2.0 * M_PI;
            arc((float)cx, (float)cy, (float)gfx_u(7),
                (float)a, (float)(a + M_PI * 1.35),
                (float)gfx_u(2.4), C_ACCENT2);
        } else {
            fill_round(cx - gfx_u(3), cy - gfx_u(3), gfx_u(6), gfx_u(6), gfx_u(3), 0x333D4B);
        }
        text(fp(14), gfx_x(CONTENT_X) + gfx_u(32), cy + gfx_u(5),
             done ? C_DIM : (active ? C_TEXT : C_MUTED), STAGE_NAME[i]);
        if (done)
            text_r(fp(9), W - gfx_x(64), cy + gfx_u(4), 0x5B8F7A, "готово");
        else if (active)
            text_r(fp(9), W - gfx_x(64), cy + gfx_u(4), C_ACCENT, "выполняется");
    }

    /* log tail */
    int lx = gfx_x(CONTENT_X), ly = gfx_y(462), lw = gfx_u(CONTENT_W), lh = gfx_u(188);
    panel(lx, ly, lw, lh, gfx_u(11), 0x090C11, C_BORDER);
    text(fp(9), lx + gfx_u(16), ly + gfx_u(24), C_MUTED, "ЖУРНАЛ УСТАНОВКИ");
    int shown = log_count < 5 ? log_count : 5;
    for (int i = 0; i < shown; i++) {
        const char *line = log_ring[log_count - shown + i];
        text_clip(fp(10), lx + gfx_u(16), ly + gfx_u(50) + i * gfx_u(26),
                  lw - gfx_u(32), 0x8C99AB, line);
    }

    /* elapsed */
    int secs = (int)difftime(now, inst_start);
    char el[80];
    if (secs >= 60) snprintf(el, sizeof(el), "Прошло %d мин %02d с", secs / 60, secs % 60);
    else snprintf(el, sizeof(el), "Прошло %d с", secs);
    hline(gfx_x(CONTENT_X), gfx_y(676), gfx_u(CONTENT_W), 0x1C232D);
    text(fp(10), gfx_x(CONTENT_X), gfx_y(700), C_MUTED, el);
    text_r(fp(10), W - gfx_x(64), gfx_y(700), 0xD3AF6C,
           "Не выключайте компьютер и не извлекайте носитель");
}

/* ------------------------------------------------------------ final pages */

static int is_virtualbox(void)
{
    FILE *f = fopen("/sys/class/dmi/id/product_name", "r");
    if (!f) return 0;
    char buf[128] = "";
    if (!fgets(buf, sizeof(buf), f)) buf[0] = 0;
    fclose(f);
    for (char *p = buf; *p; p++) *p = (char)tolower((unsigned char)*p);
    return strstr(buf, "virtualbox") != NULL;
}

static void draw_done(void)
{
    int cx = gfx_x(CONTENT_X + CONTENT_W / 2), cy = gfx_y(224);
    int r = gfx_u(58);
    fill_round(cx - r - gfx_u(12), cy - r - gfx_u(12),
               (r + gfx_u(12)) * 2, (r + gfx_u(12)) * 2,
               r + gfx_u(12), 0x10211A);
    fill_round(cx - r, cy - r, r * 2, r * 2, r, 0x163A2C);
    fill_round(cx - r + gfx_u(5), cy - r + gfx_u(5), (r - gfx_u(5)) * 2,
               (r - gfx_u(5)) * 2, r - gfx_u(5), 0x0E241B);

    double t = 1.0;
    if (anim_on)
        t = ease_out((double)(now_ms() - done_t0) / 480.0);
    if (t <= 0.0) t = 0.01;
    icon_check(cx, cy, (int)(gfx_u(62) * t), C_OK);

    text_c(fp(36), cx, gfx_y(330), C_TEXT, "MuskOS установлен");
    text_c(fp(14), cx, gfx_y(374), C_DIM,
           "Извлеките установочный носитель и нажмите «Перезагрузить».");
    text_c(fp(11), cx, gfx_y(402), C_MUTED,
           "После перезагрузки система запустится с жёсткого диска.");

    if (is_virtualbox())
        text_c(fp(11), cx, gfx_y(440), C_WARN,
               "VirtualBox: Устройства → Оптические диски → Извлечь диск");

    int bh = gfx_u(54);
    int bw1 = gfx_u(250), bw2 = gfx_u(180), gap = gfx_u(14);
    int x = cx - (bw1 + bw2 + gap) / 2;
    int y = gfx_y(520);
    button(x, y, bw1, bh, "Перезагрузить", 1, A_REBOOT_NOW);
    button(x + bw1 + gap, y, bw2, bh, "Выключить", 3, A_POWEROFF);

    text_c(fp(9), cx, gfx_y(640), C_MUTED, "MUSKOS / RENEW / 0.5.6");
}

static void draw_error(void)
{
    int cx = gfx_x(CONTENT_X + CONTENT_W / 2), cy = gfx_y(190);
    int r = gfx_u(52);
    fill_round(cx - r, cy - r, r * 2, r * 2, r, C_ERR_DARK);
    icon_warn(cx, cy, gfx_u(54), C_ERR, C_ERR_DARK);

    text_c(fp(30), cx, gfx_y(292), C_TEXT, "Установка не завершена");
    text_c(fp(13), cx, gfx_y(326), C_ERR_SOFT,
           inst_err[0] ? inst_err : "Произошла неизвестная ошибка.");

    int lx = gfx_x(CONTENT_X + 40), ly = gfx_y(364);
    int lw = gfx_u(CONTENT_W - 80), lh = gfx_u(148);
    panel(lx, ly, lw, lh, gfx_u(11), 0x090C11, 0x3A2226);
    int shown = log_count < 5 ? log_count : 5;
    for (int i = 0; i < shown; i++)
        text_clip(fp(10), lx + gfx_u(16), ly + gfx_u(28) + i * gfx_u(25),
                  lw - gfx_u(32), 0x9AA5B5, log_ring[log_count - shown + i]);

    text_c(fp(10), cx, gfx_y(542), C_MUTED,
           "Полный журнал: /var/log/musk-install.log");

    int bh = gfx_u(52);
    int bw1 = gfx_u(240), bw2 = gfx_u(180), gap = gfx_u(14);
    int x = cx - (bw1 + bw2 + gap) / 2;
    int y = gfx_y(590);
    button(x, y, bw1, bh, "Перезагрузить", 3, A_REBOOT_NOW);
    button(x + bw1 + gap, y, bw2, bh, "Выключить", 2, A_POWEROFF);
}

/* --------------------------------------------------------------- actions */

static void cycle_focus(int dir)
{
    if (nfocus == 0) return;
    int idx = -1;
    for (int i = 0; i < nfocus; i++)
        if (focus_ids[i] == focus_id) { idx = i; break; }
    if (idx < 0) idx = dir > 0 ? -1 : 0;
    idx = (idx + dir + nfocus) % nfocus;
    focus_id = focus_ids[idx];
    dirty = 1;
}

static void click_at(int x, int y)
{
    FILE *lf = fopen("/dev/ttyS0", "a");
    if (lf) fprintf(lf, "CLICK %d,%d nhits=%d screen=%d\n", x, y, nhits, screen);
    for (int i = nhits - 1; i >= 0; i--) {
        Hit *h = &hits[i];
        if (x >= h->x && x < h->x + h->w && y >= h->y && y < h->y + h->h) {
            if (lf) fprintf(lf, "HIT id=%d rect=%d,%d %dx%d\n", h->id, h->x, h->y, h->w, h->h);
            if (h->key) focus_id = h->id;
            if (lf) fclose(lf);
            do_action(h->id);
            return;
        }
    }
    if (lf) { fprintf(lf, "MISS\n"); fclose(lf); }
}

static int key_char(int code, int shift)
{
    static const struct { int code; char ch; } map[] = {
        {KEY_Q,'q'},{KEY_W,'w'},{KEY_E,'e'},{KEY_R,'r'},{KEY_T,'t'},
        {KEY_Y,'y'},{KEY_U,'u'},{KEY_I,'i'},{KEY_O,'o'},{KEY_P,'p'},
        {KEY_A,'a'},{KEY_S,'s'},{KEY_D,'d'},{KEY_F,'f'},{KEY_G,'g'},
        {KEY_H,'h'},{KEY_J,'j'},{KEY_K,'k'},{KEY_L,'l'},
        {KEY_Z,'z'},{KEY_X,'x'},{KEY_C,'c'},{KEY_V,'v'},{KEY_B,'b'},
        {KEY_N,'n'},{KEY_M,'m'},
        {KEY_1,'1'},{KEY_2,'2'},{KEY_3,'3'},{KEY_4,'4'},{KEY_5,'5'},
        {KEY_6,'6'},{KEY_7,'7'},{KEY_8,'8'},{KEY_9,'9'},{KEY_0,'0'},
        {KEY_MINUS,'-'},{KEY_SPACE,' '},
    };
    unsigned i;
    for (i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
        if (map[i].code == code)
            return shift ? toupper((unsigned char)map[i].ch) : map[i].ch;
    }
    if (code >= KEY_KP1 && code <= KEY_KP9) return '1' + (code - KEY_KP1);
    if (code == KEY_KP0) return '0';
    return 0;
}

static void do_action(int id)
{
    if (modal) {
        if (id == A_MODAL_YES) do_poweroff();
        else if (id == A_MODAL_NO) { modal = 0; dirty = 1; }
        return;
    }
    if (id >= A_DISK0 && id < A_DISK0 + MAX_DISKS) {
        disk_sel = id - A_DISK0;
        if (disk_sel >= ndisks) disk_sel = ndisks - 1;
        dirty = 1;
        return;
    }
    if (id >= A_ED0 && id < A_ED0 + 5) { ed_sel = id - A_ED0; dirty = 1; return; }
    if (id >= A_AI0 && id < A_AI0 + 3) { ai_sel = id - A_AI0; dirty = 1; return; }

    switch (id) {
    case A_CONF:
        focus_id = A_CONF;
        dirty = 1;
        break;
    case A_TZ:
        focus_id = A_TZ;
        dirty = 1;
        break;
    case A_CONFOK:
        conf_check = !conf_check;
        focus_id = A_CONFOK;
        dirty = 1;
        break;
    case A_POWEROFF:
        modal = 1;
        modal_t0 = now_ms();
        focus_id = A_MODAL_NO;   /* safe default: Enter cancels */
        dirty = 1;
        break;
    case A_REFRESH:
        scan_disks();
        focus_id = disk_sel >= 0 ? A_DISK0 + disk_sel : A_REFRESH;
        dirty = 1;
        break;
    case A_BACK:
        if (screen == SCR_OPT) {
            go_screen(SCR_DISK);
            focus_id = disk_sel >= 0 ? A_DISK0 + disk_sel : A_REFRESH;
        } else if (screen == SCR_CONF) {
            go_screen(SCR_OPT);
            focus_id = A_HOST;
        }
        dirty = 1;
        break;
    case A_NEXT:
        if (screen == SCR_DISK && disk_sel >= 0) {
            go_screen(SCR_OPT);
            focus_id = A_HOST;
        } else if (screen == SCR_OPT && hostname[0]) {
            conf_host[0] = 0;
            conf_check = 0;
            go_screen(SCR_CONF);
            focus_id = A_CONFOK;
        }
        break;
    case A_GO:
        if (screen == SCR_CONF && (conf_check ||
            (conf_host[0] && !strcmp(conf_host, hostname))))
            start_install();
        break;
    case A_REBOOT_NOW:
        do_reboot();
        break;
    }
}

static void on_key(int code, int value)
{
    static int shift = 0;
    if (code == KEY_LEFTSHIFT || code == KEY_RIGHTSHIFT) {
        shift = (value != 0);
        return;
    }
    if (value == 0) return;

    if (code == KEY_F2) {
        int on = !input_get_invert_y();
        input_set_invert_y(on);
        save_invert_y(on);
        set_toast(on ? "Инверсия мыши: включена" : "Инверсия мыши: выключена");
        return;
    }

    if (modal) {
        if (code == KEY_ESC) { modal = 0; dirty = 1; }
        else if (code == KEY_TAB) cycle_focus(shift ? -1 : 1);
        else if (code == KEY_ENTER || code == KEY_KPENTER)
            do_action(focus_id == A_MODAL_YES ? A_MODAL_YES : A_MODAL_NO);
        return;
    }

    if (code == KEY_TAB) { cycle_focus(shift ? -1 : 1); return; }
    if (code == KEY_UP || code == KEY_LEFT) { cycle_focus(-1); return; }
    if (code == KEY_DOWN || code == KEY_RIGHT) { cycle_focus(1); return; }

    if (code == KEY_ESC) {
        if (screen == SCR_DISK || screen == SCR_OPT || screen == SCR_CONF)
            do_action(A_BACK);
        return;
    }
    if (code == KEY_ENTER || code == KEY_KPENTER) {
        if (focus_id == A_HOST) do_action(A_NEXT);
        else if (focus_id == A_CONF) {
            if (conf_check || (conf_host[0] && !strcmp(conf_host, hostname)))
                do_action(A_GO);
        } else if (focus_id != A_NONE) do_action(focus_id);
        return;
    }
    if (screen == SCR_CONF) {
        if (code == KEY_BACKSPACE) {
            size_t l = strlen(conf_host);
            if (l) { conf_host[l - 1] = 0; dirty = 1; }
            return;
        }
        int cc = key_char(code, shift);
        if (cc) {
            size_t l = strlen(conf_host);
            if (l < 30 && (isalnum((unsigned char)cc) || cc == '-')) {
                conf_host[l] = (char)cc;
                conf_host[l + 1] = 0;
                dirty = 1;
            }
        }
        return;
    }
    if (screen == SCR_OPT && focus_id == A_HOST) {
        if (code == KEY_BACKSPACE) {
            size_t l = strlen(hostname);
            if (l) { hostname[l - 1] = 0; dirty = 1; }
            return;
        }
        int c = key_char(code, shift);
        if (c) {
            size_t l = strlen(hostname);
            if (l < 30 && (isalnum((unsigned char)c) || c == '-')) {
                hostname[l] = (char)c;
                hostname[l + 1] = 0;
                dirty = 1;
            }
        }
        return;
    }
    if (screen == SCR_OPT && focus_id == A_TZ) {
        if (code == KEY_BACKSPACE) {
            size_t l = strlen(tz_zone);
            if (l) { tz_zone[l - 1] = 0; dirty = 1; }
            return;
        }
        int c = key_char(code, shift);
        if (c) {
            size_t l = strlen(tz_zone);
            if (l < 60 && (isalnum((unsigned char)c) || c == '/' || c == '_' ||
                           c == '-' || c == '+')) {
                tz_zone[l] = (char)c;
                tz_zone[l + 1] = 0;
                dirty = 1;
            }
        }
        return;
    }
}

static void on_mouse(int x, int y, int left)
{
    int moved = (x != mx || y != my);
    mx = x; my = y;
    if (left && !mleft) {
        FILE *lf = fopen("/dev/ttyS0", "a");
        if (lf) { fprintf(lf, "PRESS %d,%d\n", x, y); fclose(lf); }
        mleft = 1; click_at(x, y); dirty = 1;
    } else if (!left && mleft) { mleft = 0; dirty = 1; }
    if (moved) dirty = 1;
}

/* ------------------------------------------------------------ disk scan */

static int dev_mounted(const char *dev)
{
    FILE *f = fopen("/proc/mounts", "r");
    if (!f) return 0;
    char line[512];
    size_t dl = strlen(dev);
    int found = 0;
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, dev, dl) == 0) {
            char c = line[dl];
            if (c == ' ' || c == '\t' || c == 'p' ||
                (c >= '0' && c <= '9')) { found = 1; break; }
        }
    }
    fclose(f);
    return found;
}

static void read_file_trim(const char *path, char *out, size_t n)
{
    out[0] = 0;
    FILE *f = fopen(path, "r");
    if (!f) return;
    if (!fgets(out, (int)n, f)) out[0] = 0;
    fclose(f);
    size_t l = strlen(out);
    while (l && (out[l - 1] == '\n' || out[l - 1] == '\r' ||
                 out[l - 1] == ' ' || out[l - 1] == '\t')) out[--l] = 0;
}

static void scan_disks(void)
{
    ndisks = 0;
    disk_sel = -1;
    char mediab[64] = "", rootb[64] = "";
    read_file_trim("/run/muskos/media-base", mediab, sizeof mediab);
    read_file_trim("/run/muskos/root-base", rootb, sizeof rootb);
    DIR *d = opendir("/sys/block");
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL && ndisks < MAX_DISKS) {
        const char *n = e->d_name;
        if (n[0] == '.') continue;
        if (!strncmp(n, "loop", 4) || !strncmp(n, "ram", 3) ||
            !strncmp(n, "zram", 4) || !strncmp(n, "sr", 2) ||
            !strncmp(n, "scd", 3) || !strncmp(n, "fd", 2) ||
            !strncmp(n, "nbd", 3) || !strncmp(n, "dm-", 3) ||
            !strncmp(n, "md", 2) || !strncmp(n, "mtdblock", 8))
            continue;

        char path[256], buf[64];
        snprintf(path, sizeof(path), "/sys/block/%s/size", n);
        read_file_trim(path, buf, sizeof(buf));
        long long sectors = atoll(buf);
        long long mb = sectors / 2048;
        if (mb < 1024) continue;

        char dev[40];
        snprintf(dev, sizeof(dev), "/dev/%s", n);
        struct stat st;
        if (stat(dev, &st) != 0 || !S_ISBLK(st.st_mode)) continue;
        if (dev_mounted(dev)) continue;
        if (mediab[0] && !strcmp(dev, mediab)) continue;
        if (rootb[0] && !strcmp(dev, rootb)) continue;

        Disk *dk = &disks[ndisks];
        memset(dk, 0, sizeof(*dk));
        snprintf(dk->dev, sizeof(dk->dev), "%s", dev);
        snprintf(dk->name, sizeof(dk->name), "%s", n);
        dk->mb = mb;

        snprintf(path, sizeof(path), "/sys/block/%s/device/model", n);
        read_file_trim(path, dk->model, sizeof(dk->model));
        if (!dk->model[0]) snprintf(dk->model, sizeof(dk->model), "жёсткий диск");

        snprintf(path, sizeof(path), "/sys/block/%s/queue/rotational", n);
        read_file_trim(path, buf, sizeof(buf));
        dk->ssd = (buf[0] == '0');
        ndisks++;
    }
    closedir(d);
    if (ndisks > 0) disk_sel = 0;
}

/* ------------------------------------------------------------------ draw */

static void set_toast(const char *msg)
{
    snprintf(toast, sizeof(toast), "%s", msg);
    toast_t0 = now_ms();
    dirty = 1;
}

static void draw_toast(void)
{
    if (!toast[0]) return;
    long long age = now_ms() - toast_t0;
    if (age >= 3200) { toast[0] = 0; return; }
    int font = fp(11);
    int tw = text_w(font, toast);
    int w = tw + gfx_u(40), h = gfx_u(42);
    int x = W - w - gfx_u(28), y = gfx_u(24);
    unsigned a = 255;
    if (age > 2700) a = (unsigned)(255.0 * (3200.0 - (double)age) / 500.0);
    gfx_set_alpha((float)a / 255.0f);
    panel(x, y, w, h, gfx_u(10), C_CARD3, C_BORDER2);
    text(font, x + gfx_u(20), y + h / 2 + gfx_u(5), C_TEXT, toast);
    gfx_set_alpha(1.0f);
}

static void save_invert_y(int on)
{
    FILE *f = fopen("/etc/muskos/input.conf", "w");
    if (!f) return;
    fprintf(f, "# MuskOS live input settings\nINVERT_Y=%d\n", on ? 1 : 0);
    fclose(f);
}

static void draw(void)
{
    nhits = 0;
    nfocus = 0;
    clear_bg();

    gfx_set_alpha(1.0f);
    rail(rail_step_for(screen), rail_power_for(screen));

    gfx_set_alpha(1.0f);
    switch (screen) {
    case SCR_DISK:   draw_disk(); break;
    case SCR_OPT:    draw_options(); break;
    case SCR_CONF:   draw_confirm(); break;
    case SCR_PROG:   draw_progress(); break;
    case SCR_DONE:   draw_done(); break;
    case SCR_ERR:    draw_error(); break;
    }
    gfx_set_alpha(1.0f);

    if (modal) {
        draw_modal();
    } else if (nfocus > 0) {
        int found = 0;
        for (int i = 0; i < nfocus; i++)
            if (focus_ids[i] == focus_id) { found = 1; break; }
        if (!found) { focus_id = focus_ids[0]; dirty = 1; }
    }

    draw_cursor(mx, my);
    draw_toast();
    present();
}

/* ANIMATIONS=0 in theme.conf (or MUSKOS_ANIM=0 in the environment) turns
 * every transition off - useful on very old machines or for screenshots. */
static void load_anim_setting(void)
{
    const char *env = getenv("MUSKOS_ANIM");
    if (env && env[0] == '0') anim_on = 0;
    FILE *f = fopen("/etc/muskos/theme.conf", "r");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (!strncmp(p, "ANIMATIONS=", 11)) {
            if (p[11] == '0') anim_on = 0;
        }
    }
    fclose(f);
}

static void on_signal(int sig)
{
    (void)sig;
    running = 0;
}

int main(int argc, char **argv)
{
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--help")) {
            printf("musk-live\n");
            return 0;
        }
    }

    if (gfx_init() != 0) {
        fprintf(stderr, "musk-live: no usable framebuffer\n");
        return 1;
    }
    if (font_load("/usr/share/muskos/musk-font.bin") != 0) {
        gfx_close();
        return 1;
    }
    W = gfx_w();
    H = gfx_h();
    S = gfx_scale();
    mx = W / 2;
    my = H / 2;

    signal(SIGTERM, on_signal);
    signal(SIGINT, on_signal);

    input_init(W, H);
    input_set_callbacks(on_key, on_mouse);
    load_anim_setting();

    scan_disks();
    screen = SCR_DISK;
    focus_id = disk_sel >= 0 ? A_DISK0 + disk_sel : A_REFRESH;
    dirty = 1;

    while (running) {
        if (dirty) { draw(); dirty = 0; }
        int wait = 120;
        if (screen == SCR_PROG) wait = 80;
        else if (anim_active()) wait = 24;
        input_poll(wait);
        tick();
    }

    input_shutdown();
    gfx_close();
    return 0;
}
