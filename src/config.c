#include "config.h"
#include "palette.h"
#include "tablet.h"
#include "config_file.h"
#include "i18n.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon.h>
#include "tunables.h"

/* ---- small helpers ---- */

static char *dupstr(const char *s) {
    char *p = strdup(s ? s : "");
    if (!p) abort();
    return p;
}

static void *grow(void *p, size_t *n, size_t size) {
    p = realloc(p, (*n + 1) * size);
    if (!p) abort();
    (*n)++;
    return p;
}

static char *trim(char *s) {
    while (isspace((unsigned char)*s)) s++;
    char *e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1])) *--e = 0;
    return s;
}

static void report(struct config_diag *d, const char *file, int line, bool err, const char *fmt, ...) {
    char msg[300];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    if (err) d->errors++; else d->warnings++;
    if (d->fn) d->fn(d->ud, file, line, msg, err);
}

static size_t edit_distance(const char *a, const char *b) {
    size_t la = strlen(a), lb = strlen(b);
    if (la > 40 || lb > 40) return 99;
    size_t row[42];
    for (size_t j = 0; j <= lb; j++) row[j] = j;
    for (size_t i = 1; i <= la; i++) {
        size_t prev = row[0];
        row[0] = i;
        for (size_t j = 1; j <= lb; j++) {
            size_t cur = row[j];
            size_t cost = a[i - 1] == b[j - 1] ? 0 : 1;
            size_t v = prev + cost;
            if (row[j] + 1 < v) v = row[j] + 1;
            if (row[j - 1] + 1 < v) v = row[j - 1] + 1;
            row[j] = v;
            prev = cur;
        }
    }
    return row[lb];
}

const char *config_suggest(const char *word, const char *const *list, size_t n) {
    const char *best = NULL;
    size_t bd = 3;
    for (size_t i = 0; i < n; i++) {
        size_t d = edit_distance(word, list[i]);
        if (d < bd) { bd = d; best = list[i]; }
    }
    return best;
}

/* Writes "<what> \"word\"" plus a "did you mean" hint when the list has a close match. */
static void unknown(char *err, size_t es, const char *what, const char *word, const char *const *list, size_t n) {
    const char *sug = config_suggest(word, list, n);
    if (sug) snprintf(err, es, "%s \"%s\" (did you mean \"%s\"?)", what, word, sug);
    else snprintf(err, es, "%s \"%s\"", what, word);
}

static bool parse_double(const char *s, double *out) {
    char *end;
    errno = 0;
    double v = strtod(s, &end);
    if (end == s || *end || errno || !isfinite(v)) return false;
    *out = v;
    return true;
}

static bool parse_int(const char *s, long *out) {
    char *end;
    errno = 0;
    long v = strtol(s, &end, 10);
    if (end == s || *end || errno) return false;
    *out = v;
    return true;
}

static bool parse_bool(const char *s, bool *out) { return pac_config_bool(s, out); }

static bool parse_color(const char *s, uint32_t *out) {
    uint8_t c[4];
    bool alpha;
    if (*s != '#' || !pac_hex_color(s, c, &alpha) || alpha) return false;   /* #rgb or #rrggbb */
    *out = (uint32_t)c[0] << 16 | (uint32_t)c[1] << 8 | c[2];
    return true;
}

bool config_parse_modifier(const char *s, enum modifier *out) {
    static const struct { const char *name; enum modifier mod; } names[] = {
        { "super", MOD_SUPER }, { "logo", MOD_SUPER }, { "win", MOD_SUPER },
        { "alt", MOD_ALT }, { "ctrl", MOD_CTRL }, { "control", MOD_CTRL }, { "shift", MOD_SHIFT },
    };
    for (size_t i = 0; i < sizeof names / sizeof *names; i++)
        if (!strcasecmp(s, names[i].name)) { *out = names[i].mod; return true; }
    return false;
}

unsigned config_resolve_mods(const struct config *c, unsigned mods) {
    if (mods & MODB_MOD) {
        mods &= ~(unsigned)MODB_MOD;
        switch (c->mod) {
        case MOD_SUPER: mods |= MODB_SUPER; break;
        case MOD_ALT: mods |= MODB_ALT; break;
        case MOD_CTRL: mods |= MODB_CTRL; break;
        case MOD_SHIFT: mods |= MODB_SHIFT; break;
        }
    }
    return mods;
}

/* ---- actions ---- */

enum argkind { A_NONE, A_STR, A_PN, A_WS, A_WS_MOVE, A_WSN, A_LAYOUT, A_DIR, A_VT, A_MAGNIFY, A_KEY };
static bool parse_keys(const char *text, bool mouse, unsigned *mods, uint32_t *key, char *err, size_t errsz);

static const struct {
    const char *name;
    enum action_type type;
    enum argkind arg;
    bool mouse_only;
} action_table[] = {
    { "exec", ACT_EXEC, A_STR, false },
    { "none", ACT_NONE, A_NONE, false },
    { "terminal", ACT_TERMINAL, A_NONE, false },
    { "launcher", ACT_LAUNCHER, A_NONE, false },
    { "browser", ACT_BROWSER, A_NONE, false },
    { "filemanager", ACT_FILEMANAGER, A_NONE, false },
    { "locker", ACT_LOCKER, A_NONE, false },
    { "logout", ACT_LOGOUT, A_NONE, false },
    { "shutdown", ACT_SHUTDOWN, A_NONE, false },
    { "restart", ACT_RESTART, A_NONE, false },
    { "notifications-history", ACT_NOTIFICATIONS_HISTORY, A_NONE, false },
    { "keys", ACT_KEYS, A_NONE, false },
    { "key", ACT_KEY, A_KEY, false },
    { "focus", ACT_FOCUS, A_PN, false },
    { "swap", ACT_SWAP, A_PN, false },
    { "promote", ACT_PROMOTE, A_NONE, false },
    { "workspace", ACT_WORKSPACE, A_WS, false },
    { "workspace-toggle", ACT_WORKSPACE_TOGGLE, A_WSN, false },
    { "move-to-workspace", ACT_MOVE_TO_WORKSPACE, A_WS_MOVE, false },
    { "window-workspace-toggle", ACT_WINDOW_WORKSPACE_TOGGLE, A_WSN, false },
    { "close", ACT_CLOSE, A_NONE, false },
    { "layout", ACT_LAYOUT, A_LAYOUT, false },
    { "float", ACT_FLOAT, A_NONE, false },
    { "fullscreen", ACT_FULLSCREEN, A_NONE, false },
    { "size-preset", ACT_SIZE_PRESET, A_NONE, false },
    { "move", ACT_MOVE, A_DIR, false },
    { "resize", ACT_RESIZE, A_DIR, false },
    { "focus-output", ACT_FOCUS_OUTPUT, A_DIR, false },
    { "move-to-output", ACT_MOVE_TO_OUTPUT, A_DIR, false },
    { "reload", ACT_RELOAD, A_NONE, false },
    { "quit", ACT_QUIT, A_NONE, false },
    { "vt", ACT_VT, A_VT, false },
    { "magnify", ACT_MAGNIFY, A_MAGNIFY, false },
    { "drag-move", ACT_DRAG_MOVE, A_NONE, true },
    { "drag-resize", ACT_DRAG_RESIZE, A_NONE, true },
    { "drag-rearrange", ACT_DRAG_REARRANGE, A_NONE, true },
};
#define N_ACTIONS (sizeof action_table / sizeof *action_table)

static const char *const dir_names[] = { N_("left"), N_("right"), N_("up"), N_("down") };
static const char *const magnify_names[] = { "in", "out", "off" };
static const char *const layout_names[] = { N_("tile"), N_("floating"), N_("monocle"), N_("previous"), N_("toggle") };

static int lookup(const char *s, const char *const *names, size_t n) {
    for (size_t i = 0; i < n; i++) if (!strcmp(s, names[i])) return (int)i;
    return -1;
}

void action_free(struct action *a) {
    free(a->s);
    a->s = NULL;
}

