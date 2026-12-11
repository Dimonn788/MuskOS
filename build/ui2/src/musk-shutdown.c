/* musk-shutdown - full-screen "shutting down" splash in the Aurum style.
 *
 *   musk-shutdown            power off
 *   musk-shutdown --reboot   reboot
 *   musk-shutdown --test     show the splash, do not touch the machine
 */
#include <gtk/gtk.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/reboot.h>
#include <sys/types.h>

static int want_reboot = 0;
static int test_mode = 0;

static gboolean power_action(gpointer data)
{
    (void)data;
    if (test_mode)
        return G_SOURCE_REMOVE;

    sync();

    /* If the normal OpenRC shutdown hangs (DHCP, a stuck service), force the
     * power off after 12 seconds.  The splash stays on screen meanwhile. */
    if (fork() == 0) {
        setsid();
        sleep(12);
        execl("/sbin/poweroff", "poweroff", "-f", (char *)NULL);
        _exit(0);
    }

    if (want_reboot)
        execl("/sbin/reboot", "reboot", (char *)NULL);
    else
        execl("/sbin/poweroff", "poweroff", (char *)NULL);
    reboot(want_reboot ? RB_AUTOBOOT : RB_POWER_OFF);
    _exit(0);
    return G_SOURCE_REMOVE;
}

static void install_css(void)
{
    static const char *css =
        "window { background-color: #0B0E13; }\n"
        "label { color: #F2F5FA; }\n"
        "#title { font-size: 34px; font-weight: 700; color: #F5F7FA; }\n"
        "#sub { font-size: 13px; color: #8B96A8; }\n"
        "#brand { color: #D9AE63; font-size: 12px; font-weight: 700; }\n"
        "spinner { color: #D9AE63; }\n"
        "progressbar trough { background-color: #141A23; border-radius: 3px; "
        "min-height: 3px; }\n"
        "progressbar progress { background-color: #D9AE63; border-radius: 3px; "
        "min-height: 3px; }\n";
    GtkCssProvider *p = gtk_css_provider_new();
    gtk_css_provider_load_from_data(p, css, -1, NULL);
    gtk_style_context_add_provider_for_screen(
        gdk_screen_get_default(), GTK_STYLE_PROVIDER(p),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(p);
}

static gboolean pulse_bar(gpointer data)
{
    gtk_progress_bar_pulse(GTK_PROGRESS_BAR(data));
    return G_SOURCE_CONTINUE;
}

int main(int argc, char **argv)
{
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--reboot")) want_reboot = 1;
        else if (!strcmp(argv[i], "--test")) test_mode = 1;
    }

    gtk_init(&argc, &argv);
    install_css();

    GtkWidget *win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_decorated(GTK_WINDOW(win), FALSE);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(win), TRUE);
    gtk_window_set_keep_above(GTK_WINDOW(win), TRUE);
    gtk_window_set_position(GTK_WINDOW(win), GTK_WIN_POS_CENTER);
    gtk_window_fullscreen(GTK_WINDOW(win));
    g_signal_connect(win, "destroy", G_CALLBACK(gtk_main_quit), NULL);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_container_add(GTK_CONTAINER(win), root);

    GtkWidget *spacer_top = gtk_label_new("");
    gtk_box_pack_start(GTK_BOX(root), spacer_top, TRUE, TRUE, 0);

    GtkWidget *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_widget_set_halign(v, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(v, GTK_ALIGN_CENTER);

    GdkPixbuf *pb = gdk_pixbuf_new_from_file_at_scale(
        "/usr/share/muskos/icons/logo-gold-128.png", 104, 104, TRUE, NULL);
    if (pb) {
        GtkWidget *img = gtk_image_new_from_pixbuf(pb);
        g_object_unref(pb);
        gtk_box_pack_start(GTK_BOX(v), img, FALSE, FALSE, 0);
    }

    GtkWidget *brand = gtk_label_new(NULL);
    gtk_label_set_markup(GTK_LABEL(brand),
        "<span foreground='#D9AE63' size='small' weight='bold'>MUSKOS / RENEW</span>");
    gtk_widget_set_name(brand, "brand");
    gtk_box_pack_start(GTK_BOX(v), brand, FALSE, FALSE, 0);

    GtkWidget *title = gtk_label_new(want_reboot ? "Перезагрузка" : "Завершение работы");
    gtk_widget_set_name(title, "title");
    gtk_box_pack_start(GTK_BOX(v), title, FALSE, FALSE, 4);

    GtkWidget *sub = gtk_label_new("Не выключайте компьютер и не извлекайте носитель");
    gtk_widget_set_name(sub, "sub");
    gtk_box_pack_start(GTK_BOX(v), sub, FALSE, FALSE, 0);

    GtkWidget *spinner = gtk_spinner_new();
    gtk_widget_set_size_request(spinner, 34, 34);
    gtk_widget_set_halign(spinner, GTK_ALIGN_CENTER);
    gtk_box_pack_start(GTK_BOX(v), spinner, FALSE, FALSE, 10);
    gtk_spinner_start(GTK_SPINNER(spinner));

    GtkWidget *bar = gtk_progress_bar_new();
    gtk_progress_bar_set_pulse_step(GTK_PROGRESS_BAR(bar), 0.05);
    gtk_widget_set_size_request(bar, 260, 3);
    gtk_box_pack_start(GTK_BOX(v), bar, FALSE, FALSE, 0);

    gtk_box_pack_start(GTK_BOX(root), v, TRUE, TRUE, 0);

    GtkWidget *foot = gtk_label_new("Сохраняем данные и останавливаем службы…");
    gtk_widget_set_name(foot, "sub");
    gtk_widget_set_halign(foot, GTK_ALIGN_CENTER);
    gtk_box_pack_end(GTK_BOX(root), foot, FALSE, FALSE, 34);

    gtk_widget_show_all(win);
    g_timeout_add(160, pulse_bar, bar);
    g_timeout_add(test_mode ? 60000 : 1300, power_action, NULL);

    gtk_main();
    return 0;
}
