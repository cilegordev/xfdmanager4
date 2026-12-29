/* xfdmanager4 daemon, runs as root. SPDX-License-Identifier: GPL-2.0-or-later
  * Each login gets one seat worker process that owns an Xorg server on its own
  * VT, the greeter, the PAM handle and the user session. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <X11/Xauth.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <linux/vt.h>
#include <poll.h>
#include <pwd.h>
#include <security/pam_appl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "common.h"
#include "session.h"

#define MAX_SLOTS 6
#define MAX_CLIENTS 16
#define FIRST_VT 7
#define LAST_USER_FILE "/var/lib/xfdmanager4.last"   /* only root writes this file */
#define SESSIONS_FILE  "/var/lib/xfdmanager4.sessions"  /* one "user session" pair per line */

struct slot   { pid_t pid; int vt, fd; uid_t uid; int logged_in; time_t started; };
struct client { int fd; uid_t uid; int locked; };

static struct slot slots[MAX_SLOTS];
static struct client clients[MAX_CLIENTS];
static volatile sig_atomic_t quit;

static void on_term(int s) { (void)s; quit = 1; }

static void set_signals(void)
{
    struct sigaction sa = { .sa_handler = on_term };  /* no SA_RESTART, so signals interrupt blocking calls */
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);
}

static void reset_signals(void)
{
    signal(SIGTERM, SIG_DFL);
    signal(SIGINT, SIG_DFL);
    signal(SIGPIPE, SIG_DFL);
}

static void say(int fd, const char *s)
{
    if (write(fd, s, strlen(s)) < 0) perror("write");
}

/* Read one line without buffering, so no copy of a password stays in memory. */
static int read_line(int fd, char *buf, size_t n)
{
    size_t i = 0;
    char c;
    for (;;) {
        ssize_t r = read(fd, &c, 1);
        if (r != 1) return -1;
        if (c == '\n') break;
        if (i + 1 >= n) return -1;
        buf[i++] = c;
    }
    buf[i] = 0;
    return 0;
}

static void stop_child(pid_t pid)
{
    if (pid <= 0) return;
    kill(pid, SIGTERM);
    for (int i = 0; i < 50; i++) {
        if (waitpid(pid, NULL, WNOHANG) != 0) return;
        usleep(100000);
    }
    kill(pid, SIGKILL);
    waitpid(pid, NULL, 0);
}

static void power(const char *verb)
{
    if (fork() == 0) {
        execl("/usr/bin/systemctl", "systemctl", verb, (char *)NULL);
        _exit(127);
    }
}

/* ------------------------------------------------------------------ worker */

static int write_auth(const char *path)
{
    unsigned char cookie[16];
    if (getrandom(cookie, sizeof cookie, 0) != sizeof cookie) return -1;
    Xauth a = { .family = FamilyWild, .address = "", .number = "",
                .name = "MIT-MAGIC-COOKIE-1", .name_length = 18,
                .data = (char *)cookie, .data_length = sizeof cookie };
    unlink(path);
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0) return -1;
    FILE *f = fdopen(fd, "w");
    int ok = f && XauWriteAuth(f, &a);
    if (f) fclose(f);
    return ok ? 0 : -1;
}

/* Activate the VT, clear it and return its file descriptor (-1 on failure).
  * Xorg prints its startup messages there. */
static int show_vt(int vt)
{
    char path[32];
    snprintf(path, sizeof path, "/dev/tty%d", vt);
    int fd = open(path, O_WRONLY | O_NOCTTY | O_CLOEXEC);
    if (fd < 0) return -1;
    say(fd, "\033[H\033[2J\033[3J\033[?25l");
    if (ioctl(fd, VT_ACTIVATE, vt) == 0) ioctl(fd, VT_WAITACTIVE, vt);
    return fd;
}

static int free_display(void)
{
    char lock[64], sock[64];
    for (int n = 0; n < 64; n++) {
        snprintf(lock, sizeof lock, "/tmp/.X%d-lock", n);
        snprintf(sock, sizeof sock, "/tmp/.X11-unix/X%d", n);
        if (access(lock, F_OK) && access(sock, F_OK)) return n;
    }
    return -1;
}

static pid_t console_filter = -1;

