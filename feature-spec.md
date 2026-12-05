# Tiling Wayland compositor: feature specification

A behaviour-level description of a small tiling Wayland compositor, written so
that it can be implemented from this document alone. It uses common names
(workspaces, windows, outputs, rows and columns) and says **what** happens, not
how any existing program does it.

## 0. Notes for the implementer

- Write the program from this document and from public references only: the
  Wayland protocol XML files, the wlroots documentation, and the xkbcommon and
  libinput manuals. **Do not read, copy or paraphrase the source code of other
  compositors** (dwl, pacland, sway, hyprland, ...). That keeps the result
  independent, so it can be released under the MIT license.
- Names of settings and actions below are suggestions; keep them or choose others,
  but keep the behaviour.
- Language and structure are free. Small and readable beats clever. Keep
  anything that does not need Wayland (the configuration parser above all) in
  its own module with unit tests.
- "Must" is required behaviour, "should" is strongly advised, "may" is optional.

## 1. Principles

1. **Lean and fast.** Event driven, no polling, no work per frame unless something
   changed, no animations, few dependencies, small code. Every feature and every
   setting has to earn its place; when in doubt, leave it out.
2. **Appealing and intuitive, but simple and pragmatic.** The defaults should look
   good and make sense without a configuration file.
3. **Explorable.** Someone who has never used a tiled window manager, with a bar
   such as pacbar running, can find their way with the mouse alone (workspace
   buttons on the bar, window bars to move, swap and close), and then learn the
   keyboard shortcuts at their own pace.
4. **Tunable for two cases only**: accessibility (high contrast, larger text) and
   low memory use (no window bars, no icons). Everything else follows the defaults.

Non-goals: a built-in desktop bar, animations or effects, client-side decoration,
scripting or an IPC protocol, window grouping or nesting, fancy layouts, rounded
corners, blur or shadows.

## 2. Platform

- **Wayland first**, like the other pac programs: there is no X11 backend. X11 programs
  run through Xwayland (started when the first one connects), which a build can leave
  out (`XWAYLAND=0`); see `docs/decisions.md`.
- A Wayland compositor on top of wlroots, using its scene graph for rendering and
  its backends for DRM, libinput, nested Wayland and headless (for tests).
- wlroots has no stable API, so target the **current stable release** and expect to
  upgrade. Do not guess a newer API from memory: read the reference of the
  installed release (https://wlroots.pages.freedesktop.org/wlroots/, its headers,
  its release notes and the example compositor it ships) and adapt. Keep all of
  wlroots' types in a few places so that an upgrade stays small, and set the
  wlroots version in one place in the build file.
- One process, one seat.
- Text and icons are drawn the way the other pac programs (pacbar, pacgreet, ...)
  do it, with the same font lookup and the same `font`, `text_scale`, `contrast`
  and `icons` settings, so that they look alike and add no new dependency family.

## 3. Windows

- A **window** is a top-level xdg-shell surface. Popups and subsurfaces follow
  their window.
- A new window opens at the front of the tiling order, on the shown workspaces of the output that has focus, and receives
  keyboard focus.
- A window is **floating** if a rule says so, if it has a parent window (a
  dialog), or if it asks for a fixed size; a child window opens on the workspaces
  and the output of its parent. A new floating window is centered on its parent, or
  on the output. Otherwise a window is **tiled**.
- A window with a parent window that says it is **modal** (the xdg-dialog protocol; with
  `children_modal = true`, every window with a parent) holds its parent: the parent
  cannot take focus (a click, the keyboard, "focus next" and the window list all give it
  to the modal window instead), gets no pointer input, and stays below the modal window;
  the menus and tooltips it had open are closed when the modal window appears;
  windows that are not its parent are not affected. The modal window follows its
  parent to other workspaces and outputs. A window that gets a parent or becomes modal
  after it was shown is made floating, moved to its parent's workspaces and output,
  centered on it, and focused if modal. A window with a parent that is not modal is
  only floating, centered on its parent.
- A window can be made **fullscreen** (by itself or by a key). A fullscreen window
  covers its whole output, has no border and no bar, and is shown over black; its
  layer is above floating windows. When another window opens on those workspaces,
  the fullscreen one leaves fullscreen.
