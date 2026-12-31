/* xfdmanager4-ui: login greeter (--greeter) and screen locker (--lock).
  * The dialog comes from xfce4-screensaver 4.18.3.
  * SPDX-License-Identifier: GPL-2.0-or-later */
#include <gtk/gtk.h>
#include <xfconf/xfconf.h>
#include <gdk/gdkx.h>
#include <gio/gunixsocketaddress.h>
#include <gio/gunixinputstream.h>
#include <X11/Xlib.h>
#include <X11/extensions/dpms.h>
#include <security/pam_appl.h>
#include <sys/file.h>
#include <fcntl.h>
#include <pwd.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "common.h"
#include "session.h"
#include "lockplug.h"

static gboolean lock_mode;
static int to_daemon = -1;             /* greeter: pipe to the daemon */
static GSocketConnection *ctl;         /* locker: control socket */
static GtkWidget *win, *fixed, *overlay, *card, *power_box, *clock_label;
static GtkWidget *infobar, *caps_label, *face;
static GtkWidget *user_entry, *pass_entry, *ok_btn, *cancel_btn, *msg_label;
static char *lock_user;
static GtkWidget *lock_icon;           /* opens the power popup */
static GtkWidget *session_box, *session_icon, *session_badge;   /* greeter: desktop and window manager switcher */
static struct session sessions[MAX_SESSIONS];
static char chosen_session[64];        /* empty: use the user's remembered session */
static char *last_user;                /* greeter: last user who logged in */
static GtkWidget *name_label;
static CARD16 old_standby, old_suspend, old_off;
static int old_saver[4];               /* X screen saver settings before we change them */
static BOOL old_dpms_on;
static gboolean have_dpms;

/* ---- daemon communication ---- */

static gboolean daemon_send(const char *s, size_t n)
{
    if (lock_mode) {
        if (!ctl) return FALSE;
        GOutputStream *o = g_io_stream_get_output_stream(G_IO_STREAM(ctl));
        return g_output_stream_write_all(o, s, n, NULL, NULL, NULL);
    }
    while (to_daemon >= 0 && n) {
        ssize_t w = write(to_daemon, s, n);
        if (w <= 0) return FALSE;
        s += w; n -= w;
    }
    return to_daemon >= 0;
}

static void toggle_infobar_visibility(void)
{
    gtk_widget_set_visible(infobar, gtk_widget_get_visible(msg_label) ||
                                    gtk_widget_get_visible(caps_label));
}

static void set_status_text(const char *text)
{
    gtk_label_set_text(GTK_LABEL(msg_label), text);
    gtk_widget_set_visible(msg_label, *text != 0);
    toggle_infobar_visibility();
}

static void set_busy(gboolean busy)
{
    gtk_widget_set_sensitive(ok_btn, !busy);
    gtk_widget_set_sensitive(pass_entry, !busy);
    if (user_entry) gtk_widget_set_sensitive(user_entry, !busy);
}

static void fail(const char *text)
{
    set_busy(FALSE);
    set_status_text(text);
    gtk_entry_set_text(GTK_ENTRY(pass_entry), "");
    gtk_widget_grab_focus(pass_entry);
}

/* ---- screen blanking ---- */

/* The screen stays on by default. The locker reads the xfconf setting of the
  * user, the greeter reads greeter.ini because it has no session bus. */
static void set_blanking(Display *x)
{
    int seconds = 0, ev, err;
    if (lock_mode) {
        if (xfconf_init(NULL)) {
            seconds = xfconf_channel_get_int(xfconf_channel_get(XFDM_CHANNEL),
                                             XFDM_PROP_SCREEN_OFF, 0);
            xfconf_shutdown();
        }
    } else {
        XfceRc *rc = xfce_rc_simple_open(XFDM_GREETER_CONF, TRUE);
        if (rc) {
            xfce_rc_set_group(rc, "greeter");
            seconds = xfce_rc_read_int_entry(rc, "screen-off-seconds", 0);
            xfce_rc_close(rc);
        }
    }
    seconds = CLAMP(seconds, 0, 32000);

    XGetScreenSaver(x, &old_saver[0], &old_saver[1], &old_saver[2], &old_saver[3]);
    XSetScreenSaver(x, seconds, seconds, DefaultBlanking, DefaultExposures);

    if (DPMSQueryExtension(x, &ev, &err) && DPMSCapable(x)) {
        CARD16 level;
        DPMSGetTimeouts(x, &old_standby, &old_suspend, &old_off);
        DPMSInfo(x, &level, &old_dpms_on);
        if (seconds) {
            DPMSEnable(x);
            DPMSSetTimeouts(x, seconds, seconds, seconds);
        } else {
            DPMSSetTimeouts(x, 0, 0, 0);
            DPMSDisable(x);
        }
        have_dpms = TRUE;
    }
    XFlush(x);
}

