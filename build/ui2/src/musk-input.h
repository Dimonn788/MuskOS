/* musk-input.h - keyboard/mouse input for the MuskOS live installer. */
#ifndef MUSK_INPUT_H
#define MUSK_INPUT_H

typedef void (*musk_key_cb)(int code, int value);   /* value: 0 up, 1 down, 2 repeat */
typedef void (*musk_mouse_cb)(int x, int y, int left);

int  input_init(int screen_w, int screen_h);
void input_shutdown(void);
void input_set_callbacks(musk_key_cb key, musk_mouse_cb mouse);
int  input_poll(int timeout_ms);   /* 1 = events processed, 0 = timeout */

/* Some panels/touchpads report the Y axis upside down.  The flag is loaded
 * from /etc/muskos/input.conf (INVERT_Y=1) or $MUSK_INVERT_Y and can be
 * toggled at run time (F2 in the installer). */
void input_set_invert_y(int on);
int  input_get_invert_y(void);

#endif