- A window can be **urgent** (xdg-activation request from a window that is not
  focused); its border and bar use the urgent color until it is focused.
- Windows may not maximize or minimize themselves; maximize requests are answered
  with the current state and otherwise ignored.
- Closing asks the window to close; it is never killed.

## 4. Window bars (title bars)

Optional, `window_bars = true` by default because it makes the mouse usable. A bar is drawn on
windows that accept server-side decorations; `bars_always = true` (off by default, since
windows that draw their own title bar would show two) draws it on every window, so none
is left without a handle to drag.

- A bar sits on top of each window and is part of it: in the tile layout it is
  inside the window's slot (the content gets the slot minus the bar), in floating
  windows it is above the content. It is not shown for fullscreen windows, nor for
  windows that chose client-side decoration (they draw their own).
- It shows, left to right: the **application icon** (found through the app id and
  the icon theme; a plain generic glyph if none is found; no icon at all when
  `icons = 0`), the **title** (one line, ellipsized, centered or left aligned), and
  a **close button**. The close button is drawn with lines, not a font glyph, and
  highlights under the pointer.
- Height and text follow `text_scale` (about 28 px at scale 1) and the look follows
  `contrast`; the focused window's bar uses the accent color, the others a neutral
  one, an urgent one the urgent color.
- Mouse:
  - Dragging the bar with the left button **moves** the window. A floating window
    moves freely. A tiled window starts the **drag-rearrange** of section 6 (the
    preview rectangle and the drop zones), so it can be swapped or moved to
    another column without a keyboard.
  - Double click on the bar toggles floating.
  - A click on the close button asks the window to close. Clicking elsewhere on the
    bar focuses the window.
  - The pointer shows the normal cursor on the bar.
- A window that draws its own title bar (client-side decoration, no bar from us) is moved
  and resized with the mouse too: when the client asks for a move or resize (xdg-shell
  `move`/`resize`) during the button press that is still held, it starts the same drag as
  a bar drag (tiled: drag-rearrange; resize: floating, as with the modifier).
- Cost: a bar is redrawn only when its title, focus, urgency, size or the pointer
  over its button changes, never per frame; with `window_bars = false` nothing of
  it is allocated, and neither are the icons.

## 5. Workspaces

Each output has **10 workspaces**, numbered 1 to 10, so that they match the ten
digit keys (key `0` is workspace 10). A window belongs to one or more of them
(normally one). An output shows one or more workspaces at the same time; it shows
the windows that belong to any of them.

Operations (all apply to the focused output):

| Operation | Effect |
|---|---|
| show N | show only workspace N |
| show all | show all of them |
| show previous | go back to the previously shown set (pressing it twice toggles) |
| show next / prev | show the single workspace after or before the first one shown; wraps from 10 to 1 |
| toggle N | show or hide workspace N in addition to the others, never leaving none shown |
| move window to N | the window now belongs to workspace N only |
| move window to all | the window belongs to every workspace |
| toggle window on N | add or remove workspace N from the window's workspaces, never leaving none |
| move window to next / prev | as "move window to N" with the next or previous workspace, and then show it |