/* ---- unlocking ---- */

static void unlock(void)
{
    Display *d = GDK_DISPLAY_XDISPLAY(gdk_display_get_default());
    XSetScreenSaver(d, old_saver[0], old_saver[1], old_saver[2], old_saver[3]);
    if (have_dpms) {
        DPMSSetTimeouts(d, old_standby, old_suspend, old_off);
        if (!old_dpms_on) DPMSDisable(d);
    }
    gdk_seat_ungrab(gdk_display_get_default_seat(gdk_display_get_default()));
    gtk_main_quit();
}

static int conv(int n, const struct pam_message **m, struct pam_response **r, void *data)
{
    if (n <= 0 || n > PAM_MAX_NUM_MSG) return PAM_CONV_ERR;
    struct pam_response *a = calloc(n, sizeof *a);
    if (!a) return PAM_BUF_ERR;
    for (int i = 0; i < n; i++)
        if (m[i]->msg_style == PAM_PROMPT_ECHO_OFF)
            a[i].resp = strdup(data);
    *r = a;
    return PAM_SUCCESS;
}

static void auth_thread(GTask *t, gpointer src, gpointer password, GCancellable *c)
{
    struct pam_conv pc = { conv, password };
    pam_handle_t *h = NULL;
    int rc = pam_start("xfdmanager4-lock", lock_user, &pc, &h);
    if (rc == PAM_SUCCESS) rc = pam_authenticate(h, PAM_DISALLOW_NULL_AUTHTOK);
    if (rc == PAM_SUCCESS) rc = pam_acct_mgmt(h, 0);
    if (h) pam_end(h, rc);
    g_task_return_boolean(t, rc == PAM_SUCCESS);
}

static void auth_done(GObject *o, GAsyncResult *res, gpointer d)
{
    if (g_task_propagate_boolean(G_TASK(res), NULL)) unlock();
    else fail("Incorrect password.");
}

static void free_secret(gpointer p) { xfdm_wipe(p, strlen(p)); g_free(p); }

/* ---- buttons ---- */

static void on_submit(GtkWidget *w, gpointer d)
{
    if (!gtk_widget_get_sensitive(ok_btn)) return;
    const char *pw = gtk_entry_get_text(GTK_ENTRY(pass_entry));
    if (user_entry && !*gtk_entry_get_text(GTK_ENTRY(user_entry))) {
        gtk_widget_grab_focus(user_entry);
        return;
    }
    if (!*pw) { gtk_widget_grab_focus(pass_entry); return; }
    set_status_text("Checking...");
    set_busy(TRUE);

    if (lock_mode) {
        GTask *t = g_task_new(NULL, NULL, auth_done, NULL);
        g_task_set_task_data(t, g_strdup(pw), free_secret);
        g_task_run_in_thread(t, auth_thread);
        g_object_unref(t);
    } else {
        char *s = g_strdup_printf("LOGIN\n%s\n%s\n%s\n",
                                  gtk_entry_get_text(GTK_ENTRY(user_entry)), pw,
                                  chosen_session);
        if (!daemon_send(s, strlen(s))) fail("Display manager is not responding");
        free_secret(s);
    }
    gtk_entry_set_text(GTK_ENTRY(pass_entry), "");
}

static void show_last_user(gboolean remembered)
{
    gtk_entry_set_text(GTK_ENTRY(user_entry), remembered ? last_user : "");
    gtk_widget_set_visible(user_entry, !remembered);
    gtk_widget_set_visible(name_label, remembered);
    gtk_widget_grab_focus(remembered ? pass_entry : user_entry);
}

