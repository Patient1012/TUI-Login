#ifndef AUTH_H
#define AUTH_H

#include <stddef.h>

typedef struct AuthSession AuthSession;

/*
 * Authenticate a user with PAM.
 * On success returns 0 and sets *out to a new session handle.
 * On failure returns -1 and writes a human-readable message to err.
 *
 * The password is used only for authentication and is never stored.
 */
int auth_begin(const char *service, const char *username, const char *password,
               AuthSession **out, char *err, size_t err_size);

/*
 * Open the PAM session and establish credentials. Must be called after
 * auth_begin succeeds. Returns 0 on success, -1 on failure.
 */
int auth_open_session(AuthSession *session, char *err, size_t err_size);

/* Close the PAM session and release credentials. Safe to call once. */
void auth_close_session(AuthSession *session);

/* Apply environment variables set by PAM modules (for example pam_systemd)
 * to the current process. Call after auth_open_session, before launching. */
void auth_apply_env(AuthSession *session);

/* Return the authenticated username, or NULL. */
const char *auth_username(const AuthSession *session);

/* Destroy the handle and end the PAM transaction. Safe to call once. */
void auth_end(AuthSession *session);

#endif