bool config_parse_action(const char *text, bool mouse, struct action *out, char *err, size_t errsz) {
    char *buf = dupstr(text), *t = trim(buf);
    char *arg = t;
    while (*arg && !isspace((unsigned char)*arg)) arg++;
    if (*arg) *arg++ = 0;
    arg = trim(arg);
    memset(out, 0, sizeof *out);

    size_t k;
    for (k = 0; k < N_ACTIONS; k++) if (!strcmp(t, action_table[k].name)) break;
    if (k == N_ACTIONS) {
        const char *names[N_ACTIONS];
        for (size_t i = 0; i < N_ACTIONS; i++) names[i] = action_table[i].name;
        unknown(err, errsz, "unknown action", t, names, N_ACTIONS);
        free(buf);
        return false;
    }
    if (action_table[k].mouse_only && !mouse) {
        snprintf(err, errsz, "action \"%s\" is only for mousebind", t);
        free(buf);
        return false;
    }
    out->type = action_table[k].type;
    bool ok = true;
    long n;
    switch (action_table[k].arg) {
    case A_NONE:
        if (*arg) { snprintf(err, errsz, "\"%s\" takes no argument", t); ok = false; }
        break;
    case A_STR:
        if (!*arg) { snprintf(err, errsz, "\"%s\" needs a command", t); ok = false; }
        else out->s = dupstr(arg);
        break;
    case A_PN:
        if (!strcmp(arg, "next")) out->i = 1;
        else if (!strcmp(arg, "prev")) out->i = -1;
        else if (action_table[k].type == ACT_FOCUS && lookup(arg, dir_names, 4) >= 0) {
            out->i = lookup(arg, dir_names, 4);     /* the window on that side, by position */
            out->absolute = true;
        } else { snprintf(err, errsz, "\"%s\" needs next or prev%s", t, action_table[k].type == ACT_FOCUS ? ", left, right, up or down" : ""); ok = false; }
        break;
    case A_WS:
    case A_WS_MOVE:
        if (!strcmp(arg, "all")) out->i = WSARG_ALL;
        else if (!strcmp(arg, "next")) out->i = WSARG_NEXT;
        else if (!strcmp(arg, "prev")) out->i = WSARG_PREV;
        else if (action_table[k].arg == A_WS && !strcmp(arg, "previous")) out->i = WSARG_PREVIOUS;
        else if (parse_int(arg, &n) && n >= 1 && n <= WS_COUNT) out->i = (int)n;
        else { snprintf(err, errsz, "\"%s\" needs a workspace 1 to %d, all, next or prev", t, WS_COUNT); ok = false; }
        break;
    case A_WSN:
        if (parse_int(arg, &n) && n >= 1 && n <= WS_COUNT) out->i = (int)n;
        else { snprintf(err, errsz, "\"%s\" needs a workspace 1 to %d", t, WS_COUNT); ok = false; }
        break;
    case A_LAYOUT:
        out->i = lookup(arg, layout_names, 5);
        if (out->i < 0) { snprintf(err, errsz, "layout must be tile, floating, monocle, previous or toggle"); ok = false; }
        break;
    case A_DIR:
        out->i = lookup(arg, dir_names, 4);
        if (out->i < 0) { snprintf(err, errsz, "\"%s\" needs left, right, up or down", t); ok = false; }
        break;
    case A_MAGNIFY:
        out->i = lookup(arg, magnify_names, 3);
        if (out->i < 0) { snprintf(err, errsz, "magnify must be in, out or off"); ok = false; }
        break;
    case A_KEY:
        if (!*arg) { snprintf(err, errsz, "\"key\" needs a key, such as ctrl+z"); ok = false; }
        else if ((ok = parse_keys(arg, false, &out->key_mods, &out->key_sym, err, errsz))) out->s = dupstr(arg);
        break;
    case A_VT:
        if (parse_int(arg, &n) && n >= 1 && n <= 12) out->i = (int)n;
        else { snprintf(err, errsz, "vt must be 1 to 12"); ok = false; }
        break;
    }
    free(buf);
    if (!ok) { action_free(out); memset(out, 0, sizeof *out); }
    return ok;
}

/* ---- bindings ---- */

static bool parse_keys(const char *text, bool mouse, unsigned *mods, uint32_t *key, char *err, size_t errsz) {
    char *buf = dupstr(text);
    char *save = NULL;
    *mods = 0;
    *key = 0;
    bool have_key = false, ok = true;
    for (char *tok = strtok_r(buf, "+", &save); tok && ok; tok = strtok_r(NULL, "+", &save)) {
        tok = trim(tok);
        if (!strcasecmp(tok, "mod")) *mods |= MODB_MOD;
        else if (!strcasecmp(tok, "shift")) *mods |= MODB_SHIFT;
        else if (!strcasecmp(tok, "ctrl") || !strcasecmp(tok, "control")) *mods |= MODB_CTRL;
        else if (!strcasecmp(tok, "alt")) *mods |= MODB_ALT;
        else if (!strcasecmp(tok, "super") || !strcasecmp(tok, "logo")) *mods |= MODB_SUPER;
        else if (have_key) { snprintf(err, errsz, "more than one key in \"%s\"", text); ok = false; }
        else if (mouse) {
            if (!strcasecmp(tok, "left")) *key = BTN_LEFT;
            else if (!strcasecmp(tok, "right")) *key = BTN_RIGHT;
            else if (!strcasecmp(tok, "middle")) *key = BTN_MIDDLE;
            else { snprintf(err, errsz, "unknown mouse button \"%s\" (left, middle or right)", tok); ok = false; }
            have_key = ok;
        } else {
            xkb_keysym_t sym = xkb_keysym_from_name(tok, XKB_KEYSYM_CASE_INSENSITIVE);
            if (sym == XKB_KEY_NoSymbol && strlen(tok) == 1)
                sym = xkb_utf32_to_keysym((unsigned char)tok[0]);
            if (sym == XKB_KEY_NoSymbol) { snprintf(err, errsz, "unknown key \"%s\"", tok); ok = false; }
            else { *key = sym; have_key = true; }
        }
    }
    if (ok && !have_key) { snprintf(err, errsz, "no key in \"%s\"", text); ok = false; }
    free(buf);
    return ok;
}

bool config_parse_binding(const char *text, bool mouse, struct binding *out, char *err, size_t errsz) {
    char *buf = dupstr(text), *t = trim(buf);
    char *rest = t;
    while (*rest && !isspace((unsigned char)*rest)) rest++;
    if (*rest) *rest++ = 0;
    memset(out, 0, sizeof *out);
    bool ok = parse_keys(t, mouse, &out->mods, &out->keysym, err, errsz);
    if (ok) {
        if (!*trim(rest)) { snprintf(err, errsz, "binding \"%s\" has no action", t); ok = false; }
        else ok = config_parse_action(rest, mouse, &out->act, err, errsz);
    }
    free(buf);
    return ok;
}

static void bindings_remove(struct binding **list, size_t *n, unsigned mods, uint32_t key) {
    size_t j = 0;
    for (size_t i = 0; i < *n; i++) {
        if ((*list)[i].mods == mods && (*list)[i].keysym == key) action_free(&(*list)[i].act);
        else (*list)[j++] = (*list)[i];
    }
    *n = j;
}

static void bindings_add(struct binding **list, size_t *n, struct binding b) {
    for (size_t i = 0; i < *n; i++)
        if ((*list)[i].mods == b.mods && (*list)[i].keysym == b.keysym) {
            action_free(&(*list)[i].act);
            (*list)[i] = b;
            return;
        }
    *list = grow(*list, n, sizeof **list);
    (*list)[*n - 1] = b;
}

/* Key and mouse bindings live in two lists; these pick one. */
static void bind_add(struct config *c, bool mouse, struct binding b) {
    if (mouse) bindings_add(&c->mbinds, &c->n_mbinds, b);
    else bindings_add(&c->binds, &c->n_binds, b);
}

static void bind_remove(struct config *c, bool mouse, unsigned mods, uint32_t key) {
    if (mouse) bindings_remove(&c->mbinds, &c->n_mbinds, mods, key);
    else bindings_remove(&c->binds, &c->n_binds, mods, key);
}

/* ---- defaults ---- */

static const char *const default_binds[] = {
    "mod+Return terminal", "mod+t terminal", "mod+d launcher", "mod+w browser", "mod+Home filemanager",
    "mod+Tab focus next", "mod+shift+Tab focus prev",
    "mod+j focus next", "mod+k focus prev", "mod+Down focus down", "mod+Up focus up",
    "mod+shift+j swap next", "mod+shift+k swap prev", "mod+shift+Return promote",
    "mod+shift+space layout toggle", "mod+m layout monocle",
    "mod+space float", "mod+F11 fullscreen", "mod+F4 close", "mod+r size-preset",
    "mod+l locker",
    "mod+Right focus right", "mod+Left focus left",
    "mod+bracketright workspace next", "mod+bracketleft workspace prev",
    "mod+shift+bracketright move-to-workspace next", "mod+shift+bracketleft move-to-workspace prev",
    "mod+a workspace all", "mod+shift+a move-to-workspace all",
    "mod+ctrl+Left move left", "mod+ctrl+Right move right", "mod+ctrl+Up move up", "mod+ctrl+Down move down",
    "mod+ctrl+shift+Left resize left", "mod+ctrl+shift+Right resize right",
    "mod+ctrl+shift+Up resize up", "mod+ctrl+shift+Down resize down",
    "mod+comma focus-output left", "mod+period focus-output right",
    "mod+shift+comma move-to-output left", "mod+shift+period move-to-output right",
    "mod+F1 keys", "mod+shift+r reload", "mod+Escape quit",
    "ctrl+alt+BackSpace quit",
};

/* Hardware keys: no modifier, and they work on the lock screen too. F23 is what the Fn key of some
   keyboards sends; swallowing it keeps it from typing "386u" into terminals. */
static const char *const default_locked_binds[] = {
    "XF86AudioRaiseVolume exec pactl set-sink-volume @DEFAULT_SINK@ +5%",
    "XF86AudioLowerVolume exec pactl set-sink-volume @DEFAULT_SINK@ -5%",
    "XF86AudioMute exec pactl set-sink-mute @DEFAULT_SINK@ toggle",
    "XF86AudioMicMute exec pactl set-source-mute @DEFAULT_SOURCE@ toggle",
    "XF86AudioPlay exec playerctl play-pause",
    "XF86AudioPause exec playerctl pause",
    "XF86AudioNext exec playerctl next",
    "XF86AudioPrev exec playerctl previous",
    "XF86AudioStop exec playerctl stop",
    "XF86MonBrightnessUp exec brightnessctl set +10%",
    "XF86MonBrightnessDown exec brightnessctl set 10%-",
    "F23 none",
};