**By mouse.** A panel can tell pacland where its workspace buttons are (protocol
`pac-drop-zones-v1`, one rectangle per workspace 1 to 10, in the panel's surface coordinates).
While a window is being moved (floating) or rearranged (tiled), the button under the pointer is
covered by the drop preview; releasing there is "move window to N" on the panel's output, and
that workspace is shown with the window focused. Released anywhere else, the drag ends as before.
Only the compositor tests the pointer, so nothing is sent while it moves. Sandboxed clients do not
see the protocol. The zones go away with the panel's surface.

A panel that lists the windows can also ask for the workspaces of each window and move one
(`pac-window-workspaces-v1`, added to a foreign toplevel handle of the window list): the
compositor sends the set (a mask of workspaces 1 to 10) when the object is made and at every
change, and "move to N" does the same as "move window to N" above. Not while the session is locked.

Showing a different set changes focus to the most recently focused visible
window, or to none. New windows go to the shown workspaces unless a rule says
otherwise.

## 6. Layouts, resizing and reordering

Each output has a layout and a previous layout (to toggle back to). Layouts:

- **tile**: the tiled windows are in nested rows and columns (see "Tiling tree"
  below).
- **floating**: windows keep their own position and size.
- **monocle**: every tiled window gets the whole area; the focused one is on top.

Floating and fullscreen windows are not part of the tiling. The **gap** (default
6 px) is the space between tiled windows and between them and the edge of the
usable area (the output minus the space reserved by panels, see 12); it also
applies in monocle. Sizes are never zero or negative, even with a huge gap.

The tiling order is the order of the windows in a list; "focus next/prev" move
through it (wrapping), and swapping and dragging reorder it.

**By keyboard** (on the focused window or output): **swap** with the next or previous
tiled window, keeping the focus on the moved window; **promote** (swap with the first
tiled window; if it already is the first, with the second).

**Moving and resizing floating windows.** A floating window can always be moved
and resized, by mouse and by keyboard, and never lost:
- mouse: modifier + left drag anywhere on the window, or a drag on its bar, moves
  it; modifier + right drag resizes it (the pointer warps to the bottom right
  corner);
- keyboard: *move* and *resize* actions that go left, right, up or down by 24 px
  (default `Mod+Ctrl+arrows` and `Mod+Ctrl+Shift+arrows`);
- a floating window is kept inside its output so that at least its bar (or, with no
  bars, a 48 px strip of it) stays reachable;
- "float" (toggle) on a tiled window makes it floating where it is, with the size it
  had; on a floating window it puts it back in the tiling.
Dragging or resizing a tiled window with the modifier makes it floating first.

**Resize by dragging an edge** (no modifier, left button) in the tile layout. The edge
between two neighbors moves their boundary by changing their shares, keeping the sum of
the two, and leaving the other windows alone. The grab zone is the gap plus at least
3 px on each side. The pointer shows a resize cursor there and no window receives the
pointer. Nothing happens if a floating window, fullscreen window, overlay or the lock
screen is on top, or in other layouts.

**Tiling tree.** Each output keeps a tree of splits: a split puts its children side by
side (columns) or one above the other (rows), and each child has a share of the
split. A new window splits the tiled window with the largest area in half, along that
window's longer side (side by side if it is wider than tall, otherwise one above the
other), so the pieces stay close to squares; the first of equal windows is chosen, and
no other window changes size. Two windows are side by side on a landscape output,
three are `AB / CB`, four are a 2x2 grid. A window that closes, floats or is on a
hidden workspace leaves the tree, and its neighbors in the split take its space
(both sides, in proportion to their sizes); the tree of the hidden windows is not
kept.

**Drag-rearrange** (a bar drag, or modifier + shift + left button): while dragging
a tiled window, a translucent rectangle in the accent color (about 40 % opaque)
previews where the dragged window will end up. The window under the pointer, and the
place in it, select (`tree_drop_point`):
- the middle: the two windows swap places (the places keep their size). A window made of
  several cells (a wide one under two narrower ones) is dropped on by cell: the dragged
  window takes that cell, and the window it leaves is filled by the one dropped on if
  that makes a rectangle, otherwise it keeps its place and grows. Over the dragged window
  itself, if it is made of several cells (it has more than one neighbor along a side), it
  is pushed into the cell under the pointer and a neighbor beside the rest takes that
  space (`AB/CB` dragged on its lower half gives `AA/CB`); its exact middle changes nothing;
- near an edge, as if dropping in the gap between windows: the window goes to that side
  of the target. Near the middle of the edge it only takes the length of that window's
  side; near an end of it, where the line goes on past the window, it takes the whole
  line (a column or row of its own between the groups). The side that faces the dragged
  window swaps instead. Over the dragged window's own edge it goes into the gap between
  itself and the window across; on the border of the screen it joins the window beside it
  that is in line, which pushes it to that side.

Releasing applies it; releasing on a gap, a floating window or another output does
nothing. The space the window leaves is given to its neighbors, and nothing else
moves: windows keep their size unless the split changes. Moving inside one split only
reorders it (`ABC` to `CAB` keeps every width). Dropping `C` above `A` in `ABC`
gives columns `[C over A]` and `B`, B keeping its width and `C`+`A` taking `a + c`. In
a new split a window that already had a size along its axis keeps it and the other
takes the rest; if neither had one, they share equally. A window that joins a split
of its axis without a size gets the average share (1/(n+1)) and the others shrink
in proportion.

