/*
 * XDG desktop-session discovery. A "session" here is a .desktop file in
 * /usr/share/wayland-sessions or /usr/share/xsessions. We read only Name= and
 * Exec= from the [Desktop Entry] group; the system owns these files, so no
 * desktop environment is hardcoded in this program.
 */

#include "sessions.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static void trim(char *s) {
    char *start = s;
    char *end;
    while (*start == ' ' || *start == '\t' || *start == '\r' || *start == '\n') {
        start++;
    }
    if (start != s) {
        memmove(s, start, strlen(start) + 1);
    }
    end = s + strlen(s);
    while (end > s && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r' || end[-1] == '\n')) {
        end--;
    }
    *end = '\0';
}

static int session_list_push(SessionList *list, const Session *s) {
    if (list->count == list->capacity) {
        size_t new_cap = (list->capacity == 0) ? 8 : list->capacity * 2;
        Session *new_items = (Session *)realloc(list->items, new_cap * sizeof(Session));
        if (new_items == NULL) {
            return -1;
        }
        list->items = new_items;
        list->capacity = new_cap;
    }
    list->items[list->count] = *s;
    list->count++;
    return 0;
}

static void copy_str(char *dst, size_t dst_size, const char *src) {
    if (dst_size == 0) {
        return;
    }
    snprintf(dst, dst_size, "%s", src);
}

static int parse_desktop_file(const char *path, SessionType type, Session *out) {
    FILE *f = fopen(path, "r");
    /* Minimal parser: skip comments/other groups, collect the friendly Name
     * and the Exec command, and reject entries marked Hidden or NoDisplay. */
    char line[512];
    int in_desktop_entry = 0;
    int have_name = 0;
    int have_exec = 0;
    char name[128] = {0};
    char exec[256] = {0};

    if (f == NULL) {
        return -1;
    }

    while (fgets(line, sizeof(line), f) != NULL) {
        char *eq;
        trim(line);
        if (line[0] == '\0' || line[0] == '#') {
            continue;
        }
        if (line[0] == '[') {
            in_desktop_entry = (strcmp(line, "[Desktop Entry]") == 0);
            continue;
        }
        if (!in_desktop_entry) {
            continue;
        }
        eq = strchr(line, '=');
        if (eq == NULL) {
            continue;
        }
        *eq = '\0';
        {
            char *key = line;
            char *value = eq + 1;
            trim(key);
            trim(value);

            if (strcmp(key, "Name") == 0 && !have_name) {
                copy_str(name, sizeof(name), value);
                have_name = (name[0] != '\0');
            }
            else if (strcmp(key, "Exec") == 0) {
                copy_str(exec, sizeof(exec), value);
                have_exec = (exec[0] != '\0');
            }
            /* Hidden/NoDisplay entries are skipped. */
            else if ((strcmp(key, "Hidden") == 0 || strcmp(key, "NoDisplay") == 0) &&
                     (strcmp(value, "true") == 0 || strcmp(value, "1") == 0)) {
                fclose(f);
                return -1;
            }
        }
    }
    fclose(f);

    if (!have_name || !have_exec) {
        return -1;
    }

    memset(out, 0, sizeof(*out));
    copy_str(out->name, sizeof(out->name), name);
    copy_str(out->exec, sizeof(out->exec), exec);
    out->type = type;
    if (type == SESSION_WAYLAND) {
        copy_str(out->type_name, sizeof(out->type_name), "Wayland");
    }
    else {
        copy_str(out->type_name, sizeof(out->type_name), "X11");
    }
    return 0;
}

static int has_suffix(const char *s, const char *suffix) {
    size_t slen = strlen(s);
    size_t tlen = strlen(suffix);
    if (tlen > slen) {
        return 0;
    }
    return strcmp(s + (slen - tlen), suffix) == 0;
}

static int scan_dir(SessionList *list, const char *dir_path, SessionType type) {
    DIR *dir = opendir(dir_path);
    struct dirent *ent;

    if (dir == NULL) {
        /* Missing session directories are not fatal. */
        if (errno == ENOENT || errno == ENOTDIR) {
            return 0;
        }
        return 0;
    }

    while ((ent = readdir(dir)) != NULL) {
        char path[512];
        Session s;
        struct stat st;
        int n;

        if (ent->d_name[0] == '.') {
            continue;
        }
        if (!has_suffix(ent->d_name, ".desktop")) {
            continue;
        }
        n = snprintf(path, sizeof(path), "%s/%s", dir_path, ent->d_name);
        if (n < 0 || (size_t)n >= sizeof(path)) {
            continue;
        }
        if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
            continue;
        }
        if (parse_desktop_file(path, type, &s) == 0) {
            if (session_list_push(list, &s) != 0) {
                closedir(dir);
                return -1;
            }
        }
    }

    closedir(dir);
    return 0;
}

int sessions_discover(SessionList *list) {
    if (list == NULL) {
        errno = EINVAL;
        return -1;
    }
    list->items = NULL;
    list->count = 0;
    list->capacity = 0;

    /* Scan Wayland sessions first, then X11, preserving directory order from
     * readdir(). The order is what the user cycles through with arrow keys. */
    if (scan_dir(list, "/usr/share/wayland-sessions", SESSION_WAYLAND) != 0) {
        sessions_free(list);
        return -1;
    }
    if (scan_dir(list, "/usr/share/xsessions", SESSION_X11) != 0) {
        sessions_free(list);
        return -1;
    }

    return 0;
}

void sessions_free(SessionList *list) {
    if (list == NULL) {
        return;
    }
    free(list->items);
    list->items = NULL;
    list->count = 0;
    list->capacity = 0;
}
