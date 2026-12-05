# pacland

![Screenshot](docs/screenshot.png)

**A tiling Wayland compositor that is ready to use before you configure it.**

Windows arrange themselves, the keyboard does the work, and the mouse still works the way you
expect. It sleeps when nothing happens: no polling, no animations, no redrawing unless something
changed.

## Is it for you?

pacland may suit you if you want:

- **Tiling without a setup weekend.** The defaults are meant to look good and make sense, and the
  configuration is a plain `key = value` file.
- **A mouse that still works.** Window bars with a close button; drag to move, swap and resize.
- **A quiet, lean desktop**, built on a fork of wlroots, with ten workspaces per monitor, and
  floating and monocle layouts when tiling is not what you need.
- **Accessibility built in:** high contrast, larger text, sticky, slow and bounce keys, and a
  screen magnifier.
- **Your usual programs:** panels, launchers, wallpapers, screen lockers and screen capture, plus
  X11 programs through Xwayland.

Look elsewhere if you want animations and visual effects, or an operating system other than Linux.
This is a young project (version 0.1.0), [tried only on Arch Linux](docs/platform.md).

## Install

You need a C compiler, make, `pkg-config` and the development files of wayland, wayland-protocols,
xkbcommon, libinput, cairo, freetype and xcb (`xcb`, `xcb-icccm`, `xcb-ewmh`), plus gettext.

First [pacwl](https://github.com/pedroac/pacwl), the fork of wlroots that pacland uses (its README
lists what it needs):

```sh
git clone https://github.com/pedroac/pacwl
make -C pacwl && sudo make -C pacwl install
```

Then pacland, next to the code shared by the pac tools:

```sh
git clone https://github.com/pedroac/pacommon
git clone https://github.com/pedroac/pacland
cd pacland
make && sudo make install
```

Build options, all on by default: `XWAYLAND=0`, `I18N=0` and `SVG=0` leave out X11 support,
translations and SVG icons. More in [Building and installing](docs/building.md).

## First steps

Choose **pacland** in your login screen, or run `pacland` from a virtual terminal. To try it first,
run it inside your current Wayland session: it opens in a window and uses **Alt** instead of Super.

| Keys | |
|---|---|
| `Super+F1` | show all shortcuts |
| `Super+t` | terminal |
| `Super+d` | launcher |
| `Super+Tab` | next window |
| `Super+1` … `Super+0` | workspaces |
| `Super+space` | float or tile the window |
| `Super+F4` | close the window |
| `Ctrl+Alt+BackSpace` | quit |

pacland uses the terminal, launcher and browser it finds installed. The installed configuration also
binds `Super+Return` to `kitty` and `Super+Escape` to [pacout](https://github.com/pedroac/pacout),
and starts no panel: [see how to change that](docs/usage.md#the-shipped-configuration).

To make it yours, put your settings in `~/.config/pac/pacland.conf`; the example
[`pacland.conf`](pacland.conf) describes every one. Check it with `pacland --check` and reload with `Super+Shift+r`.

## Documentation

- [Using pacland](docs/usage.md): mouse, keyboard, workspaces, accessibility, panels
- [Building and installing](docs/building.md): dependencies, options, installed files
- [Platform support, size and known limits](docs/platform.md)
- `man pacland` ([source](pacland.1)): command-line options, signals, files
- [Development](docs/development.md) and [Decisions](docs/decisions.md): source, tests, and why
- [Contributing](CONTRIBUTING.md): contributions, forks and alternatives are welcome

pacland is part of the pac family, with [pacbar](https://github.com/pedroac/pacbar),
[pacmenu](https://github.com/pedroac/pacmenu) and others; none of them is required.

## Privacy

No telemetry. pacland reads its configuration and the system's desktop and icon files. The one file
it writes is a small state file for bars and scripts in `$XDG_RUNTIME_DIR` (layout, shown
workspaces, title of the focused window), removed when it exits.

## License and disclaimer

[MIT](LICENSE). The software comes **as is, without warranty of any kind**: a compositor runs your
whole desktop, so try it before you rely on it.

### AI Assistance Disclosure

pacland was developed with AI tools: Claude (code generation), Dropstone (review and improvement),
and Gemini and ChatGPT (investigation), as
[the principles](https://github.com/pedroac/pacommon/blob/main/PRINCIPLES.md#ai-assisted-human-owned)
describe. They helped with design discussions, code, quality and security review, and
documentation. All code was reviewed, tested and curated by the human author.
