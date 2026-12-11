/* musk-files - файловый менеджер MuskOS (GTK3)
 *
 * Простой, но полноценный менеджер: панель навигации, список файлов с
 * размерами и датами, открытие, переименование, удаление в корзину,
 * свойства и создание папок.  Весь интерфейс на русском языке.
 */
#include <gtk/gtk.h>
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <string.h>
#include <stdlib.h>

#define ICON_BIG "/usr/share/muskos/icons/files-128.png"

static GtkWidget *window;
static GtkWidget *tree;
static GtkWidget *path_entry;
static GtkWidget *status_label;
static GtkListStore *store;
static char *cwd;
static GList *back_list, *fwd_list;
static gboolean show_hidden;

enum {
    COL_ICON, COL_NAME, COL_SIZE, COL_DATE, COL_PATH, COL_ISDIR, N_COLS
};

typedef struct {
    char *name;
    char *path;
    goffset size;
    char *date;
    gboolean isdir;
    GdkPixbuf *pix;
} Entry;

static void load_dir(void);
static void navigate(const char *path);

/* ------------------------------------------------------------------ utils */
static char *fmt_size(goffset size)
{
    double v = (double)size;
    const char *unit = "Б";

    if (v >= 1024.0) { v /= 1024.0; unit = "КБ"; }
    if (v >= 1024.0) { v /= 1024.0; unit = "МБ"; }
    if (v >= 1024.0) { v /= 1024.0; unit = "ГБ"; }
    if (v >= 1024.0) { v /= 1024.0; unit = "ТБ"; }
    if (v >= 100.0 || !strcmp(unit, "Б"))
        return g_strdup_printf("%.0f %s", v, unit);
    return g_strdup_printf("%.1f %s", v, unit);
}

static void entry_free(Entry *e)
{
    if (!e)
        return;
    g_free(e->name);
    g_free(e->path);
    g_free(e->date);
    if (e->pix)
        g_object_unref(e->pix);
    g_free(e);
}

static gint entry_cmp(gconstpointer a, gconstpointer b)
{
    const Entry *ea = *(Entry * const *)a;
    const Entry *eb = *(Entry * const *)b;

    if (ea->isdir != eb->isdir)
        return ea->isdir ? -1 : 1;
    return g_utf8_collate(ea->name, eb->name);
}

static void show_error(const char *text)
{
    GtkWidget *d = gtk_message_dialog_new(GTK_WINDOW(window), GTK_DIALOG_MODAL,
                                          GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE,
                                          "%s", text);
    gtk_dialog_run(GTK_DIALOG(d));
    gtk_widget_destroy(d);
}

static gboolean confirm_box(const char *text, const char *accept)
{
    GtkWidget *d;
    gint r;

    d = gtk_message_dialog_new(GTK_WINDOW(window), GTK_DIALOG_MODAL,
                               GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE, "%s", text);
    gtk_dialog_add_button(GTK_DIALOG(d), "Отмена", GTK_RESPONSE_CANCEL);
    gtk_dialog_add_button(GTK_DIALOG(d), accept, GTK_RESPONSE_ACCEPT);
    gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_CANCEL);
    r = gtk_dialog_run(GTK_DIALOG(d));
    gtk_widget_destroy(d);
    return r == GTK_RESPONSE_ACCEPT;
}

static char *ask_text(const char *title, const char *label, const char *def,
                      const char *accept)
{
    GtkWidget *d, *box, *l, *e;
    char *res = NULL;

    d = gtk_dialog_new_with_buttons(title, GTK_WINDOW(window),
            GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
            "Отмена", GTK_RESPONSE_CANCEL, accept, GTK_RESPONSE_ACCEPT, NULL);
    box = gtk_dialog_get_content_area(GTK_DIALOG(d));
    gtk_container_set_border_width(GTK_CONTAINER(box), 14);
    l = gtk_label_new(label);
    gtk_widget_set_halign(l, GTK_ALIGN_START);
    e = gtk_entry_new();
    gtk_entry_set_text(GTK_ENTRY(e), def ? def : "");
    gtk_entry_set_activates_default(GTK_ENTRY(e), TRUE);
    gtk_entry_set_width_chars(GTK_ENTRY(e), 38);
    gtk_box_pack_start(GTK_BOX(box), l, FALSE, FALSE, 6);
    gtk_box_pack_start(GTK_BOX(box), e, FALSE, FALSE, 6);
    gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_ACCEPT);
    gtk_widget_show_all(d);
    if (gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_ACCEPT) {
        const char *t = gtk_entry_get_text(GTK_ENTRY(e));
        if (t && *t)
            res = g_strdup(t);
    }
    gtk_widget_destroy(d);
    return res;
}

