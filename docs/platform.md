# Platform support

pacland (a Wayland compositor) is Linux only. The project started on **Arch Linux** and the author's setup is **Hyprland**, **Sway** and **pacland**; anything not listed here as run is *untested*, not *supported* (principle 14).

## What was run

| Distribution | Compositor | Run by | Date |
|---|---|---|---|
| Arch Linux | the author's setup | the author | not recorded |
| Debian, Ubuntu or Fedora | | | **not tried** |
| Alpine (musl) | | | **not tried** |

`make test` runs without a display. `make headless` runs the compositor with a virtual output and the test driver (`tests/keyhelp.sh`, `tests/magnify.sh` and `tests/bardrag.sh`, which also need `grim`; `tests/bench.sh` and `tests/lag.sh` measure and check nothing); it was run on Arch only, with the pixman renderer, a virtual keyboard and no real screen, keyboard or GPU. The release check of principle 15 (a glibc distribution that is not Arch, and Alpine) has not been done for pacland; `../pacommon/tests/distros.sh` does it for pacommon. Whoever runs pacland somewhere else should add a row.

## What assumes Linux or a setup

- **wlroots:** built on **pacwl 0.21** (`pacwl-0.21`), a fork of wlroots 0.21, installed in `/usr/local` (unstable API; the version is set once in the Makefile: `WLROOTS`, see [apis.md](../../pacommon/docs/apis.md)).
- **Linux APIs:** libinput and the wlroots session (VT switching with `ctrl+alt+F1..F12`), `/proc/self/exe` and `/proc/<pid>/stat` (`tiling.c`, `main.c`).
- **System files:** `/usr/share/applications`, `/usr/share/icons` and `/usr/share/pixmaps` (window icons and the launcher), `/usr/share/wayland-sessions/pacland.desktop` (installed).
- **X11 programs:** through Xwayland, built in by default (`XWAYLAND=0` compiles it out): wlroots built with Xwayland, the `xcb`, `xcb-icccm` and `xcb-ewmh` headers to build, the `Xwayland` program to run. See [decisions.md](decisions.md) for what was and was not tried.
- **Optional programs:** `rsvg-convert` for SVG icons (`SVG=0` compiles it out); a terminal and a launcher, found on `PATH` (`terminal`, `launcher`).
- **Build:** GNU make, a C compiler, `pkg-config` and `wayland-scanner`.

## Size

Built on Arch Linux with GCC 16.2.1 and the default options: **141,528 bytes** (`-Os`, stripped,
`--gc-sections`). The resident memory of an idle compositor was not measured here.

## Known limits

- **X11 programs:** started together while Xwayland is starting, two of them can lose their windows (also in sway); only tried with a small test client, not with real programs, and not on a scaled output. A program that wants the keyboard for a menu it draws itself (override-redirect: dmenu or rofi in X11 mode) does not get it.
- **Keyboard help (sticky, slow and bounce keys):** the clients get the modifiers of the keys that count whenever a key is handled, but a window that gets the focus may be told the modifiers the keyboard really holds (from reading the wlroots seat code, not tried), so a sticky modifier may not be known to it until the next key. Keys from virtual keyboards go through the filter too. Not tried with a real keyboard.
- **Magnifier:** needs the output not to be rotated (it says so and does nothing). The screen is drawn whole and zoomed each frame: more work than normal. A fullscreen window that is handed straight to the screen (direct scan-out) makes it show the screen unmagnified: not tried. It follows the pointer only, not the keyboard focus or the text cursor. Not run on a real GPU or a real screen; only headless with the pixman renderer.
