/* musk-start - MuskOS application menu (GTK3)
 *
 * A Windows-style start menu: a search box, a row of pinned tiles, a list of
 * every installed application and power buttons (reboot / shut down) at the
 * bottom.  Launched by the panel's first button (musk-menu) and toggles itself
 * off when invoked again.
 */
#include <gtk/gtk.h>
#include <glib/gstdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <signal.h>
#include <time.h>

#include <gdk/gdkx.h>
#include <X11/Xlib.h>
#include <X11/keysym.h>

#define CONF_PATH "/etc/muskos/theme.conf"
#define ICON_DIR  "/usr/share/muskos/icons"

typedef struct {
    char *name;
    char *exec;
    char *icon;
    char *path;
    gboolean terminal;
} App;

static GPtrArray *apps;
static GtkWidget *window;
static GtkWidget *listbox;
static GtkWidget *search_entry;
static char panel_pos[16] = "top";
static int panel_height = 44;
static int theme_dark = 1;
static int animations = 1;
static char accent_hex[8] = "#D9AE63";

/* ------------------------------------------------------------------ files */
static char *read_file(const char *path)
{
    char *data = NULL;
    gsize len = 0;
    if (g_file_get_contents(path, &data, &len, NULL)) {
        g_strstrip(data);
        return data;
    }
    return NULL;
}

static void write_file(const char *path, const char *text)
{
    g_file_set_contents(path, text, -1, NULL);
}

static void ensure_cache_dir(void)
{
    char *d = g_strdup(g_get_user_cache_dir());
    g_mkdir_with_parents(d, 0700);
    g_free(d);
}

static char *pid_path(void)
{
    /* /tmp is a tmpfs: a stale PID from a previous boot must never be reused. */
    return g_build_filename(g_get_tmp_dir(), "musk-start.pid", NULL);
}

static char *last_path(void)
{
    /* Monotonic time restarts at boot, so the cooldown stamp also lives in /tmp. */
    return g_build_filename(g_get_tmp_dir(), "musk-start.last", NULL);
}

/* ------------------------------------------------------------------ theme */
static void load_theme_conf(void)
{
    char *data = read_file(CONF_PATH);
    char **lines;
    int i;

    if (!data)
        return;
    lines = g_strsplit(data, "\n", -1);
    for (i = 0; lines[i]; i++) {
        char *line = lines[i];
        char *eq;
        char *key;
        char *val;
        if (line[0] == '#' || !strchr(line, '='))
            continue;
        eq = strchr(line, '=');
        *eq = 0;
        key = g_strstrip(line);
        val = g_strstrip(eq + 1);
        if (!strcmp(key, "PANEL_POS"))
            g_strlcpy(panel_pos, val, sizeof panel_pos);
        else if (!strcmp(key, "PANEL_HEIGHT")) {
            int h = atoi(val);
            if (h >= 24 && h <= 96)
                panel_height = h;
        } else if (!strcmp(key, "THEME")) {
            theme_dark = strcmp(val, "light") != 0;
        } else if (!strcmp(key, "ANIMATIONS")) {
            animations = atoi(val) != 0;
        } else if (!strcmp(key, "ACCENT") && val[0] == '#' && strlen(val) == 7) {
            g_strlcpy(accent_hex, val, sizeof accent_hex);
        }
    }
    g_strfreev(lines);
    g_free(data);
}

/* ------------------------------------------------------------------ icons */
static GdkPixbuf *resolve_icon(const char *icon, int size)
{
    GdkPixbuf *pb = NULL;
    GtkIconTheme *theme;

    if (!icon || !*icon)
        icon = "application-x-executable";

    if (g_path_is_absolute(icon)) {
        pb = gdk_pixbuf_new_from_file_at_scale(icon, size, size, TRUE, NULL);
    } else {
        char *p = g_strdup_printf(ICON_DIR "/%s.png", icon);
        if (g_file_test(p, G_FILE_TEST_EXISTS))
            pb = gdk_pixbuf_new_from_file_at_scale(p, size, size, TRUE, NULL);
        g_free(p);
        if (!pb) {
            p = g_strdup_printf(ICON_DIR "/%s-128.png", icon);
            if (g_file_test(p, G_FILE_TEST_EXISTS))
                pb = gdk_pixbuf_new_from_file_at_scale(p, size, size, TRUE, NULL);
            g_free(p);
        }
    }

    theme = gtk_icon_theme_get_default();
    if (!pb)
        pb = gtk_icon_theme_load_icon(theme, icon, size, GTK_ICON_LOOKUP_FORCE_SIZE, NULL);
    if (!pb)
        pb = gtk_icon_theme_load_icon(theme, "application-x-executable", size,
                                      GTK_ICON_LOOKUP_FORCE_SIZE, NULL);
    return pb;
}

/* ------------------------------------------------------------------ apps */
static void app_free(App *a)
{
    if (!a)
        return;
    g_free(a->name);
    g_free(a->exec);
    g_free(a->icon);
    g_free(a->path);
    g_free(a);
}

