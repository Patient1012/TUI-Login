/*
 * PAM wrapper. All password verification is delegated to the system PAM
 * stack. The password supplied by the UI is only copied into PAM responses;
 * it is never logged, written to disk, or used for a custom comparison.
 *
 * Authentication (auth_begin) is deliberately separate from session creation
 * (auth_open_session) so main.c can start the desktop process between them and
 * tear the PAM session down when that process exits.
 */

#include "auth.h"

#include <security/pam_appl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct AuthSession {
    pam_handle_t *pamh;
    char *username;
    int session_opened;
    int creds_set;
};

typedef struct {
    const char *username;
    const char *password;
} AuthCreds;

static void wipe_string(char *s) {
    volatile unsigned char *p;
    if (s == NULL) {
        return;
    }
    /* Best-effort wipe; avoids leaving password in memory longer than needed. */
    p = (volatile unsigned char *)s;
    while (*p != '\0') {
        *p = 0;
        p++;
    }
}

static int pam_conv_cb(int num_msg, const struct pam_message **msg,
                       struct pam_response **resp, void *appdata_ptr) {
    AuthCreds *creds = (AuthCreds *)appdata_ptr;
    /*
     * PAM calls this callback when a module asks for input. echo-off prompts
     * receive the password; echo-on prompts receive the username. Other
     * message types (information/errors) need no response.
     */
    struct pam_response *replies;

    if (num_msg <= 0 || msg == NULL || resp == NULL) {
        return PAM_CONV_ERR;
    }

    replies = (struct pam_response *)calloc((size_t)num_msg, sizeof(struct pam_response));
    if (replies == NULL) {
        return PAM_BUF_ERR;
    }

    for (int i = 0; i < num_msg; i++) {
        const struct pam_message *m = msg[i];
        if (m == NULL) {
            continue;
        }
        switch (m->msg_style) {
            case PAM_PROMPT_ECHO_ON:
                if (creds != NULL && creds->username != NULL) {
                    replies[i].resp = strdup(creds->username);
                    if (replies[i].resp == NULL) {
                        goto fail;
                    }
                }
                break;
            case PAM_PROMPT_ECHO_OFF:
                if (creds != NULL && creds->password != NULL) {
                    replies[i].resp = strdup(creds->password);
                    if (replies[i].resp == NULL) {
                        goto fail;
                    }
                }
                break;
            case PAM_TEXT_INFO:
            case PAM_ERROR_MSG:
                /* No response required. */
                break;
            default:
                goto fail;
        }
    }

    *resp = replies;
    return PAM_SUCCESS;

fail:
    for (int i = 0; i < num_msg; i++) {
        if (replies[i].resp != NULL) {
            wipe_string(replies[i].resp);
            free(replies[i].resp);
            replies[i].resp = NULL;
        }
    }
    free(replies);
    return PAM_CONV_ERR;
}

static void set_err(char *err, size_t err_size, const char *msg) {
    if (err == NULL || err_size == 0) {
        return;
    }
    snprintf(err, err_size, "%s", msg);
}

int auth_begin(const char *service, const char *username, const char *password,
               AuthSession **out, char *err, size_t err_size) {
    pam_handle_t *pamh = NULL;
    AuthCreds creds;
    struct pam_conv conv;
    AuthSession *session;
    int r;

    if (out == NULL) {
        set_err(err, err_size, "Internal error");
        return -1;
    }
    *out = NULL;

    if (username == NULL || username[0] == '\0' || password == NULL) {
        set_err(err, err_size, "Username and password are required");
        return -1;
    }
    if (service == NULL || service[0] == '\0') {
        service = "tuilogin";
    }

    creds.username = username;
    creds.password = password;
    conv.conv = pam_conv_cb;
    conv.appdata_ptr = &creds;

    r = pam_start(service, username, &conv, &pamh);
    if (r != PAM_SUCCESS) {
        set_err(err, err_size, "PAM start failed");
        return -1;
    }

    /* pam_authenticate verifies the password using /etc/pam.d/<service>. */
    r = pam_authenticate(pamh, 0);
    if (r != PAM_SUCCESS) {
        set_err(err, err_size, pam_strerror(pamh, r));
        (void)pam_end(pamh, r);
        return -1;
    }

    /* Account management checks expiry, locked accounts, access rules, etc. */
    r = pam_acct_mgmt(pamh, 0);
    if (r != PAM_SUCCESS) {
        set_err(err, err_size, pam_strerror(pamh, r));
        (void)pam_end(pamh, r);
        return -1;
    }

    session = (AuthSession *)calloc(1, sizeof(AuthSession));
    if (session == NULL) {
        set_err(err, err_size, "Out of memory");
        (void)pam_end(pamh, PAM_ABORT);
        return -1;
    }
    session->pamh = pamh;
    session->username = strdup(username);
    if (session->username == NULL) {
        set_err(err, err_size, "Out of memory");
        (void)pam_end(pamh, PAM_ABORT);
        free(session);
        return -1;
    }
    session->session_opened = 0;
    session->creds_set = 0;

    *out = session;
    set_err(err, err_size, "");
    return 0;
}

int auth_open_session(AuthSession *session, char *err, size_t err_size) {
    int r;

    if (session == NULL || session->pamh == NULL) {
        set_err(err, err_size, "Invalid session");
        return -1;
    }

    r = pam_setcred(session->pamh, PAM_ESTABLISH_CRED);
    if (r != PAM_SUCCESS) {
        set_err(err, err_size, pam_strerror(session->pamh, r));
        return -1;
    }
    session->creds_set = 1;

    r = pam_open_session(session->pamh, 0);
    if (r != PAM_SUCCESS) {
        set_err(err, err_size, pam_strerror(session->pamh, r));
        (void)pam_setcred(session->pamh, PAM_DELETE_CRED);
        session->creds_set = 0;
        return -1;
    }
    session->session_opened = 1;
    set_err(err, err_size, "");
    return 0;
}

void auth_close_session(AuthSession *session) {
    if (session == NULL || session->pamh == NULL) {
        return;
    }
    if (session->session_opened) {
        (void)pam_close_session(session->pamh, 0);
        session->session_opened = 0;
    }
    if (session->creds_set) {
        (void)pam_setcred(session->pamh, PAM_DELETE_CRED);
        session->creds_set = 0;
    }
}

void auth_apply_env(AuthSession *session) {
    char **env;
    if (session == NULL || session->pamh == NULL) {
        return;
    }
    env = pam_getenvlist(session->pamh);
    if (env == NULL) {
        return;
    }
    for (int i = 0; env[i] != NULL; i++) {
        char *eq = strchr(env[i], '=');
        if (eq != NULL) {
            *eq = '\0';
            (void)setenv(env[i], eq + 1, 1);
            *eq = '=';
        }
        free(env[i]);
    }
    free(env);
}

const char *auth_username(const AuthSession *session) {
    if (session == NULL) {
        return NULL;
    }
    return session->username;
}

void auth_end(AuthSession *session) {
    if (session == NULL) {
        return;
    }
    auth_close_session(session);
    if (session->pamh != NULL) {
        (void)pam_end(session->pamh, PAM_SUCCESS);
        session->pamh = NULL;
    }
    free(session->username);
    session->username = NULL;
    free(session);
}
