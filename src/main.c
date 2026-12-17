/*
 * Application control flow:
 *
 * 1. Discover XDG desktop sessions and load the saved username.
 * 2. Show the ncurses UI and wait for the user to submit credentials.
 * 3. Authenticate through PAM. No password checking happens here.
 * 4. On success, open the PAM session, leave ncurses mode and fork.
 * 5. The child drops root privileges and execs the selected desktop session.
 * 6. The parent waits for that session, then closes the PAM session and
 *    restores the login UI.
 *
 * This file intentionally contains the only privileged process-management
 * code. The UI, session discovery and config modules never need root.
 */

#include "auth.h"
#include "config.h"
#include "sessions.h"
#include "ui.h"

#include <errno.h>
#include <grp.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

static void wipe_memory(void *p, size_t len) {
    volatile unsigned char *vp = (volatile unsigned char *)p;
    while (len > 0) {
        *vp = 0;
        vp++;
        len--;
    }
}

static void set_status(char *status, size_t size, const char *msg) {
    if (status == NULL || size == 0) {
        return;
    }
    if (msg == NULL) {
        status[0] = '\0';
        return;
    }
    snprintf(status, size, "%s", msg);
}

static int drop_privileges(const struct passwd *pw) {
    if (pw == NULL) {
        return -1;
    }
    /*
     * Order matters: supplementary groups are reset before gid/uid. Once uid
     * is changed, these calls are no longer permitted when starting as root.
     */
    if (initgroups(pw->pw_name, pw->pw_gid) != 0) {
        return -1;
    }
    if (setgid(pw->pw_gid) != 0) {
        return -1;
    }
    if (setuid(pw->pw_uid) != 0) {
        return -1;
    }
    /* Verify we cannot regain privileges. */
    if (setuid(0) == 0) {
        return -1;
    }
    return 0;
}

static void build_env(const struct passwd *pw, const Session *session) {
    /* Minimal environment for the user session. */
    if (pw == NULL) {
        return;
    }
    (void)setenv("HOME", pw->pw_dir ? pw->pw_dir : "/", 1);
    (void)setenv("USER", pw->pw_name, 1);
    (void)setenv("LOGNAME", pw->pw_name, 1);
    (void)setenv("SHELL", (pw->pw_shell && pw->pw_shell[0]) ? pw->pw_shell : "/bin/sh", 1);
    (void)setenv("XDG_SESSION_DESKTOP", (session != NULL && session->name[0]) ? session->name : "", 1);
    /* Preserve PATH from the inherited environment (possibly updated by PAM)
     * and fall back to a sane default when it is unset. */
    if (getenv("PATH") == NULL) {
        (void)setenv("PATH", "/usr/local/bin:/usr/bin:/bin", 1);
    }

    /* When testing from an existing graphical session, inherit its display
     * connection so an X11/Wayland client can connect. A real display manager
     * would start its own display or allocate a VT instead. */
    if (getenv("DISPLAY") != NULL && getenv("DISPLAY")[0] != '\0') {
        (void)setenv("DISPLAY", getenv("DISPLAY"), 1);
    }
    if (getenv("XAUTHORITY") != NULL && getenv("XAUTHORITY")[0] != '\0') {
        (void)setenv("XAUTHORITY", getenv("XAUTHORITY"), 1);
    }
    if (getenv("WAYLAND_DISPLAY") != NULL && getenv("WAYLAND_DISPLAY")[0] != '\0') {
        (void)setenv("WAYLAND_DISPLAY", getenv("WAYLAND_DISPLAY"), 1);
    }

    if (session != NULL) {
        if (session->type == SESSION_WAYLAND) {
            (void)setenv("XDG_SESSION_TYPE", "wayland", 1);
        }
        else {
            (void)setenv("XDG_SESSION_TYPE", "x11", 1);
        }
    }
}

static int check_display_env(const Session *session, char *status, size_t status_size) {
    if (session == NULL) {
        return -1;
    }
    if (session->type == SESSION_WAYLAND && getenv("WAYLAND_DISPLAY") == NULL) {
        set_status(status, status_size,
                   "No Wayland display available; test from a VT or nested compositor");
        return -1;
    }
    if (session->type == SESSION_X11 && getenv("DISPLAY") == NULL) {
        set_status(status, status_size,
                   "No X11 display available; start an X server or test from a VT");
        return -1;
    }
    return 0;
}