/* Programs that belong to the system itself and would only confuse people
 * in the menu (they are still available from a terminal). */
static gboolean is_system_only(const char *exec, const char *name)
{
    static const char *skip[] = {
        "musk-x11", "musk-setup", "musk-net", "musk-mount", "musk-install",
        "musk-boot", "musk-session", "muskdesk", "musk-apply-theme",
        "musk-pin", "musk-power", "musk-open", "musk-gpu",
        /* desktop internals: the panel already has buttons for these */
        "rofi", "tint2", "openbox", "uxterm", "xterm", "avahi",
        "gtk3-demo", "gtk3-widget-factory", "gtk3-icon-browser", NULL
    };
    int i;
    for (i = 0; skip[i]; i++) {
        if (strstr(exec, skip[i]))
            return TRUE;
    }
    (void)name;
    return FALSE;
}

static char *strip_field_codes(const char *exec)
{
    GString *out = g_string_new(NULL);
    const char *p;

    for (p = exec; *p; p++) {
        if (*p == '%' && p[1]) {
            if (p[1] == '%') {
                g_string_append_c(out, '%');
                p++;
            } else {
                p++; /* drop %f, %U, %i, ... */
            }
        } else {
            g_string_append_c(out, *p);
        }
    }
    return g_string_free(out, FALSE);
}

static void launch_app(App *app)
{
    char *clean;
    gchar **argv = NULL;
    gint argc = 0;
    GError *err = NULL;

    if (!app)
        return;
    clean = strip_field_codes(app->exec);
    if (g_shell_parse_argv(clean, &argc, &argv, &err) && argc > 0) {
        if (app->terminal) {
            gchar **nargv = g_new0(gchar *, argc + 3);
            gint i;
            nargv[0] = g_strdup("xterm");
            nargv[1] = g_strdup("-e");
            for (i = 0; i < argc; i++)
                nargv[i + 2] = g_strdup(argv[i]);
            nargv[argc + 2] = NULL;
            g_spawn_async(NULL, nargv, NULL, G_SPAWN_SEARCH_PATH,
                          NULL, NULL, NULL, NULL);
            g_strfreev(nargv);
        } else {
            g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH,
                          NULL, NULL, NULL, NULL);
        }
        g_strfreev(argv);
    }
    if (err)
        g_error_free(err);
    g_free(clean);
}

static void on_open_item(GtkMenuItem *mi, gpointer data)
{
    (void)mi;
    launch_app((App *)data);
    gtk_main_quit();
}

static void add_app_from_file(const char *path, GHashTable *seen){
    GKeyFile *kf = g_key_file_new();
    char *type;
    char *tryexec;
    char *name;
    char *exec;
    char *icon;
    gboolean terminal;
    App *app;

    if (!g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, NULL)) {
        g_key_file_free(kf);
        return;
    }
    if (g_key_file_get_boolean(kf, "Desktop Entry", "NoDisplay", NULL) ||
        g_key_file_get_boolean(kf, "Desktop Entry", "Hidden", NULL)) {
        g_key_file_free(kf);
        return;
    }
    type = g_key_file_get_string(kf, "Desktop Entry", "Type", NULL);
    if (!type || strcmp(type, "Application") != 0) {
        g_free(type);
        g_key_file_free(kf);
        return;
    }
    g_free(type);

    tryexec = g_key_file_get_string(kf, "Desktop Entry", "TryExec", NULL);
    if (tryexec && *tryexec) {
        char *prog = g_find_program_in_path(tryexec);
        if (!prog) {
            g_free(tryexec);
            g_key_file_free(kf);
            return;
        }
        g_free(prog);
    }
    g_free(tryexec);

    name = g_key_file_get_locale_string(kf, "Desktop Entry", "Name", NULL, NULL);
    exec = g_key_file_get_string(kf, "Desktop Entry", "Exec", NULL);
    icon = g_key_file_get_string(kf, "Desktop Entry", "Icon", NULL);
    terminal = g_key_file_get_boolean(kf, "Desktop Entry", "Terminal", NULL);
    {
        /* "Install MuskOS" is only offered by the live medium */
        gboolean live_only = g_key_file_get_boolean(kf, "Desktop Entry",
                                                    "X-Musk-Live-Only", NULL);
        if (live_only && g_file_test("/etc/muskos/install.conf", G_FILE_TEST_EXISTS)) {
            g_free(name);
            g_free(exec);
            g_free(icon);
            g_key_file_free(kf);
            return;
        }
    }
    g_key_file_free(kf);

    if (!name || !*name || !exec || !*exec) {
        g_free(name);
        g_free(exec);
        g_free(icon);
        return;
    }
    /* never list the menu itself */
    if (strstr(exec, "musk-menu") || strstr(exec, "musk-start")) {
        g_free(name);
        g_free(exec);
        g_free(icon);
        return;
    }
    if (is_system_only(exec, name)) {
        g_free(name);
        g_free(exec);
        g_free(icon);
        return;
    }
    if (g_hash_table_contains(seen, name)) {
        g_free(name);
        g_free(exec);
        g_free(icon);
        return;
    }
    g_hash_table_add(seen, g_strdup(name));

    app = g_new0(App, 1);
    app->name = name;
    app->exec = exec;
    app->icon = icon ? icon : g_strdup("application-x-executable");
    app->path = g_strdup(path);
    app->terminal = terminal;
    g_ptr_array_add(apps, app);
}