## 7. Focus and pointer

- Focus follows the mouse (`focus_follows_mouse`, default on): entering a window
  focuses it and its output. Clicking a window focuses and raises it.
- The focused output is where new windows open and where actions apply.
- A layer-surface (launcher) that asks for keyboard focus takes it, and focus
  returns to the previous window afterwards.
- The cursor follows the theme and the cursor-shape protocol.

## 8. Appearance

- Flat and plain: a border (default 2 px, `border_width`, 0..16) and the window
  bars; no animations, shadows or rounded corners. A floating window has a 1 px dark line
  just outside its border (`OUTLINE_WIDTH`), so it stands out from a background of a similar color.
- **One accent color** (`accent`, default a calm blue, `#3b82f6`) is used for the
  focused window's border and bar and for the drag preview; every other color (neutral borders and bars, urgent red, the black behind a
  fullscreen window) is derived from it and from `contrast`.
- `contrast = high`: black and white with nothing dimmed, and thicker borders; the
  accent is ignored.
- Text size follows `text_scale` (0.5..2.5); the font is the one found by the same
  lookup as the other pac programs, or `font`.
- The background is black unless a wallpaper program provides one (layer shell).
- Every frame must be complete: a tiled window is never shown at its old size and
  then at the new one. After telling a window its new size, wait for it to
  acknowledge (for at most 250 ms) before drawing the output, for tiled windows
  shown on it, including one that has just been created. Floating windows are not
  waited for, and neither are stopped processes.

## 9. Outputs (monitors)

- Any number of outputs, hot-plugged. Each has its own workspaces, layout
  and tiling tree.
- **Output lines**, one per output, matched by a part of the output name: scale,
  transform (normal, 90, 180, 270, flipped, flipped-90, ...), position x, y (-1 =
  automatic). A line without a name is the default for the others. The mode is the
  preferred one. Outputs are placed in the order they appear unless positioned.
- When an output is removed its windows move to another one; floating windows that
  were beyond it are brought back.
- Actions: focus the output left, right, up or down of the current one; move the
  window to the output in a direction.
- Support output-management, xdg-output, gamma control and presentation time.

## 10. Input

- **Keyboard**: layout from `xkb_layout`, `xkb_variant`, `xkb_options` (empty means
  the system default). An invalid keymap does not stop the program: it warns and
  uses the default. `repeat_rate` (default 25/s) and `repeat_delay` (600 ms).
- **The modifier key.** Every default binding uses a single configurable modifier,
  written `mod` in bindings. `mod` is `super` by default and can be `super`,
  `alt`, `ctrl` or `shift`, set in the configuration or with the command-line
  option `-m MOD`, which wins. A program started inside another Wayland
  session (the nested case, where the host window manager would take the
  keys) should default to `alt` instead, and say so in a message, unless `mod` was
  set explicitly.
- **Bindings**: modifier(s) + key name (xkbcommon) -> action; `mod` stands for the
  configurable modifier. A later binding of the same keys replaces the earlier one;
  `unbind` removes one. Shift is accounted for (Shift+c is the keysym `C`). A held
  key repeats only for the action "focus". Keys
  that a binding consumes do not reach the window.
- **Mouse bindings**: modifier(s) + left, middle or right button -> action.
- **Touchpad** (libinput, every touchpad), with libinput's sensible defaults and
  only these settings: `tap_to_click` (on), `natural_scrolling` (off),
  `disable_while_typing` (on), `left_handed` (off), and `pointer_speed` (-1..1).
  `cursor_theme` (empty: the system default) and `cursor_size` (24, 8..256) set the
  cursor; they are also exported as `XCURSOR_THEME` and `XCURSOR_SIZE` to programs started later.
- Virtual keyboard and virtual pointer protocols are supported (on-screen
  keyboards).
- Virtual terminals: key bindings switch to VT 1..12 (`ctrl+alt+F1..F12`), and
  `ctrl+alt+Backspace` quits.

## 11. Actions and default bindings

