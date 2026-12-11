/* musk-mixer.h - the sound mixer widget used by the Settings window.
 *
 * This is the same logic as the standalone musk-sound program, packaged as a
 * page so that "Настройки -> Звук" works without starting a second window.
 * All symbols are prefixed with mx_ so they cannot clash with musk-settings.
 */
#ifndef MUSK_MIXER_H
#define MUSK_MIXER_H

#include <gtk/gtk.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MX_ASOUND_CONF "/etc/asound.conf"
#define MX_ALSA_STATE  "/var/lib/alsa/asound.state"
#define MX_TEST_WAV    "/usr/share/muskos/sounds/test.wav"

typedef struct {
    int card;
    int device;
    char label[192];
} MxDev;

static struct {
    GtkWidget *combo;
    GtkWidget *scale;
    GtkWidget *vol_label;
    GtkWidget *mute;
    GtkWidget *status;
    MxDev devs[64];
    int ndev;
    int card;
    int device;
    gboolean have_selection;
    char ctl[64];
    gboolean updating;
    guint store_id;
} mx;

static gchar *mx_capture(const gchar *cmd)
{
    gchar *out = NULL;
    GError *err = NULL;
    if (!g_spawn_command_line_sync(cmd, &out, NULL, NULL, &err)) {
        g_clear_error(&err);
        g_free(out);
        return NULL;
    }
    return out;
}

static void mx_run(const gchar *cmd)
{
    GError *err = NULL;
    if (!g_spawn_command_line_sync(cmd, NULL, NULL, NULL, &err))
        g_clear_error(&err);
}

static void mx_add_dev(int card, int device, const char *cname, const char *dname)
{
    if (mx.ndev >= (int)G_N_ELEMENTS(mx.devs))
        return;
    mx.devs[mx.ndev].card = card;
    mx.devs[mx.ndev].device = device;
    if (dname && *dname)
        g_snprintf(mx.devs[mx.ndev].label, sizeof mx.devs[mx.ndev].label,
                   "%s — %s", cname && *cname ? cname : "Звуковая карта", dname);
    else
        g_snprintf(mx.devs[mx.ndev].label, sizeof mx.devs[mx.ndev].label, "%s",
                   cname && *cname ? cname : "Звуковая карта");
    mx.ndev++;
}

static void mx_scan_devices(void)
{
    gchar *out;
    gchar **lines;
    int i;

    mx.ndev = 0;
    out = mx_capture("aplay -l");
    if (out) {
        lines = g_strsplit(out, "\n", -1);
        for (i = 0; lines[i]; i++) {
            const char *line = lines[i];
            const char *devpos;
            char cname[128] = "";
            char dname[128] = "";
            char *b, *e;
            int card, device;

            if (!g_str_has_prefix(line, "card "))
                continue;
            card = atoi(line + 5);
            devpos = strstr(line, ", device ");
            if (!devpos)
                continue;
            device = atoi(devpos + 9);
            b = strchr(line, '[');
            e = b ? strchr(b, ']') : NULL;
            if (b && e) {
                size_t n = (size_t)(e - b - 1);
                if (n >= sizeof cname)
                    n = sizeof cname - 1;
                memcpy(cname, b + 1, n);
                cname[n] = 0;
            }
            b = strchr(devpos, '[');
            e = b ? strchr(b, ']') : NULL;
            if (b && e) {
                size_t n = (size_t)(e - b - 1);
                if (n >= sizeof dname)
                    n = sizeof dname - 1;
                memcpy(dname, b + 1, n);
                dname[n] = 0;
            }
            mx_add_dev(card, device, cname, dname);
        }
        g_strfreev(lines);
        g_free(out);
    }
    if (mx.ndev == 0) {
        gchar *txt = NULL;
        if (g_file_get_contents("/proc/asound/cards", &txt, NULL, NULL)) {
            lines = g_strsplit(txt, "\n", -1);
            for (i = 0; lines[i]; i++) {
                const char *l = lines[i];
                char name[128] = "";
                char *b, *e;
                int card;
                while (*l == ' ' || *l == '\t')
                    l++;
                if (!g_ascii_isdigit(*l))
                    continue;
                card = atoi(l);
                b = strchr(l, ']');
                if (b) {
                    b++;
                    while (*b == ':' || *b == ' ')
                        b++;
                    e = strchr(b, '\n');
                    g_snprintf(name, sizeof name, "%.*s",
                               e ? (int)(e - b) : (int)strlen(b), b);
                }
                mx_add_dev(card, 0, name, NULL);
            }
            g_strfreev(lines);
            g_free(txt);
        }
    }
}

