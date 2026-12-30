/* xfdmanager4, SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef XFDM_COMMON_H
#define XFDM_COMMON_H

#define XFDM_SOCKET   "/run/xfdmanager4/control.sock"
#define XFDM_RUNDIR   "/run/xfdmanager4"
#define XFDM_USER     "xfdmanager4"
#define XFDM_CHANNEL  "xfdmanager4"          /* xfconf channel of each user */
#define XFDM_PROP_SCREEN_OFF "/lock/screen-off-seconds"
#ifndef XFDM_UI
#define XFDM_UI "/usr/local/libexec/xfdmanager4-ui"
#endif
#ifndef XFDM_XSESSION
#define XFDM_XSESSION "/etc/xfdmanager4/Xsession"
#endif

static inline void xfdm_wipe(void *p, size_t n)
{
    volatile unsigned char *v = p;
    while (n--) *v++ = 0;
}
#endif
