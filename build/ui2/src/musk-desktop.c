/* musk-desktop - the MuskOS desktop: wallpaper plus a grid of icons.
 *
 * The desktop is an ordinary folder (~/Desktop): whatever you put there is
 * shown on the screen.  Icons can be dragged, the grid snaps them into place,
 * and the size is switchable (small / medium / large).  Right-click offers
 * "create folder", "show icons", "icon size" and settings; files can be
 * dropped onto the desktop from a file manager.
 *
 * Positions are stored in ~/.config/muskos/desktop.conf.
 */
#include <gtk/gtk.h>
#include <glib/gstdio.h>
#include <glib-unix.h>
#include <string.h>
#include <stdlib.h>
#include <signal.h>
#include <unistd.h>

#define CONF_PATH  "/etc/muskos/theme.conf"
#define MUSK_PI 3.14159265358979323846
#define ICON_DIR   "/usr/share/muskos/icons"
#define WALL_DIR   "/usr/share/muskos/wallpapers"

typedef struct {
    char *name;
    char *path;
    char *label;
    char *icon;          /* icon theme name or absolute path */
    char *exec;
    gboolean terminal;
    gboolean is_desktop;
    GdkPixbuf *pix;
    int col;
    int row;
    gboolean dragging;
    double x, y;         /* pixel position while dragging */
    int grab_dx, grab_dy;
} Item;

static GtkWidget *window;
static GtkWidget *area;
static GPtrArray *items;
static GdkPixbuf *wall;
static int screen_w = 1920, screen_h = 1080;
static int panel_height = 46;
static char panel_pos[16] = "top";
static char wallpaper[32] = "aurora";
static char icon_size_name[16] = "medium";
static gboolean show_icons = TRUE;
static int icon_size = 56;
static int cell_w = 112, cell_h = 112;
static int origin_x = 14, origin_y = 14;
static int drag_col = -1, drag_row = -1;
static char accent_hex[8] = "#D9AE63";
static guint rescan_id;
static guint save_id;
static gboolean dirty_positions;

/* ------------------------------------------------------------------ config */
static char *read_file(const char *path)
{
    char *data = NULL;
    if (g_file_get_contents(path, &data, NULL, NULL)) {
        g_strstrip(data);
        return data;
    }
    return NULL;
}

static void load_theme(void)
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
        char *key, *val;
        if (line[0] == '#' || !(eq = strchr(line, '=')))
            continue;
        *eq = 0;
        key = g_strstrip(line);
        val = g_strstrip(eq + 1);
        if (!strcmp(key, "WALLPAPER"))
            g_strlcpy(wallpaper, val, sizeof wallpaper);
        else if (!strcmp(key, "PANEL_POS"))
            g_strlcpy(panel_pos, val, sizeof panel_pos);
        else if (!strcmp(key, "PANEL_HEIGHT"))
            panel_height = atoi(val);
        else if (!strcmp(key, "DESKTOP_ICONS"))
            show_icons = atoi(val) != 0;
        else if (!strcmp(key, "DESKTOP_ICON_SIZE"))
            g_strlcpy(icon_size_name, val, sizeof icon_size_name);
        else if (!strcmp(key, "ACCENT") && val[0] == '#' && strlen(val) == 7)
            g_strlcpy(accent_hex, val, sizeof accent_hex);
    }
    g_strfreev(lines);
    g_free(data);

    if (panel_height < 24 || panel_height > 120)
        panel_height = 46;
    if (strcmp(panel_pos, "bottom") != 0 && strcmp(panel_pos, "left") != 0 &&
        strcmp(panel_pos, "right") != 0)
        g_strlcpy(panel_pos, "top", sizeof panel_pos);

    if (!strcmp(icon_size_name, "small")) {
        icon_size = 40;
        cell_w = 92;
        cell_h = 92;
    } else if (!strcmp(icon_size_name, "large")) {
        icon_size = 80;
        cell_w = 156;
        cell_h = 156;
    } else {
        g_strlcpy(icon_size_name, "medium", sizeof icon_size_name);
        icon_size = 56;
        cell_w = 112;
        cell_h = 112;
    }
}

static void load_wallpaper(void)
{
    char path[512];

    if (wall)
        g_object_unref(wall);
    wall = NULL;
    if (strcmp(wallpaper, "none") == 0)
        return;
    g_snprintf(path, sizeof path, WALL_DIR "/%s.png", wallpaper);
    wall = gdk_pixbuf_new_from_file_at_scale(path, screen_w, screen_h, FALSE, NULL);
}

/* ------------------------------------------------------------------ positions */
static char *conf_path(void)
{
    char *dir = g_build_filename(g_get_user_config_dir(), "muskos", NULL);
    char *path;
    g_mkdir_with_parents(dir, 0700);
    path = g_build_filename(dir, "desktop.conf", NULL);
    g_free(dir);
    return path;
}