#define MAX_EXEC_ARGS 64

/*
 * Split a desktop entry Exec line into argv without invoking a shell.
 * Field codes (%f, %F, etc.) are removed because a display manager does not
 * pass file arguments to desktop sessions. Double quotes are handled.
 * Returns the number of arguments, or -1 on error.
 */
static int split_exec(const char *exec_line, char *argv[], int max_args) {
    char buf[512];
    char *p = buf;
    int argc = 0;

    if (exec_line == NULL || exec_line[0] == '\0') {
        return -1;
    }
    snprintf(buf, sizeof(buf), "%s", exec_line);

    while (*p != '\0' && argc < max_args - 1) {
        char *arg_start;
        char *arg_end;
        int quoted = 0;

        while (*p == ' ' || *p == '\t') {
            p++;
        }
        if (*p == '\0') {
            break;
        }
        if (*p == '"') {
            quoted = 1;
            p++;
        }
        arg_start = p;
        if (quoted) {
            char *q = p;
            while (*q != '\0' && *q != '"') {
                q++;
            }
            arg_end = q;
            if (*q == '"') {
                *q = '\0';
                p = q + 1;
            }
            else {
                p = q;
            }
        }
        else {
            while (*p != '\0' && *p != ' ' && *p != '\t') {
                p++;
            }
            arg_end = p;
        }

        /* Skip XDG field codes like %f/%F/%u/%U/%d/%D/%n/%N/%i/%c/%k. */
        if (arg_end > arg_start && *arg_start == '%' && arg_end - arg_start == 2) {
            char code = arg_start[1];
            if (strchr("fFuUdDnNickvm", code) != NULL) {
                continue;
            }
        }

        argv[argc++] = arg_start;
    }

    if (argc == 0) {
        return -1;
    }
    argv[argc] = NULL;
    return argc;
}

/*
 * Launch the selected session as the authenticated user.
 * Returns 0 if the session process was launched and reaped, -1 on error.
 * This is a minimal implementation: it forks, drops privileges, and execs
 * the command from the desktop entry without using a shell. A full display
 * manager would also handle VT allocation and logind session registration.
 */
static int launch_session(const Session *session, const char *username,
                          char *status, size_t status_size) {
    struct passwd *pw;
    pid_t pid;
    int wstatus;
    char *exec_args[MAX_EXEC_ARGS];
    int exec_argc;

    if (session == NULL || username == NULL) {
        set_status(status, status_size, "No session selected");
        return -1;
    }

    exec_argc = split_exec(session->exec, exec_args, MAX_EXEC_ARGS);
    if (exec_argc < 0) {
        set_status(status, status_size, "Session command is invalid");
        return -1;
    }

    if (check_display_env(session, status, status_size) != 0) {
        return -1;
    }

    pw = getpwnam(username);
    if (pw == NULL) {
        set_status(status, status_size, "User account not found");
        return -1;
    }

    /*
     * Fork before dropping privileges. The parent remains privileged only to
     * manage the PAM session and wait for the child; the desktop session runs
     * as the authenticated user, never as root.
     */
    pid = fork();
    if (pid < 0) {
        set_status(status, status_size, "Failed to fork session process");
        return -1;
    }

    if (pid == 0) {
        /* Child: create a new session and drop privileges. */
        (void)setsid();

        if (chdir(pw->pw_dir ? pw->pw_dir : "/") != 0) {
            /* Non-fatal; continue with / as fallback. */
            (void)chdir("/");
        }

        build_env(pw, session);

        if (drop_privileges(pw) != 0) {
            _exit(127);
        }

        /* Exec directly; no shell involved. */
        execvp(exec_args[0], exec_args);
        _exit(127);
    }

    /* Parent: wait for the session to exit. */
    while (waitpid(pid, &wstatus, 0) < 0) {
        if (errno != EINTR) {
            set_status(status, status_size, "Failed while waiting for session");
            return -1;
        }
    }

    if (WIFEXITED(wstatus) && WEXITSTATUS(wstatus) == 0) {
        set_status(status, status_size, "Session ended");
        return 0;
    }

    if (WIFEXITED(wstatus)) {
        char msg[128];
        snprintf(msg, sizeof(msg), "Session exited with code %d", WEXITSTATUS(wstatus));
        set_status(status, status_size, msg);
    }
    else if (WIFSIGNALED(wstatus)) {
        char msg[128];
        snprintf(msg, sizeof(msg), "Session terminated by signal %d", WTERMSIG(wstatus));
        set_status(status, status_size, msg);
    }
    else {
        set_status(status, status_size, "Session ended");
    }
    return 0;
}

