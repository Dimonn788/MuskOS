/* musk-calendar - per-day notes and reminders for MuskOS (GTK3)
 *
 * Notes are plain text files in ~/.config/muskos/calendar/YYYY-MM-DD.txt.
 * The calendar marks every day that has a note.  `musk-calendar --daemon`
 * runs in the session: when the system starts (or the date changes) and the
 * current day has a note, a small notification appears in the corner of the
 * screen - top or bottom, following the panel position.
 */
#include <gtk/gtk.h>
#include <glib/gstdio.h>
#include <string.h>
#include <stdlib.h>
#include <signal.h>
#include <unistd.h>
#include <time.h>

#define CONF_PATH "/etc/muskos/theme.conf"
#define ICON_BIG  "/usr/share/muskos/icons/calendar-128.png"

static GtkWidget *window;
static GtkWidget *month_label;
static GtkWidget *day_buttons[6][7];
static GtkWidget *date_label;
static GtkWidget *text_view;
static GtkWidget *status_label;
static char current_date[16];      /* YYYY-MM-DD of the loaded note */
static gboolean loading;
static guint save_id;
static char panel_pos[16] = "top";
static int panel_height = 46;

/* The month grid is drawn by hand: musl's strftime knows no Russian month or
 * weekday names, so GtkCalendar would always print "November" and "Sun". */
static const char *MONTHS_RU[12] = {
    "Январь", "Февраль", "Март", "Апрель", "Май", "Июнь",
    "Июль", "Август", "Сентябрь", "Октябрь", "Ноябрь", "Декабрь"
};
static const char *WEEKDAYS_RU[7] = { "Пн", "Вт", "Ср", "Чт", "Пт", "Сб", "Вс" };

static int view_year, view_month;   /* month shown in the grid, 0..11 */
static int sel_year, sel_month, sel_day;

/* ------------------------------------------------------------------ paths */
static char *notes_dir(void)
{
    return g_build_filename(g_get_user_config_dir(), "muskos", "calendar", NULL);
}

static char *note_path(const char *date)
{
    char *dir = notes_dir();
    char *name = g_strdup_printf("%s.txt", date);
    char *path = g_build_filename(dir, name, NULL);
    g_free(dir);
    g_free(name);
    return path;
}

static void date_of_tm(const struct tm *tm, char *buf, size_t len)
{
    g_snprintf(buf, len, "%04d-%02d-%02d", tm->tm_year + 1900, tm->tm_mon + 1,
               tm->tm_mday);
}

static void today(char *buf, size_t len)
{
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    date_of_tm(&tm, buf, len);
}

static void read_conf(void)
{
    char *data = NULL;
    if (!g_file_get_contents(CONF_PATH, &data, NULL, NULL))
        return;
    {
        char **lines = g_strsplit(data, "\n", -1);
        int i;
        for (i = 0; lines[i]; i++) {
            char *line = lines[i];
            char *eq;
            if (line[0] == '#' || !(eq = strchr(line, '=')))
                continue;
            *eq = 0;
            if (!strcmp(g_strstrip(line), "PANEL_POS"))
                g_strlcpy(panel_pos, g_strstrip(eq + 1), sizeof panel_pos);
            else if (!strcmp(g_strstrip(line), "PANEL_HEIGHT"))
                panel_height = atoi(g_strstrip(eq + 1));
        }
        g_strfreev(lines);
    }
    g_free(data);
    if (panel_height < 24 || panel_height > 120)
        panel_height = 46;
    if (strcmp(panel_pos, "bottom") != 0 && strcmp(panel_pos, "left") != 0 &&
        strcmp(panel_pos, "right") != 0)
        g_strlcpy(panel_pos, "top", sizeof panel_pos);
}

/* ------------------------------------------------------------------ notes */
static char *note_get(const char *date)
{
    char *path = note_path(date);
    char *data = NULL;
    if (!g_file_get_contents(path, &data, NULL, NULL))
        data = NULL;
    g_free(path);
    return data;
}

static void note_set(const char *date, const char *text)
{
    char *path = note_path(date);
    char *dir = notes_dir();
    char *copy = g_strdup(text ? text : "");
    char *trimmed = copy;

    while (*trimmed == ' ' || *trimmed == '\t' || *trimmed == '\n' ||
           *trimmed == '\r')
        trimmed++;
    if (!*trimmed) {
        g_unlink(path);
    } else {
        g_mkdir_with_parents(dir, 0700);
        g_file_set_contents(path, text, -1, NULL);
    }
    g_free(copy);
    g_free(dir);
    g_free(path);
}