static GHashTable *load_positions(void)
{
    GHashTable *h = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    char *path = conf_path();
    char *data = read_file(path);
    g_free(path);
    if (data) {
        char **lines = g_strsplit(data, "\n", -1);
        int i;
        for (i = 0; lines[i]; i++) {
            char **p;
            if (!g_str_has_prefix(lines[i], "POS\t"))
                continue;
            p = g_strsplit(lines[i], "\t", 4);
            if (p[0] && p[1] && p[2] && p[3])
                g_hash_table_insert(h, g_strdup(p[3]),
                                    g_strdup_printf("%s,%s", p[1], p[2]));
            g_strfreev(p);
        }
        g_strfreev(lines);
        g_free(data);
    }
    return h;
}

static void save_positions(void)
{
    GString *s = g_string_new("# MuskOS desktop icon positions\n");
    char *path;
    guint i;

    for (i = 0; i < items->len; i++) {
        Item *it = g_ptr_array_index(items, i);
        if (!it->path || !*it->path)
            continue;      /* the live installer is not a real file */
        g_string_append_printf(s, "POS\t%d\t%d\t%s\n", it->col, it->row, it->name);
    }
    path = conf_path();
    g_file_set_contents(path, s->str, -1, NULL);
    g_free(path);
    g_string_free(s, TRUE);
    dirty_positions = FALSE;
}

static gboolean save_idle(gpointer data)
{
    (void)data;
    save_id = 0;
    if (dirty_positions)
        save_positions();
    return G_SOURCE_REMOVE;
}

static void schedule_save(void)
{
    dirty_positions = TRUE;
    if (save_id)
        g_source_remove(save_id);
    save_id = g_timeout_add(600, save_idle, NULL);
}

static int max_rows(void)
{
    int top = (!strcmp(panel_pos, "top") ? panel_height : 0);
    int bottom = (!strcmp(panel_pos, "bottom") ? panel_height : 0);
    int h = screen_h - top - bottom - 2 * origin_y;
    if (h < cell_h)
        return 1;
    return h / cell_h;
}

static int max_cols(void)
{
    int w = screen_w - 2 * origin_x;
    if (w < cell_w)
        return 1;
    return w / cell_w;
}

static gboolean cell_free(int col, int row, Item *skip)
{
    guint i;
    for (i = 0; i < items->len; i++) {
        Item *it = g_ptr_array_index(items, i);
        if (it != skip && it->col == col && it->row == row)
            return FALSE;
    }
    return TRUE;
}

static void find_free_cell(Item *it)
{
    int col, row;
    for (col = 0; col < max_cols(); col++)
        for (row = 0; row < max_rows(); row++)
            if (cell_free(col, row, it)) {
                it->col = col;
                it->row = row;
                return;
            }
    it->col = 0;
    it->row = 0;
}

/* ------------------------------------------------------------------ icons */
static GdkPixbuf *load_icon(const char *icon, int size)
{
    GdkPixbuf *pb = NULL;
    GtkIconTheme *theme = gtk_icon_theme_get_default();

    if (!icon || !*icon)
        icon = "text-x-generic";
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
    if (!pb)
        pb = gtk_icon_theme_load_icon(theme, icon, size, GTK_ICON_LOOKUP_FORCE_SIZE, NULL);
    if (!pb)
        pb = gtk_icon_theme_load_icon(theme, "text-x-generic", size,
                                      GTK_ICON_LOOKUP_FORCE_SIZE, NULL);
    return pb;
}

static char *content_icon(const char *path, gboolean is_dir)
{
    char *name = NULL;
    GFile *f;
    GFileInfo *info;

    if (is_dir)
        return g_strdup("folder");
    f = g_file_new_for_path(path);
    info = g_file_query_info(f, "standard::content-type,standard::icon",
                             G_FILE_QUERY_INFO_NONE, NULL, NULL);
    if (info) {
        GIcon *icon = g_file_info_get_icon(info);
        if (icon) {
            char *str = g_icon_to_string(icon);
            if (str && *str && !g_str_has_prefix(str, ".")) {
                /* GThemedIcon strings look like "text-x-generic,text-x-generic-symbolic" */
                char *comma = strchr(str, ',');
                if (comma)
                    *comma = 0;
                name = g_strdup(str);
            }
            g_free(str);
        }
        g_object_unref(info);
    }
    g_object_unref(f);
    if (!name) {
        const char *ct = g_content_type_guess(path, NULL, 0, NULL);
        if (ct && g_str_has_prefix(ct, "image/"))
            name = g_strdup("image-x-generic");
        else if (ct && g_str_has_prefix(ct, "audio/"))
            name = g_strdup("audio-x-generic");
        else if (ct && g_str_has_prefix(ct, "video/"))
            name = g_strdup("video-x-generic");
        else
            name = g_strdup("text-x-generic");
        g_free((char *)ct);
    }
    return name;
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
                p++;
            }
        } else {
            g_string_append_c(out, *p);
        }
    }
    return g_string_free(out, FALSE);
}

static void item_free(Item *it)
{
    if (!it)
        return;
    g_free(it->name);
    g_free(it->path);
    g_free(it->label);
    g_free(it->icon);
    g_free(it->exec);
    if (it->pix)
        g_object_unref(it->pix);
    g_free(it);
}

