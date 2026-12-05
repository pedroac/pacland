/* A small X11 client to try the compositor's Xwayland support with (not installed): it opens a red window and
 * prints "configure X Y W H" each time the window manager tells it where it is.
 *     xclient [-t TITLE] [-c CLASS] [-s WxH] [-o X,Y]
 * -o makes the window override-redirect (a menu or tooltip) at X,Y. It runs until it is killed. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <xcb/xcb.h>

int main(int argc, char **argv) {
    const char *title = "xclient", *class = "xclient";
    int w = 300, h = 200, ox = 0, oy = 0, redirect = 0;
    for (int i = 1; i + 1 < argc; i += 2) {
        if (!strcmp(argv[i], "-t")) title = argv[i + 1];
        else if (!strcmp(argv[i], "-c")) class = argv[i + 1];
        else if (!strcmp(argv[i], "-s")) sscanf(argv[i + 1], "%dx%d", &w, &h);
        else if (!strcmp(argv[i], "-o")) { redirect = 1; sscanf(argv[i + 1], "%d,%d", &ox, &oy); }
    }
    xcb_connection_t *c = xcb_connect(NULL, NULL);
    if (xcb_connection_has_error(c)) { fprintf(stderr, "cannot connect to the X server\n"); return 1; }
    xcb_screen_t *s = xcb_setup_roots_iterator(xcb_get_setup(c)).data;
    xcb_window_t win = xcb_generate_id(c);
    uint32_t values[3] = { 0xff0000, (uint32_t)redirect, XCB_EVENT_MASK_EXPOSURE | XCB_EVENT_MASK_STRUCTURE_NOTIFY };
    xcb_create_window(c, XCB_COPY_FROM_PARENT, win, s->root, (int16_t)ox, (int16_t)oy, (uint16_t)w, (uint16_t)h, 0,
        XCB_WINDOW_CLASS_INPUT_OUTPUT, s->root_visual, XCB_CW_BACK_PIXEL | XCB_CW_OVERRIDE_REDIRECT | XCB_CW_EVENT_MASK, values);
    xcb_change_property(c, XCB_PROP_MODE_REPLACE, win, XCB_ATOM_WM_NAME, XCB_ATOM_STRING, 8, (uint32_t)strlen(title), title);
    char cls[256];
    int n = snprintf(cls, sizeof cls, "%s%c%s", class, 0, class) + 1;
    xcb_change_property(c, XCB_PROP_MODE_REPLACE, win, XCB_ATOM_WM_CLASS, XCB_ATOM_STRING, 8, (uint32_t)n, cls);
    xcb_map_window(c, win);
    xcb_flush(c);
    xcb_generic_event_t *e;
    while ((e = xcb_wait_for_event(c))) {
        if ((e->response_type & 0x7f) == XCB_CONFIGURE_NOTIFY) {
            xcb_configure_notify_event_t *ev = (void *)e;
            printf("configure %d %d %d %d\n", ev->x, ev->y, ev->width, ev->height);
            fflush(stdout);
        }
        free(e);
    }
    return 0;
}