static const char *const default_mbinds[] = {
    "mod+left drag-move", "mod+right drag-resize", "mod+middle float", "mod+shift+left drag-rearrange",
};

static void add_default(struct config *c, const char *line, bool mouse, bool locked) {
    struct binding b;
    char err[200];
    if (!config_parse_binding(line, mouse, &b, err, sizeof err)) {
        fprintf(stderr, "pacland: internal: bad default binding \"%s\": %s\n", line, err);
        return;
    }
    b.locked = locked;
    bind_add(c, mouse, b);
}

/* Bindings repeated for a number: printf templates taking (key, n) for n = 1..count.
   `digit` makes the key the last digit of n, so workspace 10 sits on key 0. */
static const struct { const char *fmt; int count; bool digit; } numbered_binds[] = {
    { "mod+%d workspace %d", WS_COUNT, true },
    { "mod+ctrl+%d workspace-toggle %d", WS_COUNT, true },
    { "mod+shift+%d move-to-workspace %d", WS_COUNT, true },
    { "mod+ctrl+shift+%d window-workspace-toggle %d", WS_COUNT, true },
    { "ctrl+alt+F%d vt %d", 12, false },
};

void config_init(struct config *c) {
    memset(c, 0, sizeof *c);
    c->contrast = CONTRAST_NORMAL;
    c->resources = RESOURCES_NORMAL;
    c->icons = ICONS_AUTO;
    c->text_scale = TEXT_SCALE_DEFAULT;
    static const struct size_preset presets[] = {
        { 1920, 1080, false, true, N_("Landscape") },
        { 1080, 1920, false, true, N_("Portrait") },
        { 1080, 1080, false, true, N_("Square") },
    };
    memcpy(c->presets, presets, sizeof presets);
    c->n_presets = sizeof presets / sizeof *presets;
    c->window_bars = true;
    c->bars_always = false;
    c->accent = ACCENT_DEFAULT;
    c->border_width = BORDER_WIDTH_DEFAULT;
    c->gap = GAP_DEFAULT;
    c->focus_follows_mouse = true;
    c->notify_on_reload = true;
    c->mod = MOD_SUPER;
    c->terminal = dupstr("auto");
    c->launcher = dupstr("auto");
    c->browser = dupstr("auto");
    c->filemanager = dupstr("auto");
    c->locker = dupstr("auto");
    c->logout = dupstr("auto");
    c->shutdown = dupstr("auto");
    c->restart = dupstr("auto");
    c->notifications_history = dupstr("auto");
    c->bar = dupstr("auto");
    c->polyauth = dupstr("auto");
    c->askpass = dupstr("auto");
    c->askpass_in_terminal = true;
    c->ssh_agent = dupstr("auto");
    c->empty_workspace_menu = dupstr("none");
    c->mod_opens_launcher = true;
    c->xkb_layout = dupstr("");
    c->cursor_theme = dupstr("");
    c->tablet_output = dupstr("");
    c->pen_button_lower = PEN_RIGHT;
    c->pen_button_upper = PEN_MIDDLE;
    c->cursor_size = CURSOR_SIZE_DEFAULT;
    c->xkb_variant = dupstr("");
    c->xkb_options = dupstr("");
    c->repeat_rate = REPEAT_RATE_DEFAULT;
    c->repeat_delay = REPEAT_DELAY_DEFAULT;
    c->magnifier_step = MAGNIFIER_STEP_DEFAULT;
    c->magnifier_max = MAGNIFIER_MAX_DEFAULT;
    c->slow_keys = c->bounce_keys = 0;
    c->sticky_keys = false;
    c->tap_to_click = true;
    c->disable_while_typing = true;

    for (size_t i = 0; i < sizeof default_binds / sizeof *default_binds; i++) add_default(c, default_binds[i], false, false);
    for (size_t i = 0; i < sizeof default_locked_binds / sizeof *default_locked_binds; i++) add_default(c, default_locked_binds[i], false, true);
    for (size_t i = 0; i < sizeof default_mbinds / sizeof *default_mbinds; i++) add_default(c, default_mbinds[i], true, false);
    for (size_t i = 0; i < sizeof numbered_binds / sizeof *numbered_binds; i++)
        for (int n = 1; n <= numbered_binds[i].count; n++) {
            char line[96];
            snprintf(line, sizeof line, numbered_binds[i].fmt, numbered_binds[i].digit ? n % 10 : n, n);
            add_default(c, line, false, false);
        }
}

void config_free(struct config *c) {
    free(c->font); free(c->language); free(c->terminal); free(c->launcher); free(c->browser); free(c->filemanager); free(c->locker); free(c->bar); free(c->polyauth); free(c->askpass); free(c->ssh_agent); free(c->empty_workspace_menu);
    free(c->logout); free(c->shutdown); free(c->restart); free(c->notifications_history);
    free(c->cursor_theme);
    free(c->tablet_output);
    free(c->xkb_layout); free(c->xkb_variant); free(c->xkb_options);
    for (size_t i = 0; i < c->n_outputs; i++) free(c->outputs[i].name);
    free(c->outputs);
    for (size_t i = 0; i < c->n_rules; i++) { free(c->rules[i].id); free(c->rules[i].title); }
    free(c->rules);
    for (size_t i = 0; i < c->n_startup; i++) free(c->startup[i]);
    free(c->startup);
    for (size_t i = 0; i < c->n_env; i++) free(c->env[i]);
    free(c->env);
    for (size_t i = 0; i < c->n_binds; i++) action_free(&c->binds[i].act);
    free(c->binds);
    for (size_t i = 0; i < c->n_mbinds; i++) action_free(&c->mbinds[i].act);
    free(c->mbinds);
    for (size_t i = 0; i < c->n_pbinds; i++) action_free(&c->pbinds[i].act);
    free(c->pbinds);
    memset(c, 0, sizeof *c);
}

/* ---- settings ---- */

static void set_str(char **dst, const char *v) {
    free(*dst);
    *dst = dupstr(v);
}

static bool set_range_int(int *dst, const char *v, long lo, long hi, char *err, size_t es, const char *name) {
    long n;
    if (!parse_int(v, &n)) { snprintf(err, es, "%s needs a whole number", name); return false; }
    if (n < lo || n > hi) { snprintf(err, es, "%s must be %ld to %ld", name, lo, hi); return false; }
    *dst = (int)n;
    return true;
}

static bool set_range_double(double *dst, const char *v, double lo, double hi, char *err, size_t es, const char *name) {
    double n;
    if (!parse_double(v, &n)) { snprintf(err, es, "%s needs a number", name); return false; }
    if (n < lo || n > hi) { snprintf(err, es, "%s must be %g to %g", name, lo, hi); return false; }
    *dst = n;
    return true;
}

static bool set_bool(bool *dst, const char *v, char *err, size_t es, const char *name) {
    if (!parse_bool(v, dst)) { snprintf(err, es, "%s needs true or false", name); return false; }
    return true;
}

static bool parse_transform(const char *s, int *out) {
    static const char *const names[] = { "normal", "90", "180", "270", "flipped", "flipped-90", "flipped-180", "flipped-270" };
    int i = lookup(s, names, 8);
    if (i < 0) return false;
    *out = i;
    return true;
}

static bool add_output(struct config *c, char *v, char *err, size_t es) {
    struct output_rule r = { .name = NULL, .scale = 0, .transform = -1, .x = -1, .y = -1 };
    char *save = NULL;
    bool ok = true;
    for (char *tok = strtok_r(v, " \t", &save); tok && ok; tok = strtok_r(NULL, " \t", &save)) {
        char *eq = strchr(tok, '=');
        if (!eq) { snprintf(err, es, "output: expected key=value, got \"%s\"", tok); ok = false; break; }
        *eq++ = 0;
        long n;
        if (!strcmp(tok, "name")) { free(r.name); r.name = dupstr(eq); }
        else if (!strcmp(tok, "scale")) ok = set_range_double(&r.scale, eq, 0.25, 8, err, es, "scale");
        else if (!strcmp(tok, "transform")) {
            if (!parse_transform(eq, &r.transform)) { snprintf(err, es, "transform must be normal, 90, 180, 270, flipped, flipped-90, ..."); ok = false; }
        } else if (!strcmp(tok, "x") || !strcmp(tok, "y")) {
            if (!parse_int(eq, &n) || n < -1 || n > 100000) { snprintf(err, es, "%s must be -1 (automatic) or a position", tok); ok = false; }
            else if (*tok == 'x') r.x = (int)n; else r.y = (int)n;
        } else if (!strcmp(tok, "mode")) {   /* 2560x1440 or 2560x1440@59.95 */
            char *x = strchr(eq, 'x'), *end;
            long w = x ? strtol(eq, &end, 10) : 0, hgt = 0;
            if (x && end == x) hgt = strtol(x + 1, &end, 10);
            double hz = 0;
            if (x && w > 0 && hgt > 0 && *end == '@') { hz = strtod(end + 1, &end); if (hz <= 0 || hz > 1000) end = (char *)"?"; }
            if (!x || w < 1 || w > 16384 || hgt < 1 || hgt > 16384 || *end) { snprintf(err, es, "mode must be like 1920x1080 or 1920x1080@60"); ok = false; }
            else { r.mode_w = (int)w; r.mode_h = (int)hgt; r.mode_refresh = (int)(hz * 1000 + 0.5); }
        } else {
            static const char *const keys[] = { "name", "scale", "transform", "x", "y", "mode" };
            unknown(err, es, "output: unknown key", tok, keys, 6);
            ok = false;
        }
    }
    if (!ok) { free(r.name); return false; }
    c->outputs = grow(c->outputs, &c->n_outputs, sizeof *c->outputs);
    c->outputs[c->n_outputs - 1] = r;
    return true;
}