static Item *item_new(const char *path, const char *name, GHashTable *pos)
{
    Item *it = g_new0(Item, 1);
    gboolean is_dir = g_file_test(path, G_FILE_TEST_IS_DIR);
    char *saved;

    it->name = g_strdup(name);
    it->path = g_strdup(path);
    it->label = g_strdup(name);
    it->col = -1;
    it->row = -1;
    if (g_str_has_suffix(name, ".desktop")) {
        GKeyFile *kf = g_key_file_new();
        if (g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, NULL)) {
            char *nm = g_key_file_get_locale_string(kf, "Desktop Entry", "Name", NULL, NULL);
            char *ic = g_key_file_get_string(kf, "Desktop Entry", "Icon", NULL);
            char *ex = g_key_file_get_string(kf, "Desktop Entry", "Exec", NULL);
            if (nm && *nm) {
                g_free(it->label);
                it->label = nm;
            } else {
                g_free(nm);
            }
            if (ic && *ic)
                it->icon = ic;
            else
                g_free(ic);
            it->exec = ex;
            it->terminal = g_key_file_get_boolean(kf, "Desktop Entry", "Terminal", NULL);
            it->is_desktop = TRUE;
        }
        g_key_file_free(kf);
    }
    if (!it->icon)
        it->icon = content_icon(path, is_dir);
    it->pix = load_icon(it->icon, icon_size);

    saved = g_hash_table_lookup(pos, name);
    if (saved) {
        int c, r;
        if (sscanf(saved, "%d,%d", &c, &r) == 2 && c >= 0 && r >= 0) {
            it->col = c;
            it->row = r;
        }
    }
    return it;
}

static gint item_compare(gconstpointer a, gconstpointer b)
{
    const Item *ia = *(const Item * const *)a;
    const Item *ib = *(const Item * const *)b;
    return g_utf8_collate(ia->name, ib->name);
}

/* The live medium offers the installer right on the desktop.  It is a virtual
 * item: it exists only while the system runs from the ISO/USB, never in
 * ~/Desktop and never on an installed machine. */
static Item *virtual_install_item(void)
{
    Item *it = g_new0(Item, 1);
    it->name = g_strdup("__install_muskos__");
    it->path = g_strdup("");
    it->label = g_strdup("Установить MuskOS");
    it->icon = g_strdup("installer");
    it->exec = g_strdup("musk-installer");
    it->is_desktop = TRUE;
    it->col = -1;
    it->row = -1;
    it->pix = load_icon(it->icon, icon_size);
    return it;
}

static void rescan(void)
{
    char *dir = g_build_filename(g_get_home_dir(), "Desktop", NULL);
    GDir *gd;
    const char *name;
    GHashTable *pos = load_positions();
    GPtrArray *fresh = g_ptr_array_new();

    g_mkdir_with_parents(dir, 0755);
    gd = g_dir_open(dir, 0, NULL);
    if (gd) {
        while ((name = g_dir_read_name(gd))) {
            char *path;
            if (name[0] == '.')
                continue;
            path = g_build_filename(dir, name, NULL);
            g_ptr_array_add(fresh, item_new(path, name, pos));
            g_free(path);
        }
        g_dir_close(gd);
    }
    g_hash_table_destroy(pos);
    g_free(dir);

    /* live medium: offer the installer on the desktop */
    if (!g_file_test("/etc/muskos/install.conf", G_FILE_TEST_EXISTS))
        g_ptr_array_add(fresh, virtual_install_item());

    g_ptr_array_sort(fresh, item_compare);
    if (items) {
        guint i;
        for (i = 0; i < fresh->len; i++) {
            Item *it = g_ptr_array_index(fresh, i);
            if (it->col < 0) {
                /* keep the old cell if the same file was already on screen */
                guint j;
                for (j = 0; j < items->len; j++) {
                    Item *old = g_ptr_array_index(items, j);
                    if (!strcmp(old->name, it->name) && old->col >= 0) {
                        it->col = old->col;
                        it->row = old->row;
                        break;
                    }
                }
            }
        }
        g_ptr_array_free(items, TRUE);
    }
    items = fresh;
    {
        guint i;
        for (i = 0; i < items->len; i++) {
            Item *it = g_ptr_array_index(items, i);
            if (it->col < 0) {
                find_free_cell(it);
                dirty_positions = TRUE;
            }
        }
    }
    if (dirty_positions)
        schedule_save();
    gtk_widget_queue_draw(area);
}

/* ------------------------------------------------------------------ drawing */
static void cell_rect(Item *it, int *x, int *y)
{
    int top = (!strcmp(panel_pos, "top") ? panel_height : 0);
    *x = origin_x + it->col * cell_w;
    *y = top + origin_y + it->row * cell_h;
}

static void rounded_rect(cairo_t *cr, double x, double y, double w, double h,
                         double r)
{
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -MUSK_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, MUSK_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, MUSK_PI / 2, MUSK_PI);
    cairo_arc(cr, x + r, y + r, r, MUSK_PI, 3 * MUSK_PI / 2);
    cairo_close_path(cr);
}