static void mx_populate(void)
{
    GtkComboBoxText *cb = GTK_COMBO_BOX_TEXT(mx.combo);
    int i, active = 0;

    mx.updating = TRUE;
    gtk_combo_box_text_remove_all(cb);
    if (mx.ndev == 0) {
        gtk_combo_box_text_append_text(cb, "Звуковые устройства не найдены");
        gtk_combo_box_set_active(GTK_COMBO_BOX(mx.combo), 0);
        gtk_widget_set_sensitive(mx.combo, FALSE);
        mx.updating = FALSE;
        return;
    }
    gtk_widget_set_sensitive(mx.combo, TRUE);
    gtk_combo_box_text_append_text(cb, "Системное устройство (по умолчанию)");
    for (i = 0; i < mx.ndev; i++) {
        gtk_combo_box_text_append_text(cb, mx.devs[i].label);
        if (mx.have_selection && mx.devs[i].card == mx.card &&
            mx.devs[i].device == mx.device)
            active = i + 1;
    }
    gtk_combo_box_set_active(GTK_COMBO_BOX(mx.combo), active);
    mx.updating = FALSE;
}

static void mx_read_selection(void)
{
    gchar *txt = NULL;
    gchar *path = g_build_filename(g_get_home_dir(), ".asoundrc", NULL);

    mx.card = 0;
    mx.device = 0;
    mx.have_selection = FALSE;
    if (!g_file_get_contents(MX_ASOUND_CONF, &txt, NULL, NULL))
        if (!g_file_get_contents(path, &txt, NULL, NULL))
            txt = NULL;
    g_free(path);
    if (txt) {
        gchar **lines = g_strsplit(txt, "\n", -1);
        int i;
        for (i = 0; lines[i]; i++) {
            const char *l = lines[i];
            int v;
            while (*l == ' ' || *l == '\t')
                l++;
            if (sscanf(l, "defaults.pcm.card %d", &v) == 1 ||
                sscanf(l, "defaults.ctl.card %d", &v) == 1) {
                mx.card = v;
                mx.have_selection = TRUE;
            } else if (sscanf(l, "defaults.pcm.device %d", &v) == 1) {
                mx.device = v;
                mx.have_selection = TRUE;
            }
        }
        g_strfreev(lines);
        g_free(txt);
    }
}

static void mx_write_selection(void)
{
    gchar *txt = g_strdup_printf(
        "# Generated by musk-sound - the output device chosen in the sound settings.\n"
        "# Delete this file to fall back to the system default device.\n"
        "defaults.pcm.card %d\n"
        "defaults.ctl.card %d\n"
        "defaults.pcm.device %d\n",
        mx.card, mx.card, mx.device);
    g_file_set_contents(MX_ASOUND_CONF, txt, -1, NULL);
    g_free(txt);
}

static void mx_clear_selection(void)
{
    gchar *txt = NULL;
    if (g_file_get_contents(MX_ASOUND_CONF, &txt, NULL, NULL)) {
        if (g_str_has_prefix(txt, "# Generated by musk-sound"))
            g_unlink(MX_ASOUND_CONF);
        g_free(txt);
    }
}

static void mx_find_control(int card, char *out, size_t len)
{
    static const char *preferred[] = {
        "Master", "PCM", "Speaker", "Headphone", "Line Out", "Front", NULL
    };
    gchar *cmd, *o;
    int i;

    g_strlcpy(out, "Master", len);
    cmd = g_strdup_printf("amixer -c %d scontrols", card);
    o = mx_capture(cmd);
    g_free(cmd);
    if (!o)
        return;
    for (i = 0; preferred[i]; i++) {
        gchar *needle = g_strdup_printf("'%s'", preferred[i]);
        gboolean found = strstr(o, needle) != NULL;
        g_free(needle);
        if (found) {
            g_strlcpy(out, preferred[i], len);
            g_free(o);
            return;
        }
    }
    {
        char *b = strstr(o, "Simple mixer control '");
        if (b) {
            char *e;
            b += strlen("Simple mixer control '");
            e = strchr(b, '\'');
            if (e && (size_t)(e - b) < len) {
                memcpy(out, b, (size_t)(e - b));
                out[e - b] = 0;
            }
        }
    }
    g_free(o);
}

