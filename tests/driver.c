/* Test driver: built only into build/pacland-test (never into the compositor). It reads commands
 * from stdin and injects input through headless devices, and prints the state of the compositor so
 * that shell scripts can check it.
 *   key alt+shift+Return [down|up]      press and release (or only one half of) a key with modifiers
 *   raw Shift_L down|up                 one key by its name, alone (to tap a modifier)
 *   motion X Y                          move the pointer to layout position X Y
 *   button left|right|middle down|up [mods]
 *   tablet proximity in|out X Y         the pen comes near the tablet (X Y from 0 to 1) or leaves it
 *   tablet axis X Y PRESSURE            the pen moves, pressing with PRESSURE (0 to 1)
 *   tablet tip down|up X Y              the pen touches the tablet, or is lifted
 *   tablet button stylus|stylus2 down|up
 *   dump                                print outputs and windows
 *   quit                                exit the driver (the compositor keeps running)
 */
#include <linux/input-event-codes.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <wlr/interfaces/wlr_keyboard.h>
#include <wlr/interfaces/wlr_pointer.h>
#include <wlr/interfaces/wlr_tablet_tool.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_pointer.h>
#include <wlr/types/wlr_tablet_tool.h>

#include "../src/server.h"

static struct wlr_keyboard tkb, *kbd = &tkb;
static struct wlr_pointer tptr, *ptr = &tptr;
static struct wlr_tablet ttab, *tab = &ttab;
static struct wlr_tablet_tool ttool, *tool = &ttool;
static const struct wlr_keyboard_impl kbd_impl = { .name = "test-keyboard" };
static const struct wlr_pointer_impl ptr_impl = { .name = "test-pointer" };
static const struct wlr_tablet_impl tab_impl = { .name = "test-tablet" };

static uint32_t now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000);
}

static uint32_t keycode_for(const char *name) {
    xkb_keysym_t sym = xkb_keysym_from_name(name, XKB_KEYSYM_CASE_INSENSITIVE);
    if (sym == XKB_KEY_NoSymbol && strlen(name) == 1) sym = xkb_utf32_to_keysym((unsigned char)name[0]);
    for (xkb_keycode_t k = 8; k < 256; k++) {
        const xkb_keysym_t *syms;
        int n = xkb_keymap_key_get_syms_by_level(kbd->keymap, k, 0, 0, &syms);
        for (int i = 0; i < n; i++)
            if (xkb_keysym_to_lower(syms[i]) == xkb_keysym_to_lower(sym)) return k - 8;
    }
    return 0;
}

static void send_key(uint32_t code, bool down) {
    struct wlr_keyboard_key_event ev = {
        .time_msec = now_ms(), .keycode = code, .update_state = true,
        .state = down ? WL_KEYBOARD_KEY_STATE_PRESSED : WL_KEYBOARD_KEY_STATE_RELEASED,
    };
    wlr_keyboard_notify_key(kbd, &ev);
}

static void key_cmd(char *spec, const char *phase) {
    uint32_t mods[4], n = 0, key = 0;
    char *save = NULL;
    for (char *t = strtok_r(spec, "+", &save); t; t = strtok_r(NULL, "+", &save)) {
        if (!strcasecmp(t, "alt")) mods[n++] = KEY_LEFTALT;
        else if (!strcasecmp(t, "shift")) mods[n++] = KEY_LEFTSHIFT;
        else if (!strcasecmp(t, "ctrl")) mods[n++] = KEY_LEFTCTRL;
        else if (!strcasecmp(t, "super")) mods[n++] = KEY_LEFTMETA;
        else key = keycode_for(t);
    }
    if (!key) { printf("error: unknown key\n"); return; }
    bool down = !phase || strcmp(phase, "up");
    bool up = !phase || strcmp(phase, "down");
    if (down) { for (uint32_t i = 0; i < n; i++) send_key(mods[i], true); send_key(key, true); }
    if (up) { send_key(key, false); for (uint32_t i = n; i-- > 0;) send_key(mods[i], false); }
}

static void motion_cmd(double x, double y) {
    struct wlr_box b;
    wlr_output_layout_get_box(srv.output_layout, NULL, &b);
    struct wlr_pointer_motion_absolute_event ev = {
        .pointer = ptr, .time_msec = now_ms(), .x = (x - b.x) / b.width, .y = (y - b.y) / b.height,
    };
    wl_signal_emit_mutable(&ptr->events.motion_absolute, &ev);
    wl_signal_emit_mutable(&ptr->events.frame, ptr);
}