static void draw_icon(GtkWidget *w, cairo_t *cr, Item *it, int x, int y)
{
    GdkRGBA accent;
    int iw = it->pix ? gdk_pixbuf_get_width(it->pix) : icon_size;
    int ih = it->pix ? gdk_pixbuf_get_height(it->pix) : icon_size;
    int pad = 7;
    gboolean selected = (it->col == drag_col && it->row == drag_row &&
                         !it->dragging);

    if (!gdk_rgba_parse(&accent, accent_hex))
        gdk_rgba_parse(&accent, "#D9AE63");

    if (selected) {
        cairo_save(cr);
        accent.alpha = 0.14;
        gdk_cairo_set_source_rgba(cr, &accent);
        rounded_rect(cr, x + 3, y + 3, cell_w - 6, cell_h - 6, 14);
        cairo_fill_preserve(cr);
        accent.alpha = 0.42;
        gdk_cairo_set_source_rgba(cr, &accent);
        cairo_set_line_width(cr, 1.0);
        cairo_stroke(cr);

        /* a barely visible champagne glow behind the icon */
        accent.alpha = 0.10;
        cairo_pattern_t *g = cairo_pattern_create_radial(
            x + cell_w / 2.0, y + pad + icon_size / 2.0, 2,
            x + cell_w / 2.0, y + pad + icon_size / 2.0,
            icon_size * 0.95);
        cairo_pattern_add_color_stop_rgba(g, 0, accent.red, accent.green,
                                          accent.blue, 0.22);
        cairo_pattern_add_color_stop_rgba(g, 1, accent.red, accent.green,
                                          accent.blue, 0);
        cairo_set_source(cr, g);
        cairo_arc(cr, x + cell_w / 2.0, y + pad + icon_size / 2.0,
                  icon_size * 0.95, 0, 2 * MUSK_PI);
        cairo_fill(cr);
        cairo_pattern_destroy(g);
        cairo_restore(cr);
    }

    if (it->pix) {
        gdk_cairo_set_source_pixbuf(cr, it->pix, x + (cell_w - iw) / 2,
                                    y + pad + (icon_size - ih) / 2);
        cairo_paint(cr);
    }

    {
        PangoLayout *layout = pango_cairo_create_layout(cr);
        PangoFontDescription *desc = pango_font_description_new();
        char *esc = g_markup_escape_text(it->label, -1);
        pango_font_description_set_family(desc, "DejaVu Sans");
        pango_font_description_set_size(desc, (icon_size >= 80 ? 10 : 9) * PANGO_SCALE);
        pango_layout_set_font_description(layout, desc);
        pango_layout_set_markup(layout, esc, -1);
        pango_layout_set_width(layout, (cell_w - 12) * PANGO_SCALE);
        pango_layout_set_alignment(layout, PANGO_ALIGN_CENTER);
        pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);
        pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
        pango_layout_set_height(layout, -3);
        cairo_set_source_rgba(cr, 0, 0, 0, 0.62);
        cairo_move_to(cr, x + 7, y + pad + icon_size + 3);
        pango_cairo_show_layout(cr, layout);
        cairo_set_source_rgba(cr, 0.96, 0.97, 0.99, selected ? 1.0 : 0.90);
        cairo_move_to(cr, x + 6, y + pad + icon_size + 2);
        pango_cairo_show_layout(cr, layout);
        g_free(esc);
        pango_font_description_free(desc);
        g_object_unref(layout);
    }
}

static gboolean on_draw(GtkWidget *w, cairo_t *cr, gpointer data)
{
    (void)data;

    if (wall) {
        gdk_cairo_set_source_pixbuf(cr, wall, 0, 0);
        cairo_paint(cr);
    } else {
        cairo_set_source_rgb(cr, 0.055, 0.063, 0.086);
        cairo_paint(cr);
    }
    if (!show_icons)
        return FALSE;

    {
        guint i;
        for (i = 0; i < items->len; i++) {
            Item *it = g_ptr_array_index(items, i);
            int x, y;
            if (it->dragging)
                draw_icon(w, cr, it, (int)it->x, (int)it->y);
            else {
                cell_rect(it, &x, &y);
                draw_icon(w, cr, it, x, y);
            }
        }
    }
    return FALSE;
}

/* ------------------------------------------------------------------ launch */
static void launch_item(Item *it)
{
    if (!it)
        return;
    if (it->is_desktop && it->exec) {
        char *clean = strip_field_codes(it->exec);
        gchar **argv = NULL;
        gint argc = 0;
        if (g_shell_parse_argv(clean, &argc, &argv, NULL) && argc > 0) {
            if (it->terminal) {
                gchar **nargv = g_new0(gchar *, argc + 3);
                gint i;
                nargv[0] = g_strdup("musk-term");
                nargv[1] = g_strdup("-e");
                for (i = 0; i < argc; i++)
                    nargv[i + 2] = g_strdup(argv[i]);
                nargv[argc + 2] = NULL;
                g_spawn_async(NULL, nargv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL);
                g_strfreev(nargv);
            } else {
                g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL);
            }
            g_strfreev(argv);
        }
        g_free(clean);
        return;
    }
    if (g_file_test(it->path, G_FILE_TEST_IS_DIR)) {
        gchar *argv[] = { "muskfiles", it->path, NULL };
        g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL);
    } else {
        gchar *argv[] = { "musk-open", it->path, NULL };
        g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL);
    }
}

