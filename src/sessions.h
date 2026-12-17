#ifndef SESSIONS_H
#define SESSIONS_H

#include <stddef.h>

typedef enum {
    SESSION_X11 = 0,
    SESSION_WAYLAND = 1
} SessionType;

typedef struct {
    char name[128];   /* Friendly name from desktop entry */
    char exec[256];   /* Exec command */
    char type_name[16]; /* "X11" or "Wayland" for display */
    SessionType type;
} Session;

typedef struct {
    Session *items;
    size_t count;
    size_t capacity;
} SessionList;

/* Discover available desktop sessions from XDG session directories.
 * Returns 0 on success (count may be 0 if none found), -1 on allocation error. */
int sessions_discover(SessionList *list);

void sessions_free(SessionList *list);

#endif