static void on_cancel(GtkWidget *w, gpointer d)
{
    gtk_entry_set_text(GTK_ENTRY(pass_entry), "");
    set_status_text("");
    if (lock_mode) {
        /* Keep this session locked and ask the daemon for a login screen. */
        if (!daemon_send("SWITCH\n", 7))
            set_status_text("xfdmanager4 daemon is not running");
    } else {
        if (gtk_widget_get_visible(name_label)) {
            show_last_user(FALSE);       /* let the user type another ID */
        } else {
            daemon_send("BACK\n", 5);    /* return to a locked session, if one exists */
            show_last_user(last_user != NULL);
        }
    }
}

static void on_power_toggle(GtkWidget *w, gpointer d)
{
    if (session_box) gtk_widget_hide(session_box);
    gtk_widget_set_visible(power_box, !gtk_widget_get_visible(power_box));
}

static void on_power(GtkWidget *w, gpointer cmd)
{
    gtk_widget_hide(power_box);
    if (!daemon_send(cmd, strlen(cmd)))
        set_status_text("xfdmanager4 daemon is not running");
}

/* ---- replies from the daemon ---- */

static void handle_line(const char *line)
{
    if (lock_mode && !strcmp(line, "UNLOCK")) unlock();
    else if (!lock_mode && !strncmp(line, "FAIL ", 5)) fail(line + 5);
}

static void read_line_cb(GObject *o, GAsyncResult *res, gpointer d)
{
    char *line = g_data_input_stream_read_line_finish(G_DATA_INPUT_STREAM(o), res, NULL, NULL);
    if (!line) {                       /* the daemon went away */
        if (lock_mode) g_clear_object(&ctl);
        return;
    }
    handle_line(line);
    g_free(line);
    g_data_input_stream_read_line_async(G_DATA_INPUT_STREAM(o), G_PRIORITY_DEFAULT,
                                        NULL, read_line_cb, NULL);
}

static void listen_to(GInputStream *in)
{
    GDataInputStream *ds = g_data_input_stream_new(in);
    g_data_input_stream_read_line_async(ds, G_PRIORITY_DEFAULT, NULL, read_line_cb, NULL);
}

static void connect_daemon(void)
{
    GSocketClient *c = g_socket_client_new();
    GSocketAddress *a = g_unix_socket_address_new(XFDM_SOCKET);
    ctl = g_socket_client_connect(c, G_SOCKET_CONNECTABLE(a), NULL, NULL);
    if (ctl) {
        listen_to(g_io_stream_get_input_stream(G_IO_STREAM(ctl)));
        daemon_send("LOCKED\n", 7);
    }
    g_object_unref(a);
    g_object_unref(c);
}

/* ---- widgets, built from the xfce4-screensaver .ui file ---- */

static GtkWidget *get(GtkBuilder *b, const char *id)
{
    return GTK_WIDGET(gtk_builder_get_object(b, id));
}

static gboolean tick(gpointer d)            /* date_time_update() */
{
    GDateTime *now = g_date_time_new_now_local();
    char *s = g_date_time_format(now, "%A, %B %e   %H:%M");
    char *m = g_markup_printf_escaped("<b>%s</b>", s);
    gtk_label_set_markup(GTK_LABEL(clock_label), m);
    g_free(m);
    g_free(s);
    g_date_time_unref(now);
    return G_SOURCE_CONTINUE;
}

static void capslock_update(GdkKeymap *k, gpointer d)
{
    gtk_widget_set_visible(caps_label, gdk_keymap_get_caps_lock_state(k));
    toggle_infobar_visibility();
}

static void set_face_image(void)            /* AccountsService picture, then ~/.face */
{
    GdkPixbuf *p = get_user_icon_from_accounts_service();
    if (!p) {
        char *path = g_build_filename(g_get_home_dir(), ".face", NULL);
        p = gdk_pixbuf_new_from_file_at_scale(path, FACE_ICON_SIZE, FACE_ICON_SIZE, FALSE, NULL);
        g_free(path);
    }
    if (!p) return;                         /* keep the theme's avatar-default icon */
    GdkPixbuf *r = round_image(p);
    gtk_image_set_from_pixbuf(GTK_IMAGE(face), r ? r : p);
    if (r) g_object_unref(r);
    g_object_unref(p);
}