Actions (names are suggestions): `exec COMMAND` (through `/bin/sh -c`, detached,
signal mask cleared) - `focus next|prev` - `swap next|prev` - `promote` -
`workspace N|all|next|prev|previous` - `workspace-toggle N` -
`move-to-workspace N|all|next|prev` - `window-workspace-toggle N` - `close` -
`layout tile|floating|monocle|previous` - `float` (toggle) - `fullscreen`
(toggle) - `move left|right|up|down` and `resize left|right|up|down` (floating
windows, 24 px) - `focus-output left|right|up|down` -
`move-to-output left|right|up|down` - `reload` - `quit` - `vt N`.
Mouse only: `drag-move`, `drag-resize`, `drag-rearrange`.

Default bindings (`Mod` is the configurable modifier):

| Keys | Action |
|---|---|
| `Mod+Return` | terminal (`terminal`, see 15) |
| `Mod+d` | launcher (`launcher`, see 15) |
| `Mod+Tab` / `Mod+Shift+Tab` (or `Mod+j` / `Mod+k`, `Mod+Down` / `Mod+Up`) | focus next / previous |
| `Mod+Shift+j` / `Mod+Shift+k` | swap with next / previous |
| `Mod+Shift+Return` | promote |
| `Mod+Shift+t` / `Mod+f` / `Mod+m` | tile / floating / monocle |
| `Mod+Space` | toggle floating for the window |
| `Mod+F11` | fullscreen |
| `Mod+F4` | close the window |
| `Mod+l` | lock the screen (`locker`: the first of paclock, hyprlock, swaylock, ... found) |
| `Mod+t` | terminal (as `Mod+Return`) |
| `Mod+w` | web browser (`browser`: the first of firefox, google-chrome-stable, chromium, ... found) |
| `Mod+Home` | file manager in the home folder (`filemanager`: the first of thunar, nautilus, dolphin, pcmanfm, ... found) |
| tap `Mod` | pressing and releasing Mod alone opens the launcher (`mod_opens_launcher`) |
| `Mod+1`..`9`, `Mod+0` | show workspace 1..9, 10 |
| `Mod+Ctrl+1`..`0` | show or hide it as well |
| `Mod+Shift+1`..`0` | move the window to it |
| `Mod+Ctrl+Shift+1`..`0` | add or remove it from the window |
| `Mod+Right` / `Mod+Left` | next / previous workspace |
| `Mod+Shift+Right` / `Mod+Shift+Left` | move the window to the next / previous |
| `Mod+a` / `Mod+Shift+a` | show all / put the window on all |
| `Mod+Ctrl+arrows` / `Mod+Ctrl+Shift+arrows` | move / resize a floating window |
| `Mod+,` / `Mod+.` and with Shift | focus / move to the output left / right |
| `Mod+F1` | show the bindings in effect (see 16) |
| `Mod+Shift+r` / `Mod+Esc` | reload the configuration / quit |

Hardware keys (no modifier, also while the screen is locked, `bindl` in the configuration):
`XF86AudioRaiseVolume` / `LowerVolume` / `Mute` / `MicMute` (`pactl`), `XF86AudioPlay` / `Pause` /
`Next` / `Prev` / `Stop` (`playerctl`), `XF86MonBrightnessUp` / `Down` (`brightnessctl`: +10% / 10%-).
`F23` (the Fn key of some keyboards) is bound to the action `none`, which swallows it, so
applications never see it (terminals would print `386u`). `unbind` gives any of them back.

Mouse: `Mod`+left drag moves, `Mod`+right drag resizes, `Mod`+middle toggles
floating, `Mod+Shift`+left drags to rearrange.

## 12. Panels, launchers, wallpapers (layer shell)

- Support wlr-layer-shell: background, bottom, top and overlay layers, anchors,
  margins, keyboard interactivity, popups, per output.
- A surface that reserves space (exclusive zone) shrinks the usable area for tiling,
  from the outside in. **The reservation must be applied when the surface is
  mapped**, and again when it changes or goes away, or windows will be laid out
  under the panel.
- Overlay and top surfaces that take keyboard focus are given it (see 7).

## 13. Integration with bars and window lists

### Workspaces (ext-workspace)

- One workspace **group** per output (with that output attached) and ten
  **workspaces** named "1".."10" in it. State: **active** if shown on that output,
  **urgent** if one of its windows is urgent, **hidden** if it is neither shown nor
  holds a window (so a bar lists only the workspaces in use). Capabilities:
  activate and deactivate.
