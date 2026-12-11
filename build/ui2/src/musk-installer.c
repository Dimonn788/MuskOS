/* musk-installer - graphical MuskOS installer (GTK3)
 *
 * A thin front-end for the proven text installer (/usr/sbin/musk-install):
 * it collects the disk, computer name, edition and assistant choice, shows a
 * warning, then runs the shell installer and streams its output into a log
 * view so long package downloads never look frozen.
 */
#include <gtk/gtk.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>

#define ICON_BIG "/usr/share/muskos/icons/installer-gold-128.png"

typedef struct {
    char *dev;
    char *model;
    guint64 mb;
    gboolean ssd;
    gboolean mounted;
} Disk;

static GPtrArray *disks;
static GtkWidget *window;
static GtkWidget *stack;
static GtkWidget *disk_combo;
static GtkWidget *host_entry;
static GtkWidget *edition_combo;
static GtkWidget *ai_combo;
static GtkWidget *tz_combo;
static GtkWidget *confirm_label;
static GtkWidget *confirm_entry;
static GtkWidget *log_view;
static GtkWidget *progress;
static GtkWidget *percent_label;
static GtkWidget *status_label;
static GtkWidget *spinner;
static GtkWidget *back_btn;
static GtkWidget *next_btn;
static GtkWidget *cancel_btn;
static GtkWidget *reboot_btn;
static GPid child_pid;
static gboolean running;

/* Progress: the same stage model as the framebuffer installer (musk-live). */
static const int STAGE_W[7] = { 5, 5, 5, 25, 6, 48, 6 };
static const int STAGE_EST[7] = { 4, 4, 6, 20, 8, 240, 6 };
static int stage_idx;
static gint64 stage_start_us;
static double pkg_frac;
static int apk_runs;
static gboolean install_done;
static char line_buf[4096];
static size_t line_buf_len;

static void set_stage(int k)
{
    if (k < 0) k = 0;
    if (k > 6) k = 6;
    stage_idx = k;
    stage_start_us = g_get_monotonic_time();
    if (k == 5) { pkg_frac = 0.0; apk_runs = 0; }
}

static double stage_fraction(int stage)
{
    if (stage >= 6) return 1.0;
    double t = (double)(g_get_monotonic_time() - stage_start_us) / 1000000.0;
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

static double overall_pct(void)
{
    double sum = 0.0, total = 0.0;
    for (int i = 0; i < 7; i++) {
        total += STAGE_W[i];
        if (i < stage_idx) sum += STAGE_W[i];
        else if (i == stage_idx) sum += STAGE_W[i] * stage_fraction(i);
    }
    double p = sum * 100.0 / total;
    if (!install_done && p > 99.0) p = 99.0;
    return p;
}

static void refresh_progress(void)
{
    double p;
    char *markup;
    char num[16];

    if (!progress || !percent_label) return;
    p = overall_pct();
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(progress), p / 100.0);
    g_snprintf(num, sizeof num, "%d%%", (int)p);
    markup = g_strdup_printf("<span size='x-large' weight='bold'>%s</span>", num);
    gtk_label_set_markup(GTK_LABEL(percent_label), markup);
    g_free(markup);
}

static gboolean progress_tick(gpointer data)
{
    (void)data;
    if (running) refresh_progress();
    return TRUE;
}

static void handle_install_line(char *b)
{
    const char *par;
    int n = 0, m = 0;

    if (strstr(b, "Writing partition table")) set_stage(0);
    else if (strstr(b, "Installing boot files")) set_stage(1);
    else if (strstr(b, "Creating root filesystem")) set_stage(2);
    else if (strstr(b, "Copying system files")) set_stage(3);
    else if (strstr(b, "Configuring")) set_stage(4);
    else if (strstr(b, "Installing the graphical desktop")) set_stage(5);
    else if (strstr(b, "MuskOS is installed")) { install_done = TRUE; set_stage(6); }

    if (strncmp(b, "OK: ", 4) == 0 && strstr(b, "packages")) apk_runs++;

    par = strchr(b, '(');
    if (par && sscanf(par, "(%d/%d)", &n, &m) == 2 && m > 0 && n >= 0 && n <= m)
        pkg_frac = (double)n / (double)m;
}

/* ------------------------------------------------------------------ disks */
static void disk_free(Disk *d)
{
    if (!d)
        return;
    g_free(d->dev);
    g_free(d->model);
    g_free(d);
}

static gboolean dev_mounted(const char *dev)
{
    char *data = NULL;
    gboolean found = FALSE;
    if (g_file_get_contents("/proc/mounts", &data, NULL, NULL)) {
        char **lines = g_strsplit(data, "\n", -1);
        int i;
        for (i = 0; lines[i]; i++) {
            char **cols = g_strsplit_set(lines[i], " \t", 2);
            if (cols[0] && !strcmp(cols[0], dev))
                found = TRUE;
            g_strfreev(cols);
            if (found)
                break;
        }
        g_strfreev(lines);
        g_free(data);
    }
    return found;
}

static char *read_trim(const char *path)
{
    char *data = NULL;
    if (g_file_get_contents(path, &data, NULL, NULL)) {
        g_strstrip(data);
        return data;
    }
    return NULL;
}