static GtkWidget *power_item(const char *icon, const char *text, const char *cmd)
{
    GtkWidget *b = gtk_button_new();
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *label = gtk_label_new_with_mnemonic(text);
    gtk_label_set_mnemonic_widget(GTK_LABEL(label), b);
    gtk_box_pack_start(GTK_BOX(row), gtk_image_new_from_icon_name(icon, GTK_ICON_SIZE_MENU),
                       FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(row), label, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(b), row);
    gtk_button_set_relief(GTK_BUTTON(b), GTK_RELIEF_NONE);
    g_signal_connect(b, "clicked", G_CALLBACK(on_power), (gpointer)cmd);
    return b;
}

/* Close a popup when the user clicks outside it and its icon. */
static void on_any_click(GtkGestureMultiPress *g, int n, double x, double y, gpointer d)
{
    GdkEvent *e = gtk_get_current_event();
    if (!e) return;
    GtkWidget *w = gtk_get_event_widget(e);
    if (w != lock_icon && w != power_box && !(w && gtk_widget_is_ancestor(w, power_box)))
        gtk_widget_hide(power_box);
    if (session_box && w != session_icon && w != session_box &&
        !(w && gtk_widget_is_ancestor(w, session_box)))
        gtk_widget_hide(session_box);
    gdk_event_free(e);
}

/* Show the logo of a session, with the same names as lightdm-gtk-greeter. */
static void set_session_badge(const char *id)
{
    if (!strncmp(id, WAYLAND_PREFIX, strlen(WAYLAND_PREFIX))) id += strlen(WAYLAND_PREFIX);
    char *low = g_ascii_strdown(id, -1);
    char *icon = g_strconcat(low, "_badge-symbolic", NULL);
    gtk_image_set_from_icon_name(GTK_IMAGE(session_badge),
        gtk_icon_theme_has_icon(gtk_icon_theme_get_default(), icon) ?
        icon : "document-properties-symbolic", GTK_ICON_SIZE_MENU);
    g_free(icon);
    g_free(low);
}

static void on_session(GtkToggleButton *b, gpointer id)
{
    if (!gtk_toggle_button_get_active(b)) return;
    g_strlcpy(chosen_session, id, sizeof chosen_session);
    set_session_badge(id);
}

static gboolean on_session_icon(GtkWidget *w, GdkEventButton *e, gpointer d)
{
    gtk_widget_hide(power_box);
    gtk_widget_set_visible(session_box, !gtk_widget_get_visible(session_box));
    return TRUE;
}

/* Radio list of installed sessions. Its icon sits left of the lock. */
static void add_session_switcher(GtkWidget *panel)
{
    int n = session_list(sessions);
    if (n == 0) return;
    struct session current;
    session_pick(g_getenv("XFDM_LAST_SESSION"), &current);

    session_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_style_context_add_class(gtk_widget_get_style_context(session_box), "background");
    GtkWidget *first = NULL, *active = NULL;
    for (int i = 0; i < n; i++) {
        GtkWidget *r = gtk_radio_button_new_with_label_from_widget(
            GTK_RADIO_BUTTON(first), sessions[i].name);
        if (!first) first = r;
        if (!strcmp(sessions[i].id, current.id)) active = r;
        g_object_set(r, "margin", 4, "margin-start", 8, "margin-end", 12, NULL);
        gtk_box_pack_start(GTK_BOX(session_box), r, FALSE, FALSE, 0);
    }
    if (active) gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(active), TRUE);
    /* Connect after preselecting, so only a user choice overrides the memory. */
    GList *radios = gtk_container_get_children(GTK_CONTAINER(session_box));
    int i = 0;
    for (GList *l = radios; l; l = l->next, i++)
        g_signal_connect(l->data, "toggled", G_CALLBACK(on_session), sessions[i].id);
    g_list_free(radios);

    session_icon = gtk_event_box_new();
    gtk_event_box_set_visible_window(GTK_EVENT_BOX(session_icon), FALSE);
    gtk_icon_theme_append_search_path(gtk_icon_theme_get_default(), XFDM_ICONS);
    session_badge = gtk_image_new();
    set_session_badge(current.id);
    g_object_set(session_badge, "margin", 6, NULL);
    gtk_container_add(GTK_CONTAINER(session_icon), session_badge);
    gtk_widget_set_tooltip_text(session_icon, "Session");
    gtk_box_pack_end(GTK_BOX(panel), session_icon, FALSE, TRUE, 0);
    g_signal_connect(session_icon, "button-press-event", G_CALLBACK(on_session_icon), NULL);

    gtk_widget_set_halign(session_box, GTK_ALIGN_END);
    gtk_widget_set_valign(session_box, GTK_ALIGN_START);
    gtk_widget_set_margin_top(session_box, 30);
    gtk_widget_set_margin_end(session_box, 4);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), session_box);
    gtk_widget_show_all(session_box);
    gtk_widget_hide(session_box);
    gtk_widget_set_no_show_all(session_box, TRUE);
}

