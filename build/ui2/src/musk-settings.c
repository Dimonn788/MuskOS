/* musk-settings - MuskOS control centre (GTK3)
 *
 * Edits /etc/muskos/theme.conf and applies it through musk-apply-theme.
 * Pages: Appearance, Panel, Display, Keyboard, System.
 */
#include <gtk/gtk.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/utsname.h>

#define CONF_PATH "/etc/muskos/theme.conf"
#define WALL_DIR  "/usr/share/muskos/wallpapers"

typedef struct {
    char accent[16];
    char theme[16];
    char wallpaper[32];
    char panel_pos[16];
    int panel_height;
    int autohide;
    int clock24;
    int clock_date;
    int clock_seconds;
    int font_size;
    char resolution[32];
    int desktop_icons;
    char desktop_icon_size[16];
} Conf;

static Conf conf;
static GtkWidget *main_window;
static GtkWidget *status_label;
static GtkWidget *color_button;
static GtkWidget *wall_view;
static GtkWidget *res_combo;
static GtkWidget *host_entry;

/* ------------------------------------------------------------------ helpers */
static void conf_defaults(Conf *c)
{
    g_strlcpy(c->accent, "#D9AE63", sizeof c->accent);
    g_strlcpy(c->theme, "dark", sizeof c->theme);
    g_strlcpy(c->wallpaper, "aurora", sizeof c->wallpaper);
    g_strlcpy(c->panel_pos, "top", sizeof c->panel_pos);
    c->panel_height = 46;
    c->autohide = 0;
    c->clock24 = 1;
    c->clock_date = 1;
    c->clock_seconds = 0;
    c->font_size = 11;
    g_strlcpy(c->resolution, "auto", sizeof c->resolution);
    c->desktop_icons = 1;
    g_strlcpy(c->desktop_icon_size, "medium", sizeof c->desktop_icon_size);
}

static void trim(char *s)
{
    char *p = s;
    size_t n;
    while (*p == ' ' || *p == '\t' || *p == '"' || *p == '\'')
        p++;
    if (p != s)
        memmove(s, p, strlen(p) + 1);
    n = strlen(s);
    while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == ' ' ||
                     s[n - 1] == '\t' || s[n - 1] == '"' || s[n - 1] == '\''))
        s[--n] = 0;
}

static void conf_load(void)
{
    FILE *f;
    char line[512];

    conf_defaults(&conf);
    f = fopen(CONF_PATH, "r");
    if (!f)
        return;
    while (fgets(line, sizeof line, f)) {
        char *eq;
        char *key = line;
        char *val;
        if (line[0] == '#' || line[0] == '\n')
            continue;
        eq = strchr(line, '=');
        if (!eq)
            continue;
        *eq = 0;
        val = eq + 1;
        trim(key);
        trim(val);
        if (!strcmp(key, "ACCENT"))
            g_strlcpy(conf.accent, val, sizeof conf.accent);
        else if (!strcmp(key, "THEME"))
            g_strlcpy(conf.theme, val, sizeof conf.theme);
        else if (!strcmp(key, "WALLPAPER"))
            g_strlcpy(conf.wallpaper, val, sizeof conf.wallpaper);
        else if (!strcmp(key, "PANEL_POS"))
            g_strlcpy(conf.panel_pos, val, sizeof conf.panel_pos);
        else if (!strcmp(key, "PANEL_HEIGHT"))
            conf.panel_height = atoi(val);
        else if (!strcmp(key, "PANEL_AUTOHIDE"))
            conf.autohide = atoi(val);
        else if (!strcmp(key, "CLOCK_24H"))
            conf.clock24 = atoi(val);
        else if (!strcmp(key, "CLOCK_DATE"))
            conf.clock_date = atoi(val);
        else if (!strcmp(key, "CLOCK_SECONDS"))
            conf.clock_seconds = atoi(val);
        else if (!strcmp(key, "FONT_SIZE"))
            conf.font_size = atoi(val);
        else if (!strcmp(key, "RESOLUTION"))
            g_strlcpy(conf.resolution, val, sizeof conf.resolution);
        else if (!strcmp(key, "DESKTOP_ICONS"))
            conf.desktop_icons = atoi(val);
        else if (!strcmp(key, "DESKTOP_ICON_SIZE"))
            g_strlcpy(conf.desktop_icon_size, val, sizeof conf.desktop_icon_size);
    }
    fclose(f);
    if (conf.panel_height < 36 || conf.panel_height > 72)
        conf.panel_height = 46;
    if (conf.font_size < 8 || conf.font_size > 16)
        conf.font_size = 11;
}

static void conf_save(void)
{
    FILE *f = fopen(CONF_PATH, "w");
    if (!f) {
        gtk_label_set_text(GTK_LABEL(status_label),
                           "Не удалось записать /etc/muskos/theme.conf");
        return;
    }
    fprintf(f,
            "# MuskOS appearance settings (written by musk-settings)\n"
            "ACCENT=%s\nTHEME=%s\nWALLPAPER=%s\nPANEL_POS=%s\nPANEL_HEIGHT=%d\n"
            "PANEL_AUTOHIDE=%d\nCLOCK_24H=%d\nCLOCK_DATE=%d\nCLOCK_SECONDS=%d\n"
            "FONT_SIZE=%d\nRESOLUTION=%s\n"
            "DESKTOP_ICONS=%d\nDESKTOP_ICON_SIZE=%s\n",
            conf.accent, conf.theme, conf.wallpaper, conf.panel_pos,
            conf.panel_height, conf.autohide, conf.clock24, conf.clock_date,
            conf.clock_seconds, conf.font_size, conf.resolution,
            conf.desktop_icons, conf.desktop_icon_size);
    fclose(f);
}