static void scan_dir(const char *dir, GHashTable *seen)
{
    GDir *gd = g_dir_open(dir, 0, NULL);
    const char *name;

    if (!gd)
        return;
    while ((name = g_dir_read_name(gd))) {
        char *path;
        if (!g_str_has_suffix(name, ".desktop"))
            continue;
        path = g_build_filename(dir, name, NULL);
        add_app_from_file(path, seen);
        g_free(path);
    }
    g_dir_close(gd);
}

static gint app_compare(gconstpointer a, gconstpointer b)
{
    const App *aa = *(const App * const *)a;
    const App *bb = *(const App * const *)b;
    return g_utf8_collate(aa->name, bb->name);
}

static void load_apps(void)
{
    GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    const gchar * const *dirs = g_get_system_data_dirs();
    char *user;
    int i;

    apps = g_ptr_array_new_with_free_func((GDestroyNotify)app_free);

    user = g_build_filename(g_get_user_data_dir(), "applications", NULL);
    scan_dir(user, seen);
    g_free(user);
    for (i = 0; dirs && dirs[i]; i++) {
        char *d = g_build_filename(dirs[i], "applications", NULL);
        scan_dir(d, seen);
        g_free(d);
    }
    g_hash_table_destroy(seen);
    g_ptr_array_sort(apps, app_compare);
}

static App *find_app_exec(const char *needle)
{
    guint i;
    for (i = 0; i < apps->len; i++) {
        App *a = g_ptr_array_index(apps, i);
        if (strstr(a->exec, needle))
            return a;
    }
    return NULL;
}

/* ------------------------------------------------------------------ ui */
static GtkWidget *section_label(const char *text)
{
    GtkWidget *l = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
    gtk_style_context_add_class(gtk_widget_get_style_context(l), "musk-section");
    gtk_widget_set_margin_start(l, 16);
    gtk_widget_set_margin_end(l, 16);
    gtk_widget_set_margin_top(l, 8);
    gtk_widget_set_margin_bottom(l, 2);
    return l;
}

static void add_app_row(App *app)
{
    GtkWidget *row = gtk_list_box_row_new();
    GtkWidget *hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    GdkPixbuf *pb = resolve_icon(app->icon, 30);
    GtkWidget *img = pb ? gtk_image_new_from_pixbuf(pb)
                        : gtk_image_new_from_icon_name("application-x-executable",
                                                       GTK_ICON_SIZE_DND);
    GtkWidget *lbl = gtk_label_new(app->name);

    if (pb)
        g_object_unref(pb);
    gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
    gtk_widget_set_hexpand(lbl, TRUE);
    gtk_widget_set_valign(img, GTK_ALIGN_CENTER);
    gtk_box_pack_start(GTK_BOX(hbox), img, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hbox), lbl, TRUE, TRUE, 0);
    gtk_container_set_border_width(GTK_CONTAINER(hbox), 6);
    gtk_container_add(GTK_CONTAINER(row), hbox);
    g_object_set_data(G_OBJECT(row), "app", app);
    gtk_list_box_insert(GTK_LIST_BOX(listbox), row, -1);
}

static void on_row_activated(GtkListBox *lb, GtkListBoxRow *row, gpointer data)
{
    App *app = g_object_get_data(G_OBJECT(row), "app");
    (void)lb;
    (void)data;
    launch_app(app);
    gtk_main_quit();
}

/* ------------------------------------------------------------------ pinning */
static gboolean is_pinned_panel(const char *path)
{
    char *data = NULL;
    gboolean found = FALSE;
    if (g_file_get_contents("/etc/muskos/panel.conf", &data, NULL, NULL)) {
        char **lines = g_strsplit(data, "\n", -1);
        int i;
        for (i = 0; lines[i]; i++) {
            char *l = g_strstrip(lines[i]);
            if (*l && *l != '#' && !strcmp(l, path)) {
                found = TRUE;
                break;
            }
        }
        g_strfreev(lines);
        g_free(data);
    }
    return found;
}

static void pin_panel_activate(GtkMenuItem *mi, gpointer data)
{
    App *app = data;
    char *cmd;
    (void)mi;
    if (!app || !app->path)
        return;
    cmd = g_strdup_printf("musk-pin panel add '%s'", app->path);
    g_spawn_command_line_async(cmd, NULL);
    g_free(cmd);
}

static void unpin_panel_activate(GtkMenuItem *mi, gpointer data)
{
    App *app = data;
    char *cmd;
    (void)mi;
    if (!app || !app->path)
        return;
    cmd = g_strdup_printf("musk-pin panel remove '%s'", app->path);
    g_spawn_command_line_async(cmd, NULL);
    g_free(cmd);
}

