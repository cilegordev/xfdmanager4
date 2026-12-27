AC_INIT([xfdmanager4], [0.1.0])
AC_CONFIG_SRCDIR([src/daemon.c])
AM_INIT_AUTOMAKE([foreign subdir-objects -Wall])
AM_SILENT_RULES([yes])
AC_PROG_CC
AC_USE_SYSTEM_EXTENSIONS

PKG_CHECK_MODULES([UI], [gtk+-3.0 gio-unix-2.0 x11 xext])
PKG_CHECK_MODULES([XAU], [xau])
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