- *Activate* shows that workspace alone on that output and focuses it.
  *Deactivate* hides it if other workspaces stay shown.
- The state is updated whenever it changes (shown set, window moved, opened or
  closed, urgency).

### Window list (wlr-foreign-toplevel-management)

- One handle per tiled or floating window (not for popups): title, app id, whether it is focused, fullscreen, and its output. Kept
  up to date, removed when the window closes.
- *Activate* shows the window's workspaces on its output and focuses it. *Close*
  closes it. Other requests are ignored.

## 14. Other protocols and window rules

Beyond the above: xdg-shell, xdg-decoration (server-side wherever the window
accepts it; the window bars are drawn only then) and the older server-decoration,
xdg-activation, ext-session-lock (screen lockers: while locked only the lock
surfaces get input and the windows are hidden), idle-notify and idle-inhibit (an
inhibitor counts only while its surface is visible), cursor-shape, data-device,
primary-selection, data-control, screencopy, export-dmabuf, single-pixel-buffer,
viewporter, fractional-scale, presentation-time, gamma control, virtual-keyboard,
xdg-output and output-management.

**Window rules**: every matching rule applies, in order, when the window first
appears. A rule matches a **substring of the app id** and/or of the **title** and
may set: **floating** yes/no, **bar** yes/no (our title bar on that window or not, over
what it asked for and over `bars_always`), the **workspaces** (1..10) and the **output** (by
number, -1 = the focused one).

## 15. Configuration

Small on purpose. Everything has a default, so no file is needed, and the settings
are the ones the other pac programs share plus a few for a window manager.

```
# look: the same in all the pac tools
contrast = normal            # normal, or high (black and white, nothing dimmed)
icons = auto                 # auto, theme, or 0 for none (theme is accepted as a name too)
text_scale = 1               # 0.5 to 2.5
# font = /usr/share/fonts/TTF/MyFont.ttf

# windows
window_bars = true           # icon, title and close button on every window
bars_always = false          # true: also on windows that did not ask for one
accent = #3b82f6             # focus color, drag preview
border_width = 2             # 0 to 16
gap = 6                      # 0 to 100
focus_follows_mouse = true
children_modal = false       # true: every window with a parent is modal
notify_on_reload = true    # a low-urgency notification after a successful reload

# keys and programs
mod = super                  # super, alt, ctrl or shift
terminal = auto              # a command, or the first of foot, kitty, alacritty, ... found
launcher = auto              # a command, or the first of pacmenu, rofi, fuzzel, wmenu, ... found
logout = auto                # a command, or "auto": pacland quits (no default key; bind it with `logout`)
shutdown = auto              # a command, or the first of systemctl poweroff, loginctl poweroff, poweroff found (`shutdown`)
restart = auto               # a command, or the first of systemctl reboot, loginctl reboot, reboot found (`restart`)
notifications_history = auto # a command, or the first of makoctl restore, dunstctl history-pop, swaync-client -t found (`notifications-history`)

# keyboard, pointer
xkb_layout =                 # xkb_variant, xkb_options
repeat_rate = 25
repeat_delay = 600
tap_to_click = true
natural_scrolling = false
disable_while_typing = true
left_handed = false
cursor_size = 24
pointer_speed = 0            # -1 to 1

# lists (each line adds)
# output = name=eDP-1 scale=2
# startup = pacbar          # nothing runs unless listed; "startup = none" forgets the earlier lines
# rule = id=firefox workspaces=2
# bind = mod+Return exec foot
# mousebind = mod+left drag-move
# unbind = mod+F4
```

- A text file of `key = value` lines; `#` starts a comment; blank lines are ignored.
  `output`, `rule`, `bind`, `mousebind` and `unbind` repeat and add to lists; every
  other setting is overwritten by the last line.
- Search order, as in the other pac tools: `SYSCONFDIR/pac/<name>.conf`, then
  `$XDG_CONFIG_HOME/pac/<name>.conf` (or `~/.config/pac/...`), then `<name>.conf` in
  the current folder, each overriding the earlier. `--config FILE` reads only FILE. A
  file is used only if the user (or root) owns it and nobody else can write to it
  (it can run commands); otherwise it is ignored with a message saying why.
