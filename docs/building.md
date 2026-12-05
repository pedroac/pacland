# Building and installing

The [README](../README.md#install) has the short version.

## Dependencies

| Needed | For |
|---|---|
| GNU make, a C compiler, `pkg-config`, `wayland-scanner`, `wayland-protocols` | building |
| [pacwl](https://github.com/pedroac/pacwl) 0.21, a fork of wlroots (`pkg-config` name `pacwl-0.21`) | the compositor; its README lists what it needs |
| wayland, xkbcommon, libinput, cairo, freetype | the compositor (`libdrm` and `pixman` headers come with wlroots; `fontconfig` is only used by cairo) |
| [pacommon](https://github.com/pedroac/pacommon) | code shared by the pac tools, compiled in |
| `xcb`, `xcb-icccm`, `xcb-ewmh` headers; `Xwayland` at run time | X11 programs; wlroots must be built with Xwayland |
| gettext (`msgfmt`) | translations |
| `rsvg-convert` (package `librsvg`), optional, at run time | SVG icons; without it only PNG icons are shown. librsvg is never linked |

pacwl is expected in `/usr/local`; set `WLROOTS_PREFIX` if it is elsewhere. pacommon is taken from
the `pacommon` submodule if it is checked out, else from `../pacommon`; set `PACOMMON=` to use
another path. The submodule's address is an SSH one, so `git submodule update --init` needs a GitHub
SSH key; cloning pacommon next to pacland, as in the README, does not.

## Build options

| Option | Default | `0` means |
|---|---|---|
| `XWAYLAND` | `1` | no X11 code and no `DISPLAY` |
| `I18N` | `1` | English only: no gettext and no catalogs |
| `SVG` | `1` | no SVG icon code |

For example `make XWAYLAND=0 SVG=0`. Run `make clean` first when you change an option. Limits,
timings and defaults are in [`src/tunables.h`](../src/tunables.h), each overridable with
`-DNAME=value`.

## Targets

    make                # builds ./pacland
    make test           # unit tests, no display needed
    sudo make install
    sudo make uninstall

To try the install in a scratch folder: `make install DESTDIR=/tmp/root PREFIX=/usr`.

## What `make install` puts where

Besides the program, its manual page, translations and a systemd user target
(`pacland-session.target`):

| File | Variable to move it |
|---|---|
| `/usr/share/wayland-sessions/pacland.desktop`, so that a greeter lists pacland | `SESSIONDIR` |
| `/etc/pac/pacland.conf` and `/etc/pac/pac.conf` (shared by the pac tools) | `SYSCONFDIR` |
| an example configuration and the license, in `share/doc/pacland` | `DOCDIR` |

A session file or configuration that already exists and differs is kept, with a warning.
`make install REPLACE=1` replaces it and saves the old one as `NAME.bak.DATE`.

## Another wlroots release

wlroots has no stable API. To move to another release, change `WLROOTS` in the `Makefile`, read that
release's notes, and adapt. wlroots' types are used only by the files in `src/` that include
`server.h`.