static void scan_disks(void)
{
    GDir *gd = g_dir_open("/sys/block", 0, NULL);
    const char *name;
    char *media_base = read_trim("/run/muskos/media-base");
    char *root_base = read_trim("/run/muskos/root-base");

    disks = g_ptr_array_new_with_free_func((GDestroyNotify)disk_free);
    if (!gd) {
        g_free(media_base);
        g_free(root_base);
        return;
    }
    while ((name = g_dir_read_name(gd))) {
        char *base = g_strdup(name);
        char *size_path, *size_s, *model_path, *model, *rot_path, *rot;
        char *dev;
        guint64 sectors;
        Disk *d;

        if (g_str_has_prefix(name, "loop") || g_str_has_prefix(name, "ram") ||
            g_str_has_prefix(name, "zram") || g_str_has_prefix(name, "sr") ||
            g_str_has_prefix(name, "scd") || g_str_has_prefix(name, "fd") ||
            g_str_has_prefix(name, "nbd") || g_str_has_prefix(name, "dm-") ||
            g_str_has_prefix(name, "md") || strstr(name, "boot"))
            continue;
        dev = g_strdup_printf("/dev/%s", name);
        if (!g_file_test(dev, G_FILE_TEST_EXISTS)) {
            g_free(dev);
            continue;
        }
        if ((media_base && !strcmp(dev, media_base)) ||
            (root_base && !strcmp(dev, root_base)) ||
            dev_mounted(dev)) {
            g_free(dev);
            continue;
        }
        size_path = g_strdup_printf("/sys/block/%s/size", name);
        size_s = read_trim(size_path);
        g_free(size_path);
        if (!size_s) {
            g_free(dev);
            continue;
        }
        sectors = g_ascii_strtoull(size_s, NULL, 10);
        g_free(size_s);
        if (sectors / 2048 < 1024) {
            g_free(dev);
            continue;
        }
        model_path = g_strdup_printf("/sys/block/%s/device/model", name);
        model = read_trim(model_path);
        g_free(model_path);
        rot_path = g_strdup_printf("/sys/block/%s/queue/rotational", name);
        rot = read_trim(rot_path);
        g_free(rot_path);

        d = g_new0(Disk, 1);
        d->dev = dev;
        d->model = model ? model : g_strdup("disk");
        d->mb = sectors / 2048;
        d->ssd = rot && !strcmp(rot, "0");
        d->mounted = dev_mounted(dev);
        g_free(rot);
        g_ptr_array_add(disks, d);
        g_free(base);
    }
    g_dir_close(gd);
    g_free(media_base);
    g_free(root_base);
}

/* ------------------------------------------------------------------ pages */
static GtkWidget *step_labels[3];

static void set_steps(int active)
{
    static const char *names[3] = { "Диск", "Параметры", "Установка" };
    for (int i = 0; i < 3; i++) {
        char *m;
        if (!step_labels[i])
            continue;
        if (i < active)
            m = g_strdup_printf(
                "<span foreground='#5FD0A0'>✓</span>  <span foreground='#9AA5B5'>%s</span>",
                names[i]);
        else if (i == active)
            m = g_strdup_printf(
                "<span foreground='#F2D49B'>●</span>  <b><span foreground='#F5F7FA'>%s</span></b>",
                names[i]);
        else
            m = g_strdup_printf(
                "<span foreground='#3E4856'>○</span>  <span foreground='#74808F'>%s</span>",
                names[i]);
        gtk_label_set_markup(GTK_LABEL(step_labels[i]), m);
        g_free(m);
    }
}

static void show_page(const char *name)
{
    gtk_stack_set_visible_child_name(GTK_STACK(stack), name);
    if (!strcmp(name, "options")) {
        set_steps(1);
        gtk_widget_set_sensitive(back_btn, FALSE);
        gtk_widget_show(next_btn);
        gtk_widget_show(cancel_btn);
        gtk_widget_hide(reboot_btn);
        gtk_widget_set_sensitive(next_btn, TRUE);
        gtk_button_set_label(GTK_BUTTON(next_btn), "Далее");
    } else if (!strcmp(name, "confirm")) {
        set_steps(2);
        gtk_widget_set_sensitive(back_btn, TRUE);
        gtk_widget_show(next_btn);
        gtk_widget_show(cancel_btn);
        gtk_widget_hide(reboot_btn);
        gtk_widget_set_sensitive(next_btn, TRUE);
        gtk_button_set_label(GTK_BUTTON(next_btn), "Установить");
    } else if (!strcmp(name, "progress")) {
        set_steps(2);
        gtk_widget_set_sensitive(back_btn, FALSE);
        gtk_widget_show(next_btn);
        gtk_widget_set_sensitive(next_btn, FALSE);
        gtk_button_set_label(GTK_BUTTON(next_btn), "Установка…");
        gtk_widget_show(cancel_btn);
        gtk_widget_hide(reboot_btn);
    } else if (!strcmp(name, "done")) {
        set_steps(3);
        gtk_widget_set_sensitive(back_btn, FALSE);
        gtk_widget_hide(next_btn);
        gtk_widget_hide(cancel_btn);
        gtk_widget_show(reboot_btn);
    }
}

static const char *selected_edition(void)
{
    const char *id = gtk_combo_box_get_active_id(GTK_COMBO_BOX(edition_combo));
    return id ? id : "standard";
}

static const char *selected_ai(void)
{
    const char *id = gtk_combo_box_get_active_id(GTK_COMBO_BOX(ai_combo));
    return id ? id : "cloud";
}