static void pin_desktop_activate(GtkMenuItem *mi, gpointer data)
{
    App *app = data;
    char *cmd;
    (void)mi;
    if (!app || !app->path)
        return;
    cmd = g_strdup_printf("musk-pin desktop add '%s'", app->path);
    g_spawn_command_line_async(cmd, NULL);
    g_free(cmd);
}

/* A popup menu takes the focus away from the start menu; without this flag the
 * focus-out handler would quit the application and destroy the menu before it
 * is even visible. */
static gboolean menu_open;

static void on_menu_done(GtkMenuShell *m, gpointer data)
{
    (void)m;
    (void)data;
    menu_open = FALSE;
    gtk_main_quit();
}

static void popup_app_menu(App *app, GdkEventButton *ev)
{
    GtkWidget *menu = gtk_menu_new();
    GtkWidget *open = gtk_menu_item_new_with_label("Открыть");
    GtkWidget *pin_panel = gtk_menu_item_new_with_label(
        is_pinned_panel(app->path) ? "Открепить от панели" : "Закрепить на панели");
    GtkWidget *pin_desk = gtk_menu_item_new_with_label("Закрепить на рабочем столе");

    g_signal_connect(open, "activate", G_CALLBACK(on_open_item), app);
    if (is_pinned_panel(app->path))
        g_signal_connect(pin_panel, "activate", G_CALLBACK(unpin_panel_activate), app);
    else
        g_signal_connect(pin_panel, "activate", G_CALLBACK(pin_panel_activate), app);
    g_signal_connect(pin_desk, "activate", G_CALLBACK(pin_desktop_activate), app);

    gtk_menu_shell_append(GTK_MENU_SHELL(menu), open);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu),
                          gtk_separator_menu_item_new());
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), pin_panel);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), pin_desk);
    menu_open = TRUE;
    g_signal_connect(menu, "selection-done", G_CALLBACK(on_menu_done), NULL);
    gtk_widget_show_all(menu);
    gtk_menu_popup_at_pointer(GTK_MENU(menu), (GdkEvent *)ev);
}

static gboolean on_list_button(GtkWidget *w, GdkEventButton *ev, gpointer data)
{
    GtkListBoxRow *row;
    App *app;
    (void)data;

    if (ev->button != 3)
        return FALSE;
    row = gtk_list_box_get_row_at_y(GTK_LIST_BOX(w), (int)ev->y);
    if (!row)
        return FALSE;
    app = g_object_get_data(G_OBJECT(row), "app");
    if (!app)
        return FALSE;
    popup_app_menu(app, ev);
    return TRUE;
}

static gboolean on_tile_button(GtkWidget *w, GdkEventButton *ev, gpointer data)
{
    (void)w;
    if (ev->button != 3)
        return FALSE;
    popup_app_menu((App *)data, ev);
    return TRUE;
}

static void on_tile_clicked(GtkButton *b, gpointer data)
{
    (void)b;
    launch_app((App *)data);
    gtk_main_quit();
}

static GtkWidget *make_tile(App *app)
{
    GtkWidget *btn = gtk_button_new();
    GtkWidget *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    GdkPixbuf *pb = resolve_icon(app->icon, 40);
    GtkWidget *img = pb ? gtk_image_new_from_pixbuf(pb)
                        : gtk_image_new_from_icon_name("application-x-executable",
                                                       GTK_ICON_SIZE_DIALOG);
    GtkWidget *lbl = gtk_label_new(app->name);

    if (pb)
        g_object_unref(pb);
    gtk_button_set_relief(GTK_BUTTON(btn), GTK_RELIEF_NONE);
    gtk_style_context_add_class(gtk_widget_get_style_context(btn), "musk-tile");
    gtk_widget_set_size_request(btn, 84, 86);
    gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(lbl), 11);
    gtk_label_set_justify(GTK_LABEL(lbl), GTK_JUSTIFY_CENTER);
    gtk_widget_set_halign(img, GTK_ALIGN_CENTER);
    gtk_widget_set_halign(lbl, GTK_ALIGN_CENTER);
    gtk_box_pack_start(GTK_BOX(v), img, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(v), lbl, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(btn), v);
    g_signal_connect(btn, "clicked", G_CALLBACK(on_tile_clicked), app);
    g_signal_connect(btn, "button-press-event", G_CALLBACK(on_tile_button), app);
    return btn;
}

static void filter_list(void)
{
    const char *q = gtk_entry_get_text(GTK_ENTRY(search_entry));
    char *needle = (q && *q) ? g_utf8_casefold(q, -1) : NULL;
    GList *children = gtk_container_get_children(GTK_CONTAINER(listbox));
    GList *l;

    for (l = children; l; l = l->next) {
        GtkWidget *row = l->data;
        App *app = g_object_get_data(G_OBJECT(row), "app");
        gboolean show = TRUE;
        if (needle && app) {
            char *hay = g_utf8_casefold(app->name, -1);
            show = strstr(hay, needle) != NULL;
            g_free(hay);
        }
        gtk_widget_set_visible(row, show);
    }
    g_list_free(children);
    g_free(needle);
}