static gboolean on_lock_icon(GtkWidget *w, GdkEventButton *e, gpointer d)
{
    on_power_toggle(w, d);
    return TRUE;
}

/* Make the lock icon clickable without changing its look. */
static void wrap_lock_icon(GtkWidget *panel)
{
    GList *kids = gtk_container_get_children(GTK_CONTAINER(panel));
    for (GList *l = kids; l; l = l->next) {
        if (!GTK_IS_IMAGE(l->data)) continue;
        GtkWidget *img = l->data, *ev = gtk_event_box_new();
        gtk_event_box_set_visible_window(GTK_EVENT_BOX(ev), FALSE);
        g_object_ref(img);
        gtk_container_remove(GTK_CONTAINER(panel), img);
        gtk_container_add(GTK_CONTAINER(ev), img);
        g_object_unref(img);
        gtk_box_pack_end(GTK_BOX(panel), ev, FALSE, TRUE, 0);
        g_signal_connect(ev, "button-press-event", G_CALLBACK(on_lock_icon), NULL);
        lock_icon = ev;
    }
    g_list_free(kids);
}

static void load_css(const char *data, gssize len)
{
    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_data(css, data, len, NULL);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),
        GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
}

/* The greeter has no xsettings daemon, so it reads greeter.ini. */
static const char *STR_KEYS[] = { "gtk-theme-name", "gtk-icon-theme-name", "gtk-font-name",
                                  "gtk-xft-hintstyle", "gtk-xft-rgba",
                                  "gtk-cursor-theme-name" };
static const char *INT_KEYS[] = { "gtk-xft-antialias", "gtk-xft-hinting", "gtk-xft-dpi",
                                  "gtk-cursor-theme-size" };

static void force_font(const char *name)
{
    PangoFontDescription *f = pango_font_description_from_string(name);
    const char *family = pango_font_description_get_family(f);
    double size = pango_font_description_get_size(f) / (double)PANGO_SCALE;
    if (family && !strchr(family, '"')) {
        char num[G_ASCII_DTOSTR_BUF_SIZE];
        g_ascii_formatd(num, sizeof num, "%.1f", size > 0 ? size : 10);
        char *css = g_strdup_printf("* { font-family: \"%s\"; font-size: %s%s; }", family,
            num, pango_font_description_get_size_is_absolute(f) ? "px" : "pt");
        GtkCssProvider *p = gtk_css_provider_new();
        gtk_css_provider_load_from_data(p, css, -1, NULL);
        gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),
            GTK_STYLE_PROVIDER(p), GTK_STYLE_PROVIDER_PRIORITY_USER);
        g_free(css);
        g_printerr("xfdmanager4-ui: font diminta: %s\n", name);
    }
    pango_font_description_free(f);
}

static void load_greeter_theme(void)
{
    GtkSettings *st = gtk_settings_get_default();
    XfceRc *rc = xfce_rc_simple_open(XFDM_GREETER_CONF, TRUE);
    if (rc) {
        xfce_rc_set_group(rc, "greeter");
        for (guint i = 0; i < G_N_ELEMENTS(STR_KEYS); i++) {
            const char *v = xfce_rc_read_entry(rc, STR_KEYS[i], NULL);
            if (!v || !*v) continue;
            g_object_set(st, STR_KEYS[i], v, NULL);
            if (!strcmp(STR_KEYS[i], "gtk-font-name")) force_font(v);
        }
        for (guint i = 0; i < G_N_ELEMENTS(INT_KEYS); i++)
            if (xfce_rc_has_entry(rc, INT_KEYS[i]))
                g_object_set(st, INT_KEYS[i], xfce_rc_read_int_entry(rc, INT_KEYS[i], 0), NULL);
        xfce_rc_close(rc);
    } else {
        g_printerr("xfdmanager4-ui: cannot read %s\n", XFDM_GREETER_CONF);
    }

    /* use dark Adwaita unless greeter.ini names another theme */
    char *theme = NULL;
    g_object_get(st, "gtk-theme-name", &theme, NULL);
    if (!theme || !strcmp(theme, "Adwaita") || !strcmp(theme, "Adwaita-dark"))
        g_object_set(st, "gtk-theme-name", "Adwaita",
                     "gtk-application-prefer-dark-theme", TRUE, NULL);
    g_free(theme);
}