/* ------------------------------------------------------------------ menus */
static void on_create_folder(GtkMenuItem *mi, gpointer data)
{
    GtkWidget *dlg, *content, *entry;
    (void)mi;
    (void)data;

    dlg = gtk_dialog_new_with_buttons("Новая папка", GTK_WINDOW(window),
                                      GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
                                      "Отмена", GTK_RESPONSE_CANCEL,
                                      "Создать", GTK_RESPONSE_ACCEPT, NULL);
    content = gtk_dialog_get_content_area(GTK_DIALOG(dlg));
    gtk_container_set_border_width(GTK_CONTAINER(content), 14);
    gtk_box_pack_start(GTK_BOX(content),
                       gtk_label_new("Имя папки на рабочем столе:"), FALSE, FALSE, 6);
    entry = gtk_entry_new();
    gtk_entry_set_text(GTK_ENTRY(entry), "Новая папка");
    gtk_box_pack_start(GTK_BOX(content), entry, FALSE, FALSE, 0);
    gtk_widget_show_all(dlg);
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
        const char *name = gtk_entry_get_text(GTK_ENTRY(entry));
        if (name && *name && !strchr(name, '/')) {
            char *home = g_build_filename(g_get_home_dir(), "Desktop", NULL);
            char *path = g_build_filename(home, name, NULL);
            g_mkdir_with_parents(path, 0755);
            g_free(path);
            g_free(home);
            rescan();
        }
    }
    gtk_widget_destroy(dlg);
}

static void on_settings(GtkMenuItem *mi, gpointer data)
{
    (void)mi;
    (void)data;
    g_spawn_command_line_async("musk-settings", NULL);
}

static void on_refresh(GtkMenuItem *mi, gpointer data)
{
    (void)mi;
    (void)data;
    rescan();
}

static void set_icon_size(const char *size)
{
    g_strlcpy(icon_size_name, size, sizeof icon_size_name);
    /* write the choice back into theme.conf, preserving the other keys */
    {
        char *data = NULL;
        GString *out = g_string_new(NULL);
        gboolean found = FALSE;
        if (g_file_get_contents(CONF_PATH, &data, NULL, NULL)) {
            char **lines = g_strsplit(data, "\n", -1);
            int i;
            for (i = 0; lines[i]; i++) {
                if (g_str_has_prefix(lines[i], "DESKTOP_ICON_SIZE=")) {
                    g_string_append_printf(out, "DESKTOP_ICON_SIZE=%s\n", size);
                    found = TRUE;
                } else {
                    g_string_append(out, lines[i]);
                    g_string_append_c(out, '\n');
                }
            }
            g_strfreev(lines);
            g_free(data);
        }
        if (!found)
            g_string_append_printf(out, "DESKTOP_ICON_SIZE=%s\n", size);
        g_file_set_contents(CONF_PATH, out->str, -1, NULL);
        g_string_free(out, TRUE);
    }
    load_theme();
    load_wallpaper();
    {
        guint i;
        for (i = 0; i < items->len; i++) {
            Item *it = g_ptr_array_index(items, i);
            if (it->pix)
                g_object_unref(it->pix);
            it->pix = load_icon(it->icon, icon_size);
        }
    }
    gtk_widget_queue_draw(area);
}

static void on_size_small(GtkMenuItem *mi, gpointer data)
{
    (void)mi; (void)data;
    set_icon_size("small");
}

static void on_size_medium(GtkMenuItem *mi, gpointer data)
{
    (void)mi; (void)data;
    set_icon_size("medium");
}

static void on_size_large(GtkMenuItem *mi, gpointer data)
{
    (void)mi; (void)data;
    set_icon_size("large");
}

static void on_toggle_icons(GtkCheckMenuItem *mi, gpointer data)
{
    char *data2 = NULL;
    GString *out = g_string_new(NULL);
    gboolean on = gtk_check_menu_item_get_active(mi);
    gboolean found = FALSE;
    (void)data;

    if (g_file_get_contents(CONF_PATH, &data2, NULL, NULL)) {
        char **lines = g_strsplit(data2, "\n", -1);
        int i;
        for (i = 0; lines[i]; i++) {
            if (g_str_has_prefix(lines[i], "DESKTOP_ICONS=")) {
                g_string_append_printf(out, "DESKTOP_ICONS=%d\n", on ? 1 : 0);
                found = TRUE;
            } else {
                g_string_append(out, lines[i]);
                g_string_append_c(out, '\n');
            }
        }
        g_strfreev(lines);
        g_free(data2);
    }
    if (!found)
        g_string_append_printf(out, "DESKTOP_ICONS=%d\n", on ? 1 : 0);
    g_file_set_contents(CONF_PATH, out->str, -1, NULL);
    g_string_free(out, TRUE);

    show_icons = on;
    gtk_widget_queue_draw(area);
}

static void on_open_item(GtkMenuItem *mi, gpointer data)
{
    (void)mi;
    launch_item((Item *)data);
}

static void on_pin_item(GtkMenuItem *mi, gpointer data)
{
    Item *it = (Item *)data;
    char *cmd;
    (void)mi;
    if (!it)
        return;
    cmd = g_strdup_printf("musk-pin panel add '%s'", it->path);
    g_spawn_command_line_async(cmd, NULL);
    g_free(cmd);
}