static void on_search_activate(GtkEntry *e, gpointer data)
{
    GList *children = gtk_container_get_children(GTK_CONTAINER(listbox));
    GList *l;
    (void)e;
    (void)data;

    for (l = children; l; l = l->next) {
        GtkWidget *row = l->data;
        if (gtk_widget_get_visible(row)) {
            App *app = g_object_get_data(G_OBJECT(row), "app");
            launch_app(app);
            gtk_main_quit();
            break;
        }
    }
    g_list_free(children);
}

static void on_power_clicked(GtkButton *b, gpointer data)
{
    const char *cmd = g_object_get_data(G_OBJECT(b), "cmd");
    (void)data;
    if (cmd)
        g_spawn_command_line_async(cmd, NULL);
    gtk_main_quit();
}

static GtkWidget *power_button(const char *icon, const char *label,
                               const char *cmd, const char *css_class)
{
    GtkWidget *b = gtk_button_new();
    GtkWidget *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *img = gtk_image_new_from_icon_name(icon, GTK_ICON_SIZE_MENU);
    GtkWidget *l = gtk_label_new(label);

    gtk_button_set_relief(GTK_BUTTON(b), GTK_RELIEF_NONE);
    gtk_box_pack_start(GTK_BOX(h), img, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(h), l, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(b), h);
    g_object_set_data_full(G_OBJECT(b), "cmd", g_strdup(cmd), g_free);
    if (css_class)
        gtk_style_context_add_class(gtk_widget_get_style_context(b), css_class);
    g_signal_connect(b, "clicked", G_CALLBACK(on_power_clicked), NULL);
    return b;
}

static gboolean on_focus_out(GtkWidget *w, GdkEventFocus *e, gpointer data)
{
    (void)w;
    (void)e;
    (void)data;
    if (menu_open)
        return FALSE;
    gtk_main_quit();
    return FALSE;
}

static gboolean on_key_press(GtkWidget *w, GdkEventKey *e, gpointer data)
{
    (void)w;
    (void)data;
    if (e->keyval == GDK_KEY_Escape) {
        gtk_main_quit();
        return TRUE;
    }
    return FALSE;
}

/* ---- close on any click outside the menu -------------------------------
 * The menu is a plain dialog window, so a click on the desktop or the panel
 * never takes the focus away from it and focus-out does not fire.  While the
 * menu is open, grab the pointer (owner_events keeps our own widgets
 * working) and quit as soon as a press lands outside the window. */
static gboolean pointer_grabbed;
static gint64 menu_opened_us;

static void ungrab_pointer(void)
{
    GdkDisplay *dpy;
    GdkSeat *seat;

    if (!pointer_grabbed)
        return;
    dpy = gdk_display_get_default();
    seat = dpy ? gdk_display_get_default_seat(dpy) : NULL;
    if (seat)
        gdk_seat_ungrab(seat);
    pointer_grabbed = FALSE;
}

static gboolean grab_pointer_cb(gpointer data)
{
    GdkSeat *seat;
    GdkWindow *gw;
    GdkGrabStatus st = GDK_GRAB_FAILED;

    (void)data;
    if (!window || !gtk_widget_get_realized(window))
        return FALSE;
    gw = gtk_widget_get_window(window);
    seat = gdk_display_get_default_seat(gtk_widget_get_display(window));
    if (seat && gw)
        st = gdk_seat_grab(seat, gw, GDK_SEAT_CAPABILITY_ALL_POINTING, TRUE,
                           NULL, NULL, NULL, NULL);
    if (st == GDK_GRAB_SUCCESS)
        pointer_grabbed = TRUE;
    return FALSE;
}

static gboolean on_window_button(GtkWidget *w, GdkEventButton *ev, gpointer data)
{
    GtkAllocation alloc;

    (void)w;
    (void)data;
    if (!pointer_grabbed || menu_open)
        return FALSE;
    if (g_get_monotonic_time() - menu_opened_us < 200000)
        return FALSE;
    if (ev->window != gtk_widget_get_window(window))
        return FALSE;
    gtk_widget_get_allocation(window, &alloc);
    if (ev->x < 0 || ev->y < 0 ||
        ev->x >= alloc.width || ev->y >= alloc.height) {
        gtk_main_quit();
        return TRUE;
    }
    return FALSE;
}

/* The Super key binding runs `musk-menu` when the key is pressed.  When it
 * is really "Super+E" and so on, the combination's own handler should win:
 * give the user a moment to press the second key and bail out if one is
 * held down. */
static gboolean extra_key_held(void)
{
    Display *dpy = GDK_DISPLAY_XDISPLAY(gdk_display_get_default());
    char keys[32];
    int i;
    KeyCode sl, sr;

    if (!dpy)
        return FALSE;
    sl = XKeysymToKeycode(dpy, XK_Super_L);
    sr = XKeysymToKeycode(dpy, XK_Super_R);
    XQueryKeymap(dpy, keys);
    for (i = 8; i < 256; i++) {
        if (!(keys[i / 8] & (1 << (i % 8))))
            continue;
        if (i == (int)sl || i == (int)sr)
            continue;
        return TRUE;
    }
    return FALSE;
}

