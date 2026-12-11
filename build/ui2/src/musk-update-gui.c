/* musk-update-gui - small GTK front-end for "musk-update".
 *
 * It only runs the shell updater (which does the network, SHA-256 and
 * backup work) and streams its output, so the GUI itself stays tiny and
 * safe.  No internet connection is required to open it. */
#include <gtk/gtk.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>

#define LOGO "/usr/share/muskos/icons/logo-gold-128.png"

static GtkWidget *window;
static GtkWidget *status_label;
static GtkWidget *detail_label;
static GtkWidget *log_view;
static GtkWidget *check_btn;
static GtkWidget *install_btn;
static GtkWidget *spinner;
static GPid child_pid;
static gboolean running;
static gboolean installing;
static gboolean update_available;
static char line_buf[4096];
static size_t line_buf_len;

static char *read_version(void)
{
    char *data = NULL;
    if (g_file_get_contents("/etc/muskos/version", &data, NULL, NULL)) {
        g_strstrip(data);
        if (*data)
            return data;
        g_free(data);
    }
    if (g_file_get_contents("/etc/os-release", &data, NULL, NULL)) {
        char **lines = g_strsplit(data, "\n", -1);
        for (int i = 0; lines[i]; i++) {
            if (g_str_has_prefix(lines[i], "VERSION_ID=")) {
                char *v = g_strdup(lines[i] + 11);
                g_strdelimit(v, "\"", ' ');
                g_strstrip(v);
                g_strfreev(lines);
                g_free(data);
                return v;
            }
        }
        g_strfreev(lines);
        g_free(data);
    }
    return g_strdup("0.0");
}

static void append_log(const char *text)
{
    GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(log_view));
    GtkTextIter end;
    gtk_text_buffer_get_end_iter(buf, &end);
    gtk_text_buffer_insert(buf, &end, text, -1);
    gtk_text_buffer_get_end_iter(buf, &end);
    GtkTextMark *mark = gtk_text_buffer_create_mark(buf, NULL, &end, FALSE);
    gtk_text_view_scroll_mark_onscreen(GTK_TEXT_VIEW(log_view), mark);
    gtk_text_buffer_delete_mark(buf, mark);
}

static void set_status(const char *text)
{
    gtk_label_set_text(GTK_LABEL(status_label), text);
}

static void update_buttons(void)
{
    gtk_widget_set_sensitive(check_btn, !running);
    gtk_widget_set_sensitive(install_btn, !running && update_available);
    if (running && !installing)
        gtk_spinner_start(GTK_SPINNER(spinner));
    else
        gtk_spinner_stop(GTK_SPINNER(spinner));
}

