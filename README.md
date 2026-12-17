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
`/etc/pam.d/tuilogin` (or adjust the `auth_begin` service name in `src/main.c`).
Never add passwords to configuration files; authentication is delegated entirely
to PAM.

## Development / Testing

Run the binary from a terminal during development:

```sh
./tuilogin
```

**Note:** Full authentication and session launching require appropriate system permissions and a valid PAM configuration. During early development the application may use mock authentication or incomplete session integration; such limitations will be documented as they exist.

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