static int slide_started, slide_step_n, slide_tx, slide_ty, slide_from_y;
static gboolean slide_step(gpointer data)
{
    (void)data;
    slide_step_n++;
    double t = (double)slide_step_n / 6.0;
    if (t > 1.0) t = 1.0;
    double e = 1.0 - (1.0 - t) * (1.0 - t) * (1.0 - t);
    int y = slide_from_y + (int)((slide_ty - slide_from_y) * e);
    gtk_window_move(GTK_WINDOW(window), slide_tx, y);
    if (slide_step_n >= 6) {
        gtk_window_move(GTK_WINDOW(window), slide_tx, slide_ty);
        return FALSE;
    }
    return TRUE;
}

static gboolean position_window(gpointer data)
{
    GdkScreen *scr = gtk_widget_get_screen(window);
    int sw = gdk_screen_get_width(scr);
    int sh = gdk_screen_get_height(scr);
    int w = 430;
    int h = 640;
    int x = 8;
    int y;

    (void)data;
    if (w > sw - 16)
        w = sw - 16;
    if (h > sh - panel_height - 24)
        h = sh - panel_height - 24;
    if (w > sw - panel_height - 24)
        w = sw - panel_height - 24;
    if (!strcmp(panel_pos, "bottom"))
        y = sh - panel_height - h;
    else if (!strcmp(panel_pos, "left")) {
        x = panel_height;
        y = (sh - h) / 2;
    } else if (!strcmp(panel_pos, "right")) {
        x = sw - panel_height - w;
        y = (sh - h) / 2;
    } else
        y = panel_height;
    if (y < 0)
        y = 0;
    gtk_window_resize(GTK_WINDOW(window), w, h);
    if (slide_started) {
        slide_tx = x;
        slide_ty = y;
        return FALSE;
    }
    slide_started = 1;
    slide_tx = x;
    slide_ty = y;
    if (animations && !getenv("MUSK_START_NO_ANIM")) {
        slide_from_y = y + (!strcmp(panel_pos, "bottom") ? 14 : -14);
        if (slide_from_y < 0) slide_from_y = 0;
        gtk_window_move(GTK_WINDOW(window), x, slide_from_y);
        g_timeout_add(16, slide_step, NULL);
    } else {
        gtk_window_move(GTK_WINDOW(window), x, y);
    }
    return FALSE;
}

/* ------------------------------------------------------------------ toggle */
static gboolean toggle_check(void)
{
    char *pp = pid_path();
    char *content = read_file(pp);
    gboolean running = FALSE;
    pid_t pid = 0;

    if (content) {
        pid = (pid_t)atoi(content);
        if (pid > 0 && kill(pid, 0) == 0)
            running = TRUE;
        g_free(content);
    }
    if (running) {
        char *lp = last_path();
        char buf[32];
        kill(pid, SIGTERM);
        g_unlink(pp);
        g_snprintf(buf, sizeof buf, "%" G_GINT64_FORMAT,
                   g_get_monotonic_time() / 1000);
        write_file(lp, buf);
        g_free(lp);
        g_free(pp);
        return TRUE;
    }
    {
        char *lp = last_path();
        char *last = read_file(lp);
        if (last) {
            gint64 t = g_ascii_strtoll(last, NULL, 10);
            g_free(last);
            if (g_get_monotonic_time() / 1000 - t < 400) {
                g_free(lp);
                g_free(pp);
                return TRUE;
            }
        }
        g_free(lp);
    }
    {
        char buf[32];
        g_snprintf(buf, sizeof buf, "%d", (int)getpid());
        write_file(pp, buf);
    }
    g_free(pp);
    return FALSE;
}

static void cleanup_pid(void)
{
    char *pp = pid_path();
    char *lp = last_path();
    char buf[32];
    g_unlink(pp);
    g_snprintf(buf, sizeof buf, "%" G_GINT64_FORMAT, g_get_monotonic_time() / 1000);
    write_file(lp, buf);
    g_free(pp);
    g_free(lp);
}