static gboolean save_now(gpointer data)
{
    GtkTextBuffer *buf;
    GtkTextIter start, end;
    char *text;
    (void)data;

    save_id = 0;
    if (!current_date[0])
        return G_SOURCE_REMOVE;
    buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(text_view));
    gtk_text_buffer_get_bounds(buf, &start, &end);
    text = gtk_text_buffer_get_text(buf, &start, &end, FALSE);
    note_set(current_date, text);
    g_free(text);
    gtk_label_set_text(GTK_LABEL(status_label), "Сохранено");
    return G_SOURCE_REMOVE;
}

static void schedule_save(void)
{
    if (save_id)
        g_source_remove(save_id);
    save_id = g_timeout_add(700, save_now, NULL);
    gtk_label_set_text(GTK_LABEL(status_label), "…");
}

static void on_text_changed(GtkTextBuffer *buf, gpointer data)
{
    (void)buf;
    (void)data;
    if (loading)
        return;
    schedule_save();
}

/* ------------------------------------------------------------- month grid */
static int days_in_month(int year, int month)
{
    static const int dm[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (month == 1 && ((year % 4 == 0 && year % 100 != 0) || year % 400 == 0))
        return 29;
    return dm[month];
}

/* 0 = Monday ... 6 = Sunday (Sakamoto's algorithm). */
static int weekday_of(int year, int month, int day)
{
    static const int t[12] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    int y = year;
    if (month < 2)
        y -= 1;
    return ((y + y / 4 - y / 100 + y / 400 + t[month] + day) % 7 + 6) % 7;
}

static gboolean day_has_note(int year, int month, int day)
{
    char date[16];
    char *path;
    gboolean has;

    g_snprintf(date, sizeof date, "%04d-%02d-%02d", year, month, day);
    path = note_path(date);
    has = g_file_test(path, G_FILE_TEST_EXISTS);
    g_free(path);
    return has;
}

static void update_view(void)
{
    time_t t = time(NULL);
    struct tm tm;
    char title[64];
    int i, j, d, first, dim;

    localtime_r(&t, &tm);

    g_snprintf(title, sizeof title, "%s %d", MONTHS_RU[view_month], view_year);
    gtk_label_set_text(GTK_LABEL(month_label), title);

    dim = days_in_month(view_year, view_month);
    first = weekday_of(view_year, view_month, 1);
    d = 1 - first;
    for (j = 0; j < 6; j++) {
        for (i = 0; i < 7; i++, d++) {
            GtkWidget *b = day_buttons[j][i];
            GtkStyleContext *sc = gtk_widget_get_style_context(b);
            char label[8];

            gtk_style_context_remove_class(sc, "marked");
            gtk_style_context_remove_class(sc, "today");
            if (d < 1 || d > dim) {
                gtk_button_set_label(GTK_BUTTON(b), "");
                gtk_widget_set_sensitive(b, FALSE);
                gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(b), FALSE);
                continue;
            }
            gtk_widget_set_sensitive(b, TRUE);
            g_snprintf(label, sizeof label, "%d", d);
            gtk_button_set_label(GTK_BUTTON(b), label);
            gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(b),
                sel_year == view_year && sel_month == view_month && sel_day == d);
            if (tm.tm_year + 1900 == view_year && tm.tm_mon == view_month &&
                tm.tm_mday == d)
                gtk_style_context_add_class(sc, "today");
            if (day_has_note(view_year, view_month + 1, d))
                gtk_style_context_add_class(sc, "marked");
        }
    }
}

static void load_day(void)
{
    char date[16];
    char *text;
    GtkTextBuffer *buf;

    g_snprintf(date, sizeof date, "%04d-%02d-%02d", sel_year, sel_month + 1, sel_day);
    if (!strcmp(date, current_date))
        return;
    if (current_date[0] && save_id) {
        g_source_remove(save_id);
        save_now(NULL);
    }
    g_strlcpy(current_date, date, sizeof current_date);

    text = note_get(date);
    buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(text_view));
    loading = TRUE;
    gtk_text_buffer_set_text(buf, text ? text : "", -1);
    loading = FALSE;
    g_free(text);

    {
        char title[128];
        g_snprintf(title, sizeof title, "%02d.%02d.%04d", sel_day, sel_month + 1,
                   sel_year);
        gtk_label_set_text(GTK_LABEL(date_label), title);
    }
    gtk_label_set_text(GTK_LABEL(status_label), "Заметка для этого дня");
    update_view();
}