static bool add_rule(struct config *c, char *v, char *err, size_t es) {
    struct window_rule r = { .id = NULL, .title = NULL, .floating = -1, .bar = -1, .workspaces = 0, .output = -2 };
    char *p = v;
    bool ok = true;
    /* Values may hold spaces (a title), so a key starts after whitespace and ends at '='. */
    while (*p && ok) {
        while (isspace((unsigned char)*p)) p++;
        if (!*p) break;
        char *eq = strchr(p, '=');
        if (!eq) { snprintf(err, es, "rule: expected key=value near \"%s\"", p); ok = false; break; }
        *eq = 0;
        char *key = p, *val = eq + 1, *end = val;
        /* value runs to the next " key=" */
        for (;;) {
            while (*end && !isspace((unsigned char)*end)) end++;
            char *q = end;
            while (isspace((unsigned char)*q)) q++;
            char *e2 = q;
            while (*e2 && *e2 != '=' && !isspace((unsigned char)*e2)) e2++;
            if (!*q || (*e2 == '=' && e2 > q)) break;
            end = q;
        }
        char saved = *end;
        *end = 0;
        if (!strcmp(key, "id")) { free(r.id); r.id = dupstr(val); }
        else if (!strcmp(key, "title")) { free(r.title); r.title = dupstr(val); }
        else if (!strcmp(key, "floating")) {
            bool b;
            if (!parse_bool(val, &b)) { snprintf(err, es, "floating needs yes or no"); ok = false; }
            else r.floating = b;
        } else if (!strcmp(key, "bar")) {
            bool b;
            if (!parse_bool(val, &b)) { snprintf(err, es, "bar needs yes or no"); ok = false; }
            else r.bar = b;
        } else if (!strcmp(key, "workspaces") || !strcmp(key, "workspace")) {
            char *w = dupstr(val), *sv = NULL;
            r.workspaces = 0;
            for (char *t = strtok_r(w, ", ", &sv); t; t = strtok_r(NULL, ", ", &sv)) {
                long n;
                if (!parse_int(t, &n) || n < 1 || n > WS_COUNT) { snprintf(err, es, "workspaces must be 1 to %d", WS_COUNT); ok = false; break; }
                r.workspaces |= 1u << (n - 1);
            }
            if (ok && !r.workspaces) { snprintf(err, es, "workspaces is empty"); ok = false; }
            free(w);
        } else if (!strcmp(key, "output")) {
            long n;
            if (!parse_int(val, &n) || n < -1 || n > 64) { snprintf(err, es, "output must be -1 (focused) or an output number"); ok = false; }
            else r.output = (int)n;
        } else {
            static const char *const keys[] = { "id", "title", "floating", "bar", "workspaces", "output" };
            unknown(err, es, "rule: unknown key", key, keys, 6);
            ok = false;
        }
        *end = saved;
        p = end;
    }
    if (ok && !r.id && !r.title) { snprintf(err, es, "rule needs id= or title="); ok = false; }
    if (!ok) { free(r.id); free(r.title); return false; }
    c->rules = grow(c->rules, &c->n_rules, sizeof *c->rules);
    c->rules[c->n_rules - 1] = r;
    return true;
}

/* "Video 1920x1080, Wide shot 16:9, ...": entries separated by commas, each a name and then, as its last
 * word, a size. The whole list, replacing the one before; "none" or nothing empties it. */
static bool set_presets(struct config *c, char *v, char *err, size_t es) {
    struct size_preset list[SIZE_PRESETS_MAX];
    size_t n = 0;
    char *save = NULL;
    if (!strcmp(v, "none")) { c->n_presets = 0; return true; }
    for (char *tok = strtok_r(v, ",", &save); tok; tok = strtok_r(NULL, ",", &save)) {
        while (isspace((unsigned char)*tok)) tok++;
        char *last = tok + strlen(tok);
        while (last > tok && isspace((unsigned char)last[-1])) *--last = 0;
        if (!*tok) continue;
        while (last > tok && !isspace((unsigned char)last[-1])) last--;
        char *name_end = last;
        while (name_end > tok && isspace((unsigned char)name_end[-1])) name_end--;
        char *sep = last + strspn(last, "0123456789"), *end = sep;
        long w = 0, h = 0;
        if (sep > last && (*sep == 'x' || *sep == ':') && isdigit((unsigned char)sep[1])) {
            w = strtol(last, NULL, 10);
            h = strtol(sep + 1, &end, 10);
        }
        if (w < 1 || w > SIZE_PRESET_LIMIT || h < 1 || h > SIZE_PRESET_LIMIT || *end) {
            snprintf(err, es, "size_presets: \"%s\" does not end in a size like 1920x1080 or a ratio like 16:9", tok);
            return false;
        }
        if (name_end == tok) { snprintf(err, es, "size_presets: \"%s\" needs a name before the size", tok); return false; }
        if (name_end - tok >= SIZE_PRESET_NAME_MAX) {
            snprintf(err, es, "size_presets: the name in \"%s\" is longer than %d bytes", tok, SIZE_PRESET_NAME_MAX - 1);
            return false;
        }
        if (n == SIZE_PRESETS_MAX) { snprintf(err, es, "size_presets holds at most %d sizes", SIZE_PRESETS_MAX); return false; }
        list[n] = (struct size_preset){ (int)w, (int)h, *sep == ':', false, "" };
        memcpy(list[n++].name, tok, (size_t)(name_end - tok));
    }
    memcpy(c->presets, list, n * sizeof *list);
    c->n_presets = n;
    return true;
}

static size_t env_name_length(const char *s) {
    if (!isalpha((unsigned char)*s) && *s != '_') return 0;
    size_t n = 1;
    while (isalnum((unsigned char)s[n]) || s[n] == '_') n++;
    return n;
}

char *config_expand_env(const char *value) {
    char *out = NULL;
    size_t len = 0;
    FILE *f = open_memstream(&out, &len);
    if (!f) abort();
    bool ok = true;
    for (const char *p = value; *p && ok; ) {
        if (*p != '$') { fputc(*p++, f); continue; }
        if (p[1] == '$') { fputc('$', f); p += 2; continue; }
        bool brace = p[1] == '{';
        const char *name = p + 1 + brace;
        size_t n = env_name_length(name);
        if (brace && (!n || name[n] != '}')) { ok = false; break; }
        if (!n) { fputc(*p++, f); continue; }
        char *key = strndup(name, n);
        if (!key) abort();
        const char *v = getenv(key);
        if (v) fputs(v, f);
        free(key);
        p = name + n + brace;
    }
    if (fclose(f)) abort();
    if (!ok) { free(out); return NULL; }
    return out;
}

/* "NAME=value", or "none" to forget the ones so far. */
static bool add_env(struct config *c, const char *val, char *err, size_t es) {
    if (!strcmp(val, "none")) {
        for (size_t i = 0; i < c->n_env; i++) free(c->env[i]);
        c->n_env = 0;
        return true;
    }
    size_t n = env_name_length(val);
    if (!n || val[n] != '=') { snprintf(err, es, "env needs NAME=value, with no space around that \"=\""); return false; }
    /* pacland's own: a program given another one would not find the compositor */
    static const char *const own[] = { "WAYLAND_DISPLAY", "DISPLAY", "XDG_RUNTIME_DIR", "PACLAND_STATE" };
    for (size_t i = 0; i < sizeof own / sizeof *own; i++)
        if (strlen(own[i]) == n && !strncmp(val, own[i], n)) { snprintf(err, es, "env cannot set %s: pacland needs it as it is", own[i]); return false; }
    char *expanded = config_expand_env(val + n + 1);
    if (!expanded) { snprintf(err, es, "env: \"${\" needs a variable name and \"}\""); return false; }
    free(expanded);
    c->env = grow(c->env, &c->n_env, sizeof *c->env);
    c->env[c->n_env - 1] = dupstr(val);
    return true;
}