static const char *edition_title(const char *id)
{
    if (!strcmp(id, "white"))
        return "White (минимальный рабочий стол)";
    if (!strcmp(id, "stream"))
        return "Stream (для стримов и записи)";
    if (!strcmp(id, "console"))
        return "Console (без загрузки рабочего стола)";
    if (!strcmp(id, "live"))
        return "Live (копия с носителя, без интернета)";
    return "Standard (рабочий стол и приложения)";
}

static const char *ai_title(const char *id)
{
    if (!strcmp(id, "local"))
        return "локальный (на этом компьютере)";
    if (!strcmp(id, "none"))
        return "без ассистента";
    return "облачный (нужен интернет)";
}

static void update_confirm(void)
{
    Disk *d = NULL;
    const char *host = gtk_entry_get_text(GTK_ENTRY(host_entry));
    guint idx = gtk_combo_box_get_active(GTK_COMBO_BOX(disk_combo));
    char *text;

    if (idx < disks->len)
        d = g_ptr_array_index(disks, idx);
    if (!d) {
        gtk_label_set_text(GTK_LABEL(confirm_label), "Не выбран диск.");
        gtk_widget_set_sensitive(next_btn, FALSE);
        return;
    }
    if (!host || !*host) {
        gtk_label_set_text(GTK_LABEL(confirm_label), "Введите имя компьютера.");
        gtk_widget_set_sensitive(next_btn, FALSE);
        return;
    }
    text = g_strdup_printf(
        "<b>Всё готово к установке.</b>\n\n"
        "<b>Диск:</b> %s  (%.0f ГиБ, %s)\n"
        "<b>Компьютер:</b> %s\n"
        "<b>Редакция:</b> %s\n"
        "<b>Ассистент:</b> %s\n\n"
        "<span foreground='#E46969'><b>Все данные на диске %s будут стёрты.</b></span>",
        d->dev, (double)d->mb / 1024.0, d->model, host,
        edition_title(selected_edition()), ai_title(selected_ai()), d->dev);
    gtk_label_set_markup(GTK_LABEL(confirm_label), text);
    g_free(text);
    {
        const char *page = gtk_stack_get_visible_child_name(GTK_STACK(stack));
        const char *typed = confirm_entry
            ? gtk_entry_get_text(GTK_ENTRY(confirm_entry)) : "";
        gboolean ok = host && typed && !strcmp(host, typed);
        if (page && !strcmp(page, "confirm"))
            gtk_widget_set_sensitive(next_btn, ok);
        else
            gtk_widget_set_sensitive(next_btn, TRUE);
    }
}

static void on_confirm_changed(GtkEditable *e, gpointer data)
{
    (void)e;
    (void)data;
    update_confirm();
}

/* ------------------------------------------------------------------ log */
static void append_log(const char *text)
{
    GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(log_view));
    GtkTextIter end;
    gtk_text_buffer_get_end_iter(buf, &end);
    gtk_text_buffer_insert(buf, &end, text, -1);
    gtk_text_buffer_get_end_iter(buf, &end);
    {
        GtkTextMark *mark = gtk_text_buffer_create_mark(buf, NULL, &end, FALSE);
        gtk_text_view_scroll_mark_onscreen(GTK_TEXT_VIEW(log_view), mark);
        gtk_text_buffer_delete_mark(buf, mark);
    }
}

static gboolean on_child_output(GIOChannel *ch, GIOCondition cond, gpointer data)
{
    char buf[4096];
    gsize got = 0;
    GError *err = NULL;
    GIOStatus st;
    (void)cond;
    (void)data;

    st = g_io_channel_read_chars(ch, buf, sizeof buf - 1, &got, &err);
    if (st == G_IO_STATUS_NORMAL && got > 0) {
        gsize i;
        buf[got] = 0;
        append_log(buf);
        for (i = 0; i < got; i++) {
            char c = buf[i];
            if (c == '\n' || c == '\r') {
                if (line_buf_len) {
                    line_buf[line_buf_len] = 0;
                    handle_install_line(line_buf);
                    line_buf_len = 0;
                }
            } else if (line_buf_len < sizeof line_buf - 1) {
                line_buf[line_buf_len++] = c;
            }
        }
        refresh_progress();
    }
    if (st == G_IO_STATUS_EOF || st == G_IO_STATUS_ERROR) {
        if (err)
            g_error_free(err);
        g_io_channel_unref(ch);
        return FALSE;
    }
    if (err)
        g_error_free(err);
    return TRUE;
}

static void on_child_exit(GPid pid, gint status, gpointer data)
{
    (void)data;
    g_spawn_close_pid(pid);
    child_pid = 0;
    running = FALSE;
    if (spinner) gtk_spinner_stop(GTK_SPINNER(spinner));
    install_done = (status == 0);
    if (status == 0) {
        stage_idx = 6;
        gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(progress), 1.0);
        gtk_label_set_markup(GTK_LABEL(percent_label),
                             "<span size='x-large' weight='bold'>100%</span>");
    } else {
        refresh_progress();
    }
    if (status == 0) {
        gtk_label_set_text(GTK_LABEL(status_label),
                           "Готово. Извлеките установочный диск и перезагрузитесь.");
        show_page("done");
    } else {
        gtk_label_set_text(GTK_LABEL(status_label),
                           "Установка не удалась. Подробности в журнале ниже.");
        gtk_button_set_label(GTK_BUTTON(next_btn), "Закрыть");
        gtk_widget_set_sensitive(next_btn, TRUE);
        gtk_widget_hide(cancel_btn);
        gtk_widget_show(next_btn);
    }
}

