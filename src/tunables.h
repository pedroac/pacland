#ifndef PACLAND_TUNABLES_H
#define PACLAND_TUNABLES_H
/* Everything in pacland that a person may want to change: sizes, limits, timings and defaults. Each can
 * be set when building, without editing a file:
 *
 *     make CFLAGS="-O2 -DNAME=value"
 *
 * Build every file with the same values. A value that would make the code unsafe or useless is
 * refused by the checks at the end of this file, at build time. */

/* ---- actions.c ---- */
/* Move step. The reason for this default is not written down yet. */
#ifndef MOVE_STEP
#define MOVE_STEP 24
#endif

/* ---- bar.c ---- */
/* Bar base height. The reason for this default is not written down yet. */
#ifndef BAR_BASE_HEIGHT
#define BAR_BASE_HEIGHT 28
#endif
/* How many freed bar pixel blocks are kept for the next draw, so a resize does not allocate and free one a frame. */
#ifndef BAR_POOL
#define BAR_POOL 8
#endif
/* The most bytes the kept blocks may hold together: a few windows' bars at a high scale are already megabytes. */
#ifndef BAR_POOL_BYTES
#define BAR_POOL_BYTES (1u << 20)
#endif
/* Icon cache. The reason for this default is not written down yet. */
#ifndef ICON_CACHE
#define ICON_CACHE 24
#endif

/* ---- theme.c ---- */
/* Windows of one program (the same Wayland client) share a hue of their own, found by turning the accent's hue,
 * with its saturation and brightness kept, so none draws more attention than another. The golden angle keeps
 * the hues of successive groups far apart. An unfocused window of a group shows its hue as this share of
 * its dark gray (a window alone has 0.12 of the accent). */
#ifndef GROUP_HUE_STEP
#define GROUP_HUE_STEP 137.508f
#endif
#ifndef GROUP_TINT
#define GROUP_TINT 0.30f
#endif

/* ---- config.c ---- */
/* A configuration is a few kilobytes; more is a mistake */
#ifndef CONFIG_MAX
#define CONFIG_MAX (1 << 20)
#endif

/* The ranges and defaults of the settings in config.c. */
#ifndef TEXT_SCALE_MIN
#define TEXT_SCALE_MIN 0.5
#endif
#ifndef TEXT_SCALE_MAX
#define TEXT_SCALE_MAX 2.5
#endif
#ifndef TEXT_SCALE_DEFAULT
#define TEXT_SCALE_DEFAULT 1.0
#endif
#ifndef BORDER_WIDTH_MAX
#define BORDER_WIDTH_MAX 16
#endif
#ifndef BORDER_WIDTH_DEFAULT
#define BORDER_WIDTH_DEFAULT 2
#endif
#ifndef GAP_MAX
#define GAP_MAX 100
#endif
#ifndef GAP_DEFAULT
#define GAP_DEFAULT 6
#endif
#ifndef REPEAT_RATE_MIN
#define REPEAT_RATE_MIN 1
#endif
#ifndef REPEAT_RATE_MAX
#define REPEAT_RATE_MAX 200
#endif
#ifndef REPEAT_RATE_DEFAULT
#define REPEAT_RATE_DEFAULT 25
#endif
#ifndef REPEAT_DELAY_MIN
#define REPEAT_DELAY_MIN 50
#endif
#ifndef REPEAT_DELAY_MAX
#define REPEAT_DELAY_MAX 5000
#endif
#ifndef REPEAT_DELAY_DEFAULT
#define REPEAT_DELAY_DEFAULT 600
#endif
#ifndef POINTER_SPEED_MIN
#define POINTER_SPEED_MIN -1.0
#endif
#ifndef POINTER_SPEED_MAX
#define POINTER_SPEED_MAX 1.0
#endif
#ifndef POINTER_SPEED_DEFAULT
#define POINTER_SPEED_DEFAULT 0.0
#endif
/* The curve of a pen's pressure: -1 (softer: a light touch counts for more) to 1 (firmer). */
#ifndef TABLET_PRESSURE_MIN
#define TABLET_PRESSURE_MIN -1.0
#endif
#ifndef TABLET_PRESSURE_MAX
#define TABLET_PRESSURE_MAX 1.0
#endif
/* The groups of a tablet pad whose mode is followed (a pad has one to three: the keys, a ring, a strip). */
#ifndef PAD_GROUPS_MAX
#define PAD_GROUPS_MAX 8
#endif
#ifndef CURSOR_SIZE_MIN
#define CURSOR_SIZE_MIN 8
#endif
#ifndef CURSOR_SIZE_MAX
#define CURSOR_SIZE_MAX 256
#endif
#ifndef CURSOR_SIZE_DEFAULT
#define CURSOR_SIZE_DEFAULT 24
#endif
/* Keyboard help (keyfilter.c), in milliseconds: a key held at least slow_keys counts; a key pressed again within
 * bounce_keys of its release does not. 0 is off. Past two seconds a keyboard is not usable, and nothing needs it. */
