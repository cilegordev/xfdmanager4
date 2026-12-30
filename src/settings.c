/* xfdmanager4-settings: per-user settings, stored in xfconf.
  * SPDX-License-Identifier: GPL-2.0-or-later */
#include <libxfce4ui/libxfce4ui.h>
#include <xfconf/xfconf.h>
#include "common.h"

#define LOCK_PROP "/general/LockCommand"   /* channel xfce4-session */
#define LOCK_CMD  "xfdmanager4-lock"

static gboolean on_lock_switch(GtkSwitch *sw, gboolean on, gpointer session)
{
    if (on) xfconf_channel_set_string(session, LOCK_PROP, LOCK_CMD);
    else xfconf_channel_reset_property(session, LOCK_PROP, FALSE);
    return FALSE;                       /* let GTK update the switch */
}

int main(int argc, char **argv)
{
    GError *error = NULL;
    gtk_init(&argc, &argv);
    if (!xfconf_init(&error)) {
        xfce_dialog_show_error(NULL, error, "Cannot connect to xfconf");
        g_error_free(error);
        return 1;
    }
    XfconfChannel *own = xfconf_channel_get(XFDM_CHANNEL);
    XfconfChannel *session = xfconf_channel_get("xfce4-session");

    GtkWidget *dialog = xfce_titled_dialog_new_with_mixed_buttons(
        "xfdmanager4", NULL, GTK_DIALOG_DESTROY_WITH_PARENT,
        "window-close-symbolic", "_Close", GTK_RESPONSE_CLOSE, NULL);
    gtk_window_set_icon_name(GTK_WINDOW(dialog), "system-lock-screen");

    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 12);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 12);
    g_object_set(grid, "margin", 12, NULL);

    GtkWidget *sw = gtk_switch_new();
    gtk_widget_set_halign(sw, GTK_ALIGN_START);
    char *current = xfconf_channel_get_string(session, LOCK_PROP, "");
    gtk_switch_set_active(GTK_SWITCH(sw), g_strcmp0(current, LOCK_CMD) == 0);
    g_free(current);
    g_signal_connect(sw, "state-set", G_CALLBACK(on_lock_switch), session);

    GtkWidget *spin = gtk_spin_button_new_with_range(0, 32000, 30);
    xfconf_g_property_bind(own, XFDM_PROP_SCREEN_OFF, G_TYPE_INT, spin, "value");

    gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Use xfdmanager4 to lock the screen"), 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), sw, 1, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Turn off locked screen after (seconds, 0 = never)"), 0, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), spin, 1, 1, 1, 1);
    gtk_container_add(GTK_CONTAINER(gtk_dialog_get_content_area(GTK_DIALOG(dialog))), grid);

    gtk_widget_show_all(dialog);
    gtk_dialog_run(GTK_DIALOG(dialog));
    gtk_widget_destroy(dialog);
    xfconf_shutdown();
    return 0;
}