/* Settings that are a plain number, flag or string: one row each. */
static const struct {
    const char *name;
    enum { T_INT, T_DOUBLE, T_BOOL, T_STR } type;
    size_t off;
    double lo, hi;
} simple_settings[] = {
#define F(f) offsetof(struct config, f)
    { "text_scale", T_DOUBLE, F(text_scale), TEXT_SCALE_MIN, TEXT_SCALE_MAX },
    { "font", T_STR, F(font), 0, 0 },
    { "language", T_STR, F(language), 0, 0 },
    { "window_bars", T_BOOL, F(window_bars), 0, 0 },
    { "bars_always", T_BOOL, F(bars_always), 0, 0 },
    { "border_width", T_INT, F(border_width), 0, BORDER_WIDTH_MAX },
    { "gap", T_INT, F(gap), 0, GAP_MAX },
    { "focus_follows_mouse", T_BOOL, F(focus_follows_mouse), 0, 0 },
    { "children_modal", T_BOOL, F(children_modal), 0, 0 },
    { "notify_on_reload", T_BOOL, F(notify_on_reload), 0, 0 },
    { "terminal", T_STR, F(terminal), 0, 0 },
    { "launcher", T_STR, F(launcher), 0, 0 },
    { "browser", T_STR, F(browser), 0, 0 },
    { "filemanager", T_STR, F(filemanager), 0, 0 },
    { "locker", T_STR, F(locker), 0, 0 },
    { "logout", T_STR, F(logout), 0, 0 },
    { "shutdown", T_STR, F(shutdown), 0, 0 },
    { "restart", T_STR, F(restart), 0, 0 },
    { "notifications_history", T_STR, F(notifications_history), 0, 0 },
    { "bar", T_STR, F(bar), 0, 0 },
    { "polyauth", T_STR, F(polyauth), 0, 0 },
    { "askpass", T_STR, F(askpass), 0, 0 },
    { "askpass_in_terminal", T_BOOL, F(askpass_in_terminal), 0, 0 },
    { "ssh_agent", T_STR, F(ssh_agent), 0, 0 },
    { "empty_workspace_menu", T_STR, F(empty_workspace_menu), 0, 0 },
    { "mod_opens_launcher", T_BOOL, F(mod_opens_launcher), 0, 0 },
    { "xkb_layout", T_STR, F(xkb_layout), 0, 0 },
    { "xkb_variant", T_STR, F(xkb_variant), 0, 0 },
    { "xkb_options", T_STR, F(xkb_options), 0, 0 },
    { "repeat_rate", T_INT, F(repeat_rate), REPEAT_RATE_MIN, REPEAT_RATE_MAX },
    { "repeat_delay", T_INT, F(repeat_delay), REPEAT_DELAY_MIN, REPEAT_DELAY_MAX },
    { "magnifier_step", T_DOUBLE, F(magnifier_step), MAGNIFIER_STEP_MIN, MAGNIFIER_STEP_MAX },
    { "magnifier_max", T_DOUBLE, F(magnifier_max), MAGNIFIER_MAX_MIN, MAGNIFIER_MAX_MAX },
    { "slow_keys", T_INT, F(slow_keys), 0, KEY_FILTER_MAX_MS },
    { "bounce_keys", T_INT, F(bounce_keys), 0, KEY_FILTER_MAX_MS },
    { "sticky_keys", T_BOOL, F(sticky_keys), 0, 0 },
    { "tap_to_click", T_BOOL, F(tap_to_click), 0, 0 },
    { "natural_scrolling", T_BOOL, F(natural_scrolling), 0, 0 },
    { "disable_while_typing", T_BOOL, F(disable_while_typing), 0, 0 },
    { "left_handed", T_BOOL, F(left_handed), 0, 0 },
    { "pointer_speed", T_DOUBLE, F(pointer_speed), POINTER_SPEED_MIN, POINTER_SPEED_MAX },
    { "tablet_output", T_STR, F(tablet_output), 0, 0 },
    { "tablet_keep_ratio", T_BOOL, F(tablet_keep_ratio), 0, 0 },
    { "tablet_left_handed", T_BOOL, F(tablet_left_handed), 0, 0 },
    { "tablet_pressure", T_DOUBLE, F(tablet_pressure), TABLET_PRESSURE_MIN, TABLET_PRESSURE_MAX },
    { "cursor_theme", T_STR, F(cursor_theme), 0, 0 },
    { "cursor_size", T_INT, F(cursor_size), CURSOR_SIZE_MIN, CURSOR_SIZE_MAX },
#undef F
};
#define N_SIMPLE (sizeof simple_settings / sizeof *simple_settings)

/* Settings that need their own parsing. */
static const char *const special_settings[] = {
    "contrast", "resources", "icons", "accent", "mod", "output", "rule", "startup", "env", "bind", "bindl", "mousebind", "unbind", "padbind",
    "pen_button_lower", "pen_button_upper", "size_presets",
};
#define N_SPECIAL (sizeof special_settings / sizeof *special_settings)

/* The same names as the two tables above, for the test that keeps pacland.conf complete. */
static const char *const all_keys[] = {
    "contrast", "resources", "icons", "text_scale", "font", "language", "window_bars", "bars_always",
    "border_width", "gap", "focus_follows_mouse", "children_modal", "notify_on_reload",
    "terminal", "launcher", "browser", "filemanager", "locker", "logout", "shutdown", "restart", "notifications_history", "bar", "polyauth", "askpass", "askpass_in_terminal", "ssh_agent", "empty_workspace_menu", "mod_opens_launcher", "xkb_layout", "xkb_variant", "xkb_options", "repeat_rate",
    "repeat_delay", "magnifier_step", "magnifier_max", "slow_keys", "bounce_keys", "sticky_keys", "tap_to_click", "natural_scrolling", "disable_while_typing", "left_handed",
    "pointer_speed", "cursor_theme", "cursor_size", "tablet_output", "tablet_keep_ratio", "tablet_left_handed", "tablet_pressure",
    "pen_button_lower", "pen_button_upper", "accent", "mod", "output", "rule", "startup", "env",
    "bind", "bindl", "mousebind", "unbind", "padbind", "size_presets",
};

const char *const *config_keys(size_t *count) {
    *count = sizeof all_keys / sizeof *all_keys;
    return all_keys;
}

static bool apply_special(struct config *c, const char *key, char *val, char *err, size_t es) {
    if (!strcmp(key, "resources")) {
        if (!strcmp(val, "normal")) c->resources = RESOURCES_NORMAL;
        else if (!strcmp(val, "low")) c->resources = RESOURCES_LOW;
        else if (!strcmp(val, "minimal")) c->resources = RESOURCES_MINIMAL;
        else { snprintf(err, es, "resources must be normal, low or minimal"); return false; }
        return true;
    }
    if (!strcmp(key, "contrast")) {
        if (!strcmp(val, "normal")) c->contrast = CONTRAST_NORMAL;
        else if (!strcmp(val, "high")) c->contrast = CONTRAST_HIGH;
        else { snprintf(err, es, "contrast must be normal or high"); return false; }
    } else if (!strcmp(key, "icons")) {
        if (!strcmp(val, "auto")) c->icons = ICONS_AUTO;
        else if (!strcmp(val, "theme")) c->icons = ICONS_THEME;
        else if (!strcmp(val, "0") || !strcmp(val, "none")) c->icons = ICONS_NONE;
        else { snprintf(err, es, "icons must be auto, theme or 0"); return false; }
    } else if (!strcmp(key, "pen_button_lower") || !strcmp(key, "pen_button_upper")) {
        int b = tablet_parse_pen_button(val);
        if (b < 0) { snprintf(err, es, "%s must be none, left, middle or right", key); return false; }
        if (!strcmp(key, "pen_button_lower")) c->pen_button_lower = b;
        else c->pen_button_upper = b;
    } else if (!strcmp(key, "accent")) {
        if (!parse_color(val, &c->accent)) { snprintf(err, es, "accent must be a color like #3b82f6"); return false; }
    } else if (!strcmp(key, "mod")) {
        if (!config_parse_modifier(val, &c->mod)) { snprintf(err, es, "mod must be super, alt, ctrl or shift"); return false; }
        c->mod_set = true;
    } else if (!strcmp(key, "size_presets")) return set_presets(c, val, err, es);
    else if (!strcmp(key, "output")) return add_output(c, val, err, es);
    else if (!strcmp(key, "rule")) return add_rule(c, val, err, es);
    else if (!strcmp(key, "startup")) {
        if (!strcmp(val, "none")) {            /* forget the commands so far, the default included */
            for (size_t i = 0; i < c->n_startup; i++) free(c->startup[i]);
            c->n_startup = 0;
        } else {
            c->startup = grow(c->startup, &c->n_startup, sizeof *c->startup);
            c->startup[c->n_startup - 1] = dupstr(val);
        }
    }
    else if (!strcmp(key, "env")) return add_env(c, val, err, es);
    else if (!strcmp(key, "padbind")) {   /* "N action": the Nth button of a tablet pad */
        char *end;
        long n = strtol(val, &end, 10);
        if (end == val || n < 1 || n > 64 || (*end && !isspace((unsigned char)*end))) { snprintf(err, es, "padbind needs a button number (1 to 64) and an action"); return false; }
        struct binding b;
        memset(&b, 0, sizeof b);
        b.keysym = (uint32_t)n;
        if (!*trim(end)) { snprintf(err, es, "padbind %ld has no action", n); return false; }
        if (!config_parse_action(trim(end), false, &b.act, err, es)) return false;
        bindings_add(&c->pbinds, &c->n_pbinds, b);
    }
    else if (!strcmp(key, "bind") || !strcmp(key, "bindl") || !strcmp(key, "mousebind")) {
        bool mouse = key[0] == 'm';
        struct binding b;
        if (!config_parse_binding(val, mouse, &b, err, es)) return false;
        b.locked = !strcmp(key, "bindl");
        bind_add(c, mouse, b);
    } else {   /* unbind: a key, or failing that a mouse button */
        unsigned mods;
        uint32_t k;
        bool mouse = !parse_keys(val, false, &mods, &k, err, es);
        if (mouse && !parse_keys(val, true, &mods, &k, err, es)) return false;
        bind_remove(c, mouse, mods, k);
    }
    return true;
}