/* ------------------------------------------------------------------ files */
static void open_path(const char *path, gboolean isdir)
{
    char *q, *cmd;

    if (isdir) {
        navigate(path);
        return;
    }
    q = g_shell_quote(path);
    cmd = g_strdup_printf("musk-open %s", q);
    g_spawn_command_line_async(cmd, NULL);
    g_free(cmd);
    g_free(q);
}

static gboolean delete_recursive(GFile *f, GError **err)
{
    GFileType t = g_file_query_file_type(f, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL);

    if (t == G_FILE_TYPE_DIRECTORY) {
        GFileEnumerator *en = g_file_enumerate_children(f, "standard::name",
                G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL, err);
        GFileInfo *info;

        if (!en)
            return FALSE;
        while ((info = g_file_enumerator_next_file(en, NULL, err))) {
            GFile *child = g_file_get_child(f, g_file_info_get_name(info));
            gboolean ok = delete_recursive(child, err);
            g_object_unref(child);
            g_object_unref(info);
            if (!ok) {
                g_file_enumerator_close(en, NULL, NULL);
                g_object_unref(en);
                return FALSE;
            }
        }
        g_file_enumerator_close(en, NULL, NULL);
        g_object_unref(en);
    }
    return g_file_delete(f, NULL, err);
}

static void do_delete(const char *path)
{
    GFile *f = g_file_new_for_path(path);
    GError *err = NULL;
    char *base = g_path_get_basename(path);
    char *msg = g_strdup_printf("Удалить «%s»?\nФайл будет перемещён в корзину.", base);
    gboolean ok;

    if (!confirm_box(msg, "Удалить")) {
        g_free(msg);
        g_free(base);
        g_object_unref(f);
        return;
    }
    g_free(msg);
    g_free(base);
    if (!g_file_trash(f, NULL, &err)) {
        g_clear_error(&err);
        ok = delete_recursive(f, &err);
        if (!ok) {
            char *m = g_strdup_printf("Не удалось удалить файл:\n%s",
                                      err ? err->message : "неизвестная ошибка");
            show_error(m);
            g_free(m);
            g_clear_error(&err);
        }
    }
    g_object_unref(f);
    load_dir();
}

static void do_rename(const char *path)
{
    char *base = g_path_get_basename(path);
    char *name = ask_text("Переименовать", "Новое имя:", base, "Переименовать");
    char *dir, *dest;
    GError *err = NULL;

    if (!name) {
        g_free(base);
        return;
    }
    if (strchr(name, '/')) {
        show_error("Имя не должно содержать символ «/».");
        g_free(name);
        g_free(base);
        return;
    }
    dir = g_path_get_dirname(path);
    dest = g_build_filename(dir, name, NULL);
    {
        GFile *src = g_file_new_for_path(path);
        GFile *dst = g_file_new_for_path(dest);
        if (!g_file_move(src, dst, G_FILE_COPY_NONE, NULL, NULL, NULL, &err)) {
            char *m = g_strdup_printf("Не удалось переименовать:\n%s",
                                      err ? err->message : "неизвестная ошибка");
            show_error(m);
            g_free(m);
            g_clear_error(&err);
        }
        g_object_unref(src);
        g_object_unref(dst);
    }
    g_free(dir);
    g_free(dest);
    g_free(name);
    g_free(base);
    load_dir();
}