static int run_cmd(const char *cmd)
{
    GError *err = NULL;
    int status = -1;
    char *out = NULL;
    if (!g_spawn_command_line_sync(cmd, &out, NULL, &status, &err)) {
        if (err)
            g_error_free(err);
        return -1;
    }
    g_free(out);
    return status;
}

static void apply_resolution(void)
{
    char *out = NULL;
    char name[128] = "";
    int status = 0;
    char cmd[320];

    if (!strcmp(conf.resolution, "auto"))
        return;
    if (!g_spawn_command_line_sync("xrandr --query", &out, NULL, &status, NULL))
        return;
    if (out) {
        char *p = out;
        while (*p) {
            char *eol = strchr(p, '\n');
            char *sp;
            if (eol)
                *eol = 0;
            sp = strstr(p, " connected");
            if (sp) {
                size_t n = (size_t)(sp - p);
                if (n > 0 && n < sizeof name) {
                    memcpy(name, p, n);
                    name[n] = 0;
                }
                break;
            }
            if (!eol)
                break;
            p = eol + 1;
        }
        g_free(out);
    }
    if (!name[0])
        return;
    g_snprintf(cmd, sizeof cmd, "xrandr --output %s --mode %s", name, conf.resolution);
    run_cmd(cmd);
}

static void apply_theme(void)
{
    char *cmd = g_find_program_in_path("musk-apply-theme");
    conf_save();
    if (cmd) {
        run_cmd("musk-apply-theme >/tmp/musk-apply-theme.log 2>&1");
        g_free(cmd);
    }
    apply_resolution();
}

/* ------------------------------------------------------------------ widgets */
static GtkWidget *page_box(void)
{
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_container_set_border_width(GTK_CONTAINER(box), 18);
    return box;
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

static GtkWidget *hint_label(const char *text)
{
    GtkWidget *l = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
    gtk_label_set_line_wrap(GTK_LABEL(l), TRUE);
    gtk_style_context_add_class(gtk_widget_get_style_context(l), "dim-label");
    return l;
}

static GtkWidget *row(const char *label, GtkWidget *widget)
{
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    GtkWidget *l = gtk_label_new(label);
    gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
    gtk_widget_set_size_request(l, 210, -1);
    gtk_box_pack_start(GTK_BOX(box), l, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), widget, FALSE, FALSE, 0);
    return box;
}

/* the sound page reuses the mixer code of the standalone musk-sound program */
#include "musk-mixer.h"

/* ------------------------------------------------------------------ appearance */
static void set_accent(const char *hex)
{
    GdkRGBA rgba;
    g_strlcpy(conf.accent, hex, sizeof conf.accent);
    if (gdk_rgba_parse(&rgba, hex))
        gtk_color_chooser_set_rgba(GTK_COLOR_CHOOSER(color_button), &rgba);
}

static void on_color_set(GtkColorButton *chooser, gpointer data)
{
    GdkRGBA rgba;
    char buf[16];
    (void)data;
    gtk_color_chooser_get_rgba(GTK_COLOR_CHOOSER(chooser), &rgba);
    g_snprintf(buf, sizeof buf, "#%02X%02X%02X",
               (int)(rgba.red * 255 + 0.5), (int)(rgba.green * 255 + 0.5),
               (int)(rgba.blue * 255 + 0.5));
    g_strlcpy(conf.accent, buf, sizeof conf.accent);
}

static void on_swatch(GtkButton *b, gpointer data)
{
    const char *hex = data;
    (void)b;
    set_accent(hex);
    gtk_label_set_text(GTK_LABEL(status_label), "Акцент изменён — нажмите «Применить»");
}

static GtkWidget *make_swatches(void)
{
    static const char *colors[] = {
        "#D9AE63", "#F2D49B", "#2FB6A8", "#5FD0A0",
        "#E7B15A", "#E46969", "#D98AA8", "#8B96A8"
    };
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    guint i;
    for (i = 0; i < G_N_ELEMENTS(colors); i++) {
        GtkWidget *b = gtk_button_new();
        GtkStyleContext *ctx = gtk_widget_get_style_context(b);
        GtkCssProvider *provider = gtk_css_provider_new();
        char cls[32];
        char *css;
        g_snprintf(cls, sizeof cls, "swatch%u", i);
        css = g_strdup_printf(
            ".%s { background-image: none; background-color: %s; min-width: 26px; "
            "min-height: 26px; border-radius: 14px; border: 1px solid alpha(#ffffff, 0.35); "
            "box-shadow: none; padding: 0; }"
            ".%s:hover { border: 2px solid alpha(#ffffff, 0.85); }",
            cls, colors[i], cls);
        gtk_css_provider_load_from_data(provider, css, -1, NULL);
        gtk_style_context_add_provider(ctx, GTK_STYLE_PROVIDER(provider),
                                       GTK_STYLE_PROVIDER_PRIORITY_USER);
        gtk_style_context_add_class(ctx, cls);
        g_free(css);
        g_object_unref(provider);
        gtk_widget_set_tooltip_text(b, colors[i]);
        g_signal_connect(b, "clicked", G_CALLBACK(on_swatch), (gpointer)colors[i]);
        gtk_box_pack_start(GTK_BOX(box), b, FALSE, FALSE, 0);
    }
    return box;
}

static void on_wall_selected(GtkIconView *view, gpointer data);