/* ------------------------------------------------------------------ css */
static const char *MUSK_CSS =
    ".musk-start {"
    "  background-image: linear-gradient(180deg, #121720, #0B0E13);"
    "  background-color: #0B0E13;"
    "  border: 1px solid #2A3240;"
    "  border-radius: 16px;"
    "}"
    ".musk-hero {"
    "  background-image: linear-gradient(135deg, rgba(217,174,99,0.20),"
    "                    rgba(217,174,99,0.04) 46%, rgba(0,0,0,0));"
    "  border-bottom: 1px solid #242B36;"
    "  border-radius: 16px 16px 0 0;"
    "}"
    ".musk-eyebrow { color: #D9AE63; font-size: 8pt; font-weight: 700; }"
    ".musk-start-title { font-weight: 300; font-size: 17pt; color: #F5F7FA; }"
    ".musk-start-sub { color: rgba(245,247,250,0.52); font-size: 9pt; }"
    ".musk-version { color: #D9AE63; font-size: 8pt; font-weight: 600; }"
    ".musk-section { color: rgba(217,174,99,0.92); font-size: 8pt; font-weight: 700; }"
    ".musk-start entry {"
    "  background-color: #0D1117; border: 1px solid #2A3240;"
    "  border-radius: 10px; padding: 6px 11px; color: #F5F7FA;"
    "}"
    ".musk-start entry:focus { border-color: #D9AE63; }"
    ".musk-start list { background-color: transparent; }"
    ".musk-start list row { border-radius: 9px; padding: 2px 4px; margin: 1px 4px; }"
    ".musk-start list row:hover { background-color: rgba(255,255,255,0.055); }"
    ".musk-start list row:selected {"
    "  background-color: rgba(217,174,99,0.18); color: #FFFFFF;"
    "  border: 1px solid rgba(217,174,99,0.35);"
    "}"
    ".musk-start button { border-radius: 10px; }"
    ".musk-tile {"
    "  background-color: rgba(255,255,255,0.035);"
    "  border: 1px solid rgba(255,255,255,0.06);"
    "  padding: 8px 4px;"
    "}"
    ".musk-tile:hover {"
    "  background-color: rgba(217,174,99,0.13);"
    "  border-color: rgba(217,174,99,0.45);"
    "}"
    ".musk-tile:active { background-color: rgba(217,174,99,0.20); }"
    ".musk-powerbar { border-top: 1px solid #242B36; }"
    ".musk-powerbar button { padding: 5px 9px; background-color: transparent;"
    "  border: 1px solid transparent; }"
    ".musk-powerbar button:hover { background-color: rgba(255,255,255,0.06);"
    "  border-color: #2A3240; }"
    ".musk-danger { color: #E46969; }";