static void on_day_clicked(GtkToggleButton *b, gpointer data)
{
    const char *txt;
    (void)data;
    if (!gtk_toggle_button_get_active(b)) {
        /* a selected day cannot be unselected by clicking it again */
        gtk_toggle_button_set_active(b, TRUE);
        return;
    }
    txt = gtk_button_get_label(GTK_BUTTON(b));
    if (!txt || !*txt)
        return;
    sel_year = view_year;
    sel_month = view_month;
    sel_day = atoi(txt);
    load_day();
    update_view();
}

static void on_prev_month(GtkButton *b, gpointer data)
{
    (void)b;
    (void)data;
    if (--view_month < 0) {
        view_month = 11;
        view_year--;
    }
    update_view();
}

static void on_next_month(GtkButton *b, gpointer data)
{
    (void)b;
    (void)data;
    if (++view_month > 11) {
        view_month = 0;
        view_year++;
    }
    update_view();
}

static void on_today(GtkButton *b, gpointer data)
{
    time_t t = time(NULL);
    struct tm tm;
    (void)b;
    (void)data;
    localtime_r(&t, &tm);
    view_year = tm.tm_year + 1900;
    view_month = tm.tm_mon;
    sel_year = view_year;
    sel_month = view_month;
    sel_day = tm.tm_mday;
    update_view();
    load_day();
}

/* ------------------------------------------------------------------ daemon */
static gboolean toast_timeout(gpointer data)
{
    gtk_widget_destroy(GTK_WIDGET(data));
    return G_SOURCE_REMOVE;
}

static void on_toast_open(GtkButton *b, gpointer data)
{
    (void)b;
    g_spawn_command_line_async("musk-calendar", NULL);
    gtk_widget_destroy(GTK_WIDGET(data));
}

/* 2026-11-27 -> 27.11.2026 */
static void date_pretty(const char *iso, char *out, gsize n)
{
    if (strlen(iso) == 10 && iso[4] == '-' && iso[7] == '-')
        g_snprintf(out, n, "%.2s.%.2s.%.4s", iso + 8, iso + 5, iso);
    else
        g_strlcpy(out, iso, n);
}