/* Forward Xorg output to the console, except the IOPL warning. Kernel lockdown
  * makes iopl() fail, and KMS drivers do not need it. /var/log/Xorg.N.log keeps
  * the full output. Returns the descriptor for Xorg to write to. */
static int filter_console(int tty)
{
    int p[2];
    if (tty < 0 || pipe2(p, O_CLOEXEC)) return tty;
    console_filter = fork();
    if (console_filter < 0) { close(p[0]); close(p[1]); return tty; }
    if (console_filter == 0) {
        reset_signals();
        for (int fd = 3; fd < 1024; fd++)
            if (fd != p[0] && fd != tty) close(fd);
        FILE *in = fdopen(p[0], "r");
        char *line = NULL;
        size_t cap = 0;
        ssize_t len;
        while (in && (len = getline(&line, &cap, in)) > 0)
            if (!strstr(line, "xf86EnableIOPorts: failed to set IOPL") &&
                write(tty, line, len) < 0) { /* keep draining the pipe */ }
        _exit(0);
    }
    close(p[0]);
    close(tty);
    return p[1];
}

/* Stop Xorg and wait for its last messages to reach the console. */
static void stop_xorg(pid_t x)
{
    stop_child(x);
    for (int i = 0; console_filter > 0 && i < 20; i++) {
        if (waitpid(console_filter, NULL, WNOHANG) != 0) console_filter = -1;
        else usleep(50000);
    }
    stop_child(console_filter);
    console_filter = -1;
}

/* Passing the display number makes Xorg log to Xorg.N.log from the start.
  * Xorg reports readiness with SIGUSR1 when it inherits SIGUSR1 as ignored. */
static pid_t start_xorg(int vt, const char *auth, char *display, size_t n)
{
    int num = free_display();
    if (num < 0) return -1;
    snprintf(display, n, ":%d", num);

    sigset_t usr1, old;
    sigemptyset(&usr1);
    sigaddset(&usr1, SIGUSR1);
    sigprocmask(SIG_BLOCK, &usr1, &old);

    int console_out = filter_console(show_vt(vt));
    pid_t pid = fork();
    if (pid == 0) {
        reset_signals();
        signal(SIGUSR1, SIG_IGN);
        sigprocmask(SIG_SETMASK, &old, NULL);
        prctl(PR_SET_PDEATHSIG, SIGTERM);
        if (console_out >= 0) {       /* show startup messages on screen */
            dup2(console_out, 1);
            dup2(console_out, 2);
        }
        char tty[16];
        snprintf(tty, sizeof tty, "vt%d", vt);
        const char *x = access("/usr/libexec/Xorg", X_OK) == 0 ? "/usr/libexec/Xorg" : "/usr/bin/Xorg";
        execl(x, "Xorg", display, tty, "-auth", auth, "-nolisten", "tcp", "-background", "none",
              "-noreset", "-novtswitch", (char *)NULL);
        _exit(127);
    }
    if (console_out >= 0) close(console_out);

    int ready = 0;
    struct timespec tick = { 0, 100 * 1000 * 1000 };
    for (int i = 0; pid > 0 && i < 300 && !quit; i++) {     /* wait up to 30 s */
        if (sigtimedwait(&usr1, NULL, &tick) == SIGUSR1) { ready = 1; break; }
        if (waitpid(pid, NULL, WNOHANG) == pid) { pid = -1; break; }
    }
    sigprocmask(SIG_SETMASK, &old, NULL);
    if (!ready) { stop_xorg(pid); return -1; }
    return pid;
}

