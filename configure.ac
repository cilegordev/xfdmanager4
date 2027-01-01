AC_INIT([xfdmanager4], [0.1.0])
AC_CONFIG_SRCDIR([src/daemon.c])
AM_INIT_AUTOMAKE([foreign subdir-objects -Wall])
AM_SILENT_RULES([yes])
AC_PROG_CC
AC_USE_SYSTEM_EXTENSIONS

dnl Xfce 4.18 is the minimum. Do not use API newer than 4.18.
XDT_CHECK_PACKAGE([LIBXFCE4UTIL], [libxfce4util-1.0], [4.18.0])
XDT_CHECK_PACKAGE([LIBXFCE4UI], [libxfce4ui-2], [4.18.0])
XDT_CHECK_PACKAGE([XFCONF], [libxfconf-0], [4.18.0])
XDT_CHECK_PACKAGE([UI], [gtk+-3.0], [3.24.0])
XDT_CHECK_PACKAGE([GIO_UNIX], [gio-unix-2.0], [2.66.0])
XDT_CHECK_PACKAGE([X11], [x11], [1.6.7])
XDT_CHECK_PACKAGE([XEXT], [xext], [1.0.0])
XDT_CHECK_PACKAGE([XAU], [xau], [1.0.0])
AC_CHECK_HEADER([security/pam_appl.h], [], [AC_MSG_ERROR([PAM headers not found (install pam-devel or libpam0g-dev)])])
AC_CHECK_LIB([pam], [pam_start], [PAM_LIBS=-lpam], [AC_MSG_ERROR([libpam not found])])
AC_SUBST([PAM_LIBS])
AC_PATH_PROG([GLIB_COMPILE_RESOURCES], [glib-compile-resources])
AS_IF([test -z "$GLIB_COMPILE_RESOURCES"], [AC_MSG_ERROR([glib-compile-resources not found (install glib2-devel or libglib2.0-dev-bin)])])

AC_ARG_WITH([pam-style],
  [AS_HELP_STRING([--with-pam-style=system-auth|common-auth], [default: auto])],
  [], [with_pam_style=auto])
AS_IF([test "x$with_pam_style" = xauto],
  [AS_IF([test -f /etc/pam.d/system-auth], [with_pam_style=system-auth],
         [test -f /etc/pam.d/common-auth], [with_pam_style=common-auth],
         [AC_MSG_ERROR([unknown PAM layout, use --with-pam-style])])])
AS_CASE([$with_pam_style], [system-auth|common-auth], [],
        [AC_MSG_ERROR([invalid --with-pam-style])])
AC_SUBST([PAM_STYLE], [$with_pam_style])

AC_ARG_WITH([pamdir], [AS_HELP_STRING([--with-pamdir=DIR], [default: /etc/pam.d])],
  [], [with_pamdir=/etc/pam.d])
AC_SUBST([pamdir], [$with_pamdir])
AC_ARG_WITH([xorgconfdir],
  [AS_HELP_STRING([--with-xorgconfdir=DIR], [default: /usr/share/X11/xorg.conf.d])],
  [], [with_xorgconfdir=/usr/share/X11/xorg.conf.d])
AC_SUBST([xorgconfdir], [$with_xorgconfdir])
AC_ARG_WITH([systemdsystemunitdir],
  [AS_HELP_STRING([--with-systemdsystemunitdir=DIR], [default: PREFIX/lib/systemd/system])],
  [], [with_systemdsystemunitdir='${prefix}/lib/systemd/system'])
AC_SUBST([systemdsystemunitdir], [$with_systemdsystemunitdir])

AC_CONFIG_FILES([Makefile])
AC_OUTPUT
AC_MSG_NOTICE([
    prefix:     $prefix
    PAM:        $PAM_STYLE ($pamdir)
])