static void on_wall_selected(GtkIconView *view, gpointer data)
{
    GtkTreeModel *model = gtk_icon_view_get_model(view);
    GList *sel = gtk_icon_view_get_selected_items(view);
    GtkTreeIter it;
    gchar *id = NULL;
    (void)data;
    if (sel) {
        if (gtk_tree_model_get_iter(model, &it, (GtkTreePath *)sel->data)) {
            gtk_tree_model_get(model, &it, 2, &id, -1);
            if (id) {
                g_strlcpy(conf.wallpaper, id, sizeof conf.wallpaper);
                g_free(id);
            }
        }
        g_list_free_full(sel, (GDestroyNotify)gtk_tree_path_free);
    }
}

static GtkWidget *make_wallpaper_view(void)
{
    GtkListStore *store = gtk_list_store_new(3, GDK_TYPE_PIXBUF, G_TYPE_STRING, G_TYPE_STRING);
    static const char *ids[] = {
        "aurora", "ember", "graphite", "ocean", "musk",
        "midnight", "sand", "forest", "violet", "ice", "none"
    };
    static const char *names[] = {
        "Aurora", "Ember", "Graphite", "Ocean", "Musk",
        "Midnight", "Sand", "Forest", "Violet", "Ice", "Без обоев"
    };
    GtkWidget *sw = gtk_scrolled_window_new(NULL, NULL);
    GtkWidget *view;
    guint i;
    GtkTreeIter it;

    for (i = 0; i < G_N_ELEMENTS(ids); i++) {
        GdkPixbuf *pb = NULL;
        char path[512];
        if (strcmp(ids[i], "none") != 0) {
            g_snprintf(path, sizeof path, WALL_DIR "/%s.png", ids[i]);
            pb = gdk_pixbuf_new_from_file_at_scale(path, 176, 99, TRUE, NULL);
        }
        if (!pb) {
            pb = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 176, 99);
            gdk_pixbuf_fill(pb, 0x101216ff);
        }
        gtk_list_store_append(store, &it);
        gtk_list_store_set(store, &it, 0, pb, 1, names[i], 2, ids[i], -1);
        g_object_unref(pb);
    }

    view = gtk_icon_view_new_with_model(GTK_TREE_MODEL(store));
    g_object_unref(store);
    gtk_icon_view_set_pixbuf_column(GTK_ICON_VIEW(view), 0);
    gtk_icon_view_set_text_column(GTK_ICON_VIEW(view), 1);
    gtk_icon_view_set_item_width(GTK_ICON_VIEW(view), 190);
    gtk_icon_view_set_columns(GTK_ICON_VIEW(view), 3);
    gtk_icon_view_set_margin(GTK_ICON_VIEW(view), 4);
    gtk_icon_view_set_spacing(GTK_ICON_VIEW(view), 8);
    gtk_icon_view_set_selection_mode(GTK_ICON_VIEW(view), GTK_SELECTION_SINGLE);
    g_signal_connect(view, "selection-changed", G_CALLBACK(on_wall_selected), NULL);

    /* preselect the configured wallpaper */
    for (i = 0; i < G_N_ELEMENTS(ids); i++) {
        if (!strcmp(ids[i], conf.wallpaper)) {
            GtkTreePath *p = gtk_tree_path_new_from_indices((int)i, -1);
            gtk_icon_view_select_path(GTK_ICON_VIEW(view), p);
            gtk_tree_path_free(p);
            break;
        }
    }

    gtk_container_add(GTK_CONTAINER(sw), view);
    gtk_widget_set_size_request(sw, -1, 280);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    wall_view = view;
    return sw;
}

static void on_theme_changed(GtkComboBox *cb, gpointer data)
{
    int i = gtk_combo_box_get_active(cb);
    g_strlcpy(conf.theme, i == 1 ? "light" : "dark", sizeof conf.theme);
    (void)data;
}

static void on_font_changed(GtkSpinButton *sp, gpointer data)
{
    conf.font_size = gtk_spin_button_get_value_as_int(sp);
    (void)data;
}

static GtkWidget *page_appearance(void)
{
    GtkWidget *box = page_box();
    GtkWidget *theme = gtk_combo_box_text_new();

    gtk_box_pack_start(GTK_BOX(box), section_label("Оформление"), FALSE, FALSE, 0);

    color_button = gtk_color_button_new();
    gtk_color_chooser_set_use_alpha(GTK_COLOR_CHOOSER(color_button), FALSE);
    gtk_widget_set_size_request(color_button, 64, 30);
    {
        GdkRGBA rgba;
        if (gdk_rgba_parse(&rgba, conf.accent))
            gtk_color_chooser_set_rgba(GTK_COLOR_CHOOSER(color_button), &rgba);
    }
    g_signal_connect(color_button, "color-set", G_CALLBACK(on_color_set), NULL);
    gtk_box_pack_start(GTK_BOX(box), row("Акцентный цвет", color_button), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), make_swatches(), FALSE, FALSE, 0);

    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(theme), "Тёмная");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(theme), "Светлая");
    gtk_combo_box_set_active(GTK_COMBO_BOX(theme), strcmp(conf.theme, "light") ? 0 : 1);
    g_signal_connect(theme, "changed", G_CALLBACK(on_theme_changed), NULL);
    gtk_box_pack_start(GTK_BOX(box), row("Тема интерфейса", theme), FALSE, FALSE, 0);

    {
        GtkWidget *spin = gtk_spin_button_new_with_range(8, 16, 1);
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(spin), conf.font_size);
        g_signal_connect(spin, "value-changed", G_CALLBACK(on_font_changed), NULL);
        gtk_box_pack_start(GTK_BOX(box), row("Размер шрифта", spin), FALSE, FALSE, 0);
    }

    gtk_box_pack_start(GTK_BOX(box), section_label("Обои рабочего стола"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), make_wallpaper_view(), TRUE, TRUE, 0);
    return box;
}