/* Copy the server cookie to a file owned by uid. */
static int copy_auth(const char *from, const char *to, uid_t uid, gid_t gid)
{
    char buf[512];
    int in = open(from, O_RDONLY);
    if (in < 0) return -1;
    ssize_t n = read(in, buf, sizeof buf);
    close(in);
    unlink(to);
    int out = open(to, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    if (out < 0) return -1;
    int ok = n > 0 && write(out, buf, n) == n && fchown(out, uid, gid) == 0;
    close(out);
    return ok ? 0 : -1;
}

static void save_last_user(const char *name)
{
    FILE *f = fopen(LAST_USER_FILE, "w");
    if (!f) { perror(LAST_USER_FILE); return; }
    fprintf(f, "%s\n", name);
    fclose(f);
}

static void load_last_user(char *buf, size_t n)
{
    int fd = open(LAST_USER_FILE, O_RDONLY | O_CLOEXEC);
    if (fd < 0 || read_line(fd, buf, n) || !getpwnam(buf)) buf[0] = 0;
    if (fd >= 0) close(fd);
}

/* Remember the session each user chose. */
static void load_user_session(const char *user, char *id, size_t n)
{
    char line[384], u[256], s[64];
    id[0] = 0;
    FILE *f = fopen(SESSIONS_FILE, "re");
    while (f && fgets(line, sizeof line, f))
        if (sscanf(line, "%255s %63s", u, s) == 2 && !strcmp(u, user))
            snprintf(id, n, "%s", s);
    if (f) fclose(f);
}

static void save_user_session(const char *user, const char *id)
{
    char line[384], u[256];
    FILE *out = fopen(SESSIONS_FILE ".tmp", "we");
    if (!out) { perror(SESSIONS_FILE); return; }
    FILE *in = fopen(SESSIONS_FILE, "re");
    while (in && fgets(line, sizeof line, in))
        if (sscanf(line, "%255s", u) == 1 && strcmp(u, user)) fputs(line, out);
    if (in) fclose(in);
    fprintf(out, "%s %s\n", user, id);
    fclose(out);
    if (rename(SESSIONS_FILE ".tmp", SESSIONS_FILE)) perror(SESSIONS_FILE);
}

static pid_t start_greeter(const char *display, const char *auth, int *in, int *out,
                           int remember)
{
    char last[256] = "";
    char last_session[64] = "";
    if (remember) load_last_user(last, sizeof last);
    if (*last) load_user_session(last, last_session, sizeof last_session);
    struct passwd *pw = getpwnam(XFDM_USER);
    if (!pw) { fprintf(stderr, "user %s missing\n", XFDM_USER); return -1; }
    uid_t uid = pw->pw_uid;
    gid_t gid = pw->pw_gid;
    char gauth[128];
    snprintf(gauth, sizeof gauth, "%s/greeter%s.auth", XFDM_RUNDIR, display);
    if (copy_auth(auth, gauth, uid, gid)) return -1;

    int to[2], from[2];
    if (pipe2(to, O_CLOEXEC) || pipe2(from, O_CLOEXEC)) return -1;
    pid_t pid = fork();
    if (pid == 0) {
        reset_signals();
        dup2(to[0], 0);
        dup2(from[1], 1);
        if (initgroups(XFDM_USER, gid) || setgid(gid) || setuid(uid)) _exit(126);
        prctl(PR_SET_PDEATHSIG, SIGTERM);
        clearenv();
        setenv("PATH", "/usr/local/bin:/usr/bin:/bin", 1);
        setenv("HOME", "/var/lib/xfdmanager4", 1);
        setenv("LANG", "C.UTF-8", 1);
        setenv("DISPLAY", display, 1);
        setenv("XAUTHORITY", gauth, 1);
        setenv("NO_AT_BRIDGE", "1", 1);
        setenv("GIO_USE_VFS", "local", 1);
        if (*last) setenv("XFDM_LAST_USER", last, 1);
        if (*last_session) setenv("XFDM_LAST_SESSION", last_session, 1);
        execl(XFDM_UI, "xfdmanager4-ui", "--greeter", (char *)NULL);
        _exit(127);
    }
    close(to[0]);
    close(from[1]);
    *in = to[1];
    *out = from[0];
    return pid;
}

struct creds { const char *user, *password; };

static int conv(int n, const struct pam_message **m, struct pam_response **r, void *data)
{
    struct creds *c = data;
    if (n <= 0 || n > PAM_MAX_NUM_MSG) return PAM_CONV_ERR;
    struct pam_response *a = calloc(n, sizeof *a);
    if (!a) return PAM_BUF_ERR;
    for (int i = 0; i < n; i++) {
        if (m[i]->msg_style == PAM_PROMPT_ECHO_OFF) a[i].resp = strdup(c->password);
        else if (m[i]->msg_style == PAM_PROMPT_ECHO_ON) a[i].resp = strdup(c->user);
    }
    *r = a;
    return PAM_SUCCESS;
}

static void run_session(pam_handle_t *h, struct passwd *pw, const char *display,
                        const char *auth, int vt,
                        const struct session *ses)
{
    char buf[128], vtbuf[16];
    snprintf(buf, sizeof buf, "tty%d", vt);
    pam_set_item(h, PAM_TTY, buf);
    if (!ses->wayland) pam_set_item(h, PAM_XDISPLAY, display);
    snprintf(vtbuf, sizeof vtbuf, "%d", vt);
    const char *name = ses->wayland ? ses->id + strlen(WAYLAND_PREFIX) : ses->id;
    const char *kv[][2] = { {"XDG_SEAT", "seat0"}, {"XDG_VTNR", vtbuf},
        {"XDG_SESSION_TYPE", ses->wayland ? "wayland" : "x11"}, {"XDG_SESSION_CLASS", "user"},
        {"XDG_SESSION_DESKTOP", name}, {"DESKTOP_SESSION", name},
        {"XDG_CURRENT_DESKTOP", ses->desktops}, {"XFDM_SESSION_EXEC", ses->exec} };
    for (size_t i = 0; i < sizeof kv / sizeof *kv; i++) {
        snprintf(buf, sizeof buf, "%s=%s", kv[i][0], kv[i][1]);
        pam_putenv(h, buf);
    }
    if (pam_setcred(h, PAM_ESTABLISH_CRED) != PAM_SUCCESS) return;
    if (pam_open_session(h, 0) != PAM_SUCCESS) {
        pam_setcred(h, PAM_DELETE_CRED);
        return;
    }

    char cookie[512];
    int in = ses->wayland ? -1 : open(auth, O_RDONLY);
    ssize_t len = in >= 0 ? read(in, cookie, sizeof cookie) : -1;
    if (in >= 0) close(in);

    pid_t pid = fork();
    if (pid == 0) {
        reset_signals();
        setsid();
        if (ses->wayland) {
            /* A compositor runs on the VT itself, with that tty as its terminal. */
            snprintf(buf, sizeof buf, "/dev/tty%d", vt);
            int t = open(buf, O_RDWR);
            if (t >= 0) {
                ioctl(t, TIOCSCTTY, 0);
                if (fchown(t, pw->pw_uid, -1)) perror(buf);
                dup2(t, 0);
                dup2(t, 1);
                dup2(t, 2);
                if (t > 2) close(t);
            }
        }
        char **env = pam_getenvlist(h);
        if (initgroups(pw->pw_name, pw->pw_gid) || setgid(pw->pw_gid) || setuid(pw->pw_uid))
            _exit(126);
        clearenv();
        for (char **e = env; e && *e; e++) putenv(*e);
        setenv("HOME", pw->pw_dir, 1);
        setenv("USER", pw->pw_name, 1);
        setenv("LOGNAME", pw->pw_name, 1);
        setenv("SHELL", *pw->pw_shell ? pw->pw_shell : "/bin/sh", 1);
        setenv("PATH", "/usr/local/bin:/usr/bin:/bin", 0);
        if (chdir(pw->pw_dir) && chdir("/")) _exit(126);
        if (!ses->wayland) {
            setenv("DISPLAY", display, 1);
            /* Write the cookie after dropping privileges, so root never writes in $HOME. */
            const char *rt = getenv("XDG_RUNTIME_DIR");
            char xa[4096];
            snprintf(xa, sizeof xa, "%s/%s", rt ? rt : pw->pw_dir,
                     rt ? "xfdmanager4.xauth" : ".Xauthority");
            unlink(xa);
            int out = open(xa, O_WRONLY | O_CREAT | O_EXCL, 0600);
            if (out < 0 || len <= 0 || write(out, cookie, len) != len) _exit(126);
            close(out);
            setenv("XAUTHORITY", xa, 1);
        }
        execl("/bin/sh", "sh", XFDM_XSESSION, (char *)NULL);
        _exit(127);
    }
    int status;
    while (pid > 0 && waitpid(pid, &status, 0) < 0 && errno == EINTR) {
        if (quit) { kill(-pid, SIGTERM); break; }
    }
    if (pid > 0) {
        if (quit) {                   /* shutting down: allow 3 s, then force it */
            int i = 0;
            while (i < 30 && waitpid(pid, NULL, WNOHANG) == 0) { usleep(100000); i++; }
            if (i == 30) { kill(-pid, SIGKILL); waitpid(pid, NULL, 0); }
        }
        kill(-pid, SIGHUP);
    }
    if (ses->wayland) {               /* take the VT back from the user */
        snprintf(buf, sizeof buf, "/dev/tty%d", vt);
        if (chown(buf, 0, -1)) perror(buf);
    }
    pam_close_session(h, 0);
    pam_setcred(h, PAM_DELETE_CRED);
}

static int worker(int vt, int ctl, int remember)
{
    char auth[128], display[24];
    snprintf(auth, sizeof auth, "%s/vt%d.auth", XFDM_RUNDIR, vt);
    set_signals();
    if (write_auth(auth)) return 1;
    pid_t x = start_xorg(vt, auth, display, sizeof display);
    if (x < 0) return 1;

    pid_t greeter = -1;
    int gin = -1, gout = -1, crashes = 0, rc = 1;
    pam_handle_t *h = NULL;
    static char cmd[16], user[256], password[512], reply[32], chosen[64];
    struct creds creds = { user, password };
    struct pam_conv pc = { conv, &creds };

    while (!quit) {
        if (greeter < 0) {
            greeter = start_greeter(display, auth, &gin, &gout, remember);
            if (greeter < 0) break;
        }
        if (read_line(gout, cmd, sizeof cmd)) {          /* the greeter died */
            stop_child(greeter);
            greeter = -1;
            close(gin); close(gout);
            if (++crashes >= 3) break;
            continue;
        }
        if (!strcmp(cmd, "REBOOT"))   { say(ctl, "REBOOT\n"); continue; }
        if (!strcmp(cmd, "POWEROFF")) { say(ctl, "POWEROFF\n"); continue; }
        if (!strcmp(cmd, "BACK")) {
            say(ctl, "BACK\n");
            if (read_line(ctl, reply, sizeof reply)) break;
            if (!strcmp(reply, "SWITCHED")) { rc = 0; break; }
            continue;
        }
        if (strcmp(cmd, "LOGIN")) continue;
        if (read_line(gout, user, sizeof user) || read_line(gout, password, sizeof password) ||
            read_line(gout, chosen, sizeof chosen))
            break;

        int r = pam_start("xfdmanager4", user, &pc, &h);
        if (r == PAM_SUCCESS) r = pam_set_item(h, PAM_TTY, "xfdmanager4");
        if (r == PAM_SUCCESS) r = pam_authenticate(h, PAM_DISALLOW_NULL_AUTHTOK);
        if (r == PAM_SUCCESS) r = pam_acct_mgmt(h, PAM_DISALLOW_NULL_AUTHTOK);
        xfdm_wipe(password, sizeof password);
        const void *real = NULL;
        struct passwd *pw = NULL;
        if (r == PAM_SUCCESS && pam_get_item(h, PAM_USER, &real) == PAM_SUCCESS && real)
            pw = getpwnam(real);
        if (!pw || pw->pw_uid == 0) {
            say(gin, r == PAM_NEW_AUTHTOK_REQD
                ? "FAIL Password expired, change it from a TTY\n"
                : "FAIL Incorrect ID or password.\n");
            if (h) pam_end(h, r);
            h = NULL;
            continue;
        }
        char msg[64];
        snprintf(msg, sizeof msg, "USER %u\n", (unsigned)pw->pw_uid);
        say(ctl, msg);
        if (read_line(ctl, reply, sizeof reply)) break;
        if (!strcmp(reply, "SWITCHED")) { rc = 0; break; }  /* the user already has a session */

        stop_child(greeter);
        greeter = -1;
        close(gin); close(gout);
        save_last_user(pw->pw_name);
        /* The greeter sends a session name. Root reads the command from disk. */
        struct session ses = { .id = "xfce", .exec = "startxfce4", .desktops = "XFCE" };
        char wanted[64];
        snprintf(wanted, sizeof wanted, "%s", chosen);
        if (!*wanted) load_user_session(pw->pw_name, wanted, sizeof wanted);
        struct session found;
        if (session_pick(wanted, &found) == 0) ses = found;
        save_user_session(pw->pw_name, ses.id);
        stop_xorg(x);
        x = -1;
        if (ses.wayland) {            /* no X server, just a clean active VT */
            int t = show_vt(vt);
            if (t >= 0) close(t);
        } else if ((x = start_xorg(vt, auth, display, sizeof display)) < 0) {
            break;
        }
        run_session(h, pw, display, auth, vt, &ses);
        rc = 0;
        break;
    }
    if (h) pam_end(h, PAM_SUCCESS);
    stop_child(greeter);
    stop_xorg(x);
    unlink(auth);
    return rc;
}

/* ------------------------------------------------------------------ daemon */

static int console = -1;

static void activate(int vt)
{
    if (ioctl(console, VT_ACTIVATE, vt) || ioctl(console, VT_WAITACTIVE, vt))
        perror("VT switch");
}

static int free_vt(void)
{
    struct vt_stat st = { 0 };
    ioctl(console, VT_GETSTATE, &st);
    for (int vt = FIRST_VT; vt < 16; vt++) {
        int used = st.v_state & (1 << vt);
        for (int i = 0; i < MAX_SLOTS; i++)
            if (slots[i].pid && slots[i].vt == vt) used = 1;
        if (!used) return vt;
    }
    return -1;
}

static int new_slot(int remember)
{
    for (int i = 0; i < MAX_SLOTS; i++) {
        if (slots[i].pid) continue;
        int vt = free_vt(), sv[2];
        if (vt < 0 || socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv)) return -1;
        pid_t pid = fork();
        if (pid < 0) { close(sv[0]); close(sv[1]); return -1; }
        if (pid == 0) {
            close(sv[0]);
            close(console);
            for (int c = 0; c < MAX_CLIENTS; c++) if (clients[c].fd >= 0) close(clients[c].fd);
            for (int s = 0; s < MAX_SLOTS; s++) if (slots[s].pid) close(slots[s].fd);
            _exit(worker(vt, sv[1], remember));
        }
        close(sv[1]);
        slots[i] = (struct slot){ .pid = pid, .vt = vt, .fd = sv[0], .started = time(NULL) };
        return i;
    }
    return -1;
}