/* Applies one "key = value". Returns false with err set; *known is false for an unknown key. */
static bool apply_setting(struct config *c, const char *key, char *val, bool *known, char *err, size_t es) {
    *known = true;
    for (size_t i = 0; i < N_SIMPLE; i++) {
        if (strcmp(key, simple_settings[i].name)) continue;
        void *dst = (char *)c + simple_settings[i].off;
        double lo = simple_settings[i].lo, hi = simple_settings[i].hi;
        switch (simple_settings[i].type) {
        case T_INT: return set_range_int(dst, val, (long)lo, (long)hi, err, es, key);
        case T_DOUBLE: return set_range_double(dst, val, lo, hi, err, es, key);
        case T_BOOL: return set_bool(dst, val, err, es, key);
        case T_STR: set_str(dst, val); return true;
        }
    }
    for (size_t i = 0; i < N_SPECIAL; i++)
        if (!strcmp(key, special_settings[i])) return apply_special(c, key, val, err, es);
    *known = false;
    return false;
}

/* pac.conf: the settings every pac tool shares, read before pacland's own files (principle 19).
 * A shared key pacland does not have (theme, speech, braille_table) is refused
 * silently by pac_config_load_shared. */
static bool shared_setting(const char *key, const char *value, void *data) {
    char val[PAC_CONFIG_MAX_LINE + 1];
    char err[300];
    bool known;
    if (snprintf(val, sizeof val, "%s", value) >= (int)sizeof val) return false;
    return apply_setting(data, key, val, &known, err, sizeof err);
}

void config_parse_text(struct config *c, const char *text, const char *file, struct config_diag *d) {
    char *copy = dupstr(text);
    int line = 0;
    /* strtok_r would merge empty lines and spoil the numbering, so split by hand. */
    for (char *p = copy; p && *p; ) {
        char *nl = strchr(p, '\n');
        if (nl) *nl = 0;
        line++;
        char *s = p;
        p = nl ? nl + 1 : NULL;
        char *hash = strchr(s, '#');
        /* a '#' starts a comment, except in a color value (accent = #3b82f6) */
        while (hash && hash > s) {
            const char *b = hash - 1;
            while (b > s && isspace((unsigned char)*b)) b--;
            if (*b == '=') hash = strchr(hash + 1, '#');
            else break;
        }
        if (hash) *hash = 0;
        s = trim(s);
        if (!*s) continue;
        char *eq = strchr(s, '=');
        if (!eq) { report(d, file, line, true, "expected \"key = value\""); continue; }
        *eq = 0;
        char *key = trim(s), *val = trim(eq + 1);
        char err[300] = "";
        bool known;
        if (!apply_setting(c, key, val, &known, err, sizeof err)) {
            if (!known) {
                const char *names[N_SIMPLE + N_SPECIAL];
                size_t n = 0;
                for (size_t i = 0; i < N_SIMPLE; i++) names[n++] = simple_settings[i].name;
                for (size_t i = 0; i < N_SPECIAL; i++) names[n++] = special_settings[i];
                unknown(err, sizeof err, "unknown setting", key, names, n);
            }
            report(d, file, line, true, "%s", err);
        }
    }
    free(copy);
}


static char *read_all(FILE *f, bool *too_big, size_t *len) {
    /* One block of the largest size a configuration may have (CONFIG_MAX), because the caller
     * frees it; a static block would be freed. One byte more finds a file over the limit. */
    char *buf = malloc(CONFIG_MAX + 1);
    if (!buf) abort();
    *len = fread(buf, 1, CONFIG_MAX + 1, f);
    *too_big = *len > CONFIG_MAX;
    if (*too_big) { free(buf); return NULL; }
    buf[*len] = 0;
    return buf;
}

bool config_read_file(struct config *c, const char *path, struct config_diag *d) {
    /* open first and judge the file that was opened: nothing can be swapped in between; O_NONBLOCK so
     * that a FIFO cannot hold the start-up */
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOCTTY);
    if (fd < 0) {
        if (errno != ENOENT) report(d, path, 0, true, "cannot read: %s", strerror(errno));
        return false;
    }
    struct stat st;
    if (fstat(fd, &st) != 0) { close(fd); return false; }
    if (!S_ISREG(st.st_mode)) { report(d, path, 0, true, "ignored: not a regular file"); close(fd); return false; }
    if (st.st_uid != getuid() && st.st_uid != 0) {
        report(d, path, 0, true, "ignored: it is owned by another user (it can run commands)");
        close(fd);
        return false;
    }
    if (st.st_mode & (S_IWGRP | S_IWOTH)) {
        report(d, path, 0, true, "ignored: other users can write to it (it can run commands); use chmod go-w");
        close(fd);
        return false;
    }
    FILE *f = fdopen(fd, "r");
    if (!f) { report(d, path, 0, true, "cannot read: %s", strerror(errno)); close(fd); return false; }
    bool too_big;
    size_t len;
    char *text = read_all(f, &too_big, &len);
    fclose(f);
    if (too_big) {
        report(d, path, 0, true, "ignored: larger than %d KiB", CONFIG_MAX >> 10);
        free(text);
        return false;
    }
    if (memchr(text, '\0', len)) {   /* every string function would stop there */
        report(d, path, 0, true, "ignored: it has a NUL byte");
        free(text);
        return false;
    }
    config_parse_text(c, text, path, d);
    free(text);
    return true;
}

void config_load(struct config *c, const char *explicit_path, const char *sysconfdir, struct config_diag *d) {
    if (explicit_path) {
        if (!config_read_file(c, explicit_path, d) && access(explicit_path, F_OK) != 0)
            report(d, explicit_path, 0, true, "no such file");
        return;
    }
    pac_config_load_shared("pacland", shared_setting, c);
    /* the system's, the user's, then the current folder's: each overrides the earlier */
    char path[1024];
    for (int which = 0; which < PAC_CONFIG_LOCATIONS; which++)
        if (pac_config_path(sysconfdir, "pacland", which, path, sizeof path)) config_read_file(c, path, d);
}

/* ---- validation, programs ---- */

/* Where `prog` is: itself if it has a "/", else the first match in $PATH. malloc'd, or NULL. */
static char *which(const char *prog) {
    if (!*prog) return NULL;
    if (strchr(prog, '/')) return access(prog, X_OK) == 0 ? dupstr(prog) : NULL;
    const char *path = getenv("PATH");
    if (!path) path = "/usr/local/bin:/usr/bin:/bin";
    char *copy = dupstr(path), *save = NULL, *found = NULL;
    for (char *dir = strtok_r(copy, ":", &save); dir && !found; dir = strtok_r(NULL, ":", &save)) {
        char full[1024];
        snprintf(full, sizeof full, "%s/%s", dir, prog);
        if (access(full, X_OK) == 0) found = dupstr(full);
    }
    free(copy);
    return found;
}

static bool in_path(const char *prog) {
    char *full = which(prog);
    free(full);
    return full != NULL;
}

static char *first_word(const char *cmd) {
    while (isspace((unsigned char)*cmd)) cmd++;
    size_t n = 0;
    while (cmd[n] && !isspace((unsigned char)cmd[n])) n++;
    char *w = malloc(n + 1);
    if (!w) abort();
    memcpy(w, cmd, n);
    w[n] = 0;
    return w;
}

struct prog { const char *bin, *cmd; };
static const struct prog terminals[] = {
    { "foot", "foot" }, { "kitty", "kitty" }, { "alacritty", "alacritty" }, { "wezterm", "wezterm" },
    { "ghostty", "ghostty" }, { "konsole", "konsole" }, { "gnome-terminal", "gnome-terminal" }, { "xterm", "xterm" },
};
static const struct prog launchers[] = {
    { "pacmenu", "pacmenu" }, { "rofi", "rofi -show drun" }, { "fuzzel", "fuzzel" }, { "wmenu-run", "wmenu-run" },
    { "bemenu-run", "bemenu-run" }, { "wofi", "wofi --show drun" }, { "tofi-drun", "tofi-drun" },
};

