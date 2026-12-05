# Using pacland

Every setting and every default is described in the example [`pacland.conf`](../pacland.conf).
`man pacland` has the command-line options, signals and the details of what is summed up here.

## Starting it

- From a virtual terminal, run `pacland`, or choose it in your greeter.
- Inside another Wayland session, `pacland` opens as a window, with Alt as the modifier so that the
  host's own shortcuts keep working.

| Command | |
|---|---|
| `pacland --keys` | lists every shortcut in effect (`Mod+F1` shows the same) |
| `pacland --check` | checks the configuration |
| `pacland --config-path` | shows which configuration files are read |

## The shipped configuration

`make install` puts `pacland.conf` in `/etc/pac/`. Apart from the defaults, it:

- binds `Mod+Return` to `kitty` and `Mod+Escape` to `pacout`. Change or remove these two `bind`
  lines if you do not have them: without them, the keys open the first terminal found and quit.
  `Ctrl+Alt+BackSpace` always quits unless you rebind it;
- opens the launcher at startup, and on a workspace with no windows (`startup = $launcher`,
  `empty_workspace_menu = launcher`).

It does not start a panel. To have one, add `startup = $bar` (the first of pacbar, waybar, yambar or
ironbar found). For a polkit password window, add `startup = $polyauth`.

Your own file, `~/.config/pac/pacland.conf`, overrides it. `Mod+Shift+r` reloads.

## Windows and workspaces

- Tiling in nested rows and columns, plus floating and monocle layouts.
- Ten workspaces per monitor; a monitor can show several at once.
- A new window opens first in the tiling order. Dialogs, windows of a fixed size and windows matched
  by a floating rule float.
- Window rules (`rule = ...`) choose floating, the window bar, the workspaces and the monitor of a window.

## With the mouse

Window bars (icon, title, close button) are on by default.

| Do this | To |
|---|---|
| drag a window's bar | move it; a tiled window shows where it would land |
| double click the bar | float or tile the window |
| click the cross | close it |
| drag the gap between tiled windows, or the border of a floating one | resize |
| `Mod` + left / right / middle drag | move / resize / toggle floating |
| drag a window onto a workspace button of the panel | move it there |
| drag a window's icon from one workspace button to another | move it there |

The last two need a panel that implements `pac-drop-zones-v1` and `pac-window-workspaces-v1`;
[pacbar](https://github.com/pedroac/pacbar) does.

## With the keyboard

- `Mod+Ctrl+arrows` moves a tiled window as a drag would: it changes places with the window next to
  it in that direction or, when that one is in another row or column, goes in beside it.
- `Mod+Ctrl+Shift+arrows` moves the window's edge in that direction. For a tiled window with no
  neighbor there, the opposite edge moves.
- `Mod+r` steps a floating window through preset sizes (`size_presets`: Landscape 1920x1080,
  Portrait 1080x1920 and Square 1080x1080 by default) and shows the name and size on it for a
  moment, handy before recording a video.
- Pressing and releasing `Mod` alone opens the launcher (`mod_opens_launcher`).

## Menu on an empty workspace

`empty_workspace_menu` opens the launcher, or any command, when a workspace with no windows has
stayed in front for a moment (a longer one after its last window closes). It closes when a window
opens or you switch to a workspace with windows. If you dismiss it with Escape it stays away until a
window has been shown. The built-in default is off; the shipped configuration turns it on.

## Accessibility

- One accent color; `contrast = high` and `text_scale` for easier reading.
- `sticky_keys`, `slow_keys` and `bounce_keys`, all off until set.
- A screen magnifier that follows the pointer: bind the `magnify in`, `out` and `off` actions (no
  key is bound by default).

Their limits are in [Platform](platform.md#known-limits).

## Passwords, SSH and environment

SSH passphrases and `sudo -A` ask in [pacauth](https://github.com/pedroac/pacauth)'s window (or
another askpass program found), and SSH finds a running agent, with no variables to set (`askpass`,
`askpass_in_terminal` and `ssh_agent`). `env = NAME=value` lines set other variables for the programs
pacland starts.

## Panels and other programs

pacland supports panels, launchers and wallpapers (layer shell), screen lockers (ext-session-lock),
bars and window lists (ext-workspace, wlr-foreign-toplevel-management), screen capture, idle
inhibition and output management. X11 programs run through Xwayland, which is started only when one
is run. Scripts can read the layout, shown workspaces and focused window from the file named by
`$PACLAND_STATE` (see `man pacland`).
