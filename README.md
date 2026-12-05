# pacland

A small tiling Wayland compositor on top of wlroots. Lean and event driven (no polling, no animations,
no work per frame unless something changed), with defaults that look good and make sense without a
configuration file. Part of the pac family (pacbar, pacgreet, ...). Wayland first; X11 programs run through Xwayland, which is only started when one is run (`make XWAYLAND=0` leaves it out).

- Tiling in nested rows and columns, floating and monocle layouts; ten workspaces per monitor
- Optional window bars (icon, title, close button) so windows can be moved, swapped, rearranged
  and closed with the mouse: drag to move, swap or rearrange tiled windows, double click to float,
  drag the gaps between tiled windows, or the border of a floating one, to resize, or use `mod+ctrl+shift` + arrows (the window's edge in that direction moves; for a tiled window, the edge on the other side if it has no neighbor there). `mod+ctrl` + arrows moves a tiled window like a drag would: it changes places with the window next to it in that direction, or, when that one is in another row or column, goes in beside it. Drag a window onto a workspace button of the panel to move it there, or drag a window's icon from one button to another (needs a panel that implements `pac-drop-zones-v1` and `pac-window-workspaces-v1`; pacbar does). The launcher and quitting are keyboard bindings.
- `empty_workspace_menu` (off by default): a menu (`launcher`, i.e. pacmenu, or any command) opens when a workspace with no windows has stayed in front for a moment (a longer one after its last window closes) and closes when a window opens or you switch to a workspace with windows; if you dismiss it with Escape it stays away until a window has been shown
- `mod+r` steps a floating window through preset sizes (`size_presets`, each with a name: Landscape 1920x1080, Portrait 1080x1920 and Square 1080x1080 by default), showing the name and size on the window for a moment, e.g. to record a video
- SSH passphrases and `sudo -A` ask in pacauth's window (or another askpass program found), and SSH finds a running agent, with no variables to set: `askpass`, `askpass_in_terminal` and `ssh_agent`, `auto` by default
- `env = NAME=value` lines set other environment variables for the programs pacland starts (see `pacland.conf`)
- One accent color; `contrast = high` and `text_scale` for accessibility; two presets (see `pacland.conf`)
- Keyboard help, all off until set in `pacland.conf`: `sticky_keys` (a tapped Shift, Ctrl, Alt or logo key stays for the next key), `slow_keys` and `bounce_keys` (milliseconds). A screen magnifier: the `magnify in`, `out` and `off` actions, which you bind to keys (none is bound by default); it follows the pointer. [Decisions](docs/decisions.md) has the limits.
- Panels, launchers, wallpapers (layer shell), screen lockers (ext-session-lock), ext-workspace and
  wlr-foreign-toplevel-management for bars and window lists, screen capture, idle, output management

Built from the behaviour specification in `feature-spec.md`, without reading other compositors' code.
MIT licensed.

## Build

Needs pacwl 0.21 (a fork of wlroots, `pkg-config` name `pacwl-0.21`) installed in `/usr/local` (set `WLROOTS_PREFIX`
if it is elsewhere; the version is set once, in the `Makefile`), wayland, xkbcommon, libinput,
cairo and freetype (`libdrm` and `pixman` headers come with wlroots; `fontconfig` is only used by cairo).
SVG icons are drawn by the optional `rsvg-convert` tool (package `librsvg`), run beside the event loop and
gone again, so librsvg is never linked; without it only PNG icons are shown. `make SVG=0` leaves the SVG
code out altogether.

Xwayland support needs wlroots built with it, the `xcb` headers (`xcb`, `xcb-icccm` and `xcb-ewmh`, which wlroots needs too)
and the `Xwayland` program at run time. `make XWAYLAND=0` builds without it: no X11 code, no `DISPLAY`.

`make I18N=0` builds an English-only binary (the notifications are translated with gettext, `po/`, and
`language = ...` in the configuration chooses the language).

The shared code is in `../pacommon`: clone that repository next to this one, or set `PACOMMON=` to its path.

    make            # builds ./pacland
    make test       # unit tests of the configuration parser and the layout maths
    sudo make install

`make install` also copies `pacland.desktop` to `/usr/share/wayland-sessions` (change `SESSIONDIR` to
move it), so a greeter lists pacland as a session. If that file already exists it is left alone and
`make install` prints a warning. The same goes for the configuration, installed as
`/etc/pac/pacland.conf` (change `SYSCONFDIR`; an example also goes to the doc directory).

wlroots has no stable API: to move to another release change `WLROOTS` in the `Makefile`, read that
release's notes, and adapt (all of wlroots' types are used in `src/` only by the files that include
`server.h`).

## Run

From a virtual terminal run `pacland`; inside another Wayland session it starts nested and uses Alt
as the modifier. `pacland --keys` lists every shortcut (the default `Mod+F1` shows it in a terminal);
`pacland --check` validates the configuration; `pacland --config-path` shows which files it reads. See `pacland(1)` and `pacland.conf`.

## Layout of the source