/* ------------------------------------------------------------------ panel */
static void on_panel_pos(GtkComboBox *cb, gpointer data)
{
    static const char *positions[] = {"top", "bottom", "left", "right"};
    int active = gtk_combo_box_get_active(cb);
    if (active >= 0 && active < 4)
        g_strlcpy(conf.panel_pos, positions[active], sizeof conf.panel_pos);
    (void)data;
}

static void on_panel_height(GtkSpinButton *sp, gpointer data)
{
    conf.panel_height = gtk_spin_button_get_value_as_int(sp);
    (void)data;
}

static void on_switch(GtkSwitch *sw, GParamSpec *ps, gpointer data)
{
    gboolean v = gtk_switch_get_active(sw);
    int *target = data;
    *target = v ? 1 : 0;
    (void)ps;
}

static GtkWidget *switch_row(const char *label, int *value)
{
    GtkWidget *sw = gtk_switch_new();
    gtk_switch_set_active(GTK_SWITCH(sw), *value ? TRUE : FALSE);
    g_signal_connect(sw, "notify::active", G_CALLBACK(on_switch), value);
    gtk_widget_set_halign(sw, GTK_ALIGN_START);
    return row(label, sw);
}

static GtkWidget *page_panel(void)
{
    GtkWidget *box = page_box();
    GtkWidget *pos = gtk_combo_box_text_new();
    GtkWidget *spin = gtk_spin_button_new_with_range(36, 72, 2);

    gtk_box_pack_start(GTK_BOX(box), section_label("Панель задач"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box),
                       hint_label("Панель занимает всю ширину экрана. Здесь можно выбрать её "
                                  "положение, высоту и поведение."), FALSE, FALSE, 0);

    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(pos), "Сверху");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(pos), "Снизу");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(pos), "Слева");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(pos), "Справа");
    int pos_index = !strcmp(conf.panel_pos, "bottom") ? 1 :
                    !strcmp(conf.panel_pos, "left") ? 2 :
                    !strcmp(conf.panel_pos, "right") ? 3 : 0;
    gtk_combo_box_set_active(GTK_COMBO_BOX(pos), pos_index);
    g_signal_connect(pos, "changed", G_CALLBACK(on_panel_pos), NULL);
    gtk_box_pack_start(GTK_BOX(box), row("Положение", pos), FALSE, FALSE, 0);

    gtk_spin_button_set_value(GTK_SPIN_BUTTON(spin), conf.panel_height);
    g_signal_connect(spin, "value-changed", G_CALLBACK(on_panel_height), NULL);
    gtk_box_pack_start(GTK_BOX(box), row("Высота, px", spin), FALSE, FALSE, 0);

    gtk_box_pack_start(GTK_BOX(box), switch_row("Скрывать автоматически", &conf.autohide),
                       FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), section_label("Часы"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), switch_row("24-часовой формат", &conf.clock24),
                       FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), switch_row("Показывать дату", &conf.clock_date),
                       FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), switch_row("Показывать секунды", &conf.clock_seconds),
                       FALSE, FALSE, 0);
    return box;
}

/* ------------------------------------------------------------------ desktop */
static void on_desktop_size(GtkComboBox *cb, gpointer data)
{
    int i = gtk_combo_box_get_active(cb);
    if (i == 0)
        g_strlcpy(conf.desktop_icon_size, "small", sizeof conf.desktop_icon_size);
    else if (i == 2)
        g_strlcpy(conf.desktop_icon_size, "large", sizeof conf.desktop_icon_size);
    else
        g_strlcpy(conf.desktop_icon_size, "medium", sizeof conf.desktop_icon_size);
    (void)data;
}

static void on_open_desktop_folder(GtkButton *b, gpointer data)
{
    char *cmd;
    (void)b;
    (void)data;
    cmd = g_strdup_printf("muskfiles '%s/Desktop'", g_get_home_dir());
    g_spawn_command_line_async(cmd, NULL);
    g_free(cmd);
}

static void on_desktop_apply(GtkButton *b, gpointer data)
{
    (void)b;
    (void)data;
    apply_theme();
    if (g_find_program_in_path("musk-desktop"))
        g_spawn_command_line_async("pkill -USR1 -x musk-desktop", NULL);
    gtk_label_set_text(GTK_LABEL(status_label), "Рабочий стол обновлён");
}