/* Run inside a user session. Print the rendered look, including fonts from
  * gtk.css and fontconfig aliases. */
static void print_settings(void)
{
    GtkWidget *w = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    GtkWidget *label = gtk_label_new("x");
    gtk_container_add(GTK_CONTAINER(w), label);
    gtk_widget_realize(label);

    GtkStyleContext *sc = gtk_widget_get_style_context(label);
    PangoFontDescription *want = NULL;
    gtk_style_context_get(sc, gtk_style_context_get_state(sc), "font", &want, NULL);
    PangoFont *font = pango_context_load_font(gtk_widget_get_pango_context(label), want);
    if (font) {                                   /* resolve aliases such as "Sans" */
        PangoFontDescription *real = pango_font_describe(font);
        pango_font_description_set_family(want, pango_font_description_get_family(real));
        pango_font_description_free(real);
        g_object_unref(font);
    }

    GtkSettings *st = gtk_settings_get_default();
    printf("[greeter]\n");
    for (guint i = 0; i < G_N_ELEMENTS(STR_KEYS); i++) {
        char *v = NULL;
        g_object_get(st, STR_KEYS[i], &v, NULL);
        if (!strcmp(STR_KEYS[i], "gtk-font-name")) {
            g_free(v);
            v = pango_font_description_to_string(want);
        }
        if (v) printf("%s=%s\n", STR_KEYS[i], v);
        g_free(v);
    }
    for (guint i = 0; i < G_N_ELEMENTS(INT_KEYS); i++) {
        int v = 0;
        g_object_get(st, INT_KEYS[i], &v, NULL);
        printf("%s=%d\n", INT_KEYS[i], v);
    }
    fprintf(stderr, "font-family:%s\n", pango_font_description_get_family(want));
    pango_font_description_free(want);
    gtk_widget_destroy(w);
}

/* Cover all monitors and place the dialog on the primary one. */
static void layout(void)
{
    GdkDisplay *d = gdk_display_get_default();
    GdkWindow *root = gdk_get_default_root_window();
    GdkMonitor *m = gdk_display_get_primary_monitor(d);
    if (!m) m = gdk_display_get_monitor(d, 0);
    GdkRectangle r;
    gdk_monitor_get_geometry(m, &r);
    gtk_window_move(GTK_WINDOW(win), 0, 0);
    gtk_window_resize(GTK_WINDOW(win), gdk_window_get_width(root), gdk_window_get_height(root));
    gtk_widget_set_size_request(overlay, r.width, r.height);
    gtk_fixed_move(GTK_FIXED(fixed), overlay, r.x, r.y);
}

static gboolean on_key(GtkWidget *w, GdkEventKey *e, gpointer d)
{
    if (e->keyval == GDK_KEY_Escape) {
        gtk_widget_hide(power_box);
        if (session_box) gtk_widget_hide(session_box);
        gtk_entry_set_text(GTK_ENTRY(pass_entry), "");
        return TRUE;
    }
    return FALSE;
}