static void button_cmd(const char *which, bool down, char *mods) {
    uint32_t code = !strcmp(which, "left") ? BTN_LEFT : !strcmp(which, "right") ? BTN_RIGHT : BTN_MIDDLE;
    uint32_t m[4], n = 0;
    char *save = NULL;
    if (mods)
        for (char *t = strtok_r(mods, "+ ", &save); t; t = strtok_r(NULL, "+ ", &save)) {
            if (!strcasecmp(t, "alt")) m[n++] = KEY_LEFTALT;
            else if (!strcasecmp(t, "shift")) m[n++] = KEY_LEFTSHIFT;
            else if (!strcasecmp(t, "ctrl")) m[n++] = KEY_LEFTCTRL;
            else if (!strcasecmp(t, "super")) m[n++] = KEY_LEFTMETA;
        }
    if (down) for (uint32_t i = 0; i < n; i++) send_key(m[i], true);
    struct wlr_pointer_button_event ev = {
        .pointer = ptr, .time_msec = now_ms(), .button = code,
        .state = down ? WL_POINTER_BUTTON_STATE_PRESSED : WL_POINTER_BUTTON_STATE_RELEASED,
    };
    wl_signal_emit_mutable(&ptr->events.button, &ev);
    wl_signal_emit_mutable(&ptr->events.frame, ptr);
    if (!down) for (uint32_t i = n; i-- > 0;) send_key(m[i], false);
}

/* The pen: the events a tablet device sends, as libinput sends them. */
static void tablet_proximity(bool in, double x, double y) {
    struct wlr_tablet_tool_proximity_event ev = {
        .tablet = tab, .tool = tool, .time_msec = now_ms(), .x = x, .y = y,
        .state = in ? WLR_TABLET_TOOL_PROXIMITY_IN : WLR_TABLET_TOOL_PROXIMITY_OUT,
    };
    wl_signal_emit_mutable(&tab->events.proximity, &ev);
}

static void tablet_axis(double x, double y, double pressure) {
    struct wlr_tablet_tool_axis_event ev = {
        .tablet = tab, .tool = tool, .time_msec = now_ms(), .x = x, .y = y, .pressure = pressure,
        .updated_axes = WLR_TABLET_TOOL_AXIS_X | WLR_TABLET_TOOL_AXIS_Y | WLR_TABLET_TOOL_AXIS_PRESSURE,
    };
    wl_signal_emit_mutable(&tab->events.axis, &ev);
}

static void tablet_tip(bool down, double x, double y) {
    struct wlr_tablet_tool_tip_event ev = {
        .tablet = tab, .tool = tool, .time_msec = now_ms(), .x = x, .y = y,
        .state = down ? WLR_TABLET_TOOL_TIP_DOWN : WLR_TABLET_TOOL_TIP_UP,
    };
    wl_signal_emit_mutable(&tab->events.tip, &ev);
}

static void tablet_button_cmd(const char *which, bool down) {
    struct wlr_tablet_tool_button_event ev = {
        .tablet = tab, .tool = tool, .time_msec = now_ms(),
        .button = !strcmp(which, "stylus2") ? BTN_STYLUS2 : BTN_STYLUS,
        .state = down ? WLR_BUTTON_PRESSED : WLR_BUTTON_RELEASED,
    };
    wl_signal_emit_mutable(&tab->events.button, &ev);
}

/* tablet SUBCOMMAND ...: the pen, as the commands at the top of this file say. */
static void tablet_cmd(const char *line) {
    char a[32] = "", b[32] = "";
    double x = 0, y = 0, p = 0;
    if (sscanf(line, "tablet proximity %31s %lf %lf", a, &x, &y) == 3)
        tablet_proximity(!strcmp(a, "in"), x, y);
    else if (sscanf(line, "tablet axis %lf %lf %lf", &x, &y, &p) == 3)
        tablet_axis(x, y, p);
    else if (sscanf(line, "tablet tip %31s %lf %lf", a, &x, &y) == 3)
        tablet_tip(!strcmp(a, "down"), x, y);
    else if (sscanf(line, "tablet button %31s %31s", a, b) == 2)
        tablet_button_cmd(a, !strcmp(b, "down"));
    else
        printf("error: tablet proximity in|out X Y | axis X Y PRESSURE | tip down|up X Y | button stylus|stylus2 down|up\n");
}

static const char *layout_name(enum layout_kind k) {
    return k == LAYOUT_TILE ? "tile" : k == LAYOUT_FLOATING ? "floating" : "monocle";
}