static GtkWidget *page_desktop(void)
{
    GtkWidget *box = page_box();
    GtkWidget *size = gtk_combo_box_text_new();
    GtkWidget *open = gtk_button_new_with_label("Открыть папку «Рабочий стол»");
    GtkWidget *refresh = gtk_button_new_with_label("Обновить значки");

    gtk_box_pack_start(GTK_BOX(box), section_label("Значки рабочего стола"),
                       FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box),
                       hint_label("Рабочий стол — это обычная папка ~/Desktop. "
                                  "Файлы, папки и ярлыки, положенные туда, "
                                  "появляются на экране. Значки можно перетаскивать "
                                  "и закреплять из меню «Пуск»."),
                       FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box),
                       switch_row("Показывать значки на рабочем столе",
                                  &conf.desktop_icons),
                       FALSE, FALSE, 0);

    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(size), "Маленькие");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(size), "Средние");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(size), "Большие");
    if (!strcmp(conf.desktop_icon_size, "small"))
        gtk_combo_box_set_active(GTK_COMBO_BOX(size), 0);
    else if (!strcmp(conf.desktop_icon_size, "large"))
        gtk_combo_box_set_active(GTK_COMBO_BOX(size), 2);
    else
        gtk_combo_box_set_active(GTK_COMBO_BOX(size), 1);
    g_signal_connect(size, "changed", G_CALLBACK(on_desktop_size), NULL);
    gtk_box_pack_start(GTK_BOX(box), row("Размер значков", size), FALSE, FALSE, 0);

    {
        GtkWidget *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_box_pack_start(GTK_BOX(h), open, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(h), refresh, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(box), h, FALSE, FALSE, 0);
    }
    g_signal_connect(open, "clicked", G_CALLBACK(on_open_desktop_folder), NULL);
    g_signal_connect(refresh, "clicked", G_CALLBACK(on_desktop_apply), NULL);

    gtk_box_pack_start(GTK_BOX(box), section_label("Подсказка"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box),
                       hint_label("Чтобы закрепить программу на рабочем столе, "
                                  "нажмите правой кнопкой на её значок в меню "
                                  "«Пуск» и выберите «Закрепить на рабочем столе». "
                                  "На панель — «Закрепить на панели»."),
                       FALSE, FALSE, 0);
    return box;
}

/* ------------------------------------------------------------------ sound */
static GtkWidget *page_sound(void)
{
    return musk_mixer_page(section_label, hint_label);
}

/* ------------------------------------------------------------------ display */
static GtkWidget *res_status;

static void fill_resolutions(void)
{
    FILE *p;
    char line[512];
    GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    GtkComboBoxText *cb = GTK_COMBO_BOX_TEXT(res_combo);
    char current[64] = "";

    gtk_combo_box_text_remove_all(cb);
    gtk_combo_box_text_append_text(cb, "Авто (текущее)");

    p = popen("xrandr --query 2>/dev/null", "r");
    if (p) {
        while (fgets(line, sizeof line, p)) {
            char mode[64];
            char *star;
            if (sscanf(line, " %63s", mode) != 1)
                continue;
            if (!strchr(mode, 'x') || !g_ascii_isdigit(mode[0]))
                continue;
            star = strchr(line, '*');
            if (star && !current[0])
                g_strlcpy(current, mode, sizeof current);
            if (g_hash_table_contains(seen, mode))
                continue;
            g_hash_table_add(seen, g_strdup(mode));
            gtk_combo_box_text_append_text(cb, mode);
        }
        pclose(p);
    }
    g_hash_table_destroy(seen);

    if (strcmp(conf.resolution, "auto") != 0) {
        GtkTreeModel *m = GTK_TREE_MODEL(gtk_combo_box_get_model(GTK_COMBO_BOX(res_combo)));
        GtkTreeIter it;
        int idx = 0, found = 0;
        if (gtk_tree_model_get_iter_first(m, &it)) {
            do {
                gchar *txt = NULL;
                gtk_tree_model_get(m, &it, 0, &txt, -1);
                if (txt && !strcmp(txt, conf.resolution)) {
                    gtk_combo_box_set_active(GTK_COMBO_BOX(res_combo), idx);
                    found = 1;
                }
                g_free(txt);
                idx++;
            } while (!found && gtk_tree_model_iter_next(m, &it));
        }
    } else {
        gtk_combo_box_set_active(GTK_COMBO_BOX(res_combo), 0);
    }

    if (res_status) {
        char buf[256];
        g_snprintf(buf, sizeof buf, "Текущее разрешение: %s",
                   current[0] ? current : "не определено");
        gtk_label_set_text(GTK_LABEL(res_status), buf);
    }
}

static void on_res_changed(GtkComboBox *cb, gpointer data)
{
    gchar *txt = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(cb));
    if (txt) {
        if (!strcmp(txt, "Авто (текущее)"))
            g_strlcpy(conf.resolution, "auto", sizeof conf.resolution);
        else
            g_strlcpy(conf.resolution, txt, sizeof conf.resolution);
        g_free(txt);
    }
    (void)data;
}

static void on_res_apply(GtkButton *b, gpointer data)
{
    (void)b;
    (void)data;
    if (!strcmp(conf.resolution, "auto")) {
        gtk_label_set_text(GTK_LABEL(status_label), "Разрешение: авто");
        return;
    }
    apply_resolution();
    gtk_label_set_text(GTK_LABEL(status_label), "Разрешение применено");
    fill_resolutions();
}

static void on_res_refresh(GtkButton *b, gpointer data)
{
    (void)b;
    (void)data;
    fill_resolutions();
}

static GtkWidget *page_display(void)
{
    GtkWidget *box = page_box();
    GtkWidget *refresh = gtk_button_new_with_label("Обновить список");
    GtkWidget *apply = gtk_button_new_with_label("Применить разрешение");

    gtk_box_pack_start(GTK_BOX(box), section_label("Экран"), FALSE, FALSE, 0);
    res_status = hint_label("Текущее разрешение: ...");
    gtk_box_pack_start(GTK_BOX(box), res_status, FALSE, FALSE, 0);

    res_combo = gtk_combo_box_text_new();
    g_signal_connect(res_combo, "changed", G_CALLBACK(on_res_changed), NULL);
    gtk_box_pack_start(GTK_BOX(box), row("Разрешение", res_combo), FALSE, FALSE, 0);

    {
        GtkWidget *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_box_pack_start(GTK_BOX(h), refresh, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(h), apply, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(box), h, FALSE, FALSE, 0);
    }
    gtk_box_pack_start(GTK_BOX(box),
                       hint_label("Список режимов берётся у видеодрайвера (xrandr). "
                                  "В виртуальной машине доступны не все разрешения."),
                       FALSE, FALSE, 0);

    g_signal_connect(refresh, "clicked", G_CALLBACK(on_res_refresh), NULL);
    g_signal_connect(apply, "clicked", G_CALLBACK(on_res_apply), NULL);
    fill_resolutions();
    return box;
}