static int find_session(uid_t uid)
{
    for (int i = 0; i < MAX_SLOTS; i++)
        if (slots[i].pid && slots[i].logged_in && slots[i].uid == uid) return i;
    return -1;
}

/* remember: show the last user after boot or logout, not on user switch */
static void show_greeter(int remember)
{
    for (int i = 0; i < MAX_SLOTS; i++)
        if (slots[i].pid && !slots[i].logged_in) { activate(slots[i].vt); return; }
    new_slot(remember);   /* Xorg switches to its VT on start */
}

static void slot_message(int i)
{
    char line[64];
    struct slot *s = &slots[i];
    if (read_line(s->fd, line, sizeof line)) return;
    if (!strncmp(line, "USER ", 5)) {
        uid_t uid = strtoul(line + 5, NULL, 10);
        int old = find_session(uid);
        if (old >= 0) {
            activate(slots[old].vt);
            /* PAM accepted the password, so unlock that session */
            for (int c = 0; c < MAX_CLIENTS; c++)
                if (clients[c].fd >= 0 && clients[c].locked && clients[c].uid == uid)
                    say(clients[c].fd, "UNLOCK\n");
            say(s->fd, "SWITCHED\n");
        } else {
            s->uid = uid;
            s->logged_in = 1;
            say(s->fd, "NEW\n");
        }
    } else if (!strcmp(line, "BACK")) {
        /* go back only to a locked session */
        for (int c = 0; c < MAX_CLIENTS; c++) {
            if (clients[c].fd < 0 || !clients[c].locked) continue;
            int old = find_session(clients[c].uid);
            if (old >= 0) { activate(slots[old].vt); say(s->fd, "SWITCHED\n"); return; }
        }
        say(s->fd, "NONE\n");
    } else if (!strcmp(line, "REBOOT")) power("reboot");
    else if (!strcmp(line, "POWEROFF")) power("poweroff");
}