static const struct prog browsers[] = {
    { "firefox", "firefox" }, { "google-chrome-stable", "google-chrome-stable" }, { "chromium", "chromium" },
    { "brave", "brave" }, { "librewolf", "librewolf" }, { "vivaldi", "vivaldi" }, { "epiphany", "epiphany" },
    { "falkon", "falkon" }, { "qutebrowser", "qutebrowser" },
};
static const struct prog filemanagers[] = {
    { "thunar", "thunar" }, { "nautilus", "nautilus" }, { "dolphin", "dolphin" }, { "pcmanfm-qt", "pcmanfm-qt" },
    { "pcmanfm", "pcmanfm" }, { "nemo", "nemo" }, { "caja", "caja" }, { "spacefm", "spacefm" },
};
/* Lockers that speak ext-session-lock (Wayland). */
static const struct prog lockers[] = {
    { "paclock", "paclock" }, { "hyprlock", "hyprlock" }, { "swaylock", "swaylock" },
    { "waylock", "waylock" }, { "gtklock", "gtklock" },
};
static const struct prog shutdowns[] = {
    { "systemctl", "systemctl poweroff" }, { "loginctl", "loginctl poweroff" }, { "poweroff", "poweroff" },
};
static const struct prog restarts[] = {
    { "systemctl", "systemctl reboot" }, { "loginctl", "loginctl reboot" }, { "reboot", "reboot" },
};
/* Notification daemons: the command that shows the notifications that went away. */
static const struct prog notification_histories[] = {
    { "makoctl", "makoctl restore" }, { "dunstctl", "dunstctl history-pop" }, { "swaync-client", "swaync-client -t" },
};
/* Status bars that use wlr-layer-shell. */
static const struct prog bars[] = {
    { "pacbar", "pacbar" }, { "waybar", "waybar" }, { "yambar", "yambar" }, { "ironbar", "ironbar" },
};
/* Polkit authentication agents (only one can serve a session). */
static const struct prog polyauths[] = {
    { "pacauth", "pacauth" }, { "polkit-gnome-authentication-agent-1", "polkit-gnome-authentication-agent-1" },
    { "lxqt-policykit-agent", "lxqt-policykit-agent" }, { "polkit-kde-authentication-agent-1", "polkit-kde-authentication-agent-1" },
    { "/usr/lib/polkit-gnome/polkit-gnome-authentication-agent-1", "/usr/lib/polkit-gnome/polkit-gnome-authentication-agent-1" },
};

/* Programs that SSH_ASKPASS and SUDO_ASKPASS can name; some are installed outside $PATH. */
static const struct prog askpasses[] = {
#define P(p) { p, p }
    P("pacauth-askpass"), P("ksshaskpass"), P("/usr/lib/seahorse/ssh-askpass"), P("gnome-ssh-askpass"),
    P("/usr/lib/ssh/gnome-ssh-askpass3"), P("/usr/lib/openssh/gnome-ssh-askpass"), P("/usr/libexec/openssh/gnome-ssh-askpass"),
    P("lxqt-openssh-askpass"), P("ssh-askpass"), P("x11-ssh-askpass"), P("/usr/lib/ssh/x11-ssh-askpass"),
#undef P
};
/* The sockets of SSH agents, under $XDG_RUNTIME_DIR: OpenSSH's and GNOME's user services. */
static const char *const agent_sockets[] = { "ssh-agent.socket", "gcr/ssh", "keyring/ssh" };

static char *find_program(const char *setting, const struct prog *list, size_t n) {
    if (strcmp(setting, "auto")) return dupstr(setting);
    for (size_t i = 0; i < n; i++) if (in_path(list[i].bin)) return dupstr(list[i].cmd);
    return NULL;
}

char *config_terminal(const struct config *c) { return find_program(c->terminal, terminals, sizeof terminals / sizeof *terminals); }
char *config_launcher(const struct config *c) { return find_program(c->launcher, launchers, sizeof launchers / sizeof *launchers); }
char *config_browser(const struct config *c) { return find_program(c->browser, browsers, sizeof browsers / sizeof *browsers); }
char *config_filemanager(const struct config *c) { return find_program(c->filemanager, filemanagers, sizeof filemanagers / sizeof *filemanagers); }
char *config_locker(const struct config *c) { return find_program(c->locker, lockers, sizeof lockers / sizeof *lockers); }
char *config_logout(const struct config *c) { return strcmp(c->logout, "auto") ? dupstr(c->logout) : NULL; }
char *config_shutdown(const struct config *c) { return find_program(c->shutdown, shutdowns, sizeof shutdowns / sizeof *shutdowns); }
char *config_restart(const struct config *c) { return find_program(c->restart, restarts, sizeof restarts / sizeof *restarts); }
char *config_notifications_history(const struct config *c) {
    return find_program(c->notifications_history, notification_histories, sizeof notification_histories / sizeof *notification_histories);
}
char *config_bar(const struct config *c) {
    if (!strcmp(c->bar, "none")) return NULL;
    return find_program(c->bar, bars, sizeof bars / sizeof *bars);
}
char *config_empty_workspace_menu(const struct config *c) {
    if (!strcmp(c->empty_workspace_menu, "none")) return NULL;
    if (!strcmp(c->empty_workspace_menu, "launcher")) return config_launcher(c);
    return dupstr(c->empty_workspace_menu);
}
char *config_polyauth(const struct config *c) {
    if (!strcmp(c->polyauth, "none")) return NULL;
    return find_program(c->polyauth, polyauths, sizeof polyauths / sizeof *polyauths);
}

static bool unset(const char *name) {
    const char *v = getenv(name);
    return !v || !*v;
}

static void auth_add(char *out[AUTH_ENV_MAX], size_t *n, const char *name, const char *value) {
    size_t size = strlen(name) + strlen(value) + 2;
    char *s = malloc(size);
    if (!s) abort();
    snprintf(s, size, "%s=%s", name, value);
    out[(*n)++] = s;
}

static char *agent_socket(void) {
    const char *run = getenv("XDG_RUNTIME_DIR");
    if (!run || !*run) return NULL;
    for (size_t i = 0; i < sizeof agent_sockets / sizeof *agent_sockets; i++) {
        char full[1024];
        struct stat st;
        snprintf(full, sizeof full, "%s/%s", run, agent_sockets[i]);
        if (stat(full, &st) == 0 && S_ISSOCK(st.st_mode)) return dupstr(full);
    }
    return NULL;
}

size_t config_auth_env(const struct config *c, char *out[AUTH_ENV_MAX]) {
    size_t n = 0;
    if (strcmp(c->askpass, "none")) {
        bool automatic = !strcmp(c->askpass, "auto");
        char *prog = NULL;
        if (automatic) {
            for (size_t i = 0; i < sizeof askpasses / sizeof *askpasses && !prog; i++) prog = which(askpasses[i].bin);
        } else prog = which(c->askpass);
        /* sudo takes only a full path */
        if (prog && prog[0] == '/') {
            bool ssh = !automatic || unset("SSH_ASKPASS");
            if (ssh) auth_add(out, &n, "SSH_ASKPASS", prog);
            if (ssh && c->askpass_in_terminal && (!automatic || unset("SSH_ASKPASS_REQUIRE")))
                auth_add(out, &n, "SSH_ASKPASS_REQUIRE", "prefer");
            if (!automatic || unset("SUDO_ASKPASS")) auth_add(out, &n, "SUDO_ASKPASS", prog);
        }
        free(prog);
    }
    if (strcmp(c->ssh_agent, "none")) {
        char *sock = NULL;
        if (strcmp(c->ssh_agent, "auto")) sock = config_expand_env(c->ssh_agent);
        else if (unset("SSH_AUTH_SOCK")) sock = agent_socket();
        if (sock && *sock) auth_add(out, &n, "SSH_AUTH_SOCK", sock);
        free(sock);
    }
    return n;
}

static void check_program(struct config_diag *d, const char *what, const char *cmd) {
    char *w = first_word(cmd);
    if (!in_path(w)) report(d, NULL, 0, false, "%s \"%s\" was not found", what, w);
    free(w);
}

void config_validate(struct config *c, struct config_diag *d) {
    bool has_quit = false;
    for (size_t i = 0; i < c->n_binds; i++) {
        struct action *a = &c->binds[i].act;
        if (a->type == ACT_QUIT) has_quit = true;
        if (a->type == ACT_EXEC) check_program(d, "bound command", a->s);
    }
    for (size_t i = 0; i < c->n_mbinds; i++)
        if (c->mbinds[i].act.type == ACT_EXEC) check_program(d, "bound command", c->mbinds[i].act.s);
    if (!has_quit) report(d, NULL, 0, false, "no key is bound to quit; the session can only be ended by closing its windows");
    if (strcmp(c->terminal, "auto")) check_program(d, "terminal", c->terminal);
    if (strcmp(c->launcher, "auto")) check_program(d, "launcher", c->launcher);
    if (strcmp(c->empty_workspace_menu, "none") && strcmp(c->empty_workspace_menu, "launcher"))
        check_program(d, "empty_workspace_menu", c->empty_workspace_menu);
    if (strcmp(c->browser, "auto")) check_program(d, "browser", c->browser);
    if (strcmp(c->filemanager, "auto")) check_program(d, "filemanager", c->filemanager);
    if (strcmp(c->locker, "auto")) check_program(d, "locker", c->locker);
    if (strcmp(c->logout, "auto")) check_program(d, "logout", c->logout);
    if (strcmp(c->shutdown, "auto")) check_program(d, "shutdown", c->shutdown);
    if (strcmp(c->restart, "auto")) check_program(d, "restart", c->restart);
    if (strcmp(c->notifications_history, "auto")) check_program(d, "notifications_history", c->notifications_history);
    if (strcmp(c->bar, "auto") && strcmp(c->bar, "none")) check_program(d, "bar", c->bar);
    if (strcmp(c->polyauth, "auto") && strcmp(c->polyauth, "none")) check_program(d, "polyauth", c->polyauth);
    if (strcmp(c->askpass, "auto") && strcmp(c->askpass, "none")) {
        char *full = which(c->askpass);
        if (!full || full[0] != '/') report(d, NULL, 0, false, "askpass \"%s\" was not found (a program or its path, without options)", c->askpass);
        free(full);
    }
    char *sock = config_expand_env(c->ssh_agent);
    if (!sock) report(d, NULL, 0, false, "ssh_agent: \"${\" needs a variable name and \"}\"");
    free(sock);
}