/* ------------------------------------------------------------------ keyboard */
static void on_kb_apply(GtkButton *b, gpointer data)
{
    GtkWidget *layout = data;
    const char *lay = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(layout));
    char cmd[256];
    FILE *f;
    (void)b;
    if (!lay)
        return;
    f = fopen("/etc/muskos/keyboard.conf", "w");
    if (f) {
        fprintf(f, "# keyboard layouts for the X11 session (first = default)\n"
                   "KB_LAYOUT=%s\nKB_OPTIONS=grp:alt_shift_toggle\n", lay);
        fclose(f);
    }
    g_snprintf(cmd, sizeof cmd,
               "setxkbmap -layout '%s' -option grp:alt_shift_toggle 2>/dev/null", lay);
    run_cmd(cmd);
    gtk_label_set_text(GTK_LABEL(status_label), "Раскладка применена");
}

static GtkWidget *page_keyboard(void)
{
    GtkWidget *box = page_box();
    GtkWidget *layout = gtk_combo_box_text_new();
    GtkWidget *apply = gtk_button_new_with_label("Применить раскладку");
    char cur[64] = "us,ru";
    FILE *f = fopen("/etc/muskos/keyboard.conf", "r");
    char line[256];
    const char *opts[] = { "us,ru", "us", "ru", "de", "fr", "es", "us,ua", NULL };
    int i, active = 0;

    if (f) {
        while (fgets(line, sizeof line, f)) {
            if (!strncmp(line, "KB_LAYOUT=", 10)) {
                char *v = line + 10;
                v[strcspn(v, "\r\n")] = 0;
                g_strlcpy(cur, v, sizeof cur);
            }
        }
        fclose(f);
    }
    for (i = 0; opts[i]; i++) {
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(layout), opts[i]);
        if (!strcmp(opts[i], cur))
            active = i;
    }
    gtk_combo_box_set_active(GTK_COMBO_BOX(layout), active);

    gtk_box_pack_start(GTK_BOX(box), section_label("Клавиатура"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), row("Раскладки", layout), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), hint_label("Переключение раскладок: Alt+Shift."),
                       FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), apply, FALSE, FALSE, 0);
    g_signal_connect(apply, "clicked", G_CALLBACK(on_kb_apply), layout);
    return box;
}

/* ------------------------------------------------------------------ system */
static void on_host_apply(GtkButton *b, gpointer data)
{
    const char *name = gtk_entry_get_text(GTK_ENTRY(host_entry));
    char cmd[512];
    FILE *f;
    (void)b;
    (void)data;
    if (!name || !*name)
        return;
    f = fopen("/etc/hostname", "w");
    if (f) {
        fprintf(f, "%s\n", name);
        fclose(f);
    }
    g_snprintf(cmd, sizeof cmd, "hostname '%s' 2>/dev/null", name);
    run_cmd(cmd);
    gtk_label_set_text(GTK_LABEL(status_label), "Имя компьютера изменено");
}

static void fill_timezones(GtkComboBoxText *cb)
{
    FILE *f = fopen("/usr/share/muskos/timezones.txt", "r");
    char line[128];
    char current[128] = "Europe/Moscow";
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
    {
        char *data = NULL;
        if (g_file_get_contents("/etc/timezone", &data, NULL, NULL)) {
            g_strchomp(data);
            if (*data)
                g_strlcpy(current, data, sizeof(current));
            g_free(data);
        }
    }
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(cb), current);
    if (gtk_combo_box_get_active(GTK_COMBO_BOX(cb)) < 0)
        gtk_combo_box_set_active(GTK_COMBO_BOX(cb), 0);
}

static void on_tz_apply(GtkButton *b, gpointer data)
{
    GtkWidget *cb = GTK_WIDGET(data);
    const char *tz = gtk_combo_box_get_active_id(GTK_COMBO_BOX(cb));
    char path[512];
    FILE *f;
    (void)b;
    if (!tz || !*tz)
        return;
    f = fopen("/etc/timezone", "w");
    if (f) {
        fprintf(f, "%s\n", tz);
        fclose(f);
    }
    g_snprintf(path, sizeof(path), "/usr/share/zoneinfo/%s", tz);
    if (g_file_test(path, G_FILE_TEST_EXISTS)) {
        unlink("/etc/localtime");
        symlink(path, "/etc/localtime");
    }
    setenv("TZ", tz, 1);
    tzset();
    gtk_label_set_text(GTK_LABEL(status_label), "Часовой пояс изменён");
}

static void theme_reload(void);
static void accent_reload(void);

static void on_reset(GtkButton *b, gpointer data)
{
    (void)b;
    (void)data;
    conf_defaults(&conf);
    conf_save();
    run_cmd("musk-apply-theme >/tmp/musk-apply-theme.log 2>&1");
    theme_reload();
    accent_reload();
    gtk_label_set_text(GTK_LABEL(status_label),
                       "Оформление сброшено.");
}

