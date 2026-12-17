/*
 * ncurses layer. This module owns terminal state and keyboard handling only.
 * It never calls PAM and does not know how passwords are verified; it simply
 * returns the entered username/password to main.c after Enter.
 *
 * Terminal settings installed by ui_init() are restored by ui_shutdown().
 * SIGINT/SIGTERM set a flag so the main loop exits through ui_shutdown()
 * rather than leaving the terminal in raw/cbreak mode.
 */

#include "ui.h"

#include <ctype.h>
#include <ncurses.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define MAX_USERNAME_LEN 63
#define MAX_PASSWORD_LEN 127

static volatile sig_atomic_t g_should_exit = 0;
static volatile sig_atomic_t g_winch = 0;

static void handle_sigint(int sig) {
    (void)sig;
    g_should_exit = 1;
}

static void handle_sigwinch(int sig) {
    (void)sig;
    g_winch = 1;
}

static void install_handlers(void) {
    struct sigaction sa;

    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_sigint;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_sigwinch;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGWINCH, &sa, NULL);
}

int ui_init(void) {
    if (initscr() == NULL) {
        return -1;
    }
    cbreak();
    noecho();
    keypad(stdscr, TRUE);
    curs_set(1);
    timeout(1000); /* 1s tick for clock updates */
    install_handlers();

    if (has_colors()) {
        start_color();
        use_default_colors();
        init_pair(1, COLOR_CYAN, -1);   /* title/accent */
        init_pair(2, COLOR_RED, -1);    /* error */
        init_pair(3, COLOR_BLACK, COLOR_WHITE); /* selected button */
        init_pair(4, COLOR_GREEN, -1);  /* hints */
    }
    return 0;
}

void ui_shutdown(void) {
    if (!isendwin()) {
        endwin();
    }
}

static void draw_centered(int row, int width, const char *text, int attrs) {
    int len = (int)strlen(text);
    int col = (width - len) / 2;
    if (col < 0) {
        col = 0;
    }
    if (attrs != 0) {
        attron(attrs);
    }
    mvaddnstr(row, col, text, width - col - 1);
    if (attrs != 0) {
        attroff(attrs);
    }
}

static void draw_boxed(int top, int left, int height, int width) {
    /* Simple box using ACS characters. */
    mvaddch(top, left, ACS_ULCORNER);
    mvaddch(top, left + width - 1, ACS_URCORNER);
    mvaddch(top + height - 1, left, ACS_LLCORNER);
    mvaddch(top + height - 1, left + width - 1, ACS_LRCORNER);
    for (int x = left + 1; x < left + width - 1; x++) {
        mvaddch(top, x, ACS_HLINE);
        mvaddch(top + height - 1, x, ACS_HLINE);
    }
    for (int y = top + 1; y < top + height - 1; y++) {
        mvaddch(y, left, ACS_VLINE);
        mvaddch(y, left + width - 1, ACS_VLINE);
    }
}

static void format_clock(char *buf, size_t buf_size) {
    time_t now = time(NULL);
    struct tm tm_now;
    if (localtime_r(&now, &tm_now) == NULL) {
        buf[0] = '\0';
        return;
    }
    strftime(buf, buf_size, "%H:%M:%S", &tm_now);
}

static const char *session_label(const SessionList *sessions, int index, char *buf, size_t buf_size) {
    if (sessions == NULL || sessions->count == 0 || index < 0 || (size_t)index >= sessions->count) {
        snprintf(buf, buf_size, "(no sessions found)");
        return buf;
    }
    snprintf(buf, buf_size, "%s (%s)", sessions->items[index].name, sessions->items[index].type_name);
    return buf;
}

static void safe_copy(char *dst, size_t dst_size, const char *src) {
    if (dst_size == 0) {
        return;
    }
    snprintf(dst, dst_size, "%s", src);
}

static void draw_field(int row, int col, int label_w, const char *label,
                       const char *value, int value_w, int active, int masked) {
    mvaddnstr(row, col, label, label_w);
    mvaddch(row, col + label_w, ' ');
    mvaddch(row, col + label_w + 1, '[');

    int max_show = value_w - 2;
    int len = (int)strlen(value);
    int start = 0;
    if (len > max_show) {
        start = len - max_show;
    }

    if (active) {
        attron(A_REVERSE);
    }
    for (int i = 0; i < max_show; i++) {
        int idx = start + i;
        char ch = ' ';
        if (idx < len) {
            ch = masked ? '*' : value[idx];
        }
        mvaddch(row, col + label_w + 2 + i, ch);
    }
    if (active) {
        attroff(A_REVERSE);
    }
    mvaddch(row, col + label_w + 2 + max_show, ']');
}

static void clear_status_line(int row, int width) {
    mvhline(row, 0, ' ', width);
}