static void on_delete_item(GtkMenuItem *mi, gpointer data)
{
    Item *it = (Item *)data;
    GtkWidget *dlg;
    char *msg;
    (void)mi;
    if (!it)
        return;
    if (!it->path || !*it->path) {
        rescan();
        return;
    }
    dlg = gtk_message_dialog_new(GTK_WINDOW(window), GTK_DIALOG_MODAL,
                                 GTK_MESSAGE_QUESTION, GTK_BUTTONS_YES_NO,
                                 "Удалить «%s» с рабочего стола?", it->label);
    gtk_window_set_title(GTK_WINDOW(dlg), "Удалить");
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_YES) {
        GFile *f = g_file_new_for_path(it->path);
        GError *err = NULL;
        if (!g_file_trash(f, NULL, &err)) {
            if (err)
                g_error_free(err);
            msg = g_strdup_printf("rm -rf '%s'", it->path);
            g_spawn_command_line_async(msg, NULL);
            g_free(msg);
        }
        g_object_unref(f);
        rescan();
    }
    gtk_widget_destroy(dlg);
}

static Item *item_at(double x, double y)
{
    guint i;
    for (i = 0; i < items->len; i++) {
        Item *it = g_ptr_array_index(items, i);
        int cx, cy;
        cell_rect(it, &cx, &cy);
        if (x >= cx && x < cx + cell_w && y >= cy && y < cy + cell_h)
            return it;
    }
    return NULL;
}

static void popup_item_menu(Item *it, GdkEventButton *ev)
{
    GtkWidget *menu = gtk_menu_new();
    GtkWidget *open = gtk_menu_item_new_with_label("Открыть");
    g_signal_connect(open, "activate", G_CALLBACK(on_open_item), it);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), open);
    if (it->path && *it->path) {
        if (it->is_desktop) {
            GtkWidget *pin = gtk_menu_item_new_with_label("Закрепить на панели");
            g_signal_connect(pin, "activate", G_CALLBACK(on_pin_item), it);
            gtk_menu_shell_append(GTK_MENU_SHELL(menu), pin);
        }
        gtk_menu_shell_append(GTK_MENU_SHELL(menu),
                              gtk_separator_menu_item_new());
        {
            GtkWidget *del = gtk_menu_item_new_with_label("Удалить");
            g_signal_connect(del, "activate", G_CALLBACK(on_delete_item), it);
            gtk_menu_shell_append(GTK_MENU_SHELL(menu), del);
        }
    }
    gtk_widget_show_all(menu);
    gtk_menu_popup_at_pointer(GTK_MENU(menu), (GdkEvent *)ev);
}

static void popup_desktop_menu(GdkEventButton *ev)
{
    GtkWidget *menu = gtk_menu_new();
    GtkWidget *create = gtk_menu_item_new_with_label("Создать папку");
    GtkWidget *sub = gtk_menu_item_new_with_label("Размер значков");
    GtkWidget *submenu = gtk_menu_new();
    GtkWidget *mi_small = gtk_radio_menu_item_new_with_label(NULL, "Маленькие");
    GSList *group = gtk_radio_menu_item_get_group(GTK_RADIO_MENU_ITEM(mi_small));
    GtkWidget *mi_med = gtk_radio_menu_item_new_with_label(group, "Средние");
    GtkWidget *mi_large = gtk_radio_menu_item_new_with_label(group, "Большие");
    GtkWidget *show = gtk_check_menu_item_new_with_label("Показывать значки");
    GtkWidget *settings = gtk_menu_item_new_with_label("Настройки");
    GtkWidget *refresh = gtk_menu_item_new_with_label("Обновить");

    if (!strcmp(icon_size_name, "small"))
        gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(mi_small), TRUE);
    else if (!strcmp(icon_size_name, "large"))
        gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(mi_large), TRUE);
    else
        gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(mi_med), TRUE);
    gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(show), show_icons);

    g_signal_connect(create, "activate", G_CALLBACK(on_create_folder), NULL);
    g_signal_connect(mi_small, "activate", G_CALLBACK(on_size_small), NULL);
    g_signal_connect(mi_med, "activate", G_CALLBACK(on_size_medium), NULL);
    g_signal_connect(mi_large, "activate", G_CALLBACK(on_size_large), NULL);
    g_signal_connect(show, "toggled", G_CALLBACK(on_toggle_icons), NULL);
    g_signal_connect(settings, "activate", G_CALLBACK(on_settings), NULL);
    g_signal_connect(refresh, "activate", G_CALLBACK(on_refresh), NULL);

    gtk_menu_shell_append(GTK_MENU_SHELL(menu), create);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
    gtk_menu_shell_append(GTK_MENU_SHELL(submenu), mi_small);
    gtk_menu_shell_append(GTK_MENU_SHELL(submenu), mi_med);
    gtk_menu_shell_append(GTK_MENU_SHELL(submenu), mi_large);
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(sub), submenu);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), sub);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), show);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), settings);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), refresh);
    gtk_widget_show_all(menu);
    gtk_menu_popup_at_pointer(GTK_MENU(menu), (GdkEvent *)ev);
}

