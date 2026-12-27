/* Desktop and window manager sessions, selected like LightDM does: *.desktop
  * files in the xsessions and wayland-sessions directories, without Hidden, NoDisplay or failing
  * TryExec entries, sorted by name. Shared by the daemon and the greeter.
  * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef XFDM_SESSION_H
#define XFDM_SESSION_H
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MAX_SESSIONS 32

struct session { char id[64], name[96], exec[512], desktops[96]; int wayland; };

/* Wayland ids carry this prefix, so both kinds may share a file name. */
#define WAYLAND_PREFIX "wayland:"

static const char *SESSION_DIRS[] = { "/usr/local/share/xsessions", "/usr/share/xsessions",
    "/usr/local/share/wayland-sessions", "/usr/share/wayland-sessions" };
#define FIRST_WAYLAND_DIR 2

static int in_path(const char *prog)
{
    if (strchr(prog, '/')) return access(prog, X_OK) == 0;
    const char *p = getenv("PATH");
    if (!p) p = "/usr/local/bin:/usr/bin:/bin";
    while (*p) {
        int len = strcspn(p, ":");
        char full[1024];
        snprintf(full, sizeof full, "%.*s/%s", len, p, prog);
        if (access(full, X_OK) == 0) return 1;
        p += len + (p[len] == ':');
    }
    return 0;
}

/* returns 0 if dir/id.desktop is a usable session */
static int session_read(const char *dir, const char *id, struct session *s)
{
    char path[512], line[1024], try_exec[256] = "";
    if (!*id || *id == '.' || strchr(id, '/') || strlen(id) >= sizeof s->id) return -1;
    snprintf(path, sizeof path, "%s/%s.desktop", dir, id);
    FILE *f = fopen(path, "re");
    if (!f) return -1;
    memset(s, 0, sizeof *s);
    strcpy(s->id, id);
    int entry = 0, hidden = 0;
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (line[0] == '[') { entry = !strcmp(line, "[Desktop Entry]"); continue; }
        char *v = strchr(line, '=');
        if (!entry || !v) continue;
        *v++ = 0;
        while (*v == ' ') v++;
        line[strcspn(line, " ")] = 0;
        if (!strcmp(line, "Name")) snprintf(s->name, sizeof s->name, "%s", v);
        else if (!strcmp(line, "Exec")) snprintf(s->exec, sizeof s->exec, "%s", v);
        else if (!strcmp(line, "TryExec")) snprintf(try_exec, sizeof try_exec, "%s", v);
        else if (!strcmp(line, "DesktopNames")) snprintf(s->desktops, sizeof s->desktops, "%s", v);
        else if ((!strcmp(line, "Hidden") || !strcmp(line, "NoDisplay")) && !strcmp(v, "true"))
            hidden = 1;
    }
    fclose(f);
    /* drop field codes such as %f and %U */
    for (char *p = s->exec; (p = strchr(p, '%')) && p[1]; )
        memmove(p, p + 2, strlen(p + 2) + 1);
    /* turn the DesktopNames list into the colon form of XDG_CURRENT_DESKTOP */
    for (char *p = s->desktops; *p; p++) if (*p == ';') *p = p[1] ? ':' : 0;
    if (hidden || !*s->name || !*s->exec || (*try_exec && !in_path(try_exec))) return -1;
    return 0;
}

/* session_read() for one directory, adding the Wayland prefix and label */
static int session_load(size_t d, const char *name, struct session *s)
{
    if (session_read(SESSION_DIRS[d], name, s)) return -1;
    if (d >= FIRST_WAYLAND_DIR) {
        s->wayland = 1;
        snprintf(s->id, sizeof s->id, WAYLAND_PREFIX "%.50s", name);
        if (!strstr(s->name, "Wayland") && strlen(s->name) + 11 < sizeof s->name)
            strcat(s->name, " (Wayland)");
    }
    return 0;
}

static int session_find(const char *id, struct session *s)
{
    int wayland = !strncmp(id, WAYLAND_PREFIX, strlen(WAYLAND_PREFIX));
    const char *name = wayland ? id + strlen(WAYLAND_PREFIX) : id;
    for (size_t d = 0; d < sizeof SESSION_DIRS / sizeof *SESSION_DIRS; d++)
        if ((d >= FIRST_WAYLAND_DIR) == wayland && session_load(d, name, s) == 0) return 0;
    return -1;
}

static int session_cmp(const void *a, const void *b)
{
    return strcmp(((const struct session *)a)->name, ((const struct session *)b)->name);
}

static int session_list(struct session *list)
{
    int n = 0;
    for (size_t d = 0; d < sizeof SESSION_DIRS / sizeof *SESSION_DIRS; d++) {
        DIR *dir = opendir(SESSION_DIRS[d]);
        struct dirent *e;
        while (dir && n < MAX_SESSIONS && (e = readdir(dir))) {
            char *dot = strrchr(e->d_name, '.'), id[64];
            if (!dot || strcmp(dot, ".desktop") || dot - e->d_name >= (long)sizeof id) continue;
            snprintf(id, sizeof id, "%.*s", (int)(dot - e->d_name), e->d_name);
            if (session_load(d, id, &list[n])) continue;
            int seen = 0;
            for (int i = 0; i < n; i++) seen |= !strcmp(list[i].id, list[n].id);
            if (!seen) n++;
        }
        if (dir) closedir(dir);
    }
    qsort(list, n, sizeof *list, session_cmp);
    return n;
}

/* Pick the wanted session, then xfce, then the first one. -1 if none exists. */
static int session_pick(const char *wanted, struct session *s)
{
    if (wanted && session_find(wanted, s) == 0) return 0;
    if (session_find("xfce", s) == 0) return 0;
    static struct session list[MAX_SESSIONS];
    if (session_list(list) == 0) return -1;
    *s = list[0];
    return 0;
}
#endif
