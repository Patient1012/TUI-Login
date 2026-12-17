# TUI-Login

A minimal Linux TUI display manager inspired by [Ly](https://codeberg.org/fairyglade/ly), written in C99 using ncurses.

## Status

Early development. The project is being built incrementally; see the repository history for milestones.

Current implementation includes:
- ncurses login UI (username, masked password, session selector, status line, clock)
- Username persistence (last successful login name only; passwords are never stored)
- XDG desktop session discovery (`/usr/share/wayland-sessions`, `/usr/share/xsessions`)
- PAM authentication and PAM session open/close
- Basic session launch as the authenticated user (privilege drop + exec)

PAM modules that create a logind session (for example `pam_systemd.so`) can
export `XDG_SESSION_ID` and `XDG_RUNTIME_DIR`; those variables are imported
into the launched session environment.

Not yet complete / limitations:
- No direct systemd-logind DBus session registration (logind is handled through PAM modules when configured that way)
- No VT management / display-manager service integration
- Minimal environment setup for launched sessions
- Should be tested manually on a Linux VT before any real use

## Goals

- Lightweight, reliable, and maintainable login manager
- Simple terminal interface that works on a Linux virtual console
- PAM-based authentication (no custom password handling)
- Automatic discovery of XDG desktop sessions (Wayland and X11)
- Remembers the last used username (never stores passwords)

## Dependencies

Build dependencies:

- GCC or Clang
- GNU Make
- ncurses development headers (`libncurses-dev` / `ncurses-devel`)
- Linux-PAM development headers (`libpam-dev` / `pam-devel`)
- systemd development headers for logind integration (`libsystemd-dev` / `systemd-devel`) *(planned)*

Runtime:

- Linux
- A working PAM configuration for the service name used by this program
- `systemd-logind` *(planned for session management)*

## Build

```sh
make
```

This produces the `tuilogin` binary in the project root.

### Install

```sh
sudo make install
```

The install prefix is configurable:

```sh
sudo make install PREFIX=/usr
```

### Clean

```sh
make clean
```

## PAM Configuration

TUI-Login uses the PAM service name `tuilogin`. Install `tuilogin.pam` as
`/etc/pam.d/tuilogin` (or adjust the service name passed to `auth_begin` in
`src/main.c`). Never add passwords to configuration files; authentication is
delegated entirely to PAM.

Without that file, PAM refuses to start the service and login fails even with
correct credentials (`PAM start failed` or a similar message in the UI).

## How it works

```text
sessions.c  reads /usr/share/{wayland,x}-sessions/*.desktop
config.c    loads/saves only the last username
ui.c        draws the ncurses screen and collects input (password is masked)
main.c      orchestrates the login flow
auth.c      asks PAM to verify the credentials and manage the session
```

On submit, `main.c` calls `auth_begin()`; PAM reads the active
`/etc/pam.d/tuilogin` stack and performs password verification and account
checks. After success it calls `auth_open_session()` to establish credentials
and open the PAM session, forks, drops privileges to the authenticated user in
the child, and executes the `Exec=` command from the selected desktop entry
directly (no shell string is built from user input). The parent waits for the
session to exit, then closes the PAM session and restores the TUI.

For systems where `pam_systemd.so` is in the PAM session stack, it can register
a logind session and export variables such as `XDG_SESSION_ID` and
`XDG_RUNTIME_DIR`; `auth_apply_env()` copies those into the launched session.

## Development / Testing

Run the binary from a terminal during development:

```sh
./tuilogin
```

**Note:** The login password must be checked by PAM, so practical use requires
running the program with the privileges needed by the active PAM modules and a
valid PAM service file. Running `./tuilogin` as an ordinary desktop user may
fail at `pam_start`, `pam_authenticate` (shadow password access), or
`pam_open_session` depending on the system policy. This is expected during
development: it is not a mock login screen.

TUI-Login does not start an X server or Wayland compositor. It only executes the
selected session command. When launched from an existing graphical session it
inherits `DISPLAY`, `XAUTHORITY` and `WAYLAND_DISPLAY`; if none exists, the UI
shows a status message instead of starting a session that will exit with code 1.

Do not replace your existing display manager with this program until it has been tested carefully on your system.

## Project structure

```
src/
  main.c      # Entry point and main control flow
  ui.c/.h     # ncurses interface and keyboard handling
  auth.c/.h   # PAM authentication
  sessions.c/.h # Desktop session discovery and selection
  config.c/.h # Username persistence and configuration
```

## License

See [LICENSE](LICENSE).