static void on_power(GtkButton *b, gpointer data)
{
    const char *what = data;
    (void)b;
    run_cmd(what);
}

static GtkWidget *page_system(void)
{
    GtkWidget *box = page_box();
    GtkWidget *apply = gtk_button_new_with_label("Применить имя");
    GtkWidget *reset = gtk_button_new_with_label("Сбросить оформление");
    GtkWidget *info = gtk_label_new(NULL);
    char host[256] = "muskos";
    char buf[1024];
    FILE *f = fopen("/etc/hostname", "r");

    if (f) {
        if (fgets(host, sizeof host, f))
            host[strcspn(host, "\r\n")] = 0;
        fclose(f);
    }
    host_entry = gtk_entry_new();
    gtk_entry_set_text(GTK_ENTRY(host_entry), host);

    gtk_box_pack_start(GTK_BOX(box), section_label("Система"), FALSE, FALSE, 0);
    {
        GtkWidget *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_widget_set_size_request(host_entry, 220, -1);
        gtk_box_pack_start(GTK_BOX(h), host_entry, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(h), apply, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(box), row("Имя компьютера", h), FALSE, FALSE, 0);
    }
    g_signal_connect(apply, "clicked", G_CALLBACK(on_host_apply), NULL);

    gtk_box_pack_start(GTK_BOX(box), section_label("Часовой пояс"), FALSE, FALSE, 0);
    {
        GtkWidget *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        GtkWidget *cb = gtk_combo_box_text_new();
        GtkWidget *apply_tz = gtk_button_new_with_label("Применить");
        fill_timezones(GTK_COMBO_BOX_TEXT(cb));
        gtk_widget_set_hexpand(cb, TRUE);
        gtk_box_pack_start(GTK_BOX(h), cb, TRUE, TRUE, 0);
        gtk_box_pack_start(GTK_BOX(h), apply_tz, FALSE, FALSE, 0);
        g_signal_connect(apply_tz, "clicked", G_CALLBACK(on_tz_apply), cb);
        gtk_box_pack_start(GTK_BOX(box), row("Город/регион", h), FALSE, FALSE, 0);
    }

    gtk_box_pack_start(GTK_BOX(box), section_label("Питание"), FALSE, FALSE, 0);
    {
        GtkWidget *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        GtkWidget *reb = gtk_button_new_with_label("Перезагрузить");
        GtkWidget *off = gtk_button_new_with_label("Выключить");
        g_signal_connect(reb, "clicked", G_CALLBACK(on_power), "musk-power reboot");
        g_signal_connect(off, "clicked", G_CALLBACK(on_power), "musk-power poweroff");
        gtk_box_pack_start(GTK_BOX(h), reb, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(h), off, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(box), h, FALSE, FALSE, 0);
    }

    gtk_box_pack_start(GTK_BOX(box), section_label("Звук"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box),
                       hint_label("Громкость, выбор устройства вывода и проверка "
                                  "звука — на вкладке «Звук»."),
                       FALSE, FALSE, 0);

    gtk_box_pack_start(GTK_BOX(box), section_label("Сброс"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), reset, FALSE, FALSE, 0);
    g_signal_connect(reset, "clicked", G_CALLBACK(on_reset), NULL);

    {
        struct utsname un;
        const char *rel = "неизвестно";
        if (uname(&un) == 0)
            rel = un.release;
        g_snprintf(buf, sizeof buf,
                   "<small>MuskOS 0.5.5 «Renew»\n"
                   "Ядро: %s\n"
                   "Настройки: /etc/muskos/theme.conf</small>", rel);
    }
    gtk_label_set_markup(GTK_LABEL(info), buf);
    gtk_label_set_xalign(GTK_LABEL(info), 0.0f);
    gtk_box_pack_end(GTK_BOX(box), info, FALSE, FALSE, 0);
    return box;
}

/* ------------------------------------------------------------------ window */
static GtkCssProvider *accent_provider;
static GtkCssProvider *theme_provider;

/* musk-apply-theme rewrites ~/.config/gtk-3.0/gtk.css.  GTK only reads that
 * file when a program starts, so the settings window used to look "broken"
 * until it was closed and reopened.  Reload the sheet and re-resolve every
 * widget to apply the new theme in place. */
static void theme_reload(void)
{
    char *path = g_build_filename(g_get_home_dir(), ".config", "gtk-3.0",
                                  "gtk.css", NULL);
    if (!theme_provider) {
        theme_provider = gtk_css_provider_new();
        gtk_style_context_add_provider_for_screen(
            gdk_screen_get_default(), GTK_STYLE_PROVIDER(theme_provider),
            GTK_STYLE_PROVIDER_PRIORITY_USER);
    }
    gtk_css_provider_load_from_path(theme_provider, path, NULL);
    gtk_style_context_reset_widgets(gdk_screen_get_default());
    g_free(path);
}

/* Restyle the widgets of this window with the current accent colour, so that
   switching the accent takes effect without restarting the application. */