static void do_properties(const char *path)
{
    GFile *f = g_file_new_for_path(path);
    GFileInfo *info = g_file_query_info(f,
        "standard::display-name,standard::type,standard::size,time::modified",
        G_FILE_QUERY_INFO_NONE, NULL, NULL);
    GtkWidget *d, *box, *grid;
    char *base = g_path_get_basename(path);
    char *title = g_strdup_printf("Свойства — %s", base);
    char *size = NULL, *date = g_strdup("—");
    const char *type = "Файл";
    int row = 0;

    if (info) {
        if (g_file_info_get_file_type(info) == G_FILE_TYPE_DIRECTORY)
            type = "Папка";
        else
            size = fmt_size(g_file_info_get_size(info));
        {
            GDateTime *dt = g_file_info_get_modification_date_time(info);
            if (dt) {
                g_free(date);
                date = g_date_time_format(dt, "%d.%m.%Y %H:%M");
                g_date_time_unref(dt);
            }
        }
    }

    d = gtk_dialog_new_with_buttons(title, GTK_WINDOW(window), GTK_DIALOG_MODAL,
                                    "Закрыть", GTK_RESPONSE_CLOSE, NULL);
    gtk_window_set_default_size(GTK_WINDOW(d), 460, -1);
    box = gtk_dialog_get_content_area(GTK_DIALOG(d));
    gtk_container_set_border_width(GTK_CONTAINER(box), 16);
    grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 14);

#define ADD_ROW(label, value) do { \
        GtkWidget *l = gtk_label_new(label); \
        GtkWidget *v = gtk_label_new(value); \
        gtk_widget_set_halign(l, GTK_ALIGN_START); \
        gtk_widget_set_halign(v, GTK_ALIGN_START); \
        gtk_label_set_selectable(GTK_LABEL(v), TRUE); \
        gtk_label_set_line_wrap(GTK_LABEL(v), TRUE); \
        gtk_grid_attach(GTK_GRID(grid), l, 0, row, 1, 1); \
        gtk_grid_attach(GTK_GRID(grid), v, 1, row, 1, 1); \
        row++; \
    } while (0)

    ADD_ROW("Имя:", base);
    ADD_ROW("Тип:", type);
    ADD_ROW("Путь:", path);
    ADD_ROW("Размер:", size ? size : "—");
    ADD_ROW("Изменён:", date);
#undef ADD_ROW

    gtk_box_pack_start(GTK_BOX(box), grid, TRUE, TRUE, 0);
    gtk_widget_show_all(d);
    gtk_dialog_run(GTK_DIALOG(d));
    gtk_widget_destroy(d);
    g_free(size);
    g_free(date);
    g_free(title);
    g_free(base);
    if (info)
        g_object_unref(info);
    g_object_unref(f);
}

static void do_new_folder(void)
{
    char *name = ask_text("Новая папка", "Имя папки:", "Новая папка", "Создать");
    char *path, *abs;
    GError *err = NULL;

    if (!name)
        return;
    path = g_build_filename(cwd, name, NULL);
    abs = g_canonicalize_filename(path, cwd);
    if (!g_mkdir_with_parents(abs, 0755)) {
        load_dir();
    } else {
        char *m = g_strdup_printf("Не удалось создать папку:\n%s",
                                  err ? err->message : "проверьте имя");
        show_error(m);
        g_free(m);
        g_clear_error(&err);
    }
    g_free(abs);
    g_free(path);
    g_free(name);
}