static void build_window(void)
{
    if (!lock_mode) load_greeter_theme();
    load_css("#xfdm_window, #screen { background: #000; }", -1);
    GBytes *css = g_resources_lookup_data("/org/xfdmanager4/dialog.css", 0, NULL);
    load_css(g_bytes_get_data(css, NULL), g_bytes_get_size(css));
    g_bytes_unref(css);

    GtkBuilder *b = gtk_builder_new_from_resource("/org/xfdmanager4/dialog.ui");
    overlay = get(b, "lock-overlay");
    GtkWidget *panel = get(b, "lock-panel");
    card = get(b, "login_window");
    gtk_widget_set_halign(panel, GTK_ALIGN_FILL);
    gtk_widget_set_valign(panel, GTK_ALIGN_START);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), panel);
    gtk_widget_set_size_request(card, 344, -1);
    gtk_widget_set_halign(card, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(card, GTK_ALIGN_CENTER);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), card);

    face = get(b, "auth-face-image");
    clock_label = get(b, "auth-date-time-label");
    pass_entry = get(b, "auth-prompt-entry");
    ok_btn = get(b, "auth-unlock-button");
    cancel_btn = get(b, "auth-cancel-button");
    infobar = get(b, "greeter_infobar");
    caps_label = get(b, "auth-capslock-label");
    msg_label = get(b, "auth-status-label");
    gtk_widget_set_no_show_all(get(b, "auth-switch-button"), TRUE);
    gtk_widget_hide(get(b, "auth-switch-button"));
    gtk_widget_set_no_show_all(get(b, "auth-logout-button"), TRUE);
    gtk_widget_hide(get(b, "auth-logout-button"));
    expand_string_for_label(get(b, "auth-hostname-label"));

    GtkWidget *name = get(b, "auth-realname-label");
    if (lock_mode) {
        expand_string_for_label(name);
        set_face_image();
    } else {
        /* The name label position doubles as the manual ID field. */
        GtkWidget *grid = gtk_widget_get_parent(name);
        user_entry = gtk_entry_new();
        gtk_entry_set_placeholder_text(GTK_ENTRY(user_entry), "Enter your user ID");
        gtk_entry_set_max_length(GTK_ENTRY(user_entry), 256);
        gtk_widget_set_valign(user_entry, GTK_ALIGN_END);
        gtk_grid_attach(GTK_GRID(grid), user_entry, 1, 0, 1, 1);
        name_label = name;
        const char *l = g_getenv("XFDM_LAST_USER");
        if (l && *l && g_utf8_validate(l, -1, NULL)) last_user = g_strdup(l);
        char *m = g_markup_printf_escaped("<span size=\"x-large\">%s</span>",
                                          last_user ? last_user : "");
        gtk_label_set_markup(GTK_LABEL(name_label), m);
        gtk_widget_set_tooltip_text(name_label, last_user);
        g_free(m);
        gtk_widget_set_no_show_all(name_label, TRUE);
        gtk_widget_set_no_show_all(user_entry, TRUE);
        g_signal_connect_swapped(user_entry, "activate",
                                 G_CALLBACK(gtk_widget_grab_focus), pass_entry);
        gtk_button_set_label(GTK_BUTTON(ok_btn), "_Log In");
    }
    g_signal_connect(pass_entry, "activate", G_CALLBACK(on_submit), NULL);
    g_signal_connect(ok_btn, "clicked", G_CALLBACK(on_submit), NULL);
    g_signal_connect(cancel_btn, "clicked", G_CALLBACK(on_cancel), NULL);
    wrap_lock_icon(panel);

    /* Draw the popup inside this window so it does not fight the input grab. */
    power_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_style_context_add_class(gtk_widget_get_style_context(power_box), "background");
    gtk_box_pack_start(GTK_BOX(power_box), power_item("view-refresh-symbolic", "_Reboot", "REBOOT\n"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(power_box), power_item("system-shutdown-symbolic", "_Shutdown", "POWEROFF\n"), FALSE, FALSE, 0);
    gtk_widget_set_halign(power_box, GTK_ALIGN_END);
    gtk_widget_set_valign(power_box, GTK_ALIGN_START);
    gtk_widget_set_margin_top(power_box, 30);
    gtk_widget_set_margin_end(power_box, 4);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), power_box);
    gtk_widget_show_all(power_box);
    gtk_widget_hide(power_box);
    gtk_widget_set_no_show_all(power_box, TRUE);
    if (!lock_mode) add_session_switcher(panel);

    win = gtk_window_new(GTK_WINDOW_POPUP);      /* override-redirect window */
    gtk_widget_set_name(win, "xfdm_window");
    gtk_window_set_mnemonics_visible(GTK_WINDOW(win), TRUE);
    fixed = gtk_fixed_new();
    gtk_fixed_put(GTK_FIXED(fixed), overlay, 0, 0);
    gtk_container_add(GTK_CONTAINER(win), fixed);
    g_object_unref(b);

    g_signal_connect(win, "key-press-event", G_CALLBACK(on_key), NULL);
    /* Capture phase: see clicks before entries and buttons consume them. */
    GtkGesture *click = gtk_gesture_multi_press_new(win);
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click), 0);
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(click), GTK_PHASE_CAPTURE);
    g_signal_connect(click, "pressed", G_CALLBACK(on_any_click), NULL);
    g_signal_connect(gdk_keymap_get_for_display(gdk_display_get_default()),
                     "state-changed", G_CALLBACK(capslock_update), NULL);
    g_signal_connect_swapped(gdk_screen_get_default(), "monitors-changed", G_CALLBACK(layout), NULL);
    g_signal_connect_swapped(gdk_screen_get_default(), "size-changed", G_CALLBACK(layout), NULL);
    tick(NULL);
    g_timeout_add_seconds(1, tick, NULL);
}