static gboolean mx_read_volume(int card, const char *ctl, int *pct, gboolean *muted)
{
    gchar *cmd = g_strdup_printf("amixer -c %d sget '%s'", card, ctl);
    gchar *o = mx_capture(cmd);
    gboolean found = FALSE;
    char *p;

    g_free(cmd);
    if (!o)
        return FALSE;
    for (p = o; (p = strchr(p, '[')) != NULL; p++) {
        int v;
        if (sscanf(p, "[%d%%]", &v) == 1) {
            *pct = v;
            found = TRUE;
            break;
        }
    }
    *muted = strstr(o, "[off]") != NULL;
    g_free(o);
    return found;
}

static void mx_set_volume(int card, const char *ctl, int pct)
{
    gchar *cmd = g_strdup_printf("amixer -c %d -q sset '%s' %d%%", card, ctl, pct);
    mx_run(cmd);
    g_free(cmd);
}

static void mx_set_mute(int card, const char *ctl, gboolean muted)
{
    gchar *cmd = g_strdup_printf("amixer -c %d -q sset '%s' %s",
                                 card, ctl, muted ? "mute" : "unmute");
    mx_run(cmd);
    g_free(cmd);
}

static void mx_alsa_prepare(void)
{
    g_mkdir_with_parents("/run/lock/alsa", 0755);
    g_mkdir_with_parents("/var/lib/alsa", 0755);
    if (!g_file_test(MX_ALSA_STATE, G_FILE_TEST_EXISTS))
        g_file_set_contents(MX_ALSA_STATE, "", 0, NULL);
}

static void mx_alsa_store(void)
{
    if (!g_find_program_in_path("alsactl"))
        return;
    mx_alsa_prepare();
    g_spawn_command_line_async("alsactl store", NULL);
}

static gboolean mx_store_cb(gpointer data)
{
    (void)data;
    mx.store_id = 0;
    mx_alsa_store();
    return G_SOURCE_REMOVE;
}

static void mx_schedule_store(void)
{
    if (mx.store_id)
        g_source_remove(mx.store_id);
    mx.store_id = g_timeout_add(900, mx_store_cb, NULL);
}

static int mx_selected_card(void)
{
    int idx = gtk_combo_box_get_active(GTK_COMBO_BOX(mx.combo));
    if (idx > 0 && idx <= mx.ndev)
        return mx.devs[idx - 1].card;
    return 0;
}

static void mx_refresh(void)
{
    int card = mx_selected_card();
    int pct = 0;
    gboolean muted = FALSE;
    char buf[64];

    mx_find_control(card, mx.ctl, sizeof mx.ctl);
    mx.updating = TRUE;
    if (mx_read_volume(card, mx.ctl, &pct, &muted)) {
        gtk_range_set_value(GTK_RANGE(mx.scale), pct);
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(mx.mute), muted);
        g_snprintf(buf, sizeof buf, "Громкость: %d%%", pct);
        gtk_label_set_text(GTK_LABEL(mx.vol_label), buf);
        gtk_widget_set_sensitive(mx.scale, TRUE);
        gtk_widget_set_sensitive(mx.mute, TRUE);
    } else {
        gtk_widget_set_sensitive(mx.scale, FALSE);
        gtk_widget_set_sensitive(mx.mute, FALSE);
        gtk_label_set_text(GTK_LABEL(mx.vol_label), "Громкость недоступна");
    }
    mx.updating = FALSE;
}

static void mx_on_device(GtkComboBox *cb, gpointer data)
{
    int idx;
    (void)data;
    if (mx.updating)
        return;
    idx = gtk_combo_box_get_active(cb);
    if (idx <= 0) {
        mx.card = 0;
        mx.device = 0;
        mx_clear_selection();
        gtk_label_set_text(GTK_LABEL(mx.status),
                           "Используется устройство по умолчанию");
    } else {
        mx.card = mx.devs[idx - 1].card;
        mx.device = mx.devs[idx - 1].device;
        mx_write_selection();
        gtk_label_set_text(GTK_LABEL(mx.status), "Устройство вывода изменено");
    }
    mx_refresh();
}

static void mx_on_volume(GtkRange *range, gpointer data)
{
    int pct;
    char buf[64];
    (void)data;
    pct = (int)(gtk_range_get_value(range) + 0.5);
    g_snprintf(buf, sizeof buf, "Громкость: %d%%", pct);
    gtk_label_set_text(GTK_LABEL(mx.vol_label), buf);
    if (mx.updating)
        return;
    mx_set_volume(mx_selected_card(), mx.ctl, pct);
    mx_schedule_store();
}

static void mx_on_mute(GtkToggleButton *b, gpointer data)
{
    (void)data;
    if (mx.updating)
        return;
    mx_set_mute(mx_selected_card(), mx.ctl, gtk_toggle_button_get_active(b));
    mx_schedule_store();
    gtk_label_set_text(GTK_LABEL(mx.status),
                       gtk_toggle_button_get_active(b) ? "Звук выключен"
                                                       : "Звук включён");
}

