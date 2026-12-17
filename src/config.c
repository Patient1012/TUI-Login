/*
 * Username persistence. Only the last successfully authenticated username is
 * saved, under $XDG_STATE_HOME/tuilogin, $HOME/.local/state/tuilogin, or
 * /var/lib/tuilogin as a fallback. The file is created with mode 0600 and
 * contains no authentication data. Missing or malformed files are treated as
 * "no saved username".
 */

#include "config.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int ensure_dir(const char *path, mode_t mode) {
    struct stat st;

    if (stat(path, &st) == 0) {
        if (S_ISDIR(st.st_mode)) {
            return 0;
        }
        errno = ENOTDIR;
        return -1;
    }
    if (errno != ENOENT) {
        return -1;
    }
    if (mkdir(path, mode) != 0) {
        if (errno == EEXIST) {
            return 0;
        }
        return -1;
    }
    return 0;
}

static int build_path(char *out, size_t out_size, const char *dir, const char *leaf) {
    int n = snprintf(out, out_size, "%s/%s", dir, leaf);
    if (n < 0 || (size_t)n >= out_size) {
        errno = ENAMETOOLONG;
        return -1;
    }
    return 0;
}

static const char *get_state_dir(void) {
    const char *xdg = getenv("XDG_STATE_HOME");
    if (xdg != NULL && xdg[0] != '\0') {
        return xdg;
    }
    return NULL;
}

static int get_config_dir(char *out, size_t out_size) {
    const char *state = get_state_dir();
    const char *home = getenv("HOME");
    int n;

    if (state != NULL) {
        n = snprintf(out, out_size, "%s/tuilogin", state);
    }
    else if (home != NULL && home[0] != '\0') {
        n = snprintf(out, out_size, "%s/.local/state/tuilogin", home);
    }
    else {
        n = snprintf(out, out_size, "/var/lib/tuilogin");
    }

    if (n < 0 || (size_t)n >= out_size) {
        errno = ENAMETOOLONG;
        return -1;
    }
    return 0;
}

static int get_username_path(char *out, size_t out_size) {
    char dir[PATH_MAX];
    if (get_config_dir(dir, sizeof(dir)) != 0) {
        return -1;
    }
    return build_path(out, out_size, dir, "lastuser");
}

static void trim_newline(char *s) {
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == '\n' || s[len - 1] == '\r')) {
        s[len - 1] = '\0';
        len--;
    }
}

int config_load_username(char *buf, size_t buf_size) {
    char path[PATH_MAX];
    FILE *f;

    if (buf == NULL || buf_size == 0) {
        errno = EINVAL;
        return -1;
    }
    buf[0] = '\0';

    if (get_username_path(path, sizeof(path)) != 0) {
        return -1;
    }

    f = fopen(path, "r");
    if (f == NULL) {
        if (errno == ENOENT) {
            /* No saved username yet; not an error. */
            return 0;
        }
        return -1;
    }

    if (fgets(buf, (int)buf_size, f) == NULL) {
        /* Empty or unreadable file: treat as no username. */
        fclose(f);
        buf[0] = '\0';
        return 0;
    }
    fclose(f);
    trim_newline(buf);
    return 0;
}

int config_save_username(const char *username) {
    /* Write to a temporary file and rename it into place so a crash cannot
     * leave a half-written username file. */
    char dir[PATH_MAX];
    char path[PATH_MAX];
    char tmp[PATH_MAX];
    FILE *f;
    int fd;
    mode_t old_umask;

    if (username == NULL || username[0] == '\0') {
        /* Nothing to save; avoid persisting empty usernames. */
        return 0;
    }

    if (get_config_dir(dir, sizeof(dir)) != 0) {
        return -1;
    }

    /* Create parent directories as needed. For ~/.local/state/tuilogin we
     * may need to create the intermediate .local/state path. */
    if (get_state_dir() == NULL) {
        const char *home = getenv("HOME");
        if (home != NULL && home[0] != '\0') {
            char p1[PATH_MAX];
            char p2[PATH_MAX];
            if (snprintf(p1, sizeof(p1), "%s/.local", home) > 0) {
                (void)ensure_dir(p1, 0700);
            }
            if (snprintf(p2, sizeof(p2), "%s/.local/state", home) > 0) {
                (void)ensure_dir(p2, 0700);
            }
        }
    }

    if (ensure_dir(dir, 0700) != 0) {
        return -1;
    }

    if (build_path(path, sizeof(path), dir, "lastuser") != 0) {
        return -1;
    }
    if (snprintf(tmp, sizeof(tmp), "%s.tmp", path) >= (int)sizeof(tmp)) {
        errno = ENAMETOOLONG;
        return -1;
    }

    old_umask = umask(077);
    f = fopen(tmp, "w");
    if (f == NULL) {
        umask(old_umask);
        return -1;
    }
    fd = fileno(f);
    if (fd >= 0) {
        (void)fchmod(fd, 0600);
    }

    if (fprintf(f, "%s\n", username) < 0) {
        fclose(f);
        (void)unlink(tmp);
        umask(old_umask);
        return -1;
    }
    if (fclose(f) != 0) {
        (void)unlink(tmp);
        umask(old_umask);
        return -1;
    }
    umask(old_umask);

    if (rename(tmp, path) != 0) {
        (void)unlink(tmp);
        return -1;
    }
    return 0;
}