/* ---- describing bindings ---- */

void action_describe(const struct action *a, char *buf, size_t size) {
    switch (a->type) {
    case ACT_NONE: snprintf(buf, size, _("Nothing (the key is swallowed)")); break;
    case ACT_EXEC: snprintf(buf, size, _("Run: %s"), a->s); break;
    case ACT_TERMINAL: snprintf(buf, size, _("Open a terminal")); break;
    case ACT_LAUNCHER: snprintf(buf, size, _("Open the launcher")); break;
    case ACT_BROWSER: snprintf(buf, size, _("Open the web browser")); break;
    case ACT_FILEMANAGER: snprintf(buf, size, _("Open the file manager in the home folder")); break;
    case ACT_LOCKER: snprintf(buf, size, _("Lock the screen")); break;
    case ACT_LOGOUT: snprintf(buf, size, _("Log out")); break;
    case ACT_SHUTDOWN: snprintf(buf, size, _("Shut down the computer")); break;
    case ACT_RESTART: snprintf(buf, size, _("Restart the computer")); break;
    case ACT_NOTIFICATIONS_HISTORY: snprintf(buf, size, _("Show the notifications that went away")); break;
    case ACT_KEYS: snprintf(buf, size, _("Show these shortcuts")); break;
    case ACT_FOCUS:
        if (a->absolute) snprintf(buf, size, a->i >= DIR_UP ? _("Focus the window %s") : _("Focus the window to the %s"),
                                  a->i == DIR_UP ? _("above") : a->i == DIR_DOWN ? _("below") : _(dir_names[a->i]));
        else snprintf(buf, size, _("Focus the %s window"), a->i > 0 ? _("next") : _("previous"));
        break;
    case ACT_SWAP: snprintf(buf, size, _("Swap the window with the %s one"), a->i > 0 ? _("next") : _("previous")); break;
    case ACT_PROMOTE: snprintf(buf, size, _("Swap the window with the first one")); break;
    case ACT_WORKSPACE:
        if (a->i == WSARG_ALL) snprintf(buf, size, _("Show all workspaces"));
        else if (a->i == WSARG_NEXT) snprintf(buf, size, _("Show the next workspace"));
        else if (a->i == WSARG_PREV) snprintf(buf, size, _("Show the previous workspace"));
        else if (a->i == WSARG_PREVIOUS) snprintf(buf, size, _("Go back to the workspaces shown before"));
        else snprintf(buf, size, _("Show workspace %d"), a->i);
        break;
    case ACT_WORKSPACE_TOGGLE: snprintf(buf, size, _("Show or hide workspace %d as well"), a->i); break;
    case ACT_MOVE_TO_WORKSPACE:
        if (a->i == WSARG_ALL) snprintf(buf, size, _("Put the window on all workspaces"));
        else if (a->i == WSARG_NEXT) snprintf(buf, size, _("Move the window to the next workspace"));
        else if (a->i == WSARG_PREV) snprintf(buf, size, _("Move the window to the previous workspace"));
        else snprintf(buf, size, _("Move the window to workspace %d"), a->i);
        break;
    case ACT_WINDOW_WORKSPACE_TOGGLE: snprintf(buf, size, _("Add or remove workspace %d from the window"), a->i); break;
    case ACT_CLOSE: snprintf(buf, size, _("Close the window")); break;
    case ACT_LAYOUT:
        if (a->i == LAYOUT_PREVIOUS) snprintf(buf, size, _("Back to the previous layout"));
        else if (a->i == LAYOUT_TOGGLE) snprintf(buf, size, _("Toggle between tiled and floating layout"));
        else snprintf(buf, size, _("Layout: %s"), _(layout_names[a->i]));
        break;
    case ACT_FLOAT: snprintf(buf, size, _("Toggle floating for the window")); break;
    case ACT_FULLSCREEN: snprintf(buf, size, _("Toggle fullscreen")); break;
    case ACT_SIZE_PRESET: snprintf(buf, size, _("Resize the floating window to the next preset size")); break;
    case ACT_MOVE: snprintf(buf, size, _("Move the window %s"), _(dir_names[a->i])); break;
    case ACT_RESIZE: snprintf(buf, size, _("Resize the window %s"), _(dir_names[a->i])); break;
    case ACT_FOCUS_OUTPUT: snprintf(buf, size, _("Focus the monitor to the %s"), _(dir_names[a->i])); break;
    case ACT_MOVE_TO_OUTPUT: snprintf(buf, size, _("Move the window to the monitor to the %s"), _(dir_names[a->i])); break;
    case ACT_RELOAD: snprintf(buf, size, _("Reload the configuration")); break;
    case ACT_QUIT: snprintf(buf, size, _("Quit")); break;
    case ACT_VT: snprintf(buf, size, _("Switch to virtual terminal %d"), a->i); break;
    case ACT_KEY: snprintf(buf, size, _("Send the key: %s"), a->s ? a->s : "?"); break;
    case ACT_MAGNIFY: snprintf(buf, size, _("Magnifier: %s"), a->i == 0 ? _("zoom in") : a->i == 1 ? _("zoom out") : _("off")); break;
    case ACT_DRAG_MOVE: snprintf(buf, size, _("Drag to move the window")); break;
    case ACT_DRAG_RESIZE: snprintf(buf, size, _("Drag to resize the window")); break;
    case ACT_DRAG_REARRANGE: snprintf(buf, size, _("Drag to rearrange tiled windows")); break;
    default: snprintf(buf, size, "?"); break;
    }
}

static const char *group_of(const struct binding *b) {
    if (b->locked) return _("Hardware keys");
    switch (b->act.type) {
    case ACT_EXEC: case ACT_TERMINAL: case ACT_LAUNCHER: case ACT_BROWSER: case ACT_FILEMANAGER: case ACT_LOCKER: case ACT_NOTIFICATIONS_HISTORY: case ACT_KEYS: return _("Programs");
    case ACT_FOCUS: case ACT_SWAP: case ACT_PROMOTE: case ACT_CLOSE: case ACT_FLOAT: case ACT_FULLSCREEN: case ACT_SIZE_PRESET:
    case ACT_MOVE: case ACT_RESIZE: case ACT_DRAG_MOVE: case ACT_DRAG_RESIZE: case ACT_DRAG_REARRANGE:
        return _("Windows");
    case ACT_LAYOUT: return _("Layout");
    case ACT_WORKSPACE: case ACT_WORKSPACE_TOGGLE: case ACT_MOVE_TO_WORKSPACE: case ACT_WINDOW_WORKSPACE_TOGGLE:
        return _("Workspaces");
    case ACT_FOCUS_OUTPUT: case ACT_MOVE_TO_OUTPUT: case ACT_MAGNIFY: return _("Monitors");
    default: return _("Session");
    }
}

static void format_keys(const struct config *c, const struct binding *b, bool mouse, char *out, size_t size) {
    static const char *const modnames[] = { "Super", "Alt", "Ctrl", "Shift" };
    out[0] = 0;
    size_t len = 0;
    #define ADD(s) do { if (len < size) len += (size_t)snprintf(out + len, size - len, "%s+", s); } while (0)
    if (b->mods & MODB_MOD) ADD(modnames[c->mod]);
    if (b->mods & MODB_SUPER) ADD("Super");
    if (b->mods & MODB_CTRL) ADD("Ctrl");
    if (b->mods & MODB_ALT) ADD("Alt");
    if (b->mods & MODB_SHIFT) ADD("Shift");
    #undef ADD
    if (len >= size) return;
    if (mouse) snprintf(out + len, size - len, "%s drag", b->keysym == BTN_LEFT ? "left" : b->keysym == BTN_RIGHT ? "right" : "middle");
    else {
        char name[64] = "?";
        xkb_keysym_get_name(b->keysym, name, sizeof name);
        snprintf(out + len, size - len, "%s", name);
    }
}

void config_print_keys(const struct config *c, void *file) {
    FILE *f = file;
    static const char *const groups[] = { N_("Programs"), N_("Windows"), N_("Layout"), N_("Workspaces"), N_("Monitors"), N_("Session"), N_("Hardware keys") };
    fprintf(f, _("Shortcuts in effect (%s is the modifier key)\n"), (const char *[]){ "Super", "Alt", "Ctrl", "Shift" }[c->mod]);
    for (size_t g = 0; g < sizeof groups / sizeof *groups; g++) {
        bool title = false;
        for (int pass = 0; pass < 2; pass++) {
            size_t n = pass ? c->n_mbinds : c->n_binds;
            for (size_t i = 0; i < n; i++) {
                const struct binding *b = pass ? &c->mbinds[i] : &c->binds[i];
                if (b->act.type == ACT_NONE || strcmp(group_of(b), _(groups[g]))) continue;
                char keys[96], what[256];
                format_keys(c, b, pass, keys, sizeof keys);
                action_describe(&b->act, what, sizeof what);
                if (!title) { fprintf(f, "\n%s\n", _(groups[g])); title = true; }
                fprintf(f, "  %-28s %s\n", keys, what);
            }
        }
    }
}