/* ------------------------------------------------------------------ main */
int main(int argc, char **argv)
{
    GtkWidget *root, *head, *titles, *t1, *t2, *flow, *sw, *bar, *spacer;
    GtkWidget *logo;
    GdkPixbuf *pb;
    GtkCssProvider *css;
    App *pinned[5];
    int i;

    gtk_init(&argc, &argv);
    ensure_cache_dir();
    load_theme_conf();
    g_object_set(gtk_settings_get_default(),
                 "gtk-application-prefer-dark-theme",
                 theme_dark ? TRUE : FALSE, NULL);

    /* Opened with the Super key: wait a moment; if another key is held this
     * is a combination (Super+E, ...), not a bare tap, so do nothing. */
    if (g_getenv("MUSK_START_SUPER")) {
        g_usleep(160000);
        if (extra_key_held())
            return 0;
    }

    if (toggle_check())
        return 0;

    load_apps();

    window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(window), "MuskOS");
    gtk_window_set_decorated(GTK_WINDOW(window), FALSE);
    gtk_window_set_resizable(GTK_WINDOW(window), FALSE);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(window), TRUE);
    gtk_window_set_skip_pager_hint(GTK_WINDOW(window), TRUE);
    gtk_window_set_keep_above(GTK_WINDOW(window), TRUE);
    gtk_window_set_type_hint(GTK_WINDOW(window), GDK_WINDOW_TYPE_HINT_DIALOG);
    gtk_window_set_position(GTK_WINDOW(window), GTK_WIN_POS_NONE);
    gtk_window_set_default_size(GTK_WINDOW(window), 430, 640);

    root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(root), "musk-start");
    gtk_container_add(GTK_CONTAINER(window), root);

    /* header */
    head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_style_context_add_class(gtk_widget_get_style_context(head), "musk-hero");
    gtk_container_set_border_width(GTK_CONTAINER(head), 16);
    pb = resolve_icon(ICON_DIR "/logo-gold-128.png", 38);
    logo = pb ? gtk_image_new_from_pixbuf(pb)
              : gtk_image_new_from_icon_name("start-here", GTK_ICON_SIZE_DND);
    if (pb)
        g_object_unref(pb);
    gtk_widget_set_valign(logo, GTK_ALIGN_CENTER);
    titles = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
    t1 = gtk_label_new("MuskOS");
    gtk_style_context_add_class(gtk_widget_get_style_context(t1), "musk-start-title");
    gtk_widget_set_halign(t1, GTK_ALIGN_START);
    t2 = gtk_label_new(g_get_host_name());
    gtk_style_context_add_class(gtk_widget_get_style_context(t2), "musk-start-sub");
    gtk_widget_set_halign(t2, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(titles), t1, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(titles), t2, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(head), logo, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(head), titles, TRUE, TRUE, 0);
    {
        GtkWidget *ver = gtk_label_new("0.5.5");
        gtk_style_context_add_class(gtk_widget_get_style_context(ver), "musk-version");
        gtk_widget_set_valign(ver, GTK_ALIGN_CENTER);
        gtk_box_pack_end(GTK_BOX(head), ver, FALSE, FALSE, 0);
    }
    gtk_box_pack_start(GTK_BOX(root), head, FALSE, FALSE, 0);

    /* search */
    search_entry = gtk_search_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(search_entry), "Поиск приложений");
    gtk_widget_set_margin_start(search_entry, 14);
    gtk_widget_set_margin_end(search_entry, 14);
    gtk_widget_set_margin_top(search_entry, 4);
    gtk_widget_set_margin_bottom(search_entry, 6);
    g_signal_connect(search_entry, "search-changed", G_CALLBACK(filter_list), NULL);
    g_signal_connect(search_entry, "activate", G_CALLBACK(on_search_activate), NULL);
    gtk_box_pack_start(GTK_BOX(root), search_entry, FALSE, FALSE, 0);

    /* pinned tiles */
    pinned[0] = find_app_exec("musk-settings");
    pinned[1] = find_app_exec("musk-term");
    pinned[2] = find_app_exec("muskfiles");
    pinned[3] = g_find_program_in_path("firefox") ? find_app_exec("firefox") : NULL;
    pinned[4] = find_app_exec("musk-calendar");
    gtk_box_pack_start(GTK_BOX(root), section_label("Закреплённые"), FALSE, FALSE, 0);
    flow = gtk_flow_box_new();
    gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(flow), TRUE);
    gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(flow), 4);
    gtk_flow_box_set_min_children_per_line(GTK_FLOW_BOX(flow), 4);
    gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(flow), GTK_SELECTION_NONE);
    gtk_flow_box_set_row_spacing(GTK_FLOW_BOX(flow), 4);
    gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(flow), 4);
    gtk_widget_set_margin_start(flow, 8);
    gtk_widget_set_margin_end(flow, 8);
    for (i = 0; i < 5; i++)
        if (pinned[i])
            gtk_container_add(GTK_CONTAINER(flow), make_tile(pinned[i]));
    gtk_box_pack_start(GTK_BOX(root), flow, FALSE, FALSE, 0);

    /* all applications */
    gtk_box_pack_start(GTK_BOX(root), section_label("Все приложения"), FALSE, FALSE, 0);
    sw = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER,
                                   GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(sw), GTK_SHADOW_NONE);
    listbox = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(listbox), GTK_SELECTION_SINGLE);
    gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(listbox), TRUE);
    g_signal_connect(listbox, "row-activated", G_CALLBACK(on_row_activated), NULL);
    g_signal_connect(listbox, "button-press-event", G_CALLBACK(on_list_button), NULL);
    for (i = 0; i < (int)apps->len; i++) {
        App *a = g_ptr_array_index(apps, i);
        gboolean skip = FALSE;
        int j;
        for (j = 0; j < 5; j++)
            if (pinned[j] == a)
                skip = TRUE;
        if (!skip)
            add_app_row(a);
    }
    gtk_container_add(GTK_CONTAINER(sw), listbox);
    gtk_widget_set_margin_start(sw, 8);
    gtk_widget_set_margin_end(sw, 8);
    gtk_widget_set_margin_bottom(sw, 6);
    gtk_box_pack_start(GTK_BOX(root), sw, TRUE, TRUE, 0);

    /* power bar */
    bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_style_context_add_class(gtk_widget_get_style_context(bar), "musk-powerbar");
    gtk_container_set_border_width(GTK_CONTAINER(bar), 10);
    gtk_box_pack_start(GTK_BOX(bar),
                       power_button("preferences-system-symbolic", "Настройки",
                                    "musk-settings", NULL),
                       FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar),
                       power_button("system-software-update", "Обновления",
                                    "musk-update-gui", NULL),
                       FALSE, FALSE, 0);
    spacer = gtk_label_new("");
    gtk_widget_set_hexpand(spacer, TRUE);
    gtk_box_pack_start(GTK_BOX(bar), spacer, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(bar),
                       power_button("system-reboot-symbolic", "Перезагрузить",
                                    "musk-power reboot", NULL),
                       FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar),
                       power_button("system-shutdown-symbolic", "Выключить",
                                    "musk-power poweroff", "musk-danger"),
                       FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(root), bar, FALSE, FALSE, 0);

    /* css */
    css = gtk_css_provider_new();
    gtk_css_provider_load_from_data(css, MUSK_CSS, -1, NULL);
    gtk_style_context_add_provider_for_screen(
        gdk_screen_get_default(), GTK_STYLE_PROVIDER(css),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);

    g_signal_connect(window, "focus-out-event", G_CALLBACK(on_focus_out), NULL);
    g_signal_connect(window, "key-press-event", G_CALLBACK(on_key_press), NULL);
    g_signal_connect(window, "button-press-event", G_CALLBACK(on_window_button),
                     NULL);
    g_signal_connect(window, "destroy", G_CALLBACK(gtk_main_quit), NULL);

    gtk_widget_show_all(window);
    position_window(NULL);
    g_idle_add(position_window, NULL);
    menu_opened_us = g_get_monotonic_time();
    g_timeout_add(150, grab_pointer_cb, NULL);
    gtk_widget_grab_focus(search_entry);
    gtk_main();

    ungrab_pointer();
    cleanup_pid();
    return 0;
}