/* ------------------------------------------------------------------ input */
static guint32 last_click_time;
static Item *last_click_item;

static gboolean on_button_press(GtkWidget *w, GdkEventButton *ev, gpointer data)
{
    Item *it;
    (void)w;
    (void)data;

    if (ev->type != GDK_BUTTON_PRESS)
        return FALSE;

    it = item_at(ev->x, ev->y);
    if (ev->button == 3) {
        if (it) {
            drag_col = it->col;
            drag_row = it->row;
            gtk_widget_queue_draw(area);
            popup_item_menu(it, ev);
        } else {
            drag_col = drag_row = -1;
            gtk_widget_queue_draw(area);
            popup_desktop_menu(ev);
        }
        return TRUE;
    }
    if (ev->button != 1)
        return FALSE;

    if (!it) {
        drag_col = drag_row = -1;
        last_click_item = NULL;
        gtk_widget_queue_draw(area);
        return TRUE;
    }

    if (it == last_click_item && ev->time - last_click_time < 420) {
        last_click_item = NULL;
        launch_item(it);
        return TRUE;
    }
    last_click_item = it;
    last_click_time = ev->time;

    drag_col = it->col;
    drag_row = it->row;
    {
        int cx, cy;
        cell_rect(it, &cx, &cy);
        it->grab_dx = (int)ev->x - cx;
        it->grab_dy = (int)ev->y - cy;
        it->x = cx;
        it->y = cy;
        it->dragging = FALSE;
    }
    gtk_widget_queue_draw(area);
    return TRUE;
}

static gboolean on_motion(GtkWidget *w, GdkEventMotion *ev, gpointer data)
{
    Item *it = NULL;
    guint i;
    (void)w;
    (void)data;

    if (!(ev->state & GDK_BUTTON1_MASK))
        return FALSE;
    for (i = 0; i < items->len; i++) {
        Item *cand = g_ptr_array_index(items, i);
        if (cand->col == drag_col && cand->row == drag_row) {
            it = cand;
            break;
        }
    }
    if (!it)
        return FALSE;
    {
        int nx = (int)ev->x - it->grab_dx;
        int ny = (int)ev->y - it->grab_dy;
        if (!it->dragging && (abs(nx - (int)it->x) > 5 || abs(ny - (int)it->y) > 5))
            it->dragging = TRUE;
        if (it->dragging) {
            it->x = nx;
            it->y = ny;
            gtk_widget_queue_draw(area);
            return TRUE;
        }
    }
    return FALSE;
}

static gboolean on_button_release(GtkWidget *w, GdkEventButton *ev, gpointer data)
{
    Item *it = NULL;
    guint i;
    (void)w;
    (void)data;

    if (ev->button != 1)
        return FALSE;
    for (i = 0; i < items->len; i++) {
        Item *cand = g_ptr_array_index(items, i);
        if (cand->col == drag_col && cand->row == drag_row) {
            it = cand;
            break;
        }
    }
    if (it && it->dragging) {
        int top = (!strcmp(panel_pos, "top") ? panel_height : 0);
        int col = (int)((it->x - origin_x + cell_w / 2) / cell_w);
        int row = (int)((it->y - top - origin_y + cell_h / 2) / cell_h);
        if (col < 0) col = 0;
        if (row < 0) row = 0;
        if (col >= max_cols()) col = max_cols() - 1;
        if (row >= max_rows()) row = max_rows() - 1;
        if (!cell_free(col, row, it)) {
            /* nearest free cell around the drop point */
            int d, best = 9999, bc = col, br = row;
            int c, r;
            for (c = 0; c < max_cols(); c++)
                for (r = 0; r < max_rows(); r++) {
                    if (!cell_free(c, r, it))
                        continue;
                    d = abs(c - col) + abs(r - row);
                    if (d < best) {
                        best = d;
                        bc = c;
                        br = r;
                    }
                }
            col = bc;
            row = br;
        }
        it->col = col;
        it->row = row;
        it->dragging = FALSE;
        drag_col = col;
        drag_row = row;
        schedule_save();
    }
    gtk_widget_queue_draw(area);
    return TRUE;
}

/* ------------------------------------------------------------------ dnd */
static void on_drag_data(GtkWidget *w, GdkDragContext *ctx, gint x, gint y,
                         GtkSelectionData *sel, guint info, guint time, gpointer data)
{
    gchar **uris;
    char *home;
    (void)w; (void)x; (void)y; (void)info; (void)data;

    uris = gtk_selection_data_get_uris(sel);
    home = g_build_filename(g_get_home_dir(), "Desktop", NULL);
    if (uris) {
        int i;
        for (i = 0; uris[i]; i++) {
            char *path = g_filename_from_uri(uris[i], NULL, NULL);
            if (!path)
                continue;
            {
                char *base = g_path_get_basename(path);
                char *dest = g_build_filename(home, base, NULL);
                GFile *src = g_file_new_for_path(path);
                GFile *dst = g_file_new_for_path(dest);
                if (!g_file_test(dest, G_FILE_TEST_EXISTS))
                    g_file_copy(src, dst, G_FILE_COPY_NONE, NULL, NULL, NULL, NULL);
                g_object_unref(src);
                g_object_unref(dst);
                g_free(dest);
                g_free(base);
            }
            g_free(path);
        }
        g_strfreev(uris);
        gtk_drag_finish(ctx, TRUE, FALSE, time);
        rescan();
    } else {
        gtk_drag_finish(ctx, FALSE, FALSE, time);
    }
    g_free(home);
}