static void start_install(void)
{
    guint idx = gtk_combo_box_get_active(GTK_COMBO_BOX(disk_combo));
    Disk *d = idx < disks->len ? g_ptr_array_index(disks, idx) : NULL;
    const char *host = gtk_entry_get_text(GTK_ENTRY(host_entry));
    gchar *argv[16];
    int n = 0;
    GError *err = NULL;
    gint out_fd = -1, err_fd = -1;
    GIOChannel *ch;

    if (!d || !host || !*host)
        return;

    argv[n++] = (gchar *)"musk-install";
    argv[n++] = (gchar *)"--disk";
    argv[n++] = d->dev;
    argv[n++] = (gchar *)"--hostname";
    argv[n++] = (gchar *)host;
    argv[n++] = (gchar *)"--edition";
    argv[n++] = (gchar *)selected_edition();
    argv[n++] = (gchar *)"--ai";
    argv[n++] = (gchar *)selected_ai();
    argv[n++] = (gchar *)"--timezone";
    argv[n++] = (gchar *)gtk_combo_box_get_active_id(GTK_COMBO_BOX(tz_combo));
    argv[n++] = (gchar *)"--confirm-hostname";
    argv[n++] = (gchar *)gtk_entry_get_text(GTK_ENTRY(confirm_entry));
    argv[n++] = (gchar *)"--yes";
    argv[n] = NULL;

    gtk_text_buffer_set_text(
        gtk_text_view_get_buffer(GTK_TEXT_VIEW(log_view)), "", -1);
    append_log("Запуск установщика MuskOS…\n\n");
    stage_idx = 0;
    stage_start_us = g_get_monotonic_time();
    pkg_frac = 0.0;
    apk_runs = 0;
    install_done = FALSE;
    line_buf_len = 0;
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(progress), 0.0);
    gtk_label_set_markup(GTK_LABEL(percent_label),
                         "<span size='x-large' weight='bold'>0%</span>");
    gtk_label_set_text(GTK_LABEL(status_label), "MuskOS устанавливается…");
    show_page("progress");
    if (spinner) gtk_spinner_start(GTK_SPINNER(spinner));

    if (!g_spawn_async_with_pipes(NULL, argv, NULL,
            G_SPAWN_SEARCH_PATH | G_SPAWN_DO_NOT_REAP_CHILD,
            NULL, NULL, &child_pid, NULL, &out_fd, &err_fd, &err)) {
        append_log("Не удалось запустить musk-install: ");
        append_log(err ? err->message : "неизвестная ошибка");
        append_log("\n");
        if (err)
            g_error_free(err);
        gtk_label_set_text(GTK_LABEL(status_label), "Ошибка запуска установщика.");
        if (spinner) gtk_spinner_stop(GTK_SPINNER(spinner));
        gtk_button_set_label(GTK_BUTTON(next_btn), "Закрыть");
        gtk_widget_set_sensitive(next_btn, TRUE);
        gtk_widget_hide(cancel_btn);
        gtk_widget_show(next_btn);
        return;
    }
    running = TRUE;
    if (out_fd >= 0) {
        ch = g_io_channel_unix_new(out_fd);
        g_io_channel_set_encoding(ch, NULL, NULL);
        g_io_add_watch(ch, G_IO_IN | G_IO_HUP, on_child_output, NULL);
    }
    if (err_fd >= 0) {
        ch = g_io_channel_unix_new(err_fd);
        g_io_channel_set_encoding(ch, NULL, NULL);
        g_io_add_watch(ch, G_IO_IN | G_IO_HUP, on_child_output, NULL);
    }
    g_child_watch_add(child_pid, on_child_exit, NULL);
}

/* ------------------------------------------------------------------ actions */
static void on_back(GtkButton *b, gpointer data)
{
    (void)b;
    (void)data;
    show_page("options");
}

static void on_next(GtkButton *b, gpointer data)
{
    const char *page = gtk_stack_get_visible_child_name(GTK_STACK(stack));
    (void)b;
    (void)data;

    if (!strcmp(page, "options")) {
        update_confirm();
        if (gtk_widget_get_sensitive(next_btn)) {
            if (confirm_entry)
                gtk_entry_set_text(GTK_ENTRY(confirm_entry), "");
            show_page("confirm");
            update_confirm();
        }
    } else if (!strcmp(page, "confirm")) {
        const char *host = gtk_entry_get_text(GTK_ENTRY(host_entry));
        const char *typed = confirm_entry
            ? gtk_entry_get_text(GTK_ENTRY(confirm_entry)) : "";
        if (host && typed && !strcmp(host, typed))
            start_install();
    } else if (!strcmp(page, "done") || running) {
        gtk_main_quit();
    } else {
        gtk_main_quit();
    }
}

static void on_cancel(GtkButton *b, gpointer data)
{
    (void)b;
    (void)data;
    if (running && child_pid > 0) {
        kill(child_pid, SIGTERM);
        g_usleep(300000);
        kill(child_pid, SIGKILL);
    }
    gtk_main_quit();
}

static void on_reboot(GtkButton *b, gpointer data)
{
    (void)b;
    (void)data;
    g_spawn_command_line_async("musk-power reboot", NULL);
    gtk_main_quit();
}

static void on_destroy(GtkWidget *w, gpointer data)
{
    (void)w;
    (void)data;
    if (running && child_pid > 0)
        kill(child_pid, SIGTERM);
    gtk_main_quit();
}