static void dump(void) {
    struct output *o;
    wl_list_for_each(o, &srv.outputs, link)
        printf("output %d %s %d,%d %dx%d usable %d,%d %dx%d shown=%#x layout=%s\n", o->index, o->wlr->name,
            o->full.x, o->full.y, o->full.width, o->full.height, o->usable.x, o->usable.y, o->usable.width, o->usable.height,
            o->shown, layout_name(o->layout));
    wl_list_for_each(o, &srv.outputs, link)
        for (int l = 0; l < 4; l++) {
            struct layer_surface *s;
            wl_list_for_each(s, &o->layer_surfaces[l], link) {
                int lx = 0, ly = 0, n = 0;
                wlr_scene_node_coords(&s->scene->tree->node, &lx, &ly);
                for (int i = 0; i < WS_COUNT; i++) if (s->zones[i].w > 0) n++;
                printf("layer %d \"%s\" at %d,%d %dx%d zones=%d", l, s->wlr->namespace, lx, ly,
                    s->wlr->current.actual_width, s->wlr->current.actual_height, n);
                for (int i = 0; i < WS_COUNT; i++)
                    if (s->zones[i].w > 0) printf(" %d:%d,%d,%dx%d", i + 1, s->zones[i].x, s->zones[i].y, s->zones[i].w, s->zones[i].h);
                printf("\n");
            }
        }
    struct view *v;
    wl_list_for_each(v, &srv.views, link)
        printf("view \"%s\" out=%d ws=%#x box=%d,%d %dx%d border=#%02x%02x%02x group=%d %s%s%s%s\n", view_title(v),
            v->out ? v->out->index : -1, v->ws, v->box.x, v->box.y, v->box.width, v->box.height,
            (int)(v->border[0]->color[0] * 255 + .5f), (int)(v->border[0]->color[1] * 255 + .5f), (int)(v->border[0]->color[2] * 255 + .5f),
            view_group(v), v->floating ? "floating " : "", v->fullscreen ? "fullscreen " : "", v->urgent ? "urgent " : "",
            srv.focused == v ? "focused" : "");
    printf("mode %d\n", (int)srv.mode);
    printf("end\n");
    fflush(stdout);
}

static int on_stdin(int fd, uint32_t mask, void *data) {
    (void)mask; (void)data;
    static char buf[4096];
    static size_t len;
    ssize_t n = read(fd, buf + len, sizeof buf - len - 1);
    if (n <= 0) return 0;
    len += (size_t)n;
    buf[len] = 0;
    char *start = buf, *nl;
    while ((nl = strchr(start, '\n'))) {
        *nl = 0;
        char a[64] = "", b[256] = "", c[64] = "", d[128] = "";
        sscanf(start, "%63s %255s %63s %127[^\n]", a, b, c, d);
        if (!strcmp(a, "key")) key_cmd(b, *c ? c : NULL);
        else if (!strcmp(a, "raw")) {
            uint32_t code = keycode_for(b);
            if (!code || (strcmp(c, "down") && strcmp(c, "up"))) printf("error: raw KEY down|up\n");
            else send_key(code, !strcmp(c, "down"));
        }
        else if (!strcmp(a, "motion")) motion_cmd(atof(b), atof(c));
        else if (!strcmp(a, "button")) button_cmd(b, !strcmp(c, "down"), *d ? d : NULL);
        else if (!strcmp(a, "tablet")) tablet_cmd(start);
        else if (!strcmp(a, "dump")) dump();
        else if (!strcmp(a, "rmoutput")) { struct output *o = output_by_index(atoi(b)); if (o) wlr_output_destroy(o->wlr); }
        else if (!strcmp(a, "heap")) { malloc_trim(0); struct mallinfo2 mi = mallinfo2(); printf("heap %zu\nend\n", mi.uordblks); fflush(stdout); }
        start = nl + 1;
    }
    len = strlen(start);
    memmove(buf, start, len + 1);
    return 0;
}

void test_driver_init(void) {
    wlr_keyboard_init(&tkb, &kbd_impl, "test-keyboard");
    wlr_pointer_init(&tptr, &ptr_impl, "test-pointer");
    wlr_tablet_init(&ttab, &tab_impl, "test-tablet");
    tab->width_mm = 100;
    tab->height_mm = 100;
    wl_signal_init(&tool->events.destroy);
    tool->type = WLR_TABLET_TOOL_TYPE_PEN;
    tool->pressure = tool->tilt = tool->distance = true;
    wl_signal_emit_mutable(&srv.backend->events.new_input, &tkb.base);
    wl_signal_emit_mutable(&srv.backend->events.new_input, &tptr.base);
    wl_signal_emit_mutable(&srv.backend->events.new_input, &tab->base);
    wl_event_loop_add_fd(srv.loop, STDIN_FILENO, WL_EVENT_READABLE, on_stdin, NULL);
}