#ifndef KEY_FILTER_MAX_MS
#define KEY_FILTER_MAX_MS 2000
#endif

/* The screen magnifier (magnify.c): the step of each zoom in or out, and the most it zooms, in times the normal size. */
#ifndef MAGNIFIER_STEP_MIN
#define MAGNIFIER_STEP_MIN 0.1
#endif
#ifndef MAGNIFIER_STEP_MAX
#define MAGNIFIER_STEP_MAX 2.0
#endif
#ifndef MAGNIFIER_STEP_DEFAULT
#define MAGNIFIER_STEP_DEFAULT 0.5
#endif
#ifndef MAGNIFIER_MAX_MIN
#define MAGNIFIER_MAX_MIN 1.5
#endif
#ifndef MAGNIFIER_MAX_MAX
#define MAGNIFIER_MAX_MAX 16.0
#endif
#ifndef MAGNIFIER_MAX_DEFAULT
#define MAGNIFIER_MAX_DEFAULT 8.0
#endif

#ifndef ACCENT_DEFAULT
#define ACCENT_DEFAULT 0x3b82f6
#endif

/* ---- config.h ---- */
/* Ws count. The reason for this default is not written down yet. */
#ifndef WS_COUNT
#define WS_COUNT 10
#endif
#define TREE_SAVED 16           /* layouts of workspaces left that an output remembers */

/* ---- winws.c ---- */
/* How many pac-window-workspaces objects one client may have for one window. A panel needs one; a few more
 * allow for a reconnect or a second view of the window. The limit keeps a client from filling memory. */
#ifndef WINDOW_WS_MAX
#define WINDOW_WS_MAX 4
#endif

/* ---- config.c ---- */
/* The most sizes size_presets may list; more than anyone would step through with one key. */
#ifndef SIZE_PRESETS_MAX
#define SIZE_PRESETS_MAX 16
#endif
/* The room for the name of a preset, in bytes, the ending zero included. */
#ifndef SIZE_PRESET_NAME_MAX
#define SIZE_PRESET_NAME_MAX 48
#endif
/* A preset that is resized gets a size of exactly its shape if that keeps at least this part of the
 * largest size that fits; otherwise the largest, rounded to whole pixels. */
#ifndef PRESET_EXACT_MIN
#define PRESET_EXACT_MIN 0.95
#endif
/* How long the name and size of a preset stay in the middle of the window, in milliseconds. */
#ifndef SIZE_LABEL_MS
#define SIZE_LABEL_MS 1500
#endif
/* The height of the name's letters in that label, in pixels at text_scale 1; the size below is smaller. */
#ifndef SIZE_LABEL_TEXT
#define SIZE_LABEL_TEXT 24
#endif
/* The largest width or height, or term of a ratio, of a preset: the largest output mode accepted. */
#ifndef SIZE_PRESET_LIMIT
#define SIZE_PRESET_LIMIT 16384
#endif

/* ---- input.c ---- */
/* Double click ms (milliseconds). The reason for this default is not written down yet. */
#ifndef DOUBLE_CLICK_MS
#define DOUBLE_CLICK_MS 400
#endif
/* Min resize w. The reason for this default is not written down yet. */
#ifndef MIN_RESIZE_W
#define MIN_RESIZE_W 120
#endif

/* ---- layer.c ---- */
/* How long a workspace must stay empty before the empty-workspace menu opens (ms), so that passing
 * through empty workspaces opens nothing. */
#ifndef EMPTY_MENU_DELAY_MS
#define EMPTY_MENU_DELAY_MS 150
#endif
/* The same after the last window closes. Longer, as a program may be replacing its window (Firefox closes
 * its profile picker before it opens the browser). */
#ifndef EMPTY_MENU_CLOSE_DELAY_MS
#define EMPTY_MENU_CLOSE_DELAY_MS 1500
#endif

/* ---- server.c ---- */
/* Quit grace ms (milliseconds). The reason for this default is not written down yet. */
#ifndef QUIT_GRACE_MS
#define QUIT_GRACE_MS 2000
#endif

/* ---- tiling.c ---- */
/* Wait ms (milliseconds). The reason for this default is not written down yet. */
#ifndef WAIT_MS
#define WAIT_MS 250
#endif
/* The dark line outside the border of a floating window: one pixel, as thin as a line can be. */
#ifndef OUTLINE_WIDTH
#define OUTLINE_WIDTH 1
#endif
/* How dark a window held by a modal window is shaded, in percent (not with contrast = high). */
#ifndef DIM_PERCENT
#define DIM_PERCENT 40
#endif
/* Grab extra. The reason for this default is not written down yet. */
#ifndef GRAB_EXTRA
#define GRAB_EXTRA 3
#endif

