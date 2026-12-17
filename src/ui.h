#ifndef UI_H
#define UI_H

#include "sessions.h"
#include <stddef.h>

typedef struct {
    char username[64];
    char password[128];
    int session_index;
} UiResult;

typedef enum {
    UI_ACTION_NONE = 0,
    UI_ACTION_LOGIN,
    UI_ACTION_QUIT
} UiAction;

/* Initialize ncurses. Returns 0 on success, -1 on failure. */
int ui_init(void);

/* Restore terminal state. Safe to call multiple times. */
void ui_shutdown(void);

/* Run the login UI loop. Populates result on UI_ACTION_LOGIN.
 * Returns the action selected by the user. */
UiAction ui_run(const SessionList *sessions, UiResult *result,
                const char *initial_username, const char *status_msg);

#endif