static gboolean on_output(GIOChannel *ch, GIOCondition cond, gpointer data)
{
    char buf[2048];
    gsize got = 0;
    GError *err = NULL;
    GIOStatus st;
    (void)cond;
    (void)data;

    st = g_io_channel_read_chars(ch, buf, sizeof buf - 1, &got, &err);
    if (st == G_IO_STATUS_NORMAL && got > 0) {
        buf[got] = 0;
        append_log(buf);
        for (gsize i = 0; i < got; i++) {
            char c = buf[i];
            if (c == '\n' || c == '\r') {
                if (line_buf_len) {
                    line_buf[line_buf_len] = 0;
                    if (strstr(line_buf, "Доступно обновление"))
                        update_available = TRUE;
                    if (strstr(line_buf, "Обновлений нет"))
                        update_available = FALSE;
                    if (strstr(line_buf, "MuskOS обновлена")) {
                        set_status("Система обновлена");
                        gtk_label_set_text(GTK_LABEL(detail_label),
                            "Перезагрузите компьютер, чтобы применились все изменения.");
                        update_available = FALSE;
                    }
                    line_buf_len = 0;
                }
            } else if (line_buf_len < sizeof line_buf - 1) {
                line_buf[line_buf_len++] = c;
            }
        }
        update_buttons();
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
    installing = FALSE;
    {
        int code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
        if (code == 0) {
            if (update_available) {
                set_status("Доступно обновление");
            } else {
                set_status("Проверка завершена");
                gtk_label_set_text(GTK_LABEL(detail_label),
                                   "Установлена последняя версия.");
            }
        } else if (code == 2) {
            update_available = FALSE;
            set_status("Обновлений нет");
            gtk_label_set_text(GTK_LABEL(detail_label),
                               "Установлена последняя версия MuskOS.");
        } else {
            set_status("Не удалось выполнить операцию");
            append_log("\nОперация завершилась с ошибкой. Журнал: /var/log/musk-update.log\n");
        }
    }
    update_buttons();
}

static void run_update(const char *action)
{
    if (running)
        return;
    gchar *argv[6];
    int n = 0;
    GError *err = NULL;
    gint out_fd = -1, err_fd = -1;
    GIOChannel *ch;

    argv[n++] = (gchar *)"musk-update";
    argv[n++] = (gchar *)action;
    argv[n] = NULL;

    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(log_view)), "", -1);
    append_log(action && !strcmp(action, "install")
               ? "Запуск установки обновления…\n\n"
               : "Проверка обновлений…\n\n");
    update_available = FALSE;
    installing = !strcmp(action, "install");
    running = TRUE;
    line_buf_len = 0;
    set_status(installing ? "Установка обновления…" : "Проверка обновлений…");
    gtk_label_set_text(GTK_LABEL(detail_label),
                       installing ? "Не выключайте компьютер." :
                       "Это займёт несколько секунд.");
    update_buttons();

    if (!g_spawn_async_with_pipes(NULL, argv, NULL,
            G_SPAWN_SEARCH_PATH | G_SPAWN_DO_NOT_REAP_CHILD,
            NULL, NULL, &child_pid, NULL, &out_fd, &err_fd, &err)) {
        append_log("Не удалось запустить musk-update: ");
        append_log(err ? err->message : "неизвестная ошибка");
        append_log("\n");
        if (err)
            g_error_free(err);
        running = FALSE;
        set_status("Ошибка запуска обновления");
        update_buttons();
        return;
    }
    if (out_fd >= 0) {
        ch = g_io_channel_unix_new(out_fd);
        g_io_channel_set_encoding(ch, NULL, NULL);
        g_io_add_watch(ch, G_IO_IN | G_IO_HUP, on_output, NULL);
    }
    if (err_fd >= 0) {
        ch = g_io_channel_unix_new(err_fd);
        g_io_channel_set_encoding(ch, NULL, NULL);
        g_io_add_watch(ch, G_IO_IN | G_IO_HUP, on_output, NULL);
    }
    g_child_watch_add(child_pid, on_child_exit, NULL);
}

static void on_check(GtkButton *b, gpointer data)
{
    (void)b;
    (void)data;
    run_update("check");
}

static void on_install(GtkButton *b, gpointer data)
{
    (void)b;
    (void)data;
    run_update("install");
}

static gboolean check_idle(gpointer data)
{
    (void)data;
    on_check(NULL, NULL);
    return FALSE;
}

static void on_destroy(GtkWidget *w, gpointer data)
{
    (void)w;
    (void)data;
    if (running && child_pid > 0) {
        kill(child_pid, SIGTERM);
        g_usleep(300000);
        kill(child_pid, SIGKILL);
    }
    gtk_main_quit();
}