static void mx_on_test(GtkButton *b, gpointer data)
{
    (void)b;
    (void)data;
    if (!g_find_program_in_path("aplay")) {
        gtk_label_set_text(GTK_LABEL(mx.status),
                           "Утилита aplay не установлена (пакет alsa-utils)");
        return;
    }
    if (!g_file_test(MX_TEST_WAV, G_FILE_TEST_EXISTS)) {
        gtk_label_set_text(GTK_LABEL(mx.status), "Проверочный звук не найден");
        return;
    }
    g_spawn_command_line_async("aplay -q " MX_TEST_WAV, NULL);
    gtk_label_set_text(GTK_LABEL(mx.status), "Проигрывается проверочный сигнал");
}

static void mx_on_refresh(GtkButton *b, gpointer data)
{
    (void)b;
    (void)data;
    mx_scan_devices();
    mx_populate();
    mx_refresh();
    gtk_label_set_text(GTK_LABEL(mx.status), "Список устройств обновлён");
}

/* Build the page.  `section` and `hint` are the caller's label helpers so the
   page looks exactly like the other settings pages. */
static GtkWidget *musk_mixer_page(GtkWidget *(*section)(const char *),
                                  GtkWidget *(*hint)(const char *))
{
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    GtkWidget *b, *row;
    GtkWidget *btns;

    gtk_container_set_border_width(GTK_CONTAINER(box), 18);
    mx_scan_devices();
    mx_read_selection();

    gtk_box_pack_start(GTK_BOX(box), section("Устройство вывода"), FALSE, FALSE, 0);
    mx.combo = gtk_combo_box_text_new();
    gtk_widget_set_hexpand(mx.combo, TRUE);
    gtk_box_pack_start(GTK_BOX(box), mx.combo, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box),
                       hint("Выбор записывается в /etc/asound.conf и применяется "
                            "к приложениям, запущенным после изменения."),
                       FALSE, FALSE, 0);

    b = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_box_pack_start(GTK_BOX(b), section("Громкость"), FALSE, FALSE, 0);
    row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    mx.scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 100, 1);
    gtk_scale_set_draw_value(GTK_SCALE(mx.scale), FALSE);
    gtk_widget_set_hexpand(mx.scale, TRUE);
    gtk_widget_set_valign(mx.scale, GTK_ALIGN_CENTER);
    mx.vol_label = gtk_label_new("Громкость: 0%");
    gtk_widget_set_size_request(mx.vol_label, 130, -1);
    gtk_label_set_xalign(GTK_LABEL(mx.vol_label), 1.0f);
    gtk_box_pack_start(GTK_BOX(row), mx.scale, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(row), mx.vol_label, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(b), row, FALSE, FALSE, 0);

    mx.mute = gtk_check_button_new_with_label("Выключить звук");
    gtk_box_pack_start(GTK_BOX(b), mx.mute, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(b),
                       hint("Настройки сохраняются автоматически (alsactl) и "
                            "восстанавливаются при загрузке."),
                       FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), b, FALSE, FALSE, 0);

    btns = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    {
        GtkWidget *test = gtk_button_new_with_label("Проверить звук");
        GtkWidget *refresh = gtk_button_new_with_label("Обновить список");
        g_signal_connect(test, "clicked", G_CALLBACK(mx_on_test), NULL);
        g_signal_connect(refresh, "clicked", G_CALLBACK(mx_on_refresh), NULL);
        gtk_box_pack_start(GTK_BOX(btns), test, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(btns), refresh, FALSE, FALSE, 0);
    }
    gtk_box_pack_start(GTK_BOX(box), btns, FALSE, FALSE, 0);

    mx.status = gtk_label_new("Готово");
    gtk_label_set_xalign(GTK_LABEL(mx.status), 0.0f);
    gtk_style_context_add_class(gtk_widget_get_style_context(mx.status), "dim-label");
    gtk_box_pack_start(GTK_BOX(box), mx.status, FALSE, FALSE, 0);

    mx_populate();
    g_signal_connect(mx.combo, "changed", G_CALLBACK(mx_on_device), NULL);
    g_signal_connect(mx.scale, "value-changed", G_CALLBACK(mx_on_volume), NULL);
    g_signal_connect(mx.mute, "toggled", G_CALLBACK(mx_on_mute), NULL);
    mx_refresh();
    return box;
}

#endif /* MUSK_MIXER_H */