/* ------------------------------------------------------------------ build */
static GtkWidget *head_row(const char *title, const char *sub)
{
    GtkWidget *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 16);
    GdkPixbuf *pb = gdk_pixbuf_new_from_file_at_scale(
        "/usr/share/muskos/icons/installer-gold-128.png", 54, 54, TRUE, NULL);
    if (!pb)
        pb = gdk_pixbuf_new_from_file_at_scale(ICON_BIG, 54, 54, TRUE, NULL);
    GtkWidget *img = pb ? gtk_image_new_from_pixbuf(pb)
                        : gtk_image_new_from_icon_name("system-software-install",
                                                       GTK_ICON_SIZE_DIALOG);
    GtkWidget *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    GtkWidget *eyebrow = gtk_label_new("MUSKOS INSTALLER");
    GtkWidget *t = gtk_label_new(NULL);
    GtkWidget *s = gtk_label_new(sub);
    char *m = g_strdup_printf("<span weight='light' size='x-large'>%s</span>", title);

    if (pb)
        g_object_unref(pb);
    gtk_style_context_add_class(gtk_widget_get_style_context(eyebrow), "musk-eyebrow");
    gtk_widget_set_halign(eyebrow, GTK_ALIGN_START);
    gtk_label_set_markup(GTK_LABEL(t), m);
    gtk_widget_set_halign(t, GTK_ALIGN_START);
    gtk_widget_set_halign(s, GTK_ALIGN_START);
    gtk_label_set_xalign(GTK_LABEL(s), 0.0f);
    gtk_style_context_add_class(gtk_widget_get_style_context(s), "dim-label");
    gtk_label_set_line_wrap(GTK_LABEL(s), TRUE);
    gtk_box_pack_start(GTK_BOX(v), eyebrow, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(v), t, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(v), s, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(h), img, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(h), v, TRUE, TRUE, 0);
    g_free(m);
    return h;
}

static void fill_timezones(GtkComboBoxText *cb)
{
    FILE *f = fopen("/usr/share/muskos/timezones.txt", "r");
    char line[128];
    int n = 0;
    if (f) {
        while (fgets(line, sizeof(line), f)) {
            size_t l = strlen(line);
            while (l && (line[l - 1] == '\n' || line[l - 1] == '\r' ||
                         line[l - 1] == ' ')) line[--l] = 0;
            if (!line[0] || line[0] == '#') continue;
            gtk_combo_box_text_append(cb, line, line);
            n++;
        }
        fclose(f);
    }
    if (!n) {
        static const char *fallback[] = {
            "Europe/Moscow", "Europe/London", "Europe/Berlin", "Europe/Paris",
            "Asia/Almaty", "Asia/Tbilisi", "Asia/Yerevan", "Asia/Dubai",
            "Asia/Tokyo", "America/New_York", "America/Los_Angeles", "UTC"
        };
        for (guint i = 0; i < G_N_ELEMENTS(fallback); i++)
            gtk_combo_box_text_append(cb, fallback[i], fallback[i]);
    }
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(cb), "Europe/Moscow");
    if (gtk_combo_box_get_active(GTK_COMBO_BOX(cb)) < 0)
        gtk_combo_box_set_active(GTK_COMBO_BOX(cb), 0);
}

