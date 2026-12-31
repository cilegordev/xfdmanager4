uipath     = $(libexecdir)/xfdmanager4-ui
daemonpath = $(sbindir)/xfdmanager4
xsessiondir = $(pkgdatadir)

AM_CFLAGS = -fstack-protector-strong
AM_CPPFLAGS = -DXFDM_ICONS=\"$(pkgdatadir)/icons\" -DXFDM_UI=\"$(uipath)\" -DXFDM_XSESSION=\"$(xsessiondir)/Xsession\" \
	-DXFDM_GREETER_CONF=\"$(xsessiondir)/greeter.ini\"

sbin_PROGRAMS = xfdmanager4
xfdmanager4_SOURCES = src/daemon.c src/common.h src/session.h
xfdmanager4_LDADD = $(LIBXFCE4UTIL_LIBS) $(XAU_LIBS) $(PAM_LIBS)
xfdmanager4_CFLAGS = $(AM_CFLAGS) $(LIBXFCE4UTIL_CFLAGS) $(XAU_CFLAGS)

libexec_PROGRAMS = xfdmanager4-ui
xfdmanager4_ui_SOURCES = src/ui.c src/common.h src/session.h src/lockplug.h
nodist_xfdmanager4_ui_SOURCES = src/resources.c
xfdmanager4_ui_CFLAGS = $(AM_CFLAGS) $(LIBXFCE4UTIL_CFLAGS) \
	$(XFCONF_CFLAGS) $(UI_CFLAGS) $(GIO_UNIX_CFLAGS) $(X11_CFLAGS) $(XEXT_CFLAGS)
xfdmanager4_ui_LDADD = $(LIBXFCE4UTIL_LIBS) $(XFCONF_LIBS) \
	$(UI_LIBS) $(GIO_UNIX_LIBS) $(X11_LIBS) $(XEXT_LIBS) $(PAM_LIBS)

bin_PROGRAMS = xfdmanager4-settings
xfdmanager4_settings_SOURCES = src/settings.c src/common.h
xfdmanager4_settings_CFLAGS = $(AM_CFLAGS) $(LIBXFCE4UI_CFLAGS) $(XFCONF_CFLAGS)
xfdmanager4_settings_LDADD = $(LIBXFCE4UI_LIBS) $(XFCONF_LIBS)

badgedir = $(pkgdatadir)/icons/hicolor/scalable/places
dist_badge_DATA = \
	data/badges/budgie-desktop_badge-symbolic.svg \
	data/badges/cinnamon2d_badge-symbolic.svg \
	data/badges/cinnamon_badge-symbolic.svg \
	data/badges/gnome-classic_badge-symbolic.svg \
	data/badges/gnome-fallback-compiz_badge-symbolic.svg \
	data/badges/gnome-fallback_badge-symbolic.svg \
	data/badges/gnome-flashback-compiz_badge-symbolic.svg \
	data/badges/gnome-flashback_badge-symbolic.svg \
	data/badges/gnome-shell_badge-symbolic.svg \
	data/badges/gnome_badge-symbolic.svg \
	data/badges/kde-plasma_badge-symbolic.svg \
	data/badges/kde_badge-symbolic.svg \
	data/badges/lubuntu_badge-symbolic.svg \
	data/badges/lxde_badge-symbolic.svg \
	data/badges/lxqt_badge-symbolic.svg \
	data/badges/mate_badge-symbolic.svg \
	data/badges/pantheon_badge-symbolic.svg \
	data/badges/ubuntu-2d_badge-symbolic.svg \
	data/badges/ubuntu_badge-symbolic.svg \
	data/badges/ubuntustudio_badge-symbolic.svg \
	data/badges/wmaker-common_badge-symbolic.svg \
	data/badges/xfce_badge-symbolic.svg \
	data/badges/xterm_badge-symbolic.svg \
	data/badges/xubuntu_badge-symbolic.svg

desktopdir = $(datadir)/applications
desktop_DATA = data/xfdmanager4-settings.desktop

bin_SCRIPTS = data/xfdmanager4-lock data/xfdmanager4-sync-theme
xsession_DATA = data/Xsession
systemdsystemunit_DATA = data/xfdmanager4.service

pam_DATA = data/pam/xfdmanager4 data/pam/xfdmanager4-lock

generated = data/xfdmanager4-sync-theme data/xfdmanager4-lock data/Xsession data/xfdmanager4.service
CLEANFILES = $(generated) $(pam_DATA) src/resources.c
BUILT_SOURCES = src/resources.c
EXTRA_DIST = data/xfdmanager4-lock.in data/Xsession.in data/xfdmanager4.service.in \
	data/pam.system-auth data/pam.common-auth data/greeter.ini README.md autogen.sh \
	data/xfdmanager4-sync-theme.in data/xfdmanager4-settings.desktop src/dialog.ui src/dialog.css src/resources.xml

# Depend on Makefile so a new --prefix regenerates the paths.
$(generated): Makefile
	$(AM_V_GEN)$(MKDIR_P) data && sed -e 's|@uipath[@]|$(uipath)|g' \
	    -e 's|@daemonpath[@]|$(daemonpath)|g' \
	    -e 's|@confdir[@]|$(xsessiondir)|g' $(srcdir)/$@.in > $@

data/xfdmanager4-lock: data/xfdmanager4-lock.in
data/xfdmanager4-sync-theme: data/xfdmanager4-sync-theme.in
data/Xsession: data/Xsession.in
data/xfdmanager4.service: data/xfdmanager4.service.in

src/resources.c: $(srcdir)/src/resources.xml $(srcdir)/src/dialog.ui $(srcdir)/src/dialog.css
	$(AM_V_GEN)$(MKDIR_P) src && $(GLIB_COMPILE_RESOURCES) --sourcedir=$(srcdir)/src \
	    --generate-source --target=$@ $(srcdir)/src/resources.xml

# Install the greeter.ini template. Keep a file the user has changed.
greeter_ini = $(DESTDIR)$(xsessiondir)/greeter.ini

install-data-local:
	@$(MKDIR_P) $(DESTDIR)$(xsessiondir)
	@if test -f $(greeter_ini); then echo "keeping existing greeter.ini"; \
	else echo " $(INSTALL_DATA) greeter.ini '$(DESTDIR)$(xsessiondir)'"; \
	  $(INSTALL_DATA) $(srcdir)/data/greeter.ini $(greeter_ini); fi

uninstall-local:
	@if cmp -s $(srcdir)/data/greeter.ini $(greeter_ini); then rm -f $(greeter_ini); \
	elif test -f $(greeter_ini); then echo "keeping modified greeter.ini"; fi

# Built under their final names so automake installs and removes them.
$(pam_DATA): Makefile $(srcdir)/data/pam.system-auth $(srcdir)/data/pam.common-auth
	$(AM_V_GEN)$(MKDIR_P) data/pam && rm -f $@ && cp $(srcdir)/data/pam.$(PAM_STYLE) $@

# Create the greeter's system user. Skipped for DESTDIR packaging.
install-data-hook:
	@if test -z "$(DESTDIR)" && test `id -u` = 0; then \
	  id xfdmanager4 >/dev/null 2>&1 || \
	    useradd -r -M -d /var/lib/xfdmanager4 -s /sbin/nologin xfdmanager4; \
	  install -d -o xfdmanager4 -m 0700 /var/lib/xfdmanager4; \
	else \
	  echo "NOTE: create the xfdmanager4 system user and /var/lib/xfdmanager4 (see README)"; \
	fi