/* ---- view.c ---- */
/* Min reachable. The reason for this default is not written down yet. */
#ifndef MIN_REACHABLE
#define MIN_REACHABLE 48
#endif

/* A zero or negative limit would make the code unsafe or useless. */
_Static_assert(MOVE_STEP > 0, "MOVE_STEP must be positive");
_Static_assert(BAR_BASE_HEIGHT > 0, "BAR_BASE_HEIGHT must be positive");
_Static_assert(GROUP_TINT >= 0.12f && GROUP_TINT <= 1, "GROUP_TINT must be from 0.12 to 1");
_Static_assert(BAR_POOL > 0, "BAR_POOL must be positive");
_Static_assert(ICON_CACHE > 0, "ICON_CACHE must be positive");
_Static_assert(CONFIG_MAX > 0, "CONFIG_MAX must be positive");
_Static_assert(TEXT_SCALE_MIN > 0 && TEXT_SCALE_MAX > TEXT_SCALE_MIN, "the text scale range is wrong");
_Static_assert(BORDER_WIDTH_MAX >= 0 && GAP_MAX >= 0, "a size limit is negative");
_Static_assert(REPEAT_RATE_MIN > 0 && REPEAT_RATE_MAX >= REPEAT_RATE_MIN, "the repeat rate range is wrong");
_Static_assert(REPEAT_DELAY_MIN > 0 && REPEAT_DELAY_MAX >= REPEAT_DELAY_MIN, "the repeat delay range is wrong");
_Static_assert(KEY_FILTER_MAX_MS > 0 && KEY_FILTER_MAX_MS <= 60000, "the key filter limit is wrong");
_Static_assert(MAGNIFIER_STEP_MIN > 0 && MAGNIFIER_STEP_MAX >= MAGNIFIER_STEP_MIN && MAGNIFIER_STEP_DEFAULT >= MAGNIFIER_STEP_MIN
               && MAGNIFIER_STEP_DEFAULT <= MAGNIFIER_STEP_MAX, "the magnifier step range is wrong");
_Static_assert(MAGNIFIER_MAX_MIN > 1 && MAGNIFIER_MAX_MAX >= MAGNIFIER_MAX_MIN && MAGNIFIER_MAX_DEFAULT >= MAGNIFIER_MAX_MIN
               && MAGNIFIER_MAX_DEFAULT <= MAGNIFIER_MAX_MAX, "the magnifier limit range is wrong");
_Static_assert(CURSOR_SIZE_MIN > 0 && CURSOR_SIZE_MAX >= CURSOR_SIZE_MIN, "the cursor size range is wrong");
_Static_assert(WINDOW_WS_MAX > 0, "WINDOW_WS_MAX must be positive");
_Static_assert(WS_COUNT > 0, "WS_COUNT must be positive");
_Static_assert(DOUBLE_CLICK_MS > 0, "DOUBLE_CLICK_MS must be positive");
_Static_assert(SIZE_PRESETS_MAX >= 3, "SIZE_PRESETS_MAX must hold the three default presets");
_Static_assert(SIZE_PRESET_NAME_MAX >= 24, "SIZE_PRESET_NAME_MAX must hold the default names");
_Static_assert(PRESET_EXACT_MIN > 0 && PRESET_EXACT_MIN <= 1, "a part of the largest size");
_Static_assert(SIZE_LABEL_MS > 0 && SIZE_LABEL_TEXT >= 8, "the size label must be seen");
_Static_assert(SIZE_PRESET_LIMIT >= 1920, "SIZE_PRESET_LIMIT must allow the default presets");
_Static_assert(MIN_RESIZE_W > 0, "MIN_RESIZE_W must be positive");
_Static_assert(QUIT_GRACE_MS > 0, "QUIT_GRACE_MS must be positive");
_Static_assert(EMPTY_MENU_DELAY_MS > 0, "EMPTY_MENU_DELAY_MS must be positive");
_Static_assert(EMPTY_MENU_CLOSE_DELAY_MS > 0, "EMPTY_MENU_CLOSE_DELAY_MS must be positive");
_Static_assert(WAIT_MS > 0, "WAIT_MS must be positive");
_Static_assert(GRAB_EXTRA > 0, "GRAB_EXTRA must be positive");
_Static_assert(OUTLINE_WIDTH > 0, "OUTLINE_WIDTH must be positive");
_Static_assert(DIM_PERCENT >= 0 && DIM_PERCENT <= 90, "DIM_PERCENT must be 0 to 90");
_Static_assert(MIN_REACHABLE > 0, "MIN_REACHABLE must be positive");

#endif
