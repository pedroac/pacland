#include "../src/magnify.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>

static int near(double a, double b) { return fabs(a - b) < 1e-9; }

static void test_viewport(void) {
    /* Not zoomed: all of it. */
    struct mag_box b = mag_viewport(1, 1920, 1080, 500, 500);
    assert(near(b.x, 0) && near(b.y, 0) && near(b.w, 1920) && near(b.h, 1080));
    b = mag_viewport(0.5, 1920, 1080, 500, 500);                    /* less than 1 is not a zoom out */
    assert(near(b.w, 1920) && near(b.h, 1080));

    /* Twice: half of it; the pointer at the corners shows the corners. */
    b = mag_viewport(2, 1920, 1080, 0, 0);
    assert(near(b.x, 0) && near(b.y, 0) && near(b.w, 960) && near(b.h, 540));
    b = mag_viewport(2, 1920, 1080, 1920, 1080);
    assert(near(b.x, 960) && near(b.y, 540) && near(b.x + b.w, 1920) && near(b.y + b.h, 1080));
    b = mag_viewport(2, 1920, 1080, 960, 540);                       /* in the middle: the middle */
    assert(near(b.x, 480) && near(b.y, 270));

    /* The pointer is at the same relative place in what is shown as on the screen, so a click lands where it shows. */
    for (double z = 1.5; z <= 8; z += 0.5)
        for (double p = 0; p <= 1920; p += 160) {
            b = mag_viewport(z, 1920, 1080, p, 100);
            assert(near((p - b.x) / b.w, p / 1920));
        }

    /* Always inside the output, however odd the numbers. */
    double odd[] = { -50, 0, 1e9, -1e9, NAN, INFINITY, -INFINITY };
    for (size_t i = 0; i < sizeof odd / sizeof *odd; i++)
        for (size_t j = 0; j < sizeof odd / sizeof *odd; j++) {
            b = mag_viewport(3, 1280, 720, odd[i], odd[j]);
            assert(b.x >= 0 && b.y >= 0 && b.x + b.w <= 1280 + 1e-9 && b.y + b.h <= 720 + 1e-9 && near(b.w, 1280 / 3.0));
        }
    b = mag_viewport(NAN, 1280, 720, 10, 10);
    assert(near(b.w, 1280));
    b = mag_viewport(INFINITY, 1280, 720, 10, 10);
    assert(near(b.w, 1280));
    b = mag_viewport(2, 0, 720, 10, 10);                             /* no output: nothing */
    assert(near(b.w, 0) && near(b.h, 0));
    b = mag_viewport(2, -5, -5, 10, 10);
    assert(near(b.w, 0));
}

static void test_step(void) {
    assert(near(mag_step(1, 1, 0.5, 8), 1.5));
    assert(near(mag_step(1.5, 1, 0.5, 8), 2));
    assert(near(mag_step(2, -1, 0.5, 8), 1.5));
    assert(near(mag_step(1.5, -1, 0.5, 8), 1));
    assert(near(mag_step(1, -1, 0.5, 8), 1));                        /* never below 1 */
    assert(near(mag_step(7.8, 1, 0.5, 8), 8));                       /* never above the max */
    assert(near(mag_step(8, 1, 0.5, 8), 8));
    assert(near(mag_step(5, 0, 0.5, 8), 1));                         /* reset */
    assert(near(mag_step(3, 1, 0.1, 8), 3.1));
    double z = 1;                                                    /* a long walk up and down does not drift */
    for (int i = 0; i < 70; i++) z = mag_step(z, 1, 0.1, 8);
    assert(near(z, 8));
    for (int i = 0; i < 70; i++) z = mag_step(z, -1, 0.1, 8);
    assert(z == 1);
    /* What makes no sense is replaced. */
    assert(near(mag_step(1, 1, NAN, 8), 1.5));
    assert(near(mag_step(1, 1, 0, 8), 1.5));
    assert(near(mag_step(1, 1, -2, 8), 1.5));
    assert(near(mag_step(1, 1, 99, 8), 1.5));
    assert(near(mag_step(7.8, 1, 0.5, NAN), 8));
    assert(near(mag_step(7.8, 1, 0.5, 0.2), 8));
    assert(near(mag_step(NAN, 1, 0.5, 8), 1.5));
    assert(near(mag_step(-3, 1, 0.5, 8), 1.5));
    assert(near(mag_step(INFINITY, -1, 0.5, 8), 1));           /* not a usable zoom: starts from 1 */
    assert(near(mag_step(1, 7, 0.5, 8), 1.5));                       /* any positive direction is in */
    assert(near(mag_step(2, -7, 0.5, 8), 1.5));
}

int main(void) {
    test_viewport();
    test_step();
    puts("magnify: ok");
    return 0;
}