static GtkWidget *page_options(void)
{
    GtkWidget *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    GtkWidget *grid = gtk_grid_new();
    GtkWidget *l;
    guint i;

    gtk_container_set_border_width(GTK_CONTAINER(v), 4);
    gtk_grid_set_row_spacing(GTK_GRID(grid), 10);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 12);

    {
        GtkWidget *top = gtk_label_new(NULL);
        gtk_label_set_markup(GTK_LABEL(top),
            "<span foreground='#D9AE63' size='small' weight='bold'>ПАРАМЕТРЫ</span>\n"
            "<span size='x-large' weight='light'>Куда и что устанавливаем</span>");
        gtk_widget_set_halign(top, GTK_ALIGN_START);
        gtk_box_pack_start(GTK_BOX(v), top, FALSE, FALSE, 0);
    }

    l = gtk_label_new("Диск для установки");
    gtk_widget_set_halign(l, GTK_ALIGN_START);
    gtk_grid_attach(GTK_GRID(grid), l, 0, 0, 1, 1);
    disk_combo = gtk_combo_box_text_new();
    for (i = 0; i < disks->len; i++) {
        Disk *d = g_ptr_array_index(disks, i);
        char *label = g_strdup_printf("%s  —  %.0f ГиБ, %s%s", d->dev,
                                      (double)d->mb / 1024.0, d->model,
                                      d->mounted ? " (смонтирован!)" : "");
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(disk_combo), label);
        g_free(label);
    }
    if (disks->len)
        gtk_combo_box_set_active(GTK_COMBO_BOX(disk_combo), 0);
    gtk_widget_set_hexpand(disk_combo, TRUE);
    gtk_grid_attach(GTK_GRID(grid), disk_combo, 1, 0, 1, 1);

    l = gtk_label_new("Имя компьютера");
    gtk_widget_set_halign(l, GTK_ALIGN_START);
    gtk_grid_attach(GTK_GRID(grid), l, 0, 1, 1, 1);
    host_entry = gtk_entry_new();
    gtk_entry_set_text(GTK_ENTRY(host_entry), "muskos");
    gtk_entry_set_max_length(GTK_ENTRY(host_entry), 63);
    gtk_widget_set_hexpand(host_entry, TRUE);
    gtk_grid_attach(GTK_GRID(grid), host_entry, 1, 1, 1, 1);

    l = gtk_label_new("Редакция");
    gtk_widget_set_halign(l, GTK_ALIGN_START);
    gtk_grid_attach(GTK_GRID(grid), l, 0, 2, 1, 1);
    edition_combo = gtk_combo_box_text_new();
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(edition_combo), "standard",
                              "Standard — рабочий стол и приложения");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(edition_combo), "white",
                              "White — только рабочий стол");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(edition_combo), "stream",
                              "Stream — для стримов и записи");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(edition_combo), "console",
                              "Console — без загрузки рабочего стола");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(edition_combo), "live",
                              "Live — как на носителе, без интернета");
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(edition_combo), "standard");
    gtk_widget_set_hexpand(edition_combo, TRUE);
    gtk_grid_attach(GTK_GRID(grid), edition_combo, 1, 2, 1, 1);

    l = gtk_label_new("ИИ-ассистент");
    gtk_widget_set_halign(l, GTK_ALIGN_START);
    gtk_grid_attach(GTK_GRID(grid), l, 0, 3, 1, 1);
    ai_combo = gtk_combo_box_text_new();
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(ai_combo), "cloud",
                              "Облачный — самый умный, нужен интернет");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(ai_combo), "local",
                              "Локальный — работает на этом компьютере");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(ai_combo), "none",
                              "Без ассистента — самый лёгкий");
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(ai_combo), "cloud");
    gtk_widget_set_hexpand(ai_combo, TRUE);
    gtk_grid_attach(GTK_GRID(grid), ai_combo, 1, 3, 1, 1);

    l = gtk_label_new("Часовой пояс");
    gtk_widget_set_halign(l, GTK_ALIGN_START);
    gtk_grid_attach(GTK_GRID(grid), l, 0, 4, 1, 1);
    tz_combo = gtk_combo_box_text_new();
    fill_timezones(GTK_COMBO_BOX_TEXT(tz_combo));
    gtk_widget_set_hexpand(tz_combo, TRUE);
    gtk_grid_attach(GTK_GRID(grid), tz_combo, 1, 4, 1, 1);

    {
        GtkWidget *card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
        GtkWidget *hint = gtk_label_new(
            "Установщик сотрёт выбранный диск и создаст загрузочный раздел. "
            "Рабочий стол ставится с носителя; Standard и Stream дополнительно "
            "скачивают приложения из Alpine (нужен интернет).");
        gtk_style_context_add_class(gtk_widget_get_style_context(card), "musk-card");
        gtk_box_pack_start(GTK_BOX(card), grid, FALSE, FALSE, 8);
        gtk_label_set_line_wrap(GTK_LABEL(hint), TRUE);
        gtk_label_set_xalign(GTK_LABEL(hint), 0.0f);
        gtk_style_context_add_class(gtk_widget_get_style_context(hint), "dim-label");
        gtk_box_pack_start(GTK_BOX(v), card, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(v), hint, FALSE, FALSE, 8);
    }
    g_signal_connect(disk_combo, "changed", G_CALLBACK(update_confirm), NULL);
    g_signal_connect(host_entry, "changed", G_CALLBACK(update_confirm), NULL);
    return v;
}

static GtkWidget *page_confirm(void)
{
    GtkWidget *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    GtkWidget *top = gtk_label_new(NULL);
    GtkWidget *card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    GtkWidget *icon = gtk_image_new_from_icon_name("dialog-warning-symbolic",
                                                   GTK_ICON_SIZE_DIALOG);
    gtk_container_set_border_width(GTK_CONTAINER(v), 4);
    gtk_label_set_markup(GTK_LABEL(top),
        "<span foreground='#D9AE63' size='small' weight='bold'>ПОДТВЕРЖДЕНИЕ</span>\n"
        "<span size='x-large' weight='light'>Проверьте параметры</span>");
    gtk_widget_set_halign(top, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(v), top, FALSE, FALSE, 0);

    confirm_label = gtk_label_new(NULL);
    gtk_label_set_line_wrap(GTK_LABEL(confirm_label), TRUE);
    gtk_label_set_xalign(GTK_LABEL(confirm_label), 0.0f);
    gtk_label_set_yalign(GTK_LABEL(confirm_label), 0.0f);
    gtk_widget_set_vexpand(confirm_label, TRUE);
    gtk_style_context_add_class(gtk_widget_get_style_context(card), "musk-card");
    gtk_box_pack_start(GTK_BOX(card), icon, FALSE, FALSE, 4);
    gtk_box_pack_start(GTK_BOX(card), confirm_label, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(v), card, TRUE, TRUE, 0);

    confirm_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(
        GTK_ENTRY(confirm_entry),
        "Введите имя компьютера для подтверждения");
    g_signal_connect(confirm_entry, "changed",
                     G_CALLBACK(on_confirm_changed), NULL);
    gtk_box_pack_start(GTK_BOX(v), confirm_entry, FALSE, FALSE, 0);
    return v;
}

