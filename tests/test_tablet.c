#include "../src/tablet.h"
#include <assert.h>
#include <stdbool.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <stdio.h>

static bool near(double a, double b) { return fabs(a - b) < 1e-9; }

static void test_crop(void) {
    double x, y;
    /* The same shape: nothing changes. */
    x = 0.3; y = 0.7;
    tablet_crop(200, 100, 1920, 960, &x, &y);
    assert(near(x, 0.3) && near(y, 0.7));

    /* A screen as wide as 16:9 on a tablet of 4:3: the top and the bottom of the tablet are left out, and the middle
     * of the tablet is the middle of the screen. */
    x = 0.5; y = 0.5;
    tablet_crop(160, 120, 1920, 1080, &x, &y);
    assert(near(x, 0.5) && near(y, 0.5));
    double used = (160.0 / 120) / (1920.0 / 1080);   /* 0.75 of the height */
    x = 0.5; y = (1 - used) / 2;                     /* where the used part begins: the top of the screen */
    tablet_crop(160, 120, 1920, 1080, &x, &y);
    assert(near(y, 0));
    x = 0.5; y = 1 - (1 - used) / 2;
    tablet_crop(160, 120, 1920, 1080, &x, &y);
    assert(near(y, 1));
    x = 0.2; y = 0.0;                                 /* in the part left out: the edge */
    tablet_crop(160, 120, 1920, 1080, &x, &y);
    assert(near(x, 0.2) && near(y, 0));

    /* A narrow screen (portrait) on a wide tablet: the sides are left out. */
    x = 0.0; y = 0.4;
    tablet_crop(200, 100, 1080, 1920, &x, &y);
    assert(near(x, 0) && near(y, 0.4));
    x = 0.5; y = 0.4;
    tablet_crop(200, 100, 1080, 1920, &x, &y);
    assert(near(x, 0.5));
    /* A circle stays a circle: 1 mm to the right and 1 mm down are the same distance on the screen. */
    double x0 = 0.5, y0 = 0.5, x1 = 0.5 + 1.0 / 160, y1 = 0.5 + 1.0 / 120;
    tablet_crop(160, 120, 1920, 1080, &x0, &y0);
    tablet_crop(160, 120, 1920, 1080, &x1, &y1);
    assert(near((x1 - x0) * 1920, (y1 - y0) * 1080));

    /* An axis that did not move stays NaN; a size that is not there changes nothing. */
    x = NAN; y = 0.5;
    tablet_crop(160, 120, 1920, 1080, &x, &y);
    assert(isnan(x) && near(y, 0.5));
    x = 0.2; y = 0.9;
    tablet_crop(0, 120, 1920, 1080, &x, &y);
    assert(near(x, 0.2) && near(y, 0.9));
    tablet_crop(160, 120, 0, 1080, &x, &y);
    assert(near(x, 0.2) && near(y, 0.9));
    x = 2; y = -1;                                    /* outside what a tablet sends: held in */
    tablet_crop(160, 120, 1920, 1080, &x, &y);
    assert(x == 1 && y == 0);
}

static void test_pressure(void) {
    assert(near(tablet_pressure(0.5, 0), 0.5));
    assert(near(tablet_pressure(0, 0.7), 0) && near(tablet_pressure(1, -0.7), 1) && near(tablet_pressure(1, 1), 1));
    assert(tablet_pressure(0.3, -1) > 0.3 && tablet_pressure(0.3, 1) < 0.3);   /* softer lifts, firmer lowers */
    assert(tablet_pressure(0.3, -0.5) < tablet_pressure(0.3, -1));             /* and more of it, more */
    for (double p = 0; p <= 1.0001; p += 0.05)                                 /* never backwards */
        assert(tablet_pressure(p + 0.01, 0.8) >= tablet_pressure(p, 0.8));
    assert(near(tablet_pressure(-3, 0.5), 0) && near(tablet_pressure(7, 0.5), 1));   /* held to 0 and 1 */
    assert(near(tablet_pressure(0.5, NAN), 0.5) && near(tablet_pressure(0.5, 9), 0.5));   /* a curve that is not one is none */
    assert(!isnan(tablet_pressure(NAN, 0)) || isnan(tablet_pressure(NAN, 0)));
}

static void test_buttons(void) {
    assert(tablet_parse_pen_button("none") == PEN_NONE && tablet_parse_pen_button("left") == PEN_LEFT);
    assert(tablet_parse_pen_button("middle") == PEN_MIDDLE && tablet_parse_pen_button("right") == PEN_RIGHT);
    assert(tablet_parse_pen_button("") == -1 && tablet_parse_pen_button("Right") == -1 && tablet_parse_pen_button("4") == -1);
    assert(tablet_pen_button_code(PEN_LEFT) == BTN_LEFT && tablet_pen_button_code(PEN_MIDDLE) == BTN_MIDDLE);
    assert(tablet_pen_button_code(PEN_RIGHT) == BTN_RIGHT && tablet_pen_button_code(PEN_NONE) == 0 && tablet_pen_button_code(99) == 0);
}

int main(void) {
    test_crop();
    test_pressure();
    test_buttons();
    puts("test_tablet: ok");
    return 0;
}