int main(void) {
    SessionList sessions;
    char saved_username[64];
    char status[256];
    UiResult result;
    UiAction action;

    set_status(status, sizeof(status), "");

    if (sessions_discover(&sessions) != 0) {
        /* Non-fatal: we can still show the UI with no sessions. */
        sessions.items = NULL;
        sessions.count = 0;
        sessions.capacity = 0;
        set_status(status, sizeof(status), "Could not read session list");
    }

    if (config_load_username(saved_username, sizeof(saved_username)) != 0) {
        saved_username[0] = '\0';
    }

    if (ui_init() != 0) {
        fprintf(stderr, "tuilogin: failed to initialize terminal UI\n");
        sessions_free(&sessions);
        return 1;
    }

    for (;;) {
        /* A failed login keeps the same status message visible until the next
         * successful attempt; ui_run() clears it when the user starts typing. */
        action = ui_run(&sessions, &result, saved_username, status[0] ? status : NULL);
        if (action == UI_ACTION_QUIT) {
            break;
        }

        if (action == UI_ACTION_LOGIN) {
            AuthSession *auth = NULL;
            char err[128] = {0};
            const Session *chosen = NULL;

            if (sessions.count > 0 && result.session_index >= 0 &&
                (size_t)result.session_index < sessions.count) {
                chosen = &sessions.items[result.session_index];
            }

            if (chosen == NULL) {
                set_status(status, sizeof(status), "No desktop session available");
                wipe_memory(result.password, sizeof(result.password));
                continue;
            }

            /*
             * "tuilogin" is the PAM service name. The system must provide an
             * /etc/pam.d/tuilogin stack (see tuilogin.pam); without it PAM
             * refuses to start even if the username/password are correct.
             */
            if (auth_begin("tuilogin", result.username, result.password, &auth, err, sizeof(err)) != 0) {
                if (err[0] != '\0') {
                    set_status(status, sizeof(status), err);
                }
                else {
                    set_status(status, sizeof(status), "Authentication failed");
                }
                wipe_memory(result.password, sizeof(result.password));
                continue;
            }

            /* Save username only after successful authentication. */
            (void)config_save_username(result.username);
            snprintf(saved_username, sizeof(saved_username), "%s", result.username);

            /* Password no longer needed. */
            wipe_memory(result.password, sizeof(result.password));

            if (auth_open_session(auth, err, sizeof(err)) != 0) {
                if (err[0] != '\0') {
                    set_status(status, sizeof(status), err);
                }
                else {
                    set_status(status, sizeof(status), "Failed to open session");
                }
                auth_end(auth);
                continue;
            }

            /* Pick up environment variables exported by PAM modules such as
             * pam_systemd (XDG_RUNTIME_DIR, XDG_SESSION_ID, etc.). */
            auth_apply_env(auth);

            /* Leave ncurses mode while the session runs. */
            ui_shutdown();

            (void)launch_session(chosen, result.username, status, sizeof(status));

            /* Close PAM session and restore UI. */
            auth_end(auth);

            if (ui_init() != 0) {
                fprintf(stderr, "tuilogin: failed to restore terminal UI\n");
                sessions_free(&sessions);
                return 1;
            }
            /* Refresh session list in case sessions changed. */
            sessions_free(&sessions);
            if (sessions_discover(&sessions) != 0) {
                sessions.items = NULL;
                sessions.count = 0;
                sessions.capacity = 0;
            }
        }
    }

    ui_shutdown();
    sessions_free(&sessions);
    return 0;
}