static GtkWidget *page_progress(void)
{
    GtkWidget *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    GtkWidget *sw = gtk_scrolled_window_new(NULL, NULL);
    GtkWidget *row;

    gtk_container_set_border_width(GTK_CONTAINER(v), 4);

    row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    spinner = gtk_spinner_new();
    gtk_widget_set_valign(spinner, GTK_ALIGN_CENTER);
    gtk_box_pack_start(GTK_BOX(row), spinner, FALSE, FALSE, 0);
    status_label = gtk_label_new("Подготовка…");
    gtk_label_set_xalign(GTK_LABEL(status_label), 0.0f);
    gtk_widget_set_halign(status_label, GTK_ALIGN_START);
    percent_label = gtk_label_new(NULL);
    gtk_label_set_markup(GTK_LABEL(percent_label),
                         "<span size='x-large' weight='bold'>0%</span>");
    gtk_widget_set_halign(percent_label, GTK_ALIGN_END);
    gtk_box_pack_start(GTK_BOX(row), status_label, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(row), percent_label, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(v), row, FALSE, FALSE, 0);

    progress = gtk_progress_bar_new();
    gtk_progress_bar_set_pulse_step(GTK_PROGRESS_BAR(progress), 0.06);
    gtk_box_pack_start(GTK_BOX(v), progress, FALSE, FALSE, 0);

    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_AUTOMATIC,
                                   GTK_POLICY_AUTOMATIC);
    log_view = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(log_view), FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(log_view), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(log_view), TRUE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(log_view), GTK_WRAP_WORD_CHAR);
    gtk_container_add(GTK_CONTAINER(sw), log_view);
    gtk_box_pack_start(GTK_BOX(v), sw, TRUE, TRUE, 0);
    return v;
}

