/* musk-input.c - evdev keyboard/mouse (with /dev/input/mice fallback). */
#define _GNU_SOURCE
#include "musk-input.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <poll.h>
#include <sys/ioctl.h>

#include <linux/input.h>

#define MAX_DEV 24

enum { DEV_KBD = 1, DEV_MOUSE_REL, DEV_MOUSE_ABS };

typedef struct {
    int fd;
    int kind;
    int minx, maxx, miny, maxy;
} Dev;

static Dev devs[MAX_DEV];
static int ndevs = 0;
static int legacy_fd = -1;         /* /dev/input/mice */
static int legacy_buf[8];
static int legacy_n = 0;

static int sw = 0, sh = 0;
static int mx = 0, my = 0, left = 0;
static int have_mouse = 0;
static int have_kbd = 0;
static int invert_y = 0;

static musk_key_cb key_cb = NULL;
static musk_mouse_cb mouse_cb = NULL;

void input_set_invert_y(int on) { invert_y = on ? 1 : 0; }
int input_get_invert_y(void) { return invert_y; }

static void load_invert_y(void)
{
    const char *env = getenv("MUSK_INVERT_Y");
    if (env) invert_y = (env[0] == '1');
    FILE *f = fopen("/etc/muskos/input.conf", "r");
    if (!f) return;
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (!strncmp(p, "INVERT_Y=", 9))
            invert_y = (p[9] == '1');
    }
    fclose(f);
}

#define TESTBIT(arr, bit) \
    (((arr)[(bit) / (8 * sizeof(unsigned long))] >> \
      ((bit) % (8 * sizeof(unsigned long)))) & 1)

void input_set_callbacks(musk_key_cb k, musk_mouse_cb m)
{
    key_cb = k;
    mouse_cb = m;
}

static void mouse_notify(void)
{
    if (mouse_cb) mouse_cb(mx, my, left);
}

static void clamp_cursor(void)
{
    if (mx < 0) mx = 0;
    if (my < 0) my = 0;
    if (mx > sw - 1) mx = sw - 1;
    if (my > sh - 1) my = sh - 1;
}

static int open_evdev(const char *path)
{
    int fd = open(path, O_RDONLY | O_NONBLOCK);
    if (fd < 0) return -1;

    unsigned long evb[4] = { 0 };
    if (ioctl(fd, EVIOCGBIT(0, sizeof(evb)), evb) < 0) { close(fd); return -1; }

    int kind = 0;
    if (TESTBIT(evb, EV_KEY) && TESTBIT(evb, EV_REL)) {
        unsigned long relb[2] = { 0 };
        if (ioctl(fd, EVIOCGBIT(EV_REL, sizeof(relb)), relb) >= 0 &&
            TESTBIT(relb, REL_X))
            kind = DEV_MOUSE_REL;
    }
    if (!kind && TESTBIT(evb, EV_KEY) && TESTBIT(evb, EV_ABS)) {
        unsigned long absb[2] = { 0 };
        if (ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(absb)), absb) >= 0 &&
            TESTBIT(absb, ABS_X))
            kind = DEV_MOUSE_ABS;
    }
    if (!kind && TESTBIT(evb, EV_KEY)) {
        unsigned long keyb[KEY_MAX / (8 * sizeof(unsigned long)) + 1];
        memset(keyb, 0, sizeof(keyb));
        if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keyb)), keyb) >= 0 &&
            TESTBIT(keyb, KEY_A))
            kind = DEV_KBD;
    }
    if (!kind) { close(fd); return -1; }

    Dev *d = &devs[ndevs++];
    d->fd = fd;
    d->kind = kind;
    d->minx = d->miny = 0;
    d->maxx = d->maxy = 0;
    if (kind == DEV_MOUSE_ABS) {
        struct input_absinfo ai;
        if (ioctl(fd, EVIOCGABS(ABS_X), &ai) >= 0) { d->minx = ai.minimum; d->maxx = ai.maximum; }
        if (ioctl(fd, EVIOCGABS(ABS_Y), &ai) >= 0) { d->miny = ai.minimum; d->maxy = ai.maximum; }
        if (d->maxx <= d->minx) { d->minx = 0; d->maxx = 32767; }
        if (d->maxy <= d->miny) { d->miny = 0; d->maxy = 32767; }
    }
    if (kind == DEV_MOUSE_REL || kind == DEV_MOUSE_ABS) have_mouse = 1;
    if (kind == DEV_KBD) have_kbd = 1;
    return 0;
}