UiAction ui_run(const SessionList *sessions, UiResult *result,
                const char *initial_username, const char *status_msg) {
    char username[MAX_USERNAME_LEN + 1];
    char password[MAX_PASSWORD_LEN + 1];
    char status[256];
    int session_index = 0;
    int focus = 0; /* 0=user,1=pass,2=session,3=login */
    int uname_len = 0;
    int pass_len = 0;

    memset(username, 0, sizeof(username));
    memset(password, 0, sizeof(password));
    memset(status, 0, sizeof(status));

    if (initial_username != NULL) {
        safe_copy(username, sizeof(username), initial_username);
        uname_len = (int)strlen(username);
        if (uname_len > 0) {
            focus = 1; /* focus password if username is prefilled */
        }
    }
    if (status_msg != NULL) {
        safe_copy(status, sizeof(status), status_msg);
    }

    while (!g_should_exit) {
        int rows;
        int cols;
        int box_w;
        int box_h;
        int top;
        int left;
        char clock_buf[32];
        char sess_buf[256];
        int ch;
        int field_w;

        if (g_winch) {
            g_winch = 0;
            endwin();
            refresh();
            clear();
        }

        getmaxyx(stdscr, rows, cols);
        erase();

        box_w = 60;
        if (box_w > cols - 2) {
            box_w = cols - 2;
        }
        if (box_w < 30) {
            box_w = cols - 2;
        }
        box_h = 15;
        if (box_h > rows - 2) {
            box_h = rows - 2;
        }
        top = (rows - box_h) / 2;
        left = (cols - box_w) / 2;
        if (top < 0) {
            top = 0;
        }
        if (left < 0) {
            left = 0;
        }

        /* Title */
        if (has_colors()) {
            attron(COLOR_PAIR(1) | A_BOLD);
        }
        else {
            attron(A_BOLD);
        }
        draw_centered(top + 1, cols, "TUI-Login", 0);
        if (has_colors()) {
            attroff(COLOR_PAIR(1) | A_BOLD);
        }
        else {
            attroff(A_BOLD);
        }

        /* Clock */
        format_clock(clock_buf, sizeof(clock_buf));
        draw_centered(top + 2, cols, clock_buf, 0);

        /* Box */
        if (box_w >= 20 && box_h >= 10) {
            draw_boxed(top + 3, left, box_h - 3, box_w);
        }

        field_w = box_w - 20;
        if (field_w < 12) {
            field_w = 12;
        }
        if (field_w > 34) {
            field_w = 34;
        }

        {
            int row0 = top + 5;
            int col0 = left + 4;
            if (col0 < 2) {
                col0 = 2;
            }

            draw_field(row0, col0, 9, "Username:", username, field_w, focus == 0, 0);
            draw_field(row0 + 2, col0, 9, "Password:", password, field_w, focus == 1, 1);

            /* Session selector */
            {
                const char *label = "Session: ";
                char sline[256];
                int max_s = field_w - 2;
                session_label(sessions, session_index, sess_buf, sizeof(sess_buf));
                snprintf(sline, sizeof(sline), "< %.240s >", sess_buf);
                mvaddnstr(row0 + 4, col0, label, 9);
                mvaddch(row0 + 4, col0 + 9, ' ');
                if (focus == 2) {
                    attron(A_REVERSE);
                }
                /* Print session value padded/truncated */
                {
                    int slen = (int)strlen(sline);
                    for (int i = 0; i < max_s; i++) {
                        char c = (i < slen) ? sline[i] : ' ';
                        mvaddch(row0 + 4, col0 + 10 + i, c);
                    }
                }
                if (focus == 2) {
                    attroff(A_REVERSE);
                }
            }

            /* Login button */
            {
                const char *btn = "[ Login ]";
                int brow = row0 + 6;
                int bcol = left + (box_w - (int)strlen(btn)) / 2;
                if (bcol < col0) {
                    bcol = col0;
                }
                if (focus == 3) {
                    if (has_colors()) {
                        attron(COLOR_PAIR(3) | A_BOLD);
                    }
                    else {
                        attron(A_REVERSE | A_BOLD);
                    }
                }
                mvaddstr(brow, bcol, btn);
                if (focus == 3) {
                    if (has_colors()) {
                        attroff(COLOR_PAIR(3) | A_BOLD);
                    }
                    else {
                        attroff(A_REVERSE | A_BOLD);
                    }
                }
            }
        }

        /* Status/error line */
        {
            int srow = top + box_h - 2;
            if (srow >= rows) {
                srow = rows - 1;
            }
            clear_status_line(srow, cols);
            if (status[0] != '\0') {
                if (has_colors()) {
                    attron(COLOR_PAIR(2));
                }
                draw_centered(srow, cols, status, 0);
                if (has_colors()) {
                    attroff(COLOR_PAIR(2));
                }
            }
        }

        /* Hints */
        {
            const char *hint = "Tab: next  Enter: login  Arrows: session  Esc/Ctrl+C: exit";
            int hrow = top + box_h;
            if (hrow < rows) {
                if (has_colors()) {
                    attron(COLOR_PAIR(4));
                }
                draw_centered(hrow, cols, hint, 0);
                if (has_colors()) {
                    attroff(COLOR_PAIR(4));
                }
            }
        }

        /* Place cursor for text fields */
        if (focus == 0) {
            int row0 = top + 5;
            int col0 = left + 4;
            if (col0 < 2) {
                col0 = 2;
            }
            int max_show = field_w - 2;
            int start = 0;
            if (uname_len > max_show) {
                start = uname_len - max_show;
            }
            curs_set(1);
            move(row0, col0 + 11 + (uname_len - start));
        }
        else if (focus == 1) {
            int row0 = top + 5;
            int col0 = left + 4;
            if (col0 < 2) {
                col0 = 2;
            }
            int max_show = field_w - 2;
            int start = 0;
            if (pass_len > max_show) {
                start = pass_len - max_show;
            }
            curs_set(1);
            move(row0 + 2, col0 + 11 + (pass_len - start));
        }
        else {
            curs_set(0);
        }

        refresh();

        ch = getch();
        if (ch == ERR) {
            /* timeout or interrupted; loop to refresh clock / handle signals */
            continue;
        }

        if (g_should_exit) {
            break;
        }

        if (ch == KEY_RESIZE) {
            continue;
        }

        /*
         * Input model: Tab/Shift+Tab move focus among the four fields. While
         * focused on Session, arrows cycle through discovered entries.
         * Elsewhere, arrows move focus. Enter submits only from this module;
         * authentication happens after ui_run() returns to main.c.
         */
        if (ch == 27) {
            /* Escape */
            return UI_ACTION_QUIT;
        }

        if (ch == '\t') {
            focus = (focus + 1) % 4;
            status[0] = '\0';
            continue;
        }
        if (ch == KEY_BTAB) {
            focus = (focus + 3) % 4;
            status[0] = '\0';
            continue;
        }

        if (ch == KEY_UP) {
            if (focus == 2) {
                if (sessions != NULL && sessions->count > 0) {
                    if (session_index == 0) {
                        session_index = (int)sessions->count - 1;
                    }
                    else {
                        session_index--;
                    }
                }
            }
            else {
                focus = (focus + 3) % 4;
            }
            continue;
        }
        if (ch == KEY_DOWN) {
            if (focus == 2) {
                if (sessions != NULL && sessions->count > 0) {
                    session_index = (session_index + 1) % (int)sessions->count;
                }
            }
            else {
                focus = (focus + 1) % 4;
            }
            continue;
        }
        if (ch == KEY_LEFT) {
            if (focus == 2 && sessions != NULL && sessions->count > 0) {
                if (session_index == 0) {
                    session_index = (int)sessions->count - 1;
                }
                else {
                    session_index--;
                }
            }
            continue;
        }
        if (ch == KEY_RIGHT) {
            if (focus == 2 && sessions != NULL && sessions->count > 0) {
                session_index = (session_index + 1) % (int)sessions->count;
            }
            continue;
        }

        if (ch == '\n' || ch == '\r' || ch == KEY_ENTER) {
            /* Submit login. */
            if (username[0] == '\0') {
                safe_copy(status, sizeof(status), "Username is required");
                focus = 0;
                continue;
            }
            if (password[0] == '\0') {
                safe_copy(status, sizeof(status), "Password is required");
                focus = 1;
                continue;
            }
            if (result != NULL) {
                memset(result, 0, sizeof(*result));
                safe_copy(result->username, sizeof(result->username), username);
                safe_copy(result->password, sizeof(result->password), password);
                result->session_index = session_index;
            }
            return UI_ACTION_LOGIN;
        }

        /* Backspace */
        if (ch == KEY_BACKSPACE || ch == 127 || ch == 8) {
            if (focus == 0 && uname_len > 0) {
                uname_len--;
                username[uname_len] = '\0';
            }
            else if (focus == 1 && pass_len > 0) {
                pass_len--;
                password[pass_len] = '\0';
            }
            continue;
        }

        /* Character input */
        if (isprint(ch)) {
            if (focus == 0) {
                if (uname_len < MAX_USERNAME_LEN) {
                    username[uname_len++] = (char)ch;
                    username[uname_len] = '\0';
                }
            }
            else if (focus == 1) {
                if (pass_len < MAX_PASSWORD_LEN) {
                    password[pass_len++] = (char)ch;
                    password[pass_len] = '\0';
                }
            }
            /* ignore printable chars on session/button focus */
            continue;
        }
    }

    return UI_ACTION_QUIT;
}
