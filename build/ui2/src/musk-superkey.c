/* musk-superkey - open the start menu on a bare Super (Windows) key tap.
 *
 * XInput2 raw key events are delivered to every client without grabbing the
 * keyboard, so normal combinations (Super+E, Super+Return, ...) keep working:
 * a tap only counts when no other key was pressed between Super and its
 * release.  Runs inside the X session (started by musk-session).
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <signal.h>
#include <time.h>

#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <X11/extensions/XInput2.h>

static void launch_menu(void)
{
    pid_t p = fork();
    if (p == 0) {
        setsid();
        execl("/usr/bin/musk-menu", "musk-menu", (char *)NULL);
        _exit(127);
    }
}

int main(void)
{
    Display *dpy;
    Window root;
    int xi_opcode = 0, ev = 0, err = 0, major = 2, minor = 2;
    unsigned char bits[XIMaskLen(XI_LASTEVENT)];
    XIEventMask mask;
    KeyCode sl, sr;
    int super_down = 0, combo = 0;
    struct timespec ts;
    long long press_ms = 0;

    signal(SIGCHLD, SIG_IGN);
    dpy = XOpenDisplay(NULL);
    if (!dpy)
        return 1;
    if (!XQueryExtension(dpy, "XInputExtension", &xi_opcode, &ev, &err))
        return 1;
    if (XIQueryVersion(dpy, &major, &minor) != Success)
        return 1;

    memset(bits, 0, sizeof bits);
    XISetMask(bits, XI_RawKeyPress);
    XISetMask(bits, XI_RawKeyRelease);
    mask.deviceid = XIAllMasterDevices;
    mask.mask_len = sizeof bits;
    mask.mask = bits;
    root = DefaultRootWindow(dpy);
    XISelectEvents(dpy, root, &mask, 1);
    XFlush(dpy);

    sl = XKeysymToKeycode(dpy, XK_Super_L);
    sr = XKeysymToKeycode(dpy, XK_Super_R);

    for (;;) {
        XEvent e;
        int kc;

        XNextEvent(dpy, &e);
        if (e.xcookie.type != GenericEvent || e.xcookie.extension != xi_opcode)
            continue;
        if (!XGetEventData(dpy, &e.xcookie))
            continue;
        kc = (int)((XIRawEvent *)e.xcookie.data)->detail;
        if (e.xcookie.evtype == XI_RawKeyPress) {
            if (kc == (int)sl || kc == (int)sr) {
                if (!super_down) {
                    clock_gettime(CLOCK_MONOTONIC, &ts);
                    press_ms = (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
                    super_down = 1;
                    combo = 0;
                }
            } else if (super_down) {
                combo = 1;
            }
        } else if (e.xcookie.evtype == XI_RawKeyRelease) {
            if (kc == (int)sl || kc == (int)sr) {
                long long now_ms = 0;
                clock_gettime(CLOCK_MONOTONIC, &ts);
                now_ms = (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
                if (super_down && !combo && now_ms - press_ms <= 1000)
                    launch_menu();
                super_down = 0;
                combo = 0;
            }
        }
        XFreeEventData(dpy, &e.xcookie);
    }
    return 0;
}