int main(int argc, char **argv)
{
    GtkWidget *root, *hero, *hbox, *titles, *body, *card, *sw, *bar;
    GtkCssProvider *css;
    char *ver;
    char sub[256];

    gtk_init(&argc, &argv);
    g_object_set(gtk_settings_get_default(),
                 "gtk-application-prefer-dark-theme", TRUE, NULL);
    ver = read_version();

    window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(window), "Обновления MuskOS");
    gtk_window_set_default_size(GTK_WINDOW(window), 680, 520);
    gtk_window_set_position(GTK_WINDOW(window), GTK_WIN_POS_CENTER);
    gtk_window_set_icon_from_file(GTK_WINDOW(window), LOGO, NULL);
    g_signal_connect(window, "destroy", G_CALLBACK(on_destroy), NULL);

    root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_container_add(GTK_CONTAINER(window), root);

    hero = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14);
    gtk_style_context_add_class(gtk_widget_get_style_context(hero), "musk-hero");
    gtk_container_set_border_width(GTK_CONTAINER(hero), 18);
    {
        GdkPixbuf *pb = gdk_pixbuf_new_from_file_at_scale(LOGO, 46, 46, TRUE, NULL);
        GtkWidget *img = pb ? gtk_image_new_from_pixbuf(pb)
                            : gtk_image_new_from_icon_name("system-software-update",
                                                           GTK_ICON_SIZE_DIALOG);
        if (pb) g_object_unref(pb);
        gtk_box_pack_start(GTK_BOX(hero), img, FALSE, FALSE, 0);
    }
    titles = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
    {
        GtkWidget *eyebrow = gtk_label_new("MUSKOS · ОБНОВЛЕНИЯ");
        GtkWidget *title = gtk_label_new("Система обновлений");
        gtk_style_context_add_class(gtk_widget_get_style_context(eyebrow), "musk-eyebrow");
        gtk_widget_set_halign(eyebrow, GTK_ALIGN_START);
        gtk_widget_set_halign(title, GTK_ALIGN_START);
        gtk_box_pack_start(GTK_BOX(titles), eyebrow, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(titles), title, FALSE, FALSE, 0);
    }
    gtk_box_pack_start(GTK_BOX(hero), titles, TRUE, TRUE, 0);
    {
        GtkWidget *chip = gtk_label_new(NULL);
        g_snprintf(sub, sizeof sub, "<span foreground='#D9AE63' size='small'>%s</span>", ver);
        gtk_label_set_markup(GTK_LABEL(chip), sub);
        gtk_widget_set_valign(chip, GTK_ALIGN_CENTER);
        gtk_box_pack_end(GTK_BOX(hero), chip, FALSE, FALSE, 0);
    }
    gtk_box_pack_start(GTK_BOX(root), hero, FALSE, FALSE, 0);

    body = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_container_set_border_width(GTK_CONTAINER(body), 18);
    gtk_box_pack_start(GTK_BOX(root), body, TRUE, TRUE, 0);

    card = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_style_context_add_class(gtk_widget_get_style_context(card), "musk-card");
    spinner = gtk_spinner_new();
    gtk_widget_set_valign(spinner, GTK_ALIGN_CENTER);
    gtk_box_pack_start(GTK_BOX(card), spinner, FALSE, FALSE, 0);
    hbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 3);
    status_label = gtk_label_new("Проверка обновлений…");
    detail_label = gtk_label_new("Канал stable · musk-update check");
    gtk_widget_set_halign(status_label, GTK_ALIGN_START);
    gtk_widget_set_halign(detail_label, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(detail_label), "dim-label");
    gtk_box_pack_start(GTK_BOX(hbox), status_label, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hbox), detail_label, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(card), hbox, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(body), card, FALSE, FALSE, 0);

    sw = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_AUTOMATIC,
                                   GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(sw, TRUE);
    log_view = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(log_view), FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(log_view), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(log_view), TRUE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(log_view), GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(log_view), 10);
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(log_view), 8);
    gtk_container_add(GTK_CONTAINER(sw), log_view);
    gtk_box_pack_start(GTK_BOX(body), sw, TRUE, TRUE, 0);

    bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_container_set_border_width(GTK_CONTAINER(bar), 16);
    check_btn = gtk_button_new_with_label("Проверить снова");
    install_btn = gtk_button_new_with_label("Установить обновление");
    gtk_style_context_add_class(gtk_widget_get_style_context(install_btn),
                                "suggested-action");
    gtk_widget_set_size_request(install_btn, 210, 40);
    gtk_widget_set_sensitive(install_btn, FALSE);
    g_signal_connect(check_btn, "clicked", G_CALLBACK(on_check), NULL);
    g_signal_connect(install_btn, "clicked", G_CALLBACK(on_install), NULL);
    gtk_box_pack_start(GTK_BOX(bar), check_btn, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(bar), install_btn, FALSE, FALSE, 0);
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
        ".musk-card { background-color: #12161D; border: 1px solid #242B36;"
        "  border-radius: 12px; padding: 14px; }"
        ".dim-label { color: rgba(242,245,250,0.55); }"
        "label { color: #F2F5FA; }"
        "textview { background-color: #090C11; color: #C7D0DD; font-size: 9pt; }"
        ".view, textview.view { background-color: #090C11; color: #C7D0DD; }"
        "scrolledwindow, viewport { background-color: #090C11; }"
        "button {"
        "  min-height: 24px; padding: 6px 14px; border-radius: 9px;"
        "  background-image: linear-gradient(180deg, #1A2029, #141922);"
        "  background-color: #161B23; border: 1px solid #2B3340;"
        "  color: #F2F5FA; box-shadow: none; text-shadow: none;"
        "}"
        "button:hover { background-image: linear-gradient(180deg, #202834, #181E28);"
        "  border-color: #3B4552; }"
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
        "scrolledwindow { border: 1px solid #242B36; border-radius: 10px; }",
        -1, NULL);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),
        GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);

    gtk_widget_show_all(window);
    update_buttons();
    g_idle_add(check_idle, NULL);
    gtk_main();
    g_free(ver);
    return 0;
}