/* --------------------------------------------------------------- navigation */
static void load_dir(void)
{
    GFile *dir;
    GFileEnumerator *en;
    GFileInfo *info;
    GError *err = NULL;
    GPtrArray *arr;
    GtkIconTheme *theme = gtk_icon_theme_get_default();
    guint i;

    if (!cwd)
        return;
    dir = g_file_new_for_path(cwd);
    en = g_file_enumerate_children(dir,
            "standard::name,standard::display-name,standard::type,standard::icon,"
            "standard::size,time::modified,standard::is-hidden",
            G_FILE_QUERY_INFO_NONE, NULL, &err);
    if (!en) {
        char *m = g_strdup_printf("Не удалось открыть папку:\n%s",
                                  err ? err->message : cwd);
        show_error(m);
        g_free(m);
        g_clear_error(&err);
        g_object_unref(dir);
        return;
    }

    arr = g_ptr_array_new_with_free_func((GDestroyNotify)entry_free);
    while ((info = g_file_enumerator_next_file(en, NULL, NULL))) {
        const char *nm = g_file_info_get_name(info);
        Entry *e;

        if (!show_hidden && nm && nm[0] == '.') {
            g_object_unref(info);
            continue;
        }
        e = g_new0(Entry, 1);
        e->name = g_strdup(g_file_info_get_display_name(info));
        e->path = g_build_filename(cwd, nm, NULL);
        e->isdir = g_file_info_get_file_type(info) == G_FILE_TYPE_DIRECTORY;
        e->size = e->isdir ? 0 : g_file_info_get_size(info);
        {
            GDateTime *dt = g_file_info_get_modification_date_time(info);
            e->date = dt ? g_date_time_format(dt, "%d.%m.%Y %H:%M") : g_strdup("—");
            if (dt)
                g_date_time_unref(dt);
        }
        {
            GIcon *ic = g_file_info_get_icon(info);
            GdkPixbuf *pb = NULL;
            if (ic) {
                GtkIconInfo *ii = gtk_icon_theme_lookup_by_gicon(theme, ic, 22,
                                        GTK_ICON_LOOKUP_FORCE_SIZE);
                if (ii) {
                    pb = gtk_icon_info_load_icon(ii, NULL);
                    g_object_unref(ii);
                }
            }
            if (!pb)
                pb = gtk_icon_theme_load_icon(theme,
                        e->isdir ? "folder" : "text-x-generic", 22,
                        GTK_ICON_LOOKUP_FORCE_SIZE, NULL);
            e->pix = pb;
        }
        g_object_unref(info);
        g_ptr_array_add(arr, e);
    }
    g_file_enumerator_close(en, NULL, NULL);
    g_object_unref(en);
    g_object_unref(dir);

    g_ptr_array_sort(arr, entry_cmp);
    gtk_list_store_clear(store);
    for (i = 0; i < arr->len; i++) {
        Entry *e = g_ptr_array_index(arr, i);
        GtkTreeIter it;
        char *size = e->isdir ? g_strdup("—") : fmt_size(e->size);

        gtk_list_store_append(store, &it);
        gtk_list_store_set(store, &it,
                           COL_ICON, e->pix,
                           COL_NAME, e->name,
                           COL_SIZE, size,
                           COL_DATE, e->date,
                           COL_PATH, e->path,
                           COL_ISDIR, e->isdir,
                           -1);
        g_free(size);
    }
    g_ptr_array_free(arr, TRUE);

    gtk_entry_set_text(GTK_ENTRY(path_entry), cwd);
    {
        char *s = g_strdup_printf("Элементов: %u", store ? gtk_tree_model_iter_n_children(GTK_TREE_MODEL(store), NULL) : 0);
        gtk_label_set_text(GTK_LABEL(status_label), s);
        g_free(s);
    }
}

static void navigate(const char *path)
{
    char *abs = g_canonicalize_filename(path, cwd ? cwd : g_get_home_dir());

    if (!g_file_test(abs, G_FILE_TEST_IS_DIR)) {
        char *m = g_strdup_printf("Папка не найдена:\n%s", abs);
        show_error(m);
        g_free(m);
        g_free(abs);
        return;
    }
    if (g_strcmp0(abs, cwd) == 0) {
        g_free(abs);
        load_dir();
        return;
    }
    if (cwd)
        back_list = g_list_prepend(back_list, cwd);
    if (fwd_list) {
        g_list_free_full(fwd_list, g_free);
        fwd_list = NULL;
    }
    cwd = abs;
    load_dir();
}

static void go_back(void)
{
    char *p;

    if (!back_list)
        return;
    p = back_list->data;
    back_list = g_list_delete_link(back_list, back_list);
    if (cwd)
        fwd_list = g_list_prepend(fwd_list, cwd);
    cwd = p;
    load_dir();
}

static void go_forward(void)
{
    char *p;

    if (!fwd_list)
        return;
    p = fwd_list->data;
    fwd_list = g_list_delete_link(fwd_list, fwd_list);
    if (cwd)
        back_list = g_list_prepend(back_list, cwd);
    cwd = p;
    load_dir();
}

static void go_up(void)
{
    char *parent;

    if (!cwd || !strcmp(cwd, "/"))
        return;
    parent = g_path_get_dirname(cwd);
    navigate(parent);
    g_free(parent);
}

static void go_home(void)
{
    navigate(g_get_home_dir());
}

/* ---------------------------------------------------------------- selection */
static gboolean selected_path(char **path, gboolean *isdir)
{
    GtkTreeSelection *sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(tree));
    GtkTreeModel *model;
    GtkTreeIter it;
    gboolean ok;

    ok = gtk_tree_selection_get_selected(sel, &model, &it);
    if (!ok)
        return FALSE;
    gtk_tree_model_get(model, &it, COL_PATH, path, COL_ISDIR, isdir, -1);
    return *path != NULL;
}

