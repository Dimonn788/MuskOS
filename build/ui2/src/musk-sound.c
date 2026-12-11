/* musk-sound - sound settings for MuskOS (GTK3 + ALSA).
 *
 * Output device, volume and mute.  Everything is applied immediately through
 * amixer(1); the selection is written to /etc/asound.conf so that newly
 * started applications use it, and the mixer state is stored with alsactl(1)
 * and restored at boot by musk-boot.
 */
#include <gtk/gtk.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ASOUND_CONF "/etc/asound.conf"
#define ALSA_STATE  "/var/lib/alsa/asound.state"
#define TEST_WAV    "/usr/share/muskos/sounds/test.wav"
#define ICON_BIG    "/usr/share/muskos/icons/sound-128.png"
#define ICON_SMALL  "/usr/share/muskos/icons/sound.png"

typedef struct {
    int card;
    int device;
    char label[192];
} Dev;

static GtkWidget *window;
static GtkWidget *dev_combo;
static GtkWidget *vol_scale;
static GtkWidget *vol_label;
static GtkWidget *mute_check;
static GtkWidget *status_label;

static Dev devs[64];
static int ndev;

static int cur_card;
static int cur_device;
static gboolean have_selection;
static char cur_ctl[64] = "Master";

static gboolean updating;
static guint store_id;

/* ------------------------------------------------------------------ helpers */
static gchar *capture(const gchar *cmd)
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

static void run(const gchar *cmd)
{
    GError *err = NULL;

    if (!g_spawn_command_line_sync(cmd, NULL, NULL, NULL, &err))
        g_clear_error(&err);
}

static int selected_card(void)
{
    int idx = gtk_combo_box_get_active(GTK_COMBO_BOX(dev_combo));

    if (idx > 0 && idx <= ndev)
        return devs[idx - 1].card;
    return 0;
}

/* ------------------------------------------------------------------ devices */
static void add_dev(int card, int device, const char *cname, const char *dname)
{
    if (ndev >= (int)G_N_ELEMENTS(devs))
        return;
    devs[ndev].card = card;
    devs[ndev].device = device;
    if (dname && *dname)
        g_snprintf(devs[ndev].label, sizeof devs[ndev].label, "%s — %s",
                   cname && *cname ? cname : "Звуковая карта", dname);
    else
        g_snprintf(devs[ndev].label, sizeof devs[ndev].label, "%s",
                   cname && *cname ? cname : "Звуковая карта");
    ndev++;
}

static void scan_devices(void)
{
    gchar *out;
    gchar **lines;
    int i;

    ndev = 0;
    out = capture("aplay -l");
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
            add_dev(card, device, cname, dname);
        }
        g_strfreev(lines);
        g_free(out);
    }

    if (ndev == 0) {
        gchar *txt = NULL;
        if (g_file_get_contents("/proc/asound/cards", &txt, NULL, NULL)) {
            lines = g_strsplit(txt, "\n", -1);
            for (i = 0; lines[i]; i++) {
                const char *line = lines[i];
                char name[128] = "";
                char *b, *e;
                const char *l = line;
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
                add_dev(card, 0, name, NULL);
            }
            g_strfreev(lines);
            g_free(txt);
        }
    }
}

static void populate_devices(void)
{
    GtkComboBoxText *cb = GTK_COMBO_BOX_TEXT(dev_combo);
    int i, active = 0;

    updating = TRUE;
    gtk_combo_box_text_remove_all(cb);
    if (ndev == 0) {
        gtk_combo_box_text_append_text(cb, "Звуковые устройства не найдены");
        gtk_combo_box_set_active(GTK_COMBO_BOX(dev_combo), 0);
        gtk_widget_set_sensitive(dev_combo, FALSE);
        updating = FALSE;
        return;
    }
    gtk_widget_set_sensitive(dev_combo, TRUE);
    gtk_combo_box_text_append_text(cb, "Системное устройство (по умолчанию)");
    for (i = 0; i < ndev; i++) {
        gtk_combo_box_text_append_text(cb, devs[i].label);
        if (have_selection && devs[i].card == cur_card && devs[i].device == cur_device)
            active = i + 1;
    }
    gtk_combo_box_set_active(GTK_COMBO_BOX(dev_combo), active);
    updating = FALSE;
}