static gboolean take_input(void)
{
    GdkWindow *gw = gtk_widget_get_window(win);
    GdkSeat *seat = gdk_display_get_default_seat(gdk_display_get_default());
    /* Another client may hold a grab. Never look locked without one. */
    for (int i = 0; i < 100; i++) {
        gdk_window_raise(gw);
        if (gdk_seat_grab(seat, gw, GDK_SEAT_CAPABILITY_ALL, TRUE,
                          NULL, NULL, NULL, NULL) == GDK_GRAB_SUCCESS)
            return TRUE;
        g_usleep(50000);
    }
    return FALSE;
}

static gboolean keep_on_top(gpointer d)
{
    gdk_window_raise(gtk_widget_get_window(win));
    return G_SOURCE_CONTINUE;
}

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "--print-settings")) {
        gtk_init(&argc, &argv);
        print_settings();
        return 0;
    }
    lock_mode = argc > 1 && !strcmp(argv[1], "--lock");
    if (!lock_mode) {                  /* keep GTK messages off the protocol pipe */
        to_daemon = fcntl(1, F_DUPFD_CLOEXEC, 3);
        dup2(2, 1);
    }
    gtk_init(&argc, &argv);
    Display *x = GDK_DISPLAY_XDISPLAY(gdk_display_get_default());

    if (lock_mode) {
        struct passwd *pw = getpwuid(getuid());
        if (!pw) return 1;
        lock_user = g_strdup(pw->pw_name);
        /* one locker per display */
        char *disp = g_strdup(g_getenv("DISPLAY"));
        g_strdelimit(disp, "/:.", '_');
        char *path = g_strdup_printf("%s/xfdmanager4-lock%s", g_get_user_runtime_dir(), disp);
        int fd = open(path, O_CREAT | O_RDWR | O_CLOEXEC, 0600);
        if (fd >= 0 && flock(fd, LOCK_EX | LOCK_NB) != 0) return 0;
    }

    build_window();
    gtk_widget_show_all(win);
    layout();
    capslock_update(gdk_keymap_get_for_display(gdk_display_get_default()), NULL);
    /* Replace the default X-shaped pointer on the root window. */
    GdkCursor *arrow = gdk_cursor_new_from_name(gdk_display_get_default(), "left_ptr");
    if (arrow) {
        gdk_window_set_cursor(gdk_get_default_root_window(), arrow);
        gdk_window_set_cursor(gtk_widget_get_window(win), arrow);
        g_object_unref(arrow);
    }
    if (!take_input()) {
        g_printerr("xfdmanager4: cannot grab keyboard and mouse\n");
        return 1;
    }
    XSetInputFocus(x, GDK_WINDOW_XID(gtk_widget_get_window(win)),
                   RevertToPointerRoot, CurrentTime);
    if (lock_mode) gtk_widget_grab_focus(pass_entry);
    else show_last_user(last_user != NULL);

    set_blanking(x);

    if (lock_mode) {
        connect_daemon();
        g_timeout_add_seconds(2, keep_on_top, NULL);
    } else {
        listen_to(g_unix_input_stream_new(0, FALSE));
    }
    gtk_main();
    return 0;
}