static void accent_reload(void)
{
    char *css;

    if (!accent_provider) {
        accent_provider = gtk_css_provider_new();
        gtk_style_context_add_provider_for_screen(
            gdk_screen_get_default(), GTK_STYLE_PROVIDER(accent_provider),
            GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    }
    css = g_strdup_printf(
        "button.suggested-action { background-image: none; background-color: %s;"
        " color: #181206; border-color: %s; }\n"
        "button.suggested-action:hover { background-color: alpha(%s, 0.85); color: #181206; }\n"
        "notebook > header > tabs > tab:checked { color: %s; }\n"
        "switch:checked { background-color: %s; border-color: %s; }\n"
        "check:checked, radio:checked { background-color: %s; border-color: %s; }\n"
        "scale highlight, progressbar progress { background-color: %s; }\n",
        conf.accent, conf.accent, conf.accent, conf.accent,
        conf.accent, conf.accent, conf.accent, conf.accent, conf.accent);
    gtk_css_provider_load_from_data(accent_provider, css, -1, NULL);
    g_free(css);
}

static void on_apply(GtkButton *b, gpointer data)
{
    (void)b;
    (void)data;
    apply_theme();
    accent_reload();
    theme_reload();
    /* Switch this window's own GTK theme immediately, without a restart. */
    g_object_set(gtk_settings_get_default(),
                 "gtk-application-prefer-dark-theme",
                 !strcmp(conf.theme, "dark") ? TRUE : FALSE, NULL);
    gtk_label_set_text(GTK_LABEL(status_label), "Настройки применены");
}

static void on_close(GtkButton *b, gpointer data)
{
    (void)b;
    (void)data;
    gtk_widget_destroy(main_window);
}

int main(int argc, char **argv)
{
    GtkWidget *root, *head, *title, *sub, *nb, *bar;

    gtk_init(&argc, &argv);
    conf_load();
    accent_reload();

    main_window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(main_window), "Настройки MuskOS");
    gtk_window_set_default_size(GTK_WINDOW(main_window), 720, 600);
    gtk_window_set_position(GTK_WINDOW(main_window), GTK_WIN_POS_CENTER);
    gtk_window_set_icon_from_file(GTK_WINDOW(main_window),
                                  "/usr/share/muskos/icons/settings-128.png", NULL);
    g_signal_connect(main_window, "destroy", G_CALLBACK(gtk_main_quit), NULL);

    root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_container_add(GTK_CONTAINER(main_window), root);

    head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14);
    gtk_container_set_border_width(GTK_CONTAINER(head), 16);
    {
        GdkPixbuf *pb = gdk_pixbuf_new_from_file_at_scale(
            "/usr/share/muskos/icons/settings-128.png", 44, 44, TRUE, NULL);
        GtkWidget *icon = pb ? gtk_image_new_from_pixbuf(pb)
                             : gtk_image_new_from_icon_name("preferences-system", GTK_ICON_SIZE_DIALOG);
        GtkWidget *texts = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
        if (pb)
            g_object_unref(pb);
        gtk_widget_set_valign(icon, GTK_ALIGN_CENTER);
        title = gtk_label_new(NULL);
        gtk_label_set_markup(GTK_LABEL(title), "<span size='x-large' weight='bold'>Настройки MuskOS</span>");
        gtk_widget_set_halign(title, GTK_ALIGN_START);
        sub = gtk_label_new("Оформление, панель, экран и система");
        gtk_widget_set_halign(sub, GTK_ALIGN_START);
        gtk_style_context_add_class(gtk_widget_get_style_context(sub), "dim-label");
        gtk_box_pack_start(GTK_BOX(texts), title, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(texts), sub, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(head), icon, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(head), texts, FALSE, FALSE, 0);
    }
    gtk_box_pack_start(GTK_BOX(root), head, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 0);

    nb = gtk_notebook_new();
    gtk_notebook_set_tab_pos(GTK_NOTEBOOK(nb), GTK_POS_LEFT);
    gtk_notebook_append_page(GTK_NOTEBOOK(nb), page_appearance(), gtk_label_new("Оформление"));
    gtk_notebook_append_page(GTK_NOTEBOOK(nb), page_desktop(), gtk_label_new("Рабочий стол"));
    gtk_notebook_append_page(GTK_NOTEBOOK(nb), page_panel(), gtk_label_new("Панель"));
    gtk_notebook_append_page(GTK_NOTEBOOK(nb), page_display(), gtk_label_new("Экран"));
    gtk_notebook_append_page(GTK_NOTEBOOK(nb), page_sound(), gtk_label_new("Звук"));
    gtk_notebook_append_page(GTK_NOTEBOOK(nb), page_keyboard(), gtk_label_new("Клавиатура"));
    gtk_notebook_append_page(GTK_NOTEBOOK(nb), page_system(), gtk_label_new("Система"));
    gtk_box_pack_start(GTK_BOX(root), nb, TRUE, TRUE, 0);

    bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_container_set_border_width(GTK_CONTAINER(bar), 12);
    status_label = gtk_label_new("Готово");
    gtk_label_set_xalign(GTK_LABEL(status_label), 0.0f);
    gtk_style_context_add_class(gtk_widget_get_style_context(status_label), "dim-label");
    gtk_box_pack_start(GTK_BOX(bar), status_label, TRUE, TRUE, 0);
    {
        GtkWidget *apply = gtk_button_new_with_label("Применить");
        GtkWidget *close = gtk_button_new_with_label("Закрыть");
        gtk_style_context_add_class(gtk_widget_get_style_context(apply), "suggested-action");
        g_signal_connect(apply, "clicked", G_CALLBACK(on_apply), NULL);
        g_signal_connect(close, "clicked", G_CALLBACK(on_close), NULL);
        gtk_box_pack_start(GTK_BOX(bar), apply, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(bar), close, FALSE, FALSE, 0);
    }
    gtk_box_pack_end(GTK_BOX(root), bar, FALSE, FALSE, 0);

    gtk_widget_show_all(main_window);
    gtk_main();
    return 0;
}