static void on_row_activated(GtkTreeView *tv, GtkTreePath *tp,
                             GtkTreeViewColumn *col, gpointer data)
{
    GtkTreeModel *model = gtk_tree_view_get_model(tv);
    GtkTreeIter it;
    char *path;
    gboolean isdir;

    (void)col;
    (void)data;
    if (!gtk_tree_model_get_iter(model, &it, tp))
        return;
    gtk_tree_model_get(model, &it, COL_PATH, &path, COL_ISDIR, &isdir, -1);
    if (path) {
        open_path(path, isdir);
        g_free(path);
    }
}

/* ------------------------------------------------------------------ menus */
static void menu_open(GtkMenuItem *mi, gpointer data)
{
    char *path;
    gboolean isdir;
    (void)mi;
    (void)data;
    if (selected_path(&path, &isdir)) {
        open_path(path, isdir);
        g_free(path);
    }
}

static void menu_rename(GtkMenuItem *mi, gpointer data)
{
    char *path;
    gboolean isdir;
    (void)mi;
    (void)data;
    if (selected_path(&path, &isdir)) {
        do_rename(path);
        g_free(path);
    }
}

static void menu_delete(GtkMenuItem *mi, gpointer data)
{
    char *path;
    gboolean isdir;
    (void)mi;
    (void)data;
    if (selected_path(&path, &isdir)) {
        do_delete(path);
        g_free(path);
    }
}

static void menu_props(GtkMenuItem *mi, gpointer data)
{
    char *path;
    gboolean isdir;
    (void)mi;
    (void)data;
    if (selected_path(&path, &isdir)) {
        do_properties(path);
        g_free(path);
    }
}

static void menu_new_folder(GtkMenuItem *mi, gpointer data)
{
    (void)mi;
    (void)data;
    do_new_folder();
}

static void menu_refresh(GtkMenuItem *mi, gpointer data)
{
    (void)mi;
    (void)data;
    load_dir();
}

static void menu_hidden(GtkCheckMenuItem *mi, gpointer data)
{
    (void)data;
    show_hidden = gtk_check_menu_item_get_active(mi);
    load_dir();
}

static gboolean on_tree_button(GtkWidget *w, GdkEventButton *ev, gpointer data)
{
    GtkTreePath *tp = NULL;
    GtkWidget *menu;

    (void)data;
    if (ev->type != GDK_BUTTON_PRESS || ev->button != 3)
        return FALSE;
    if (!gtk_tree_view_get_path_at_pos(GTK_TREE_VIEW(w), (int)ev->x, (int)ev->y,
                                       &tp, NULL, NULL, NULL))
        tp = NULL;
    if (tp) {
        gtk_tree_view_set_cursor(GTK_TREE_VIEW(w), tp, NULL, FALSE);
        gtk_tree_path_free(tp);
        menu = gtk_menu_new();
        {
            GtkWidget *i1 = gtk_menu_item_new_with_label("Открыть");
            GtkWidget *i2 = gtk_menu_item_new_with_label("Переименовать");
            GtkWidget *i3 = gtk_menu_item_new_with_label("Удалить");
            GtkWidget *i4 = gtk_menu_item_new_with_label("Свойства");
            g_signal_connect(i1, "activate", G_CALLBACK(menu_open), NULL);
            g_signal_connect(i2, "activate", G_CALLBACK(menu_rename), NULL);
            g_signal_connect(i3, "activate", G_CALLBACK(menu_delete), NULL);
            g_signal_connect(i4, "activate", G_CALLBACK(menu_props), NULL);
            gtk_menu_shell_append(GTK_MENU_SHELL(menu), i1);
            gtk_menu_shell_append(GTK_MENU_SHELL(menu), i2);
            gtk_menu_shell_append(GTK_MENU_SHELL(menu), i3);
            gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
            gtk_menu_shell_append(GTK_MENU_SHELL(menu), i4);
        }
    } else {
        GtkWidget *i1 = gtk_menu_item_new_with_label("Новая папка");
        GtkWidget *i2 = gtk_menu_item_new_with_label("Обновить");
        GtkWidget *i3 = gtk_check_menu_item_new_with_label("Показать скрытые файлы");
        gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(i3), show_hidden);
        g_signal_connect(i1, "activate", G_CALLBACK(menu_new_folder), NULL);
        g_signal_connect(i2, "activate", G_CALLBACK(menu_refresh), NULL);
        g_signal_connect(i3, "toggled", G_CALLBACK(menu_hidden), NULL);
        menu = gtk_menu_new();
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), i1);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), i2);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), i3);
    }
    gtk_widget_show_all(menu);
    gtk_menu_popup_at_pointer(GTK_MENU(menu), (GdkEvent *)ev);
    return TRUE;
}