/* ------------------------------------------------------------------ config */
static void read_selection(void)
{
    gchar *txt = NULL;
    gchar *path = g_build_filename(g_get_home_dir(), ".asoundrc", NULL);

    cur_card = 0;
    cur_device = 0;
    have_selection = FALSE;
    if (!g_file_get_contents(ASOUND_CONF, &txt, NULL, NULL))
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
                cur_card = v;
                have_selection = TRUE;
            } else if (sscanf(l, "defaults.pcm.device %d", &v) == 1) {
                cur_device = v;
                have_selection = TRUE;
            }
        }
        g_strfreev(lines);
        g_free(txt);
    }
}

static void write_selection(void)
{
    gchar *txt = g_strdup_printf(
        "# Generated by musk-sound - the output device chosen in the sound settings.\n"
        "# Delete this file to fall back to the system default device.\n"
        "defaults.pcm.card %d\n"
        "defaults.ctl.card %d\n"
        "defaults.pcm.device %d\n",
        cur_card, cur_card, cur_device);
    g_file_set_contents(ASOUND_CONF, txt, -1, NULL);
    g_free(txt);
}

static void clear_selection(void)
{
    gchar *txt = NULL;

    if (g_file_get_contents(ASOUND_CONF, &txt, NULL, NULL)) {
        if (g_str_has_prefix(txt, "# Generated by musk-sound"))
            g_unlink(ASOUND_CONF);
        g_free(txt);
    }
}

