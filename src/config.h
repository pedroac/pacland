/* The configuration: defaults, parsing, validation. No Wayland in here, so it can be
 * unit-tested on its own. */
#ifndef CONFIG_H
#define CONFIG_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "tunables.h"

#define WS_ALL_MASK ((1u << WS_COUNT) - 1)

enum modifier { MOD_SUPER, MOD_ALT, MOD_CTRL, MOD_SHIFT };

/* Bits of a binding's modifier mask. MODB_MOD stands for the configurable modifier. */
enum { MODB_SHIFT = 1, MODB_CTRL = 2, MODB_ALT = 4, MODB_SUPER = 8, MODB_MOD = 16 };

enum action_type {
    ACT_NONE,
    ACT_EXEC, ACT_TERMINAL, ACT_LAUNCHER, ACT_BROWSER, ACT_FILEMANAGER, ACT_LOCKER, ACT_LOGOUT, ACT_SHUTDOWN, ACT_RESTART,
    ACT_NOTIFICATIONS_HISTORY, ACT_KEYS, ACT_KEY,
    ACT_FOCUS, ACT_SWAP, ACT_PROMOTE,
    ACT_WORKSPACE, ACT_WORKSPACE_TOGGLE, ACT_MOVE_TO_WORKSPACE, ACT_WINDOW_WORKSPACE_TOGGLE,
    ACT_CLOSE, ACT_LAYOUT, ACT_FLOAT, ACT_FULLSCREEN, ACT_SIZE_PRESET,
    ACT_MOVE, ACT_RESIZE,
    ACT_FOCUS_OUTPUT, ACT_MOVE_TO_OUTPUT,
    ACT_RELOAD, ACT_QUIT, ACT_VT, ACT_MAGNIFY,
    ACT_DRAG_MOVE, ACT_DRAG_RESIZE, ACT_DRAG_REARRANGE,
    ACT_COUNT
};

enum direction { DIR_LEFT, DIR_RIGHT, DIR_UP, DIR_DOWN };
enum layout_kind { LAYOUT_TILE, LAYOUT_FLOATING, LAYOUT_MONOCLE, LAYOUT_PREVIOUS, LAYOUT_TOGGLE };

/* Special workspace arguments (1..10 are the workspaces themselves). */
enum { WSARG_ALL = -1, WSARG_NEXT = -2, WSARG_PREV = -3, WSARG_PREVIOUS = -4 };

struct action {
    enum action_type type;
    int i;          /* direction, +-1, workspace, count, layout, vt, magnify (0 in, 1 out, 2 off) */
    bool absolute;  /* focus: by direction */
    char *s;        /* command */
    unsigned key_mods;   /* key: the chord sent to the focused window (MODB_*) */
    uint32_t key_sym;
};

struct binding {
    unsigned mods;      /* MODB_* */
    uint32_t keysym;    /* keys; for mouse bindings the button (BTN_LEFT...) */
    bool locked;        /* also works while the screen is locked (bindl; the media keys) */
    struct action act;
};

struct output_rule {
    char *name;          /* substring of the output name; NULL = default for the others */
    double scale;        /* 0 = unset */
    int transform;       /* WL_OUTPUT_TRANSFORM_* value, or -1 = unset */
    int x, y;            /* -1 = automatic */
    int mode_w, mode_h;  /* the size of the picture, 0 = the one the monitor likes best */
    int mode_refresh;    /* mHz, 0 = the best of that size */
};

struct window_rule {
    char *id, *title;    /* substrings; NULL = not tested */
    int floating;        /* -1 unset, 0, 1 */
    int bar;             /* -1 unset, 0, 1: our title bar, whatever the window asked for */
    unsigned workspaces; /* 0 = unset, else a mask */
    int output;          /* -2 unset, -1 focused, else index */
};

enum contrast { CONTRAST_NORMAL, CONTRAST_HIGH };
/* The shared "resources" levels (pac.conf): each higher level does no less than the one before. */
enum resources { RESOURCES_NORMAL, RESOURCES_LOW, RESOURCES_MINIMAL };
enum icons_mode { ICONS_AUTO, ICONS_THEME, ICONS_NONE };

/* One entry of size_presets: a name and a size in the screen's pixels (1920x1080), or only a shape (16:9).
 * `builtin`: a default one, whose name is translated when shown. */
struct size_preset { int w, h; bool ratio, builtin; char name[SIZE_PRESET_NAME_MAX]; };

struct config {
    enum contrast contrast;
    enum icons_mode icons;
    double text_scale;
    char *font;
    char *language;             /* the language of the texts, e.g. pt or pt_BR; NULL: the environment's */

    struct size_preset presets[SIZE_PRESETS_MAX]; size_t n_presets;   /* the sizes "size-preset" steps through */
    bool window_bars;
    bool bars_always;           /* a bar also on windows that did not ask for one (they may draw their own too) */
    uint32_t accent;            /* 0xRRGGBB */
    int border_width, gap;
    bool focus_follows_mouse;
    bool notify_on_reload;      /* a low-urgency notification after a successful reload */
    enum resources resources;   /* low or minimal: fewer extras (no dimming of held windows) */
    bool children_modal;        /* every window with a parent window is modal, not only the ones that say so */