/* ------------------------------------------------------------------ reload */
static gboolean rescan_idle(gpointer data)
{
    (void)data;
    rescan_id = 0;
    rescan();
    return G_SOURCE_REMOVE;
}

static void schedule_rescan(void)
{
    if (rescan_id)
        g_source_remove(rescan_id);
    rescan_id = g_timeout_add(400, rescan_idle, NULL);
}

static void on_dir_changed(GFileMonitor *mon, GFile *file, GFile *other,
                           GFileMonitorEvent ev, gpointer data)
{
    (void)mon; (void)file; (void)other; (void)ev; (void)data;
    schedule_rescan();
}

static gboolean on_reload_signal(gpointer data)
{
    (void)data;
    load_theme();
    load_wallpaper();
    {
        guint i;
        for (i = 0; i < items->len; i++) {
            Item *it = g_ptr_array_index(items, i);
            if (it->pix)
                g_object_unref(it->pix);
            it->pix = load_icon(it->icon, icon_size);
        }
    }
    gtk_widget_queue_draw(area);
    return G_SOURCE_CONTINUE;
}

static gboolean on_rescan_signal(gpointer data)
{
    (void)data;
    schedule_rescan();
    return G_SOURCE_CONTINUE;
}

/* ------------------------------------------------------------------ main */
static gboolean on_configure(GtkWidget *w, GdkEventConfigure *ev, gpointer data)
{
    (void)w; (void)data;
    if (ev->width != screen_w || ev->height != screen_h) {
        screen_w = ev->width;
        screen_h = ev->height;
        load_wallpaper();
        gtk_widget_queue_draw(area);
    }
    return FALSE;
}

int main(int argc, char **argv)
{
    GdkScreen *scr;
    GFile *dir;
    GFileMonitor *mon;

    gtk_init(&argc, &argv);
    load_theme();

    scr = gdk_screen_get_default();
    screen_w = gdk_screen_get_width(scr);
    screen_h = gdk_screen_get_height(scr);
    load_wallpaper();

    window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(window), "MuskOS Desktop");
    gtk_window_set_decorated(GTK_WINDOW(window), FALSE);
    gtk_window_set_resizable(GTK_WINDOW(window), FALSE);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(window), TRUE);
    gtk_window_set_skip_pager_hint(GTK_WINDOW(window), TRUE);
    gtk_window_set_keep_below(GTK_WINDOW(window), TRUE);
    gtk_window_set_accept_focus(GTK_WINDOW(window), FALSE);
    gtk_window_set_type_hint(GTK_WINDOW(window), GDK_WINDOW_TYPE_HINT_DESKTOP);
    gtk_window_stick(GTK_WINDOW(window));
    gtk_window_set_default_size(GTK_WINDOW(window), screen_w, screen_h);
    gtk_window_move(GTK_WINDOW(window), 0, 0);

    area = gtk_drawing_area_new();
    gtk_widget_set_size_request(area, screen_w, screen_h);
    gtk_widget_add_events(area,
        GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK |
        GDK_POINTER_MOTION_MASK | GDK_BUTTON1_MOTION_MASK |
        GDK_ENTER_NOTIFY_MASK);
    gtk_container_add(GTK_CONTAINER(window), area);

    items = g_ptr_array_new_with_free_func((GDestroyNotify)item_free);
    rescan();

    g_signal_connect(area, "draw", G_CALLBACK(on_draw), NULL);
    g_signal_connect(area, "button-press-event", G_CALLBACK(on_button_press), NULL);
    g_signal_connect(area, "button-release-event", G_CALLBACK(on_button_release), NULL);
    g_signal_connect(area, "motion-notify-event", G_CALLBACK(on_motion), NULL);
    g_signal_connect(window, "configure-event", G_CALLBACK(on_configure), NULL);

    gtk_drag_dest_set(area, GTK_DEST_DEFAULT_ALL, NULL, 0, GDK_ACTION_COPY);
    gtk_drag_dest_add_uri_targets(area);
    g_signal_connect(area, "drag-data-received", G_CALLBACK(on_drag_data), NULL);

    g_unix_signal_add(SIGUSR1, on_reload_signal, NULL);
    g_unix_signal_add(SIGUSR2, on_rescan_signal, NULL);

    {
        char *home = g_build_filename(g_get_home_dir(), "Desktop", NULL);
        dir = g_file_new_for_path(home);
        mon = g_file_monitor_directory(dir, G_FILE_MONITOR_NONE, NULL, NULL);
        if (mon)
            g_signal_connect(mon, "changed", G_CALLBACK(on_dir_changed), NULL);
        g_free(home);
    }

    gtk_widget_show_all(window);
    gtk_window_fullscreen(GTK_WINDOW(window));
    gtk_main();

    if (mon)
        g_object_unref(mon);
    if (dir)
        g_object_unref(dir);
    return 0;
}