/* ------------------------------------------------------------------ mixer */
static void find_control(int card, char *out, size_t len)
{
    static const char *preferred[] = {
        "Master", "PCM", "Speaker", "Headphone", "Line Out", "Front", NULL
    };
    gchar *cmd, *o;
    int i;

    g_strlcpy(out, "Master", len);
    cmd = g_strdup_printf("amixer -c %d scontrols", card);
    o = capture(cmd);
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

static gboolean read_volume(int card, const char *ctl, int *pct, gboolean *muted)
{
    gchar *cmd = g_strdup_printf("amixer -c %d sget '%s'", card, ctl);
    gchar *o = capture(cmd);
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

static void set_volume(int card, const char *ctl, int pct)
{
    gchar *cmd = g_strdup_printf("amixer -c %d -q sset '%s' %d%%", card, ctl, pct);
    run(cmd);
    g_free(cmd);
}

static void set_mute(int card, const char *ctl, gboolean muted)
{
    gchar *cmd = g_strdup_printf("amixer -c %d -q sset '%s' %s",
                                 card, ctl, muted ? "mute" : "unmute");
    run(cmd);
    g_free(cmd);
}

/* alsactl expects its lock directory and the state file to exist already: it
   never creates the default state file itself, and the per-card lock lives in
   /run/lock/alsa, which is empty at boot because /run is a tmpfs. */
static void alsa_prepare(void)
{
    g_mkdir_with_parents("/run/lock/alsa", 0755);
    g_mkdir_with_parents("/var/lib/alsa", 0755);
    if (!g_file_test(ALSA_STATE, G_FILE_TEST_EXISTS))
        g_file_set_contents(ALSA_STATE, "", 0, NULL);
}

static void alsa_store(void)
{
    if (!g_find_program_in_path("alsactl"))
        return;
    alsa_prepare();
    g_spawn_command_line_async("alsactl store", NULL);
}

static gboolean store_cb(gpointer data)
{
    (void)data;
    store_id = 0;
    alsa_store();
    return G_SOURCE_REMOVE;
}

static void schedule_store(void)
{
    if (store_id)
        g_source_remove(store_id);
    store_id = g_timeout_add(900, store_cb, NULL);
}

/* ------------------------------------------------------------------ refresh */
static void refresh_volume(void)
{
    int card = selected_card();
    int pct = 0;
    gboolean muted = FALSE;
    char buf[64];

    find_control(card, cur_ctl, sizeof cur_ctl);

    updating = TRUE;
    if (read_volume(card, cur_ctl, &pct, &muted)) {
        gtk_range_set_value(GTK_RANGE(vol_scale), pct);
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(mute_check), muted);
        g_snprintf(buf, sizeof buf, "Громкость: %d%%", pct);
        gtk_label_set_text(GTK_LABEL(vol_label), buf);
        gtk_widget_set_sensitive(vol_scale, TRUE);
        gtk_widget_set_sensitive(mute_check, TRUE);
    } else {
        gtk_widget_set_sensitive(vol_scale, FALSE);
        gtk_widget_set_sensitive(mute_check, FALSE);
        gtk_label_set_text(GTK_LABEL(vol_label), "Громкость недоступна");
    }
    updating = FALSE;
}

/* ------------------------------------------------------------------ handlers */
static void on_device_changed(GtkComboBox *cb, gpointer data)
{
    int idx;
    (void)data;

    if (updating)
        return;
    idx = gtk_combo_box_get_active(cb);
    if (idx <= 0) {
        cur_card = 0;
        cur_device = 0;
        clear_selection();
        gtk_label_set_text(GTK_LABEL(status_label),
                           "Используется устройство по умолчанию");
    } else {
        cur_card = devs[idx - 1].card;
        cur_device = devs[idx - 1].device;
        write_selection();
        gtk_label_set_text(GTK_LABEL(status_label),
                           "Устройство вывода изменено");
    }
    refresh_volume();
}

static void on_volume_changed(GtkRange *range, gpointer data)
{
    int pct;
    char buf[64];
    (void)data;

    pct = (int)(gtk_range_get_value(range) + 0.5);
    g_snprintf(buf, sizeof buf, "Громкость: %d%%", pct);
    gtk_label_set_text(GTK_LABEL(vol_label), buf);
    if (updating)
        return;
    set_volume(selected_card(), cur_ctl, pct);
    schedule_store();
}

static void on_mute_toggled(GtkToggleButton *b, gpointer data)
{
    (void)data;
    if (updating)
        return;
    set_mute(selected_card(), cur_ctl, gtk_toggle_button_get_active(b));
    schedule_store();
    gtk_label_set_text(GTK_LABEL(status_label),
                       gtk_toggle_button_get_active(b) ? "Звук выключен"
                                                       : "Звук включён");
}

static void on_test(GtkButton *b, gpointer data)
{
    (void)b;
    (void)data;

    if (!g_find_program_in_path("aplay")) {
        gtk_label_set_text(GTK_LABEL(status_label),
                           "Утилита aplay не установлена (пакет alsa-utils)");
        return;
    }
    if (!g_file_test(TEST_WAV, G_FILE_TEST_EXISTS)) {
        gtk_label_set_text(GTK_LABEL(status_label),
                           "Проверочный звук не найден");
        return;
    }
    g_spawn_command_line_async("aplay -q " TEST_WAV, NULL);
    gtk_label_set_text(GTK_LABEL(status_label), "Проигрывается проверочный сигнал");
}

static void on_refresh(GtkButton *b, gpointer data)
{
    (void)b;
    (void)data;
    scan_devices();
    populate_devices();
    refresh_volume();
    gtk_label_set_text(GTK_LABEL(status_label), "Список устройств обновлён");
}

static void on_destroy(GtkWidget *w, gpointer data)
{
    (void)w;
    (void)data;
    if (store_id) {
        g_source_remove(store_id);
        store_id = 0;
    }
    alsa_store();
    gtk_main_quit();
}

/* ------------------------------------------------------------------ widgets */
static GtkWidget *section_label(const char *text)
{
    GtkWidget *l = gtk_label_new(NULL);
    char *m = g_strdup_printf("<b>%s</b>", text);
    gtk_label_set_markup(GTK_LABEL(l), m);
    gtk_widget_set_halign(l, GTK_ALIGN_START);
    g_free(m);
    return l;
}

static GtkWidget *hint_label(const char *text)
{
    GtkWidget *l = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
    gtk_label_set_line_wrap(GTK_LABEL(l), TRUE);
    gtk_style_context_add_class(gtk_widget_get_style_context(l), "dim-label");
    return l;
}

int main(int argc, char **argv)
{
    GtkWidget *root, *head, *texts, *title, *sub, *icon;
    GtkWidget *body, *box, *row, *btns;
    GdkPixbuf *pb;

    gtk_init(&argc, &argv);

    scan_devices();
    read_selection();

    window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(window), "Звук");
    gtk_window_set_default_size(GTK_WINDOW(window), 640, 470);
    gtk_window_set_position(GTK_WINDOW(window), GTK_WIN_POS_CENTER);
    gtk_window_set_icon_from_file(GTK_WINDOW(window), ICON_BIG, NULL);
    g_signal_connect(window, "destroy", G_CALLBACK(on_destroy), NULL);

    root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_container_add(GTK_CONTAINER(window), root);

    head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14);
    gtk_container_set_border_width(GTK_CONTAINER(head), 16);
    pb = gdk_pixbuf_new_from_file_at_scale(ICON_BIG, 44, 44, TRUE, NULL);
    icon = pb ? gtk_image_new_from_pixbuf(pb)
              : gtk_image_new_from_icon_name("audio-volume-high", GTK_ICON_SIZE_DIALOG);
    if (pb)
        g_object_unref(pb);
    gtk_widget_set_valign(icon, GTK_ALIGN_CENTER);
    texts = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    title = gtk_label_new(NULL);
    gtk_label_set_markup(GTK_LABEL(title),
                         "<span size='x-large' weight='bold'>Звук</span>");
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    sub = gtk_label_new("Устройство вывода, громкость и проверка");
    gtk_widget_set_halign(sub, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(texts), title, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(texts), sub, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(head), icon, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(head), texts, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(root), head, FALSE, FALSE, 0);

    body = gtk_box_new(GTK_ORIENTATION_VERTICAL, 16);
    gtk_container_set_border_width(GTK_CONTAINER(body), 18);
    gtk_box_pack_start(GTK_BOX(root), body, TRUE, TRUE, 0);

    /* output device */
    box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_box_pack_start(GTK_BOX(box), section_label("Устройство вывода"),
                       FALSE, FALSE, 0);
    dev_combo = gtk_combo_box_text_new();
    gtk_widget_set_hexpand(dev_combo, TRUE);
    gtk_box_pack_start(GTK_BOX(box), dev_combo, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box),
                       hint_label("Выбор записывается в /etc/asound.conf и "
                                  "применяется к приложениям, запущенным после "
                                  "изменения."),
                       FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(body), box, FALSE, FALSE, 0);

    /* volume */
    box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_box_pack_start(GTK_BOX(box), section_label("Громкость"), FALSE, FALSE, 0);
    row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    vol_scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 100, 1);
    gtk_scale_set_draw_value(GTK_SCALE(vol_scale), FALSE);
    gtk_widget_set_hexpand(vol_scale, TRUE);
    gtk_widget_set_valign(vol_scale, GTK_ALIGN_CENTER);
    vol_label = gtk_label_new("Громкость: 0%");
    gtk_widget_set_size_request(vol_label, 130, -1);
    gtk_label_set_xalign(GTK_LABEL(vol_label), 1.0f);
    gtk_box_pack_start(GTK_BOX(row), vol_scale, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(row), vol_label, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), row, FALSE, FALSE, 0);

    mute_check = gtk_check_button_new_with_label("Выключить звук");
    gtk_box_pack_start(GTK_BOX(box), mute_check, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box),
                       hint_label("Настройки сохраняются автоматически "
                                  "(alsactl) и восстанавливаются при загрузке."),
                       FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(body), box, FALSE, FALSE, 0);

    /* buttons */
    btns = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    {
        GtkWidget *test = gtk_button_new_with_label("Проверить звук");
        GtkWidget *refresh = gtk_button_new_with_label("Обновить список");
        GtkWidget *close = gtk_button_new_with_label("Закрыть");
        GtkWidget *spacer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
        gtk_widget_set_hexpand(spacer, TRUE);
        gtk_style_context_add_class(gtk_widget_get_style_context(close),
                                    "suggested-action");
        g_signal_connect(test, "clicked", G_CALLBACK(on_test), NULL);
        g_signal_connect(refresh, "clicked", G_CALLBACK(on_refresh), NULL);
        g_signal_connect_swapped(close, "clicked", G_CALLBACK(gtk_widget_destroy),
                                 window);
        gtk_box_pack_start(GTK_BOX(btns), test, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(btns), refresh, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(btns), spacer, TRUE, TRUE, 0);
        gtk_box_pack_start(GTK_BOX(btns), close, FALSE, FALSE, 0);
    }
    gtk_box_pack_start(GTK_BOX(body), btns, FALSE, FALSE, 0);

    status_label = gtk_label_new("Готово");
    gtk_label_set_xalign(GTK_LABEL(status_label), 0.0f);
    gtk_box_pack_end(GTK_BOX(body), status_label, FALSE, FALSE, 0);

    populate_devices();
    g_signal_connect(dev_combo, "changed", G_CALLBACK(on_device_changed), NULL);
    g_signal_connect(vol_scale, "value-changed", G_CALLBACK(on_volume_changed), NULL);
    g_signal_connect(mute_check, "toggled", G_CALLBACK(on_mute_toggled), NULL);
    refresh_volume();

    gtk_widget_show_all(window);
    gtk_main();
    return 0;
}
