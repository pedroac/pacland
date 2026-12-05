# Development

pacland was built from the behaviour specification in [`feature-spec.md`](../feature-spec.md),
without reading other compositors' code. The rules for changes are in
[CONTRIBUTING.md](../CONTRIBUTING.md); the reasons behind the code are in [Decisions](decisions.md).

## Layout of the source

| File in `src/` | |
|---|---|
| `config.c/h` | defaults, parsing, validation, `--keys` (no Wayland; `tests/test_config.c`) |
| `tree.c/h` | the tiling tree: splits, drop and sizes (no Wayland; `tests/test_tree.c`) |
| `layout.c/h` | monocle geometry, edge sizes, drop zone hit-testing (no Wayland; `tests/test_layout.c`) |
| `barlogic.c/h` | the parts of the window bars that need neither cairo nor Wayland (`tests/test_barlogic.c`) |
| `keyfilter.c/h` | slow, bounce and sticky keys (no wlroots; `tests/test_keyfilter.c`) |
| `tablet.c/h` | the shape of a tablet's area, the pressure curve, the pen buttons (no wlroots; `tests/test_tablet.c`) |
| `magnify.c/h` | the geometry of the magnifier (no wlroots; `tests/test_magnify.c`) |
| `tunables.h` | every limit, timing and default, each overridable with `-DNAME=value` |
| `i18n.c/h` | gettext set-up and the `language` setting |
| `view.c` | windows: lifecycle, focus, borders, floating, fullscreen, popups, decorations |
| `xwayland.c` | X11 windows and menus through Xwayland (compiled out with `XWAYLAND=0`) |
| `tiling.c` | arranging, workspaces, frame completeness (waiting for resized clients) |
| `bar.c`, `theme.c` | window bars drawn with cairo; colors from the accent and `contrast` |
| `output.c` | outputs, hot-plug, output lines, output management, drawing the magnified screen |
| `input.c` | keyboard, pointer, graphics tablets, bindings, drags, touchpad settings |
| `layer.c` | layer shell and session lock |
| `winws.c` | `pac-window-workspaces-v1`: a window's workspaces for panels, moving it, where it is and what is above it |
| `dropzones.c` | `pac-drop-zones-v1`: the workspace buttons of a panel as drop targets |
| `protocols.c` | ext-workspace, window list, idle inhibit |
| `actions.c`, `server.c`, `main.c` | actions; setup, reload and exit; command line |

Graphics tablets support pens and tablet-v2 (tried with a Wacom Intuos in Krita); a drag started
by the pen works. The output, shape, hand, pressure, pen buttons and pad buttons are settings, and
the pad's rings and strips go to the programs that ask for them.

## Testing

### Unit tests

    make test

They need no display.

### The compositor, headless

    make headless

This builds the compositor with a test driver (`tests/driver.c`: it injects keys, pointer and pen
events through virtual devices and prints the window state on request) and small test clients, then
runs these scripts:

| Script | Checks | Also needs |
|---|---|---|
| `keyhelp.sh` | slow, bounce and sticky keys | |
| `keyaction.sh` | the `key` action: a binding sends a key to the focused window | `wev` |
| `tilekeys.sh` | moving and resizing a tiled window with the keyboard | |
| `magnify.sh` | the magnifier, measured on a screenshot | `grim` |
| `bardrag.sh` | the window bar while a window is resized with the pointer | `grim` |
| `tablet.sh` | pen events as Qt reads them, and the pointer focus under the pen | |
| `popup.sh` | menus and tooltips: where the pointer enters them, and that they follow their window | |
| `env.sh` | `env`, `askpass` and `ssh_agent`, before and after a reload | |
| `xwayland.sh` | X11 windows (not run with `XWAYLAND=0`) | `Xwayland` |

A script whose extra program is missing is skipped or says so.

Two more are run by hand, after `make build/pacland-test build/testclient`:

- `tests/emptymenu.sh`: the menu of an empty workspace;
- `tests/geometry.sh`: the window positions that `pac-window-workspaces-v1` reports.

To drive the test compositor yourself:

    make build/pacland-test build/testclient
    WLR_BACKENDS=headless WLR_RENDERER=pixman build/pacland-test -m alt

### Measurements

These measure and check nothing.

- `tests/bench.sh`: CPU time of the compositor (headless, pixman) for a scripted piece of work: a
  tiled window resized, workspaces switched, a floating window moved and resized. It compares with
  sway if installed. With `-g` each compositor runs as a window in your session, on the GPU, and GPU
  use is sampled with `nvidia-smi`. Hyprland can be added with `-g`, but it uses a whole core even
  when idle there, so read its CPU figures as saturation, not work.
- `tests/lag.sh`: time from a workspace switch until `grim` sees the new color (about one frame).
  Headless only in practice, as `grim` refuses the nested compositors.