    enum modifier mod;
    bool mod_set;               /* set explicitly (file or command line) */
    char *terminal, *launcher, *browser, *filemanager, *locker, *bar, *polyauth;
    char *askpass;              /* asks for SSH's and sudo's passwords: "auto", "none" or a program */
    bool askpass_in_terminal;   /* also when SSH is run in a terminal (SSH_ASKPASS_REQUIRE=prefer) */
    char *ssh_agent;            /* SSH_AUTH_SOCK: "auto", "none" or the socket */
    char *logout, *shutdown, *restart, *notifications_history;
    char *empty_workspace_menu; /* opened when an empty workspace is shown, closed when one with windows is: "none", "launcher" or a command */
    bool mod_opens_launcher;    /* releasing the modifier key, pressed alone, opens the launcher */

    char *xkb_layout, *xkb_variant, *xkb_options;
    int repeat_rate, repeat_delay;
    double magnifier_step, magnifier_max;   /* each zoom step, and the most it zooms (magnify.h) */
    int slow_keys, bounce_keys; /* ms, 0 = off (keyfilter.h) */
    bool sticky_keys;           /* a tapped Shift, Ctrl, Alt or logo key stays for the next key */
    bool tap_to_click, natural_scrolling, disable_while_typing, left_handed;
    double pointer_speed;
    /* graphics tablets (tablet.h) */
    char *tablet_output;        /* all of a tablet is mapped to the output whose name has this in it; "" = all outputs */
    bool tablet_keep_ratio;     /* only the part of the tablet that has the shape of the output is used */
    bool tablet_left_handed;    /* the tablet is turned 180 degrees */
    double tablet_pressure;     /* TABLET_PRESSURE_MIN to TABLET_PRESSURE_MAX, 0 = as the tablet sends it */
    int pen_button_lower, pen_button_upper;   /* enum pen_button: what the pen's side buttons do for a client without tablet support */
    char *cursor_theme;         /* "" = the system default */
    int cursor_size;

    struct output_rule *outputs; size_t n_outputs;
    struct window_rule *rules;   size_t n_rules;
    struct binding *binds;       size_t n_binds;
    struct binding *mbinds;      size_t n_mbinds;
    struct binding *pbinds;      size_t n_pbinds;      /* the buttons of a tablet pad: keysym is the number, from 1 */
    char **startup;              size_t n_startup;     /* commands to run when pacland starts */
    char **env;                  size_t n_env;         /* "NAME=value", not expanded: for the programs pacland starts */
};

/* Called for each problem. `file` may be NULL, `line` 0 when not about a line. */
typedef void (*config_report_fn)(void *ud, const char *file, int line, const char *msg, bool is_error);

struct config_diag {
    config_report_fn fn;
    void *ud;
    int errors, warnings;
};

void config_init(struct config *c);              /* the defaults, bindings included */
void config_free(struct config *c);
/* Parse text (one "key = value" per line) onto c. */
void config_parse_text(struct config *c, const char *text, const char *file, struct config_diag *d);
/* Read one file if it is safe to use; returns false if it was not used. */
bool config_read_file(struct config *c, const char *path, struct config_diag *d);
/* The usual search order, or only `explicit_path` when given. */
void config_load(struct config *c, const char *explicit_path, const char *sysconfdir, struct config_diag *d);
/* Checks that need the system: bound commands exist, quit is bound. */
void config_validate(struct config *c, struct config_diag *d);

/* The value of an "env" line with $NAME and ${NAME} taken from the environment ("" when unset) and
 * "$$" as "$"; any other "$" stays. malloc'd; NULL if a "${" has no name or no "}". */
char *config_expand_env(const char *value);

/* The variables the askpass and ssh_agent settings give, from the environment as it is now: "auto"
 * keeps what the session already has. Fills `out` with up to AUTH_ENV_MAX malloc'd "NAME=value" (not
 * to be expanded) and returns how many. */
#define AUTH_ENV_MAX 4
size_t config_auth_env(const struct config *c, char *out[AUTH_ENV_MAX]);

bool config_parse_modifier(const char *s, enum modifier *out);
/* Resolve MODB_MOD into a real modifier bit. */
unsigned config_resolve_mods(const struct config *c, unsigned mods);
/* The terminal, launcher, browser, file manager, locker and bar actually used ("auto" resolved by searching $PATH); malloc'd or NULL. */
char *config_terminal(const struct config *c);
char *config_launcher(const struct config *c);
char *config_empty_workspace_menu(const struct config *c);   /* the command, or NULL for none */
char *config_browser(const struct config *c);
char *config_filemanager(const struct config *c);
char *config_locker(const struct config *c);
char *config_bar(const struct config *c);        /* also NULL for "none" */
char *config_polyauth(const struct config *c);   /* the polkit agent; also NULL for "none" */
/* The commands of logout, shutdown, restart and notifications_history ("auto" resolved by searching $PATH); malloc'd or NULL.
 * Logout is NULL for "auto" as well: pacland itself is the session, so the action quits it. */
char *config_logout(const struct config *c);
char *config_shutdown(const struct config *c);
char *config_restart(const struct config *c);
char *config_notifications_history(const struct config *c);

bool config_parse_action(const char *text, bool mouse, struct action *out, char *err, size_t errsz);
bool config_parse_binding(const char *text, bool mouse, struct binding *out, char *err, size_t errsz);
void action_free(struct action *a);

/* Plain words for an action ("Focus the next window"), and a grouped listing of all bindings. */
void action_describe(const struct action *a, char *buf, size_t size);
void config_print_keys(const struct config *c, void *file /* FILE* */);

/* Every key the file may set, for the test that keeps pacland.conf complete. */
const char *const *config_keys(size_t *count);

/* "Did you mean" helper: the closest of list[] to word, or NULL. */
const char *config_suggest(const char *word, const char *const *list, size_t n);

#endif