- A bad line is reported (file, line, reason) and skipped, never fatal. Unknown
  setting or action names get a "did you mean" hint. Numbers have ranges. Warn when
  a bound command is not found, and when no key is bound to `quit`.
- `--check` validates, prints every problem and exits non-zero on errors.
- **Reload** (the `reload` action, SIGHUP): bindings, rules, colors, bars, gap and
  borders must apply at once; output lines and keyboard/touchpad settings may apply
  only to outputs and devices that appear later. A failed reload keeps the old
  configuration and shows a notification (`notify-send` if present, also for
  problems at start).
- **Two presets**, documented as comments in the shipped file:
  *accessibility*: `contrast = high`, `text_scale = 1.5` or more, bars on;
  *low memory*: `window_bars = false`, `icons = 0`, and nothing else.

## 16. Command line, startup, exit and discoverability

- **Startup commands**: when pacland starts it runs the commands of the `startup`
  list, each with `/bin/sh -c` as a child that gets a SIGTERM at exit. The list is empty
  by default. Each `startup = COMMAND` line adds a command; `startup = none`
  forgets the commands so far. A command that is not
  installed just fails; reloading the configuration does not run them again.
- Options: `--config FILE`, `-m MOD`, `-s COMMAND` (one more startup command, run
  besides the configured ones), `--check`, `--keys`,
  `-v` (version), `-h`. Short forms `-c` and `-t` for the first and the check are
  welcome.
- `--keys` prints the bindings in effect, grouped and in plain words, and exits;
  the default `Mod+F1` runs the terminal with it, so a newcomer can see every
  shortcut. The man page has the same table.
- Information about the layout, the focused window and the workspaces may also be
  written as text lines to the standard input of each startup command (optional; bars that
  use section 13 do not need it); a command that does not read it must be able to
  close it without hanging the compositor.
- Spawned programs get a clean signal mask and are reaped.
- **Exit** (the action or a signal): first ask every window to close and keep
  serving for up to 2 seconds until they are gone; then terminate the startup
  commands and clean up in an order that does not touch objects the library has
  already freed. It must not crash on exit, on output removal or when the last
  window closes.

## 17. Resource goals

Measured in a headless run with the software renderer and the default settings:
the compositor's own heap (not shared libraries, not clients' buffers) at most about
3 MB idle, and growing by at most about 200 KB per window, window bar included. After
opening and closing windows a hundred times it returns to the same value. Startup
to first frame under about 100 ms. Idle CPU is zero. With `window_bars = false` and
`icons = 0` no bar, icon or font data is loaded.

## 18. Acceptance checks

By tests where possible, by running nested otherwise:

1. Three tiled windows with the defaults: three equal columns, the gap between and
   around them.
2. Opening and closing windows 100 times leaves memory unchanged (section 17).
3. A panel with an exclusive zone, started before or after the windows, always
   leaves them clear of it.
4. A new tiled window is never visible at a wrong size, not even for one frame.
5. Dragging an edge between two windows changes the sizes of those two windows and
   no others.
6. Drag-rearrange to each of the four zones and the middle (from a bar and from the
   modifier + shift drag) gives the result in section 6, and the preview shows it.
7. Every workspace 1..10 is reachable by its digit key; `workspace next` from 10
   shows 1; `move-to-workspace next` takes the window and the view with it.
8. A floating window can be moved and resized by mouse, by bar drag and by key, and
   cannot be put out of reach of the pointer.
9. With `window_bars = true`, a window shows icon, title and a working close button,
   a drag on the bar moves or rearranges it, a double click toggles floating; with
   `false` nothing of this exists.
10. `mod = alt`, `-m alt` and the nested default each move every default binding to
    Alt, and nothing else uses Super then.
11. A bar using ext-workspace lists only the workspaces in use, marks the shown
    ones, and switches workspace on click; a launcher using the window list sees
    every window and can focus and close them.
12. An invalid configuration produces a report and a notification and never stops
    the compositor; `--check` lists every problem; reload applies what it says.
13. With a lock screen running, nothing but its surfaces gets input.
14. Quitting with windows open closes them first and exits with status 0.
15. With `contrast = high` and `text_scale = 2`, everything remains legible and
    usable.