| File | |
|---|---|
| `config.c/h` | defaults, parsing, validation, `--keys` (no Wayland; tested in `tests/test_config.c`) |
| `tree.c/h` | the tiling tree: splits, drop and sizes (no Wayland; tested in `tests/test_tree.c`) |
| `layout.c/h` | monocle geometry, edge sizes (no Wayland; tested in `tests/test_layout.c`) |
| `tunables.h` | every limit, timing and default, each overridable with `-DNAME=value` |
| `i18n.c/h` | gettext set-up and the `language` setting |
| `view.c` | windows: lifecycle, focus, borders, floating, fullscreen, popups, decorations |
| `xwayland.c` | X11 windows and menus through Xwayland (compiled out with `XWAYLAND=0`) |
| `tiling.c` | arranging, workspaces, frame completeness (waiting for resized clients) |
| `bar.c`, `theme.c` | window bars drawn with cairo; colors from the accent and `contrast` |
| `output.c` | outputs, hot-plug, output lines, output management, drawing the magnified screen |
| `keyfilter.c/h` | slow, bounce and sticky keys (no wlroots; tested in `tests/test_keyfilter.c`) |
| `tablet.c/h` | the shape of a tablet's area, the curve of its pressure and the pen buttons (no wlroots; tested in `tests/test_tablet.c`) |
| `magnify.c/h` | the geometry of the magnifier (no wlroots; tested in `tests/test_magnify.c`) |
| `input.c` | keyboard, pointer, graphics tablets (pen, tablet-v2, tried with a Wacom Intuos in Krita; a drag started by the pen works; the output, shape, hand, pressure, pen buttons and the pad buttons are settings; the pad's rings and strips go to the programs that ask for them), bindings, drags, touchpad settings |
| `layer.c` | layer shell and session lock |
| `winws.c` | `pac-window-workspaces-v1`: the workspaces of a window for panels, moving it, and where it is and what is above it (for a screen recorder) |
| `dropzones.c` | `pac-drop-zones-v1`: the workspace buttons of a panel as drop targets (hit-testing in `layout.c`) |
| `protocols.c` | ext-workspace, window list, idle inhibit |
| `actions.c`, `server.c`, `main.c` | actions, setup/reload/exit, command line |

## Testing the compositor

`make build/pacland-test build/testclient` builds the compositor with a test driver (`tests/driver.c`:
injects keys, pointer and pen events through virtual devices and prints the window state on stdin
commands) and a tiny xdg-shell client. Run it headless, for example:

    WLR_BACKENDS=headless WLR_RENDERER=pixman build/pacland-test -m alt

`make headless` runs `tests/keyhelp.sh` (slow, bounce and sticky keys: keys are injected and what a binding did is
read back) and `tests/tilekeys.sh` (a tiled window moved and resized with the keyboard) and `tests/magnify.sh` (the magnifier: a red window is shown, the screen is zoomed and `grim` takes a
screenshot to measure it; it needs `grim`, and is skipped without it) and `tests/bardrag.sh` (the window bar while a
window is resized with the pointer: screenshots before, during and after the drag are compared; it needs `grim` too) and
`tests/tablet.sh` (the pen: `tests/tabletclient.c` reads the tablet events as Qt's Wayland plugin does and says whether
Krita would start a stroke, and whether the client got a pointer leave while the pen was over it) and
`tests/popup.sh` (menus and tooltips: `tests/popupclient.c` opens one and reports the pointer, which must enter it where
it is drawn, go back to the window outside it, and follow the window when it moves or changes workspace) and
`tests/env.sh` (the `env`, `askpass` and `ssh_agent` settings: what a started program is given, before and after a reload) and
`tests/xwayland.sh` (X11 windows through Xwayland, with the small X11 client `tests/xclient.c`; skipped without `Xwayland`).
`tests/bench.sh` is not a check but a measurement: the CPU time of the compositor (headless, pixman) for the same scripted
work (a tiled window resized, workspaces switched, a floating window moved and resized), compared with sway if it is installed;
with `-g` each compositor is a window in the session you are in, on the GPU, and the GPU use is sampled with `nvidia-smi`.
`tests/lag.sh` measures the time from a workspace switch until `grim` sees the new color (about one frame; it needs `grim`; headless only in practice, as `grim` refuses the nested ones).
`tests/bench.sh -g ... hyprland` can put Hyprland beside them, but Hyprland uses a whole core even idle there, so read its CPU figures as saturation, not work.

## What it stores

Nothing. pacland writes no file. It reads its configuration and the system's desktop and icon files.

## Size

The binary is 138 KiB stripped (`make`, GCC `-Os`, measured 2026-11-15). The memory of an idle tool has not been measured yet.

## More

- [Platform](docs/platform.md): what assumes Linux, and what was run
- [Decisions](docs/decisions.md): why it is the way it is
- [Contributing](CONTRIBUTING.md)

## AI Assistance Disclosure

The tools were Claude (code generation), Dropstone (review and improvement), and Gemini and ChatGPT (investigation), as [the principles](../pacommon/PRINCIPLES.md#ai-assisted-human-owned) describe. They were used during the development of pacland for:

- Architecture & Ideation: Discussing design trade-offs (e.g., C-first philosophy, avoiding heavy dependencies, and leveraging Wayland protocols).
- Quality & Security Auditing: Reviewing code for correctness, safety, and reliability.
- Code Refinement: Structuring wlroots, input-handling and layout code.
- Documentation: Drafting documentation.

All code was reviewed, tested, and curated by the human author to ensure performance, security, and minimal overhead.

## License

MIT, see [LICENSE](LICENSE).