static void show_toast(const char *date, const char *text)
{
    GtkWidget *win, *frame, *box, *head, *img, *labels, *title, *sub, *body;
    GtkWidget *bar, *open, *close;
    GdkPixbuf *pb;
    GdkScreen *scr = gdk_screen_get_default();
    int sw = gdk_screen_get_width(scr);
    int sh = gdk_screen_get_height(scr);
    int w = 380, h;

    win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_decorated(GTK_WINDOW(win), FALSE);
    gtk_window_set_resizable(GTK_WINDOW(win), FALSE);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(win), TRUE);
    gtk_window_set_skip_pager_hint(GTK_WINDOW(win), TRUE);
    gtk_window_set_keep_above(GTK_WINDOW(win), TRUE);
    gtk_window_set_type_hint(GTK_WINDOW(win), GDK_WINDOW_TYPE_HINT_NOTIFICATION);
    gtk_window_set_default_size(GTK_WINDOW(win), w, -1);

    frame = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(frame), "musk-toast");
    gtk_container_add(GTK_CONTAINER(win), frame);

    head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_container_set_border_width(GTK_CONTAINER(head), 12);
    pb = gdk_pixbuf_new_from_file_at_scale(ICON_BIG, 38, 38, TRUE, NULL);
    img = pb ? gtk_image_new_from_pixbuf(pb)
             : gtk_image_new_from_icon_name("x-office-calendar", GTK_ICON_SIZE_DND);
    if (pb)
        g_object_unref(pb);
    labels = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    title = gtk_label_new("Напоминание на сегодня");
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(title), "musk-toast-title");
    sub = gtk_label_new(date);
    gtk_widget_set_halign(sub, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(sub), "dim-label");
    gtk_box_pack_start(GTK_BOX(labels), title, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(labels), sub, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(head), img, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(head), labels, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(frame), head, FALSE, FALSE, 0);

    body = gtk_label_new(text);
    gtk_label_set_line_wrap(GTK_LABEL(body), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(body), 44);
    gtk_label_set_xalign(GTK_LABEL(body), 0.0f);
    gtk_widget_set_margin_start(body, 14);
    gtk_widget_set_margin_end(body, 14);
    gtk_widget_set_margin_top(body, 2);
    gtk_widget_set_margin_bottom(body, 8);
    gtk_box_pack_start(GTK_BOX(frame), body, FALSE, FALSE, 0);

    bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_container_set_border_width(GTK_CONTAINER(bar), 10);
    open = gtk_button_new_with_label("Открыть календарь");
    close = gtk_button_new_with_label("Закрыть");
    gtk_style_context_add_class(gtk_widget_get_style_context(open), "suggested-action");
    g_signal_connect(open, "clicked", G_CALLBACK(on_toast_open), win);
    g_signal_connect_swapped(close, "clicked", G_CALLBACK(gtk_widget_destroy), win);
    gtk_box_pack_start(GTK_BOX(bar), open, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(bar), close, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(frame), bar, FALSE, FALSE, 0);

    {
        GtkCssProvider *css = gtk_css_provider_new();
        gtk_css_provider_load_from_data(css,
            ".musk-toast { background-color: @theme_bg_color;"
            " border: 1px solid @borders; border-radius: 10px; }"
            ".musk-toast-title { font-weight: bold; }", -1, NULL);
        gtk_style_context_add_provider_for_screen(scr, GTK_STYLE_PROVIDER(css),
                                                  GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        g_object_unref(css);
    }

    gtk_widget_show_all(win);
    h = 160;
    if (!strcmp(panel_pos, "bottom"))
        gtk_window_move(GTK_WINDOW(win), sw - w - 16, sh - panel_height - h - 16);
    else if (!strcmp(panel_pos, "left"))
        gtk_window_move(GTK_WINDOW(win), panel_height + 16, sh - h - 16);
    else if (!strcmp(panel_pos, "right"))
        gtk_window_move(GTK_WINDOW(win), sw - panel_height - w - 16, sh - h - 16);
    else
        gtk_window_move(GTK_WINDOW(win), sw - w - 16, panel_height + 16);
    g_timeout_add_seconds(20, toast_timeout, win);
}

static gboolean check_reminder(gpointer data)
{
    char date[16];
    char pretty[24];
    char *text;
    char stamp[64];
    (void)data;

    today(date, sizeof date);
    text = note_get(date);
    if (text) {
        g_strstrip(text);
        if (*text) {
            g_snprintf(stamp, sizeof stamp, "/tmp/musk-reminder-%s", date);
            if (!g_file_test(stamp, G_FILE_TEST_EXISTS)) {
                date_pretty(date, pretty, sizeof pretty);
                show_toast(pretty, text);
                g_file_set_contents(stamp, "shown", -1, NULL);
            }
        }
        g_free(text);
    }
    return G_SOURCE_CONTINUE;
}

static int run_daemon(void)
{
    read_conf();
    check_reminder(NULL);
    g_timeout_add_seconds(20, check_reminder, NULL);
    gtk_main();
    return 0;
}

/* ------------------------------------------------------------------ window */
static void on_destroy(GtkWidget *w, gpointer data)
{
    char *pid;
    (void)w;
    (void)data;
    if (save_id) {
        g_source_remove(save_id);
        save_now(NULL);
    }
    pid = g_build_filename(g_get_tmp_dir(), "musk-calendar.pid", NULL);
    g_unlink(pid);
    g_free(pid);
    gtk_main_quit();
}

static gboolean already_running(void)
{
    char *pidpath = g_build_filename(g_get_tmp_dir(), "musk-calendar.pid", NULL);
    char *data = NULL;
    gboolean running = FALSE;
    if (g_file_get_contents(pidpath, &data, NULL, NULL)) {
        pid_t pid = (pid_t)atoi(data);
        if (pid > 0 && kill(pid, 0) == 0)
            running = TRUE;
        g_free(data);
    }
    if (!running) {
        char buf[32];
        g_snprintf(buf, sizeof buf, "%d", (int)getpid());
        g_file_set_contents(pidpath, buf, -1, NULL);
    }
    g_free(pidpath);
    return running;
}