static void client_message(int c)
{
    char line[32];
    struct client *k = &clients[c];
    if (read_line(k->fd, line, sizeof line)) {
        close(k->fd);
        k->fd = -1;
        return;
    }
    if (k->uid != 0 && find_session(k->uid) < 0) return;  /* ignore users without a session */
    if (!strcmp(line, "LOCKED")) k->locked = 1;
    else if (!strcmp(line, "SWITCH")) show_greeter(0);
    else if (!strcmp(line, "REBOOT")) power("reboot");
    else if (!strcmp(line, "POWEROFF")) power("poweroff");
}

static void accept_client(int srv)
{
    int fd = accept4(srv, NULL, NULL, SOCK_CLOEXEC);
    if (fd < 0) return;
    struct ucred u;
    socklen_t n = sizeof u;
    struct timeval tv = { 1, 0 };   /* stop a silent client from stalling the daemon */
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &u, &n) == 0)
        for (int c = 0; c < MAX_CLIENTS; c++)
            if (clients[c].fd < 0) { clients[c] = (struct client){ fd, u.uid, 0 }; return; }
    close(fd);
}

int main(void)
{
    if (getuid() != 0) { fprintf(stderr, "xfdmanager4 must run as root\n"); return 1; }
    set_signals();
    umask(022);
    mkdir(XFDM_RUNDIR, 0755);
    console = open("/dev/tty0", O_RDWR | O_NOCTTY | O_CLOEXEC);
    if (console < 0) { perror("/dev/tty0"); return 1; }

    int srv = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    strncpy(a.sun_path, XFDM_SOCKET, sizeof a.sun_path - 1);
    unlink(XFDM_SOCKET);
    if (bind(srv, (struct sockaddr *)&a, sizeof a) || chmod(XFDM_SOCKET, 0666) || listen(srv, 8)) {
        perror("socket");
        return 1;
    }
    for (int c = 0; c < MAX_CLIENTS; c++) clients[c].fd = -1;

    int failures = 0;
    new_slot(1);
    while (!quit) {
        struct pollfd p[1 + MAX_SLOTS + MAX_CLIENTS];
        p[0] = (struct pollfd){ srv, POLLIN, 0 };
        for (int i = 0; i < MAX_SLOTS; i++)
            p[1 + i] = (struct pollfd){ slots[i].pid ? slots[i].fd : -1, POLLIN, 0 };
        for (int c = 0; c < MAX_CLIENTS; c++)
            p[1 + MAX_SLOTS + c] = (struct pollfd){ clients[c].fd, POLLIN, 0 };
        if (poll(p, 1 + MAX_SLOTS + MAX_CLIENTS, 500) > 0) {
            for (int i = 0; i < MAX_SLOTS; i++)
                if (p[1 + i].revents & POLLIN) slot_message(i);
            for (int c = 0; c < MAX_CLIENTS; c++)
                if (p[1 + MAX_SLOTS + c].revents) client_message(c);
            if (p[0].revents) accept_client(srv);
        }
        int status;
        pid_t dead;
        while ((dead = waitpid(-1, &status, WNOHANG)) > 0) {
            for (int i = 0; i < MAX_SLOTS; i++) {
                if (slots[i].pid != dead) continue;
                int bad = !(WIFEXITED(status) && WEXITSTATUS(status) == 0);
                int quick = time(NULL) - slots[i].started < 30;
                int was_greeter = !slots[i].logged_in;
                close(slots[i].fd);
                slots[i].pid = 0;
                failures = bad && quick ? failures + 1 : 0;
                /* Show a fresh login after logout or a greeter failure. Never switch into
                 * another user's session. */
                if (failures >= 3) {
                    fprintf(stderr, "Xorg/greeter keeps failing, giving up\n");
                    quit = 1;
                } else if (!quit && (!was_greeter || bad)) {
                    show_greeter(1);
                }
            }
        }
    }
    for (int i = 0; i < MAX_SLOTS; i++)
        if (slots[i].pid) kill(slots[i].pid, SIGTERM);
    for (int t = 0; t < 80; ) {       /* wait at most 8 s for the workers */
        pid_t r = waitpid(-1, NULL, WNOHANG);
        if (r < 0 && errno != EINTR) break;
        if (r == 0) { usleep(100000); t++; }
    }
    for (int i = 0; i < MAX_SLOTS; i++)
        if (slots[i].pid && waitpid(slots[i].pid, NULL, WNOHANG) == 0) kill(slots[i].pid, SIGKILL);
    unlink(XFDM_SOCKET);
    /* Do not wait for the switch. During shutdown it may never complete. */
    if (ioctl(console, VT_ACTIVATE, 1)) perror("VT switch");
    return failures >= 3;
}