/* -------------------------------------------------------------- keyboard */
static gboolean on_key(GtkWidget *w, GdkEventKey *e, gpointer data)
{
    gboolean ctrl = (e->state & GDK_CONTROL_MASK) != 0;
    gboolean alt = (e->state & GDK_MOD1_MASK) != 0;

    (void)w;
    (void)data;
    if (ctrl && (e->keyval == GDK_KEY_h || e->keyval == GDK_KEY_H)) {
        show_hidden = !show_hidden;
        load_dir();
        return TRUE;
    }
    if (ctrl && (e->keyval == GDK_KEY_l || e->keyval == GDK_KEY_L)) {
        gtk_widget_grab_focus(path_entry);
        return TRUE;
    }
    if (alt && e->keyval == GDK_KEY_Left) {
        go_back();
        return TRUE;
    }
    if (alt && e->keyval == GDK_KEY_Right) {
        go_forward();
        return TRUE;
    }
    if (alt && e->keyval == GDK_KEY_Up) {
        go_up();
        return TRUE;
    }
    if (e->keyval == GDK_KEY_F5) {
        load_dir();
        return TRUE;
    }
    if (e->keyval == GDK_KEY_F2) {
        char *path;
        gboolean isdir;
        if (selected_path(&path, &isdir)) {
            do_rename(path);
            g_free(path);
        }
        return TRUE;
    }
    if (e->keyval == GDK_KEY_Delete) {
        char *path;
        gboolean isdir;
        if (selected_path(&path, &isdir)) {
            do_delete(path);
            g_free(path);
        }
        return TRUE;
    }
    return FALSE;
}

static void on_path_enter(GtkEntry *entry, gpointer data)
{
    const char *t = gtk_entry_get_text(entry);
    char *expanded;

    (void)data;
    if (!t || !*t)
        return;
    if (t[0] == '~')
        expanded = g_build_filename(g_get_home_dir(), t + 1, NULL);
    else
        expanded = g_strdup(t);
    navigate(expanded);
    g_free(expanded);
    gtk_widget_grab_focus(tree);
}

/* -------------------------------------------------------------------- ui */
static GtkWidget *tool_button(const char *icon, const char *tip, GCallback cb)
{
    GtkWidget *b = gtk_button_new_from_icon_name(icon, GTK_ICON_SIZE_BUTTON);

    gtk_button_set_relief(GTK_BUTTON(b), GTK_RELIEF_NONE);
    gtk_widget_set_tooltip_text(b, tip);
    g_signal_connect(b, "clicked", cb, NULL);
    return b;
}

