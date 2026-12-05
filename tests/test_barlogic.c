#include "../src/barlogic.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* A text 10 wide for each UTF-8 character, the ellipsis too. */
static double measure(void *ctx, const char *t) {
    (void)ctx;
    int n = 0;
    for (; *t; t++) if (((unsigned char)*t & 0xC0) != 0x80) n++;
    return n * 10.0;
}

static void fit(const char *text, double w, char *out, double *from, double *to) {
    bar_fit_title(measure, NULL, text, w, out, 300, from, to);
}

/* Valid UTF-8, so a cut never left half of a character. */
static int utf8_ok(const char *s) {
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        int more = c < 0x80 ? 0 : (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : (c >> 3) == 30 ? 3 : -1;
        if (more < 0) return 0;
        while (more--) if (((unsigned char)*++s & 0xC0) != 0x80) return 0;
    }
    return 1;
}

static void test_fit(void) {
    char out[300];
    double from, to;
    const char *title = "abcdefghijklmnopqrstuvwxyz0123";       /* 30 characters, 300 wide */

    fit(title, 300, out, &from, &to);                           /* fits exactly: not cut, for any wider */
    assert(!strcmp(out, title) && from == 300 && isinf(to));
    fit(title, 1e9, out, &from, &to);
    assert(!strcmp(out, title) && isinf(to));

    fit(title, 95, out, &from, &to);                            /* 8 characters and the ellipsis: 90 */
    assert(!strcmp(out, "abcdefgh\xE2\x80\xA6") && from == 90 && to == 100);
    fit(title, 100, out, &from, &to);
    assert(!strcmp(out, "abcdefghi\xE2\x80\xA6") && from == 100 && to == 110);

    fit(title, 10, out, &from, &to);                            /* room for the ellipsis alone */
    assert(!strcmp(out, "\xE2\x80\xA6") && from == 10 && to == 20);
    fit(title, 5, out, &from, &to);                             /* not even that: nothing, until it fits */
    assert(!*out && isinf(from) && from < 0 && to == 10);
    fit(title, 0, out, &from, &to);
    assert(!*out);
    fit(title, -50, out, &from, &to);
    assert(!*out && -50 < to);
    fit("", 0, out, &from, &to);                                /* an empty title fits anywhere */
    assert(!*out && isinf(to));
}

/* The answer is the same all through the range it gives, which is what lets a bar keep it while it is resized. */
static void test_fit_range(void) {
    const char *titles[] = {
        "abcdefghijklmnopqrstuvwxyz0123",
        "\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9",    /* 2 bytes each */
        "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E",            /* 3 bytes each */
        "a", "ab", "",
    };
    for (unsigned t = 0; t < sizeof titles / sizeof *titles; t++)
        for (double w = -20; w <= 340; w += 0.5) {
            char out[300], again[300];
            double from, to, f2, t2;
            fit(titles[t], w, out, &from, &to);
            assert(utf8_ok(out));
            assert(measure(NULL, out) <= (w < 0 ? 0 : w) || !*out);      /* it fits, or there is nothing */
            assert(w >= from && w < to);
            for (double x = from; x < to && x < from + 60; x += 0.5) {   /* every width in the range: the same */
                if (isinf(x)) break;
                fit(titles[t], x, again, &f2, &t2);
                assert(!strcmp(out, again) && f2 == from && t2 == to);
            }
            /* and the width just before the range is another answer */
            if (!isinf(from) && from > -1e8) {
                fit(titles[t], from - 0.5, again, &f2, &t2);
                assert(strcmp(out, again) != 0 || from <= 0);
            }
        }
}

static void test_fit_limits(void) {
    char title[256], out[300];
    double from, to;
    memset(title, 'x', 255);
    title[255] = 0;
    for (double w = 0; w <= 2600; w += 37) {                    /* a longest title, in a buffer of 300 */
        fit(title, w, out, &from, &to);
        assert(strlen(out) < 300 && utf8_ok(out));
    }
    fit(title, 1e9, out, &from, &to);
    assert(!strcmp(out, title));
}