int main(int argc, char **argv)
{
    GtkWidget *root, *head, *sep, *bar, *spacer, *steps;
    GtkCssProvider *css;

    gtk_init(&argc, &argv);
    g_object_set(gtk_settings_get_default(),
                 "gtk-application-prefer-dark-theme", TRUE, NULL);

    if (geteuid() != 0) {
        GtkWidget *dlg = gtk_message_dialog_new(NULL, 0, GTK_MESSAGE_ERROR,
                                                GTK_BUTTONS_CLOSE,
            "Установщик нужно запускать от имени root.\n"
            "В live-системе MuskOS это уже так.");
        gtk_dialog_run(GTK_DIALOG(dlg));
        return 1;
    }

    scan_disks();

    window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(window), "Установка MuskOS");
    gtk_window_set_default_size(GTK_WINDOW(window), 900, 640);
    gtk_window_set_position(GTK_WINDOW(window), GTK_WIN_POS_CENTER);
    gtk_window_set_icon_from_file(GTK_WINDOW(window), ICON_BIG, NULL);
    g_signal_connect(window, "destroy", G_CALLBACK(on_destroy), NULL);

    root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_container_add(GTK_CONTAINER(window), root);

    head = head_row("Установка MuskOS",
                    "Несколько шагов — и система готова к работе.");
    gtk_style_context_add_class(gtk_widget_get_style_context(head), "musk-hero");
    gtk_container_set_border_width(GTK_CONTAINER(head), 22);
    {
        GtkWidget *brand = gtk_label_new(NULL);
        gtk_label_set_markup(GTK_LABEL(brand),
            "<span foreground='#D9AE63' size='small' weight='bold'>0.5.6 · RENEW</span>");
        gtk_widget_set_valign(brand, GTK_ALIGN_CENTER);
        gtk_box_pack_end(GTK_BOX(head), brand, FALSE, FALSE, 0);
    }
    gtk_box_pack_start(GTK_BOX(root), head, FALSE, FALSE, 0);

    /* step indicator */
    steps = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 22);
    gtk_container_set_border_width(GTK_CONTAINER(steps), 20);
    for (int i = 0; i < 3; i++) {
        step_labels[i] = gtk_label_new("");
        gtk_widget_set_halign(step_labels[i], GTK_ALIGN_START);
        gtk_box_pack_start(GTK_BOX(steps), step_labels[i], FALSE, FALSE, 0);
    }
    gtk_box_pack_start(GTK_BOX(root), steps, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root),
                       gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 0);

    stack = gtk_stack_new();
    gtk_stack_set_transition_type(GTK_STACK(stack), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
    gtk_stack_set_transition_duration(GTK_STACK(stack), 220);
    gtk_widget_set_margin_start(stack, 22);
    gtk_widget_set_margin_end(stack, 22);
    gtk_widget_set_margin_top(stack, 16);
    gtk_widget_set_margin_bottom(stack, 16);
    gtk_stack_add_named(GTK_STACK(stack), page_options(), "options");
    gtk_stack_add_named(GTK_STACK(stack), page_confirm(), "confirm");
    gtk_stack_add_named(GTK_STACK(stack), page_progress(), "progress");
    {
        GtkWidget *done = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
        GtkWidget *img = gtk_image_new_from_icon_name("emblem-ok-symbolic",
                                                      GTK_ICON_SIZE_DIALOG);
        GtkWidget *l = gtk_label_new(NULL);
        gtk_label_set_markup(GTK_LABEL(l),
            "<span size='xx-large' weight='light'>MuskOS установлена</span>\n\n"
            "<span foreground='#9AA5B5'>Извлеките установочный диск (в VirtualBox: "
            "Устройства → Оптические диски → Убрать диск)\nи нажмите «Перезагрузить».</span>");
        gtk_label_set_line_wrap(GTK_LABEL(l), TRUE);
        gtk_label_set_justify(GTK_LABEL(l), GTK_JUSTIFY_CENTER);
        gtk_widget_set_margin_top(img, 30);
        gtk_box_pack_start(GTK_BOX(done), img, FALSE, FALSE, 8);
        gtk_box_pack_start(GTK_BOX(done), l, FALSE, FALSE, 0);
        gtk_widget_set_valign(done, GTK_ALIGN_CENTER);
        gtk_stack_add_named(GTK_STACK(stack), done, "done");
    }
    gtk_box_pack_start(GTK_BOX(root), stack, TRUE, TRUE, 0);

    sep = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_box_pack_start(GTK_BOX(root), sep, FALSE, FALSE, 0);

    bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_container_set_border_width(GTK_CONTAINER(bar), 16);
    back_btn = gtk_button_new_with_label("Назад");
    cancel_btn = gtk_button_new_with_label("Отмена");
    next_btn = gtk_button_new_with_label("Далее");
    reboot_btn = gtk_button_new_with_label("Перезагрузить");
    gtk_style_context_add_class(gtk_widget_get_style_context(next_btn),
                                "suggested-action");
    gtk_widget_set_size_request(next_btn, 170, 40);
    gtk_widget_set_size_request(reboot_btn, 190, 40);
    g_signal_connect(back_btn, "clicked", G_CALLBACK(on_back), NULL);
    g_signal_connect(cancel_btn, "clicked", G_CALLBACK(on_cancel), NULL);
    g_signal_connect(next_btn, "clicked", G_CALLBACK(on_next), NULL);
    g_signal_connect(reboot_btn, "clicked", G_CALLBACK(on_reboot), NULL);
    gtk_box_pack_start(GTK_BOX(bar), back_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), cancel_btn, FALSE, FALSE, 0);
    spacer = gtk_label_new("");
    gtk_widget_set_hexpand(spacer, TRUE);
    gtk_box_pack_start(GTK_BOX(bar), spacer, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(bar), next_btn, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(bar), reboot_btn, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(root), bar, FALSE, FALSE, 0);

    css = gtk_css_provider_new();
    gtk_css_provider_load_from_data(css,
        "window, .background { background-color: #0B0E13; color: #F2F5FA; }"
        ".musk-hero {"
        "  background-image: linear-gradient(135deg, rgba(217,174,99,0.18),"
        "                    rgba(217,174,99,0.03) 52%, rgba(0,0,0,0));"
        "  border-bottom: 1px solid #242B36;"
        "}"
        ".musk-eyebrow { color: #D9AE63; font-size: 8pt; font-weight: 700; }"
        ".musk-card {"
        "  background-color: #12161D; border: 1px solid #242B36;"
        "  border-radius: 12px; padding: 16px;"
        "}"
        ".dim-label { color: rgba(242,245,250,0.55); }"
        "textview { font-family: monospace; font-size: 9pt;"
        "  background-color: #090C11; color: #C7D0DD; }"
        ".view, textview.view { background-color: #090C11; color: #C7D0DD; }"
        "scrolledwindow, viewport { background-color: #090C11; }"
        "combobox button { background-color: #0D1117; border: 1px solid #2A3240;"
        "  border-radius: 9px; padding: 6px 10px; }"
        "combobox button:hover { border-color: #D9AE63; }"
        "progressbar trough { background-color: #1A202A; border-radius: 7px;"
        "  min-height: 10px; }"
        "progressbar progress { background-image: linear-gradient(90deg,"
        "  #B98F49, #F2D49B); border-radius: 7px; min-height: 10px; }"
        "label { color: #F2F5FA; }"
        "button {"
        "  min-height: 24px; padding: 6px 14px; border-radius: 9px;"
        "  background-image: linear-gradient(180deg, #1A2029, #141922);"
        "  background-color: #161B23; border: 1px solid #2B3340;"
        "  color: #F2F5FA; box-shadow: none; text-shadow: none;"
        "}"
        "button:hover { background-image: linear-gradient(180deg, #202834, #181E28);"
        "  border-color: #3B4552; }"
        "button:active, button:checked { background-image: none;"
        "  background-color: #12171F; border-color: #D9AE63; }"
        "button:disabled { color: rgba(242,245,250,0.32); background-image: none;"
        "  background-color: #10141A; border-color: #1D2430; }"
        "button.suggested-action {"
        "  background-image: linear-gradient(180deg, #F0D199, #D9AE63);"
        "  background-color: #D9AE63; color: #181206; border: 1px solid #B98F49;"
        "  font-weight: 600; text-shadow: none;"
        "}"
        "button.suggested-action:hover {"
        "  background-image: linear-gradient(180deg, #F7DFB2, #E3BC75);"
        "}"
        "entry, spinbutton { min-height: 28px; padding: 5px 10px; border-radius: 9px;"
        "  background-color: #0D1117; border: 1px solid #2A3240; color: #F2F5FA;"
        "  caret-color: #D9AE63; box-shadow: none; }"
        "entry:focus, spinbutton:focus { border-color: #D9AE63; }"
        "menuitem { border-radius: 7px; padding: 6px 10px; }"
        "menuitem:hover { background-color: rgba(217,174,99,0.16); }"
        "scrolledwindow { border: 1px solid #242B36; border-radius: 10px; }",
        -1, NULL);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),
        GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);

    if (disks->len == 0) {
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(disk_combo),
                                       "Диски не найдены");
        gtk_widget_set_sensitive(next_btn, FALSE);
    }
    show_page("options");
    update_confirm();

    gtk_widget_show_all(window);
    gtk_widget_hide(reboot_btn);
    g_timeout_add(500, progress_tick, NULL);
    gtk_main();
    return 0;
}