int input_init(int screen_w, int screen_h)
{
    sw = screen_w;
    sh = screen_h;
    mx = sw / 2;
    my = sh / 2;
    left = 0;
    load_invert_y();

    /* The live image starts the welcome screen as early as possible; the
     * input devices may still be appearing.  Retry for a few seconds. */
    for (int attempt = 0; attempt < 20; attempt++) {
        for (int i = 0; i < ndevs; i++)
            if (devs[i].fd >= 0) { close(devs[i].fd); devs[i].fd = -1; }
        ndevs = 0;
        have_mouse = 0;
        have_kbd = 0;
        if (legacy_fd >= 0) { close(legacy_fd); legacy_fd = -1; }
        legacy_n = 0;

        for (int i = 0; i < 64 && ndevs < MAX_DEV; i++) {
            char path[64];
            snprintf(path, sizeof(path), "/dev/input/event%d", i);
            if (open_evdev(path) != 0) {
                if (i > 3) break;   /* no more devices after a few empty slots */
            }
        }
        if (!have_mouse)
            legacy_fd = open("/dev/input/mice", O_RDONLY | O_NONBLOCK);
        if (have_kbd && (have_mouse || legacy_fd >= 0)) break;
        if (have_kbd && attempt >= 4) break;
        usleep(150000);
    }
    return ndevs > 0 || legacy_fd >= 0 ? 0 : -1;
}

void input_shutdown(void)
{
    for (int i = 0; i < ndevs; i++) {
        if (devs[i].fd >= 0) close(devs[i].fd);
        devs[i].fd = -1;
    }
    ndevs = 0;
    if (legacy_fd >= 0) close(legacy_fd);
    legacy_fd = -1;
    legacy_n = 0;
}

static void handle_key(int code, int value)
{
    if (key_cb) key_cb(code, value);
}

static void handle_evdev(Dev *d)
{
    struct input_event ev;
    while (read(d->fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
        if (ev.type == EV_KEY) {
            if (d->kind == DEV_KBD) {
                handle_key(ev.code, ev.value);
            } else if (ev.code == BTN_LEFT || ev.code == BTN_TOUCH) {
                left = ev.value ? 1 : 0;
                mouse_notify();
            }
        } else if (d->kind == DEV_MOUSE_REL) {
            if (ev.type == EV_REL) {
                if (ev.code == REL_X) { mx += (int)(ev.value * 1.7); clamp_cursor(); mouse_notify(); }
                else if (ev.code == REL_Y) {
                    int dy = (int)(ev.value * 1.7);
                    my += invert_y ? -dy : dy;
                    clamp_cursor(); mouse_notify();
                }
            }
        } else if (d->kind == DEV_MOUSE_ABS && ev.type == EV_ABS) {
            if (ev.code == ABS_X && d->maxx > d->minx) {
                mx = (int)((long)(ev.value - d->minx) * (sw - 1) / (d->maxx - d->minx));
                clamp_cursor(); mouse_notify();
            } else if (ev.code == ABS_Y && d->maxy > d->miny) {
                my = (int)((long)(ev.value - d->miny) * (sh - 1) / (d->maxy - d->miny));
                if (invert_y) my = (sh - 1) - my;
                clamp_cursor(); mouse_notify();
            }
        }
    }
}

static void handle_legacy(void)
{
    unsigned char buf[64];
    ssize_t n = read(legacy_fd, buf, sizeof(buf));
    if (n <= 0) return;
    for (ssize_t i = 0; i < n; i++) {
        legacy_buf[legacy_n++] = buf[i];
        if (legacy_n == 3) {
            legacy_n = 0;
            int b = legacy_buf[0];
            int dx = (signed char)legacy_buf[1];
            /* PS/2 mice report Y with positive = up, while evdev (and the
             * screen) use positive = down.  Normalise before applying. */
            int dy = -(signed char)legacy_buf[2];
            if (dx || dy) {
                mx += (int)(dx * 1.7);
                my += (int)((invert_y ? -dy : dy) * 1.7);
                clamp_cursor();
            }
            int nl = (b & 1) ? 1 : 0;
            if (nl != left) left = nl;
            mouse_notify();
        }
    }
}

int input_poll(int timeout_ms)
{
    struct pollfd pfd[MAX_DEV + 1];
    int map[MAX_DEV + 1];
    int n = 0;
    for (int i = 0; i < ndevs; i++) {
        if (devs[i].fd < 0) continue;
        pfd[n].fd = devs[i].fd;
        pfd[n].events = POLLIN;
        map[n] = i;
        n++;
    }
    if (legacy_fd >= 0) {
        pfd[n].fd = legacy_fd;
        pfd[n].events = POLLIN;
        map[n] = -1;
        n++;
    }
    if (n == 0) {
        if (timeout_ms > 0) usleep((useconds_t)timeout_ms * 1000);
        return 0;
    }
    int r = poll(pfd, (nfds_t)n, timeout_ms);
    if (r <= 0) return 0;
    for (int i = 0; i < n; i++) {
        if (!(pfd[i].revents & POLLIN)) continue;
        if (map[i] < 0) handle_legacy();
        else handle_evdev(&devs[map[i]]);
    }
    return 1;
}