static GtkWidget *section_label(const char *text)
{
    GtkWidget *l = gtk_label_new(NULL);
    char *m = g_strdup_printf("<b>%s</b>", text);
    gtk_label_set_markup(GTK_LABEL(l), m);
    gtk_widget_set_halign(l, GTK_ALIGN_START);
    g_free(m);
    return l;
}

static int run_gui(int argc, char **argv)
{
    GtkWidget *root, *head, *texts, *title, *sub, *icon, *body, *left, *right;
    GtkWidget *sw, *today_btn, *hint, *sep;
    GtkWidget *cal_head, *prev_btn, *next_btn, *wd_grid, *days_grid;
    GdkPixbuf *pb;
    GtkTextBuffer *buf;
    int i, j;

    if (already_running())
        return 0;

    window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(window), "Календарь MuskOS");
    gtk_window_set_default_size(GTK_WINDOW(window), 840, 560);
    gtk_window_set_position(GTK_WINDOW(window), GTK_WIN_POS_CENTER);
    gtk_window_set_icon_from_file(GTK_WINDOW(window), ICON_BIG, NULL);
    g_signal_connect(window, "destroy", G_CALLBACK(on_destroy), NULL);

    root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_container_add(GTK_CONTAINER(window), root);

    head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14);
    gtk_container_set_border_width(GTK_CONTAINER(head), 16);
    pb = gdk_pixbuf_new_from_file_at_scale(ICON_BIG, 44, 44, TRUE, NULL);
    icon = pb ? gtk_image_new_from_pixbuf(pb)
              : gtk_image_new_from_icon_name("x-office-calendar", GTK_ICON_SIZE_DIALOG);
    if (pb)
        g_object_unref(pb);
    gtk_widget_set_valign(icon, GTK_ALIGN_CENTER);
    texts = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    title = gtk_label_new(NULL);
    gtk_label_set_markup(GTK_LABEL(title),
                         "<span size='x-large' weight='bold'>Календарь</span>");
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    sub = gtk_label_new("Заметки по дням и напоминания при входе");
    gtk_widget_set_halign(sub, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(sub), "dim-label");
    gtk_box_pack_start(GTK_BOX(texts), title, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(texts), sub, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(head), icon, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(head), texts, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(root), head, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root),
                       gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 0);

    body = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 16);
    gtk_container_set_border_width(GTK_CONTAINER(body), 18);
    gtk_box_pack_start(GTK_BOX(root), body, TRUE, TRUE, 0);

    left = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);

    month_label = gtk_label_new("");
    gtk_style_context_add_class(gtk_widget_get_style_context(month_label),
                                "musk-cal-head");
    prev_btn = gtk_button_new_with_label("‹");
    next_btn = gtk_button_new_with_label("›");
    gtk_widget_set_size_request(prev_btn, 34, -1);
    gtk_widget_set_size_request(next_btn, 34, -1);
    g_signal_connect(prev_btn, "clicked", G_CALLBACK(on_prev_month), NULL);
    g_signal_connect(next_btn, "clicked", G_CALLBACK(on_next_month), NULL);
    cal_head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_box_pack_start(GTK_BOX(cal_head), prev_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(cal_head), month_label, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(cal_head), next_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(left), cal_head, FALSE, FALSE, 0);

    wd_grid = gtk_grid_new();
    gtk_grid_set_column_homogeneous(GTK_GRID(wd_grid), TRUE);
    gtk_grid_set_column_spacing(GTK_GRID(wd_grid), 2);
    for (i = 0; i < 7; i++) {
        GtkWidget *l = gtk_label_new(WEEKDAYS_RU[i]);
        gtk_style_context_add_class(gtk_widget_get_style_context(l), "musk-cal-wd");
        gtk_grid_attach(GTK_GRID(wd_grid), l, i, 0, 1, 1);
    }
    gtk_box_pack_start(GTK_BOX(left), wd_grid, FALSE, FALSE, 0);

    days_grid = gtk_grid_new();
    gtk_grid_set_column_homogeneous(GTK_GRID(days_grid), TRUE);
    gtk_grid_set_row_homogeneous(GTK_GRID(days_grid), TRUE);
    gtk_grid_set_column_spacing(GTK_GRID(days_grid), 2);
    gtk_grid_set_row_spacing(GTK_GRID(days_grid), 2);
    for (j = 0; j < 6; j++) {
        for (i = 0; i < 7; i++) {
            GtkWidget *b = gtk_toggle_button_new_with_label("");
            gtk_button_set_relief(GTK_BUTTON(b), GTK_RELIEF_NONE);
            gtk_style_context_add_class(gtk_widget_get_style_context(b),
                                        "musk-cal-day");
            g_signal_connect(b, "clicked", G_CALLBACK(on_day_clicked), NULL);
            gtk_grid_attach(GTK_GRID(days_grid), b, i, j, 1, 1);
            day_buttons[j][i] = b;
        }
    }
    gtk_widget_set_size_request(days_grid, 296, -1);
    gtk_box_pack_start(GTK_BOX(left), days_grid, FALSE, FALSE, 0);

    today_btn = gtk_button_new_with_label("Сегодня");
    g_signal_connect(today_btn, "clicked", G_CALLBACK(on_today), NULL);
    gtk_widget_set_halign(today_btn, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(left), today_btn, FALSE, FALSE, 0);

    hint = gtk_label_new("Дни с заметками выделены цветом.\n"
                         "В день заметки при входе появится\n"
                         "уведомление в углу экрана.");
    gtk_label_set_xalign(GTK_LABEL(hint), 0.0f);
    gtk_style_context_add_class(gtk_widget_get_style_context(hint), "dim-label");
    gtk_box_pack_start(GTK_BOX(left), hint, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(body), left, FALSE, FALSE, 0);

    sep = gtk_separator_new(GTK_ORIENTATION_VERTICAL);
    gtk_box_pack_start(GTK_BOX(body), sep, FALSE, FALSE, 0);

    right = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_hexpand(right, TRUE);
    date_label = gtk_label_new("—");
    gtk_widget_set_halign(date_label, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(date_label),
                                "musk-calendar-date");
    gtk_box_pack_start(GTK_BOX(right), date_label, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(right), section_label("Заметка"), FALSE, FALSE, 0);

    sw = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER,
                                   GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(sw), GTK_SHADOW_IN);
    text_view = gtk_text_view_new();
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(text_view), GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(text_view), 8);
    gtk_text_view_set_right_margin(GTK_TEXT_VIEW(text_view), 8);
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(text_view), 8);
    gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(text_view), 8);
    buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(text_view));
    g_signal_connect(buf, "changed", G_CALLBACK(on_text_changed), NULL);
    gtk_container_add(GTK_CONTAINER(sw), text_view);
    gtk_box_pack_start(GTK_BOX(right), sw, TRUE, TRUE, 0);

    status_label = gtk_label_new("Заметка для этого дня");
    gtk_label_set_xalign(GTK_LABEL(status_label), 0.0f);
    gtk_style_context_add_class(gtk_widget_get_style_context(status_label),
                                "dim-label");
    gtk_box_pack_start(GTK_BOX(right), status_label, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(body), right, TRUE, TRUE, 0);

    {
        GtkCssProvider *css = gtk_css_provider_new();
        gtk_css_provider_load_from_data(css,
            ".musk-calendar-date { font-size: 16pt; font-weight: bold; }"
            ".musk-cal-head { font-size: 13pt; font-weight: bold; }"
            ".musk-cal-wd { font-size: 9pt; color: alpha(currentColor, 0.65); }"
            ".musk-cal-day { padding: 2px 0; min-height: 28px; }"
            ".musk-cal-day.today { background-color: alpha(@theme_selected_bg_color, 0.22);"
            " border-radius: 5px; }"
            ".musk-cal-day.marked { color: @theme_selected_bg_color;"
            " font-weight: bold; }", -1, NULL);
        gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),
            GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        g_object_unref(css);
    }

    gtk_widget_show_all(window);
    on_today(NULL, NULL);
    gtk_widget_grab_focus(text_view);
    gtk_main();
    return 0;
}

int main(int argc, char **argv)
{
    gboolean daemon = FALSE;
    int i;

    for (i = 1; i < argc; i++)
        if (!strcmp(argv[i], "--daemon") || !strcmp(argv[i], "-d"))
            daemon = TRUE;

    gtk_init(&argc, &argv);
    if (daemon)
        return run_daemon();
    return run_gui(argc, argv);
}