static void test_pool(void) {
    struct pix_pool p = { .n = 0 };
    size_t sz, sz2;
    void *a = pix_pool_take(&p, 1000, &sz);
    assert(a && sz == PIX_POOL_STEP);                          /* rounded up */
    pix_pool_give(&p, a, sz);
    assert(p.n == 1);
    void *b = pix_pool_take(&p, 20000, &sz2);                  /* a bigger draw, within four times: the same block */
    assert(b == a && sz2 == sz && p.n == 0);
    pix_pool_give(&p, b, sz2);

    void *big = pix_pool_take(&p, 10 * PIX_POOL_STEP, &sz);    /* too small for this: a new one */
    assert(big != a && sz == 10 * PIX_POOL_STEP && p.n == 1);
    pix_pool_give(&p, big, sz);
    assert(p.n == 2);
    void *small = pix_pool_take(&p, 20000, &sz);               /* the smaller block that fits, not the big one */
    assert(small == a && sz == PIX_POOL_STEP);
    void *c = pix_pool_take(&p, 3 * PIX_POOL_STEP, &sz2);      /* 3 steps: 10 steps is under four times that */
    assert(c == big && sz2 == 10 * PIX_POOL_STEP);
    pix_pool_give(&p, small, sz);
    pix_pool_give(&p, c, sz2);
    assert(p.n == 2);
    size_t tiny;
    void *t = pix_pool_take(&p, 100, &tiny);                   /* a block over four times the need is not wasted on it */
    assert(t != a && t != big && tiny == PIX_POOL_STEP && p.n == 2);
    free(t);

    pix_pool_clear(&p);
    assert(p.n == 0);

    for (int i = 0; i < BAR_POOL + 3; i++) {                   /* more than it keeps: the rest is freed, not lost */
        void *x = malloc(64);
        pix_pool_give(&p, x, 64);
        assert(p.n <= BAR_POOL);
    }
    assert(p.n == BAR_POOL);
    pix_pool_clear(&p);

    void *h1 = malloc(BAR_POOL_BYTES / 2 + 1), *h2 = malloc(BAR_POOL_BYTES / 2 + 1);   /* together over the byte cap */
    pix_pool_give(&p, h1, BAR_POOL_BYTES / 2 + 1);
    pix_pool_give(&p, h2, BAR_POOL_BYTES / 2 + 1);
    assert(p.n == 1 && p.bytes == BAR_POOL_BYTES / 2 + 1);
    pix_pool_clear(&p);
    assert(p.bytes == 0);

    void *z = pix_pool_take(&p, 0, &sz);                       /* nothing needed is still a block */
    assert(z && sz == 0);
    free(z);
}

static void test_crop(void) {
    struct bar_crop c = bar_lead_crop(500, 400, 28, 1);        /* more room: as drawn, not wider */
    assert(!c.cropped && c.w == 400 && c.h == 28);
    c = bar_lead_crop(400, 400, 28, 1);
    assert(!c.cropped && c.w == 400);
    c = bar_lead_crop(250, 400, 28, 1);                        /* less: cut, one to one */
    assert(c.cropped && c.w == 250 && c.h == 28 && c.src_w == 250 && c.src_h == 28);
    c = bar_lead_crop(250, 400, 28, 1.5);                      /* scale 1.5: the buffer has more pixels */
    assert(c.cropped && c.w == 250 && c.src_w == 375 && c.src_h == 42);
    c = bar_lead_crop(250, 400, 19, 1.25);                     /* a height that is not whole in pixels: rounded up */
    assert(c.src_h == 24);
    c = bar_lead_crop(0, 400, 28, 1);                          /* never nothing */
    assert(c.cropped && c.w == 1);
    c = bar_lead_crop(-9, 400, 28, 1);
    assert(c.w == 1);
    c = bar_lead_crop(0, 0, 28, 1);                            /* nothing drawn yet: stays 1 */
    assert(!c.cropped && c.w == 1);
}

int main(void) {
    test_fit();
    test_fit_range();
    test_fit_limits();
    test_pool();
    test_crop();
    puts("barlogic: ok");
    return 0;
}