static int run_gui(int argc, char **argv)
{
    GtkWidget *root, *bar, *sw, *sep;
    GtkCellRenderer *r;
    GtkTreeViewColumn *c;

    gtk_init(&argc, &argv);

    window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(window), "Файлы");
    gtk_window_set_default_size(GTK_WINDOW(window), 920, 580);
    gtk_window_set_position(GTK_WINDOW(window), GTK_WIN_POS_CENTER);
    gtk_window_set_icon_from_file(GTK_WINDOW(window), ICON_BIG, NULL);
    g_signal_connect(window, "destroy", G_CALLBACK(gtk_main_quit), NULL);
    g_signal_connect(window, "key-press-event", G_CALLBACK(on_key), NULL);

    root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_container_add(GTK_CONTAINER(window), root);

    bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_container_set_border_width(GTK_CONTAINER(bar), 8);
    gtk_box_pack_start(GTK_BOX(bar),
        tool_button("go-previous-symbolic", "Назад", G_CALLBACK(go_back)),
        FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar),
        tool_button("go-next-symbolic", "Вперёд", G_CALLBACK(go_forward)),
        FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar),
        tool_button("go-up-symbolic", "Вверх", G_CALLBACK(go_up)),
        FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar),
        tool_button("go-home-symbolic", "Домашняя папка", G_CALLBACK(go_home)),
        FALSE, FALSE, 0);

    path_entry = gtk_entry_new();
    gtk_entry_set_activates_default(GTK_ENTRY(path_entry), FALSE);
    g_signal_connect(path_entry, "activate", G_CALLBACK(on_path_enter), NULL);
    gtk_box_pack_start(GTK_BOX(bar), path_entry, TRUE, TRUE, 6);

    gtk_box_pack_start(GTK_BOX(bar),
        tool_button("view-refresh-symbolic", "Обновить", G_CALLBACK(menu_refresh)),
        FALSE, FALSE, 0);
    {
        GtkWidget *nb = gtk_button_new_with_label("Новая папка");
        g_signal_connect(nb, "clicked", G_CALLBACK(menu_new_folder), NULL);
        gtk_box_pack_start(GTK_BOX(bar), nb, FALSE, FALSE, 0);
    }
    gtk_box_pack_start(GTK_BOX(root), bar, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root),
        gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 0);

    store = gtk_list_store_new(N_COLS, GDK_TYPE_PIXBUF, G_TYPE_STRING,
                               G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING,
                               G_TYPE_BOOLEAN);
    tree = gtk_tree_view_new_with_model(GTK_TREE_MODEL(store));
    gtk_tree_view_set_headers_visible(GTK_TREE_VIEW(tree), TRUE);
    g_signal_connect(tree, "row-activated", G_CALLBACK(on_row_activated), NULL);
    g_signal_connect(tree, "button-press-event", G_CALLBACK(on_tree_button), NULL);

    c = gtk_tree_view_column_new();
    gtk_tree_view_column_set_title(c, "Имя");
    gtk_tree_view_column_set_expand(c, TRUE);
    r = gtk_cell_renderer_pixbuf_new();
    g_object_set(r, "xpad", 4, NULL);
    gtk_tree_view_column_pack_start(c, r, FALSE);
    gtk_tree_view_column_add_attribute(c, r, "pixbuf", COL_ICON);
    r = gtk_cell_renderer_text_new();
    gtk_tree_view_column_pack_start(c, r, TRUE);
    gtk_tree_view_column_add_attribute(c, r, "text", COL_NAME);
    gtk_tree_view_append_column(GTK_TREE_VIEW(tree), c);

    r = gtk_cell_renderer_text_new();
    g_object_set(r, "xalign", 1.0f, NULL);
    c = gtk_tree_view_column_new_with_attributes("Размер", r, "text", COL_SIZE, NULL);
    gtk_tree_view_column_set_min_width(c, 110);
    gtk_tree_view_append_column(GTK_TREE_VIEW(tree), c);

    r = gtk_cell_renderer_text_new();
    c = gtk_tree_view_column_new_with_attributes("Изменён", r, "text", COL_DATE, NULL);
    gtk_tree_view_column_set_min_width(c, 150);
    gtk_tree_view_append_column(GTK_TREE_VIEW(tree), c);

    sw = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_AUTOMATIC,
                                   GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(sw), GTK_SHADOW_IN);
    gtk_container_add(GTK_CONTAINER(sw), tree);
    gtk_box_pack_start(GTK_BOX(root), sw, TRUE, TRUE, 0);

    sep = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_box_pack_start(GTK_BOX(root), sep, FALSE, FALSE, 0);
    status_label = gtk_label_new("Элементов: 0");
    gtk_label_set_xalign(GTK_LABEL(status_label), 0.0f);
    gtk_widget_set_margin_start(status_label, 10);
    gtk_widget_set_margin_end(status_label, 10);
    gtk_widget_set_margin_top(status_label, 4);
    gtk_widget_set_margin_bottom(status_label, 4);
    gtk_style_context_add_class(gtk_widget_get_style_context(status_label),
                                "dim-label");
    gtk_box_pack_start(GTK_BOX(root), status_label, FALSE, FALSE, 0);

    gtk_widget_show_all(window);

    cwd = g_strdup(g_get_home_dir());
    load_dir();
    gtk_widget_grab_focus(tree);
    gtk_main();
    return 0;
}

int main(int argc, char **argv)
{
    return run_gui(argc, argv);
}
