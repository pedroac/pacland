#include "../src/layout.h"
#include <assert.h>
#include <stdio.h>

static void test_huge_gap(void) {
    struct box a = { 0, 0, 50, 50 };
    struct box m = layout_monocle(a, 100);
    assert(m.w >= 1 && m.h >= 1);
}

static void test_monocle(void) {
    struct box m = layout_monocle((struct box){ 0, 0, 100, 80 }, 5);
    assert(m.x == 5 && m.y == 5 && m.w == 90 && m.h == 70);
}

static void test_boundary(void) {
    double wa = 1, wb = 1;
    layout_set_boundary(&wa, &wb, 0, 100, 25);
    assert(wa + wb > 1.999 && wa + wb < 2.001 && wa < 0.51 && wa > 0.49);
    layout_set_boundary(&wa, &wb, 0, 100, 1);          /* never below a tenth of the pair */
    assert(wa >= 0.19 && wa <= 0.21);
}

static void test_border_edges(void) {
    struct box b = { 100, 100, 200, 150 };
    assert(box_border_edges(&b, 2, 4, 16, 200, 200) == 0);                    /* the inside */
    assert(box_border_edges(&b, 2, 4, 16, 50, 50) == 0);                      /* far outside */
    assert(box_border_edges(&b, 2, 4, 16, 100, 200) == EDGE_L);
    assert(box_border_edges(&b, 2, 4, 16, 97, 200) == EDGE_L);                /* just outside the box */
    assert(box_border_edges(&b, 2, 4, 16, 299, 200) == EDGE_R);
    assert(box_border_edges(&b, 2, 4, 16, 200, 100) == EDGE_T);
    assert(box_border_edges(&b, 2, 4, 16, 200, 251) == EDGE_B);
    assert(box_border_edges(&b, 2, 4, 16, 105, 100) == (EDGE_T | EDGE_L));    /* near a corner */
    assert(box_border_edges(&b, 2, 4, 16, 299, 245) == (EDGE_B | EDGE_R));
    assert(box_border_edges(&b, 0, 0, 16, 200, 200) == 0);
    struct box tiny = { 0, 0, 3, 3 };                                         /* the border covers it all */
    assert(box_border_edges(&tiny, 2, 0, 16, 1, 1) != 0);
}

static void test_drag_edges(void) {
    struct box s = { 100, 100, 200, 150 }, r;
    r = box_drag_edges(s, EDGE_R | EDGE_B, 30, -20, 120, 80);
    assert(r.x == 100 && r.y == 100 && r.w == 230 && r.h == 130);
    r = box_drag_edges(s, EDGE_L | EDGE_T, 30, 20, 120, 80);                  /* the far corner stays */
    assert(r.x == 130 && r.y == 120 && r.w == 170 && r.h == 130);
    assert(r.x + r.w == 300 && r.y + r.h == 250);
    r = box_drag_edges(s, EDGE_L, 500, 0, 120, 80);                           /* never below the minimum */
    assert(r.w == 120 && r.x + r.w == 300);
    r = box_drag_edges(s, EDGE_B, 0, -500, 120, 80);
    assert(r.h == 80 && r.y == 100);
}

static void test_zone_at(void) {
    struct box z[3] = { { 0, 0, 0, 20 }, { 10, 0, 30, 20 }, { 40, 0, 30, 20 } };
    assert(box_zone_at(z, 3, 5, 5) == -1);                    /* the first has no width: not set */
    assert(box_zone_at(z, 3, 10, 0) == 1);
    assert(box_zone_at(z, 3, 39, 19) == 1);
    assert(box_zone_at(z, 3, 40, 5) == 2);                    /* the edge belongs to the next one */
    assert(box_zone_at(z, 3, 70, 5) == -1 && box_zone_at(z, 3, 20, 20) == -1);
    assert(box_zone_at(z, 0, 20, 5) == -1);
}

static void test_place_floating(void) {
    struct box area = { 0, 0, 1000, 600 };
    struct box p = layout_place_floating(area, 400, 300, NULL, 0, 6, 30);
    assert(p.x == 300 && p.y == 150);                                  /* nothing there: centered */
    struct box mid = { 400, 150, 200, 300 };
    p = layout_place_floating(area, 200, 300, &mid, 1, 6, 30);         /* the center is taken: beside it, not over it */
    assert(p.x == 606 && p.y == 150);
    struct box right = { 606, 150, 200, 300 };
    struct box two_mid[2] = { right, mid };
    p = layout_place_floating(area, 200, 300, two_mid, 2, 6, 30);      /* no room beside the newest: tried beside the next one */
    assert(p.x == 194 && p.y == 150);
    struct box wide[2] = { { 0, 0, 900, 300 }, { 0, 300, 900, 300 } };
    p = layout_place_floating(area, 400, 300, wide, 2, 6, 30);         /* only a strip is free: it does not fit */
    assert(p.x == 30 && p.y == 30);                                    /* so it is offset from the first */
    struct box full = { 0, 0, 1000, 600 };
    p = layout_place_floating(area, 400, 300, &full, 1, 6, 30);
    assert(p.x == 30 && p.y == 30);
    struct box corner = { 700, 400, 300, 200 };                       /* offset would leave the area: back to its corner */
    struct box two[2] = { corner, { 0, 0, 700, 400 } };
    p = layout_place_floating((struct box){ 0, 0, 1000, 600 }, 900, 590, two, 2, 6, 30);
    assert(p.x == 0 && p.y == 0);
}

static void test_preset(void) {
    struct box area = { 0, 30, 2560, 1410 }, now = { 100, 100, 800, 600 };
    bool shrunk;
    struct box b = layout_preset(area, now, 1920, 1080, false, 1, &shrunk);     /* fits: exact, pushed inside */
    assert(!shrunk && b.w == 1920 && b.h == 1080 && b.x == 0 && b.y == 30);
    b = layout_preset(area, (struct box){ 1000, 500, 400, 400 }, 200, 100, false, 1, &shrunk);
    assert(b.x == 1100 && b.y == 650);                                          /* the center stays */
    b = layout_preset(area, now, 1080, 1920, false, 1, &shrunk);                /* too tall: the shape stays */
    assert(shrunk && b.w == 792 && b.h == 1408);                               /* exactly 9:16, not 793x1410 */
    b = layout_preset((struct box){ 0, 30, 1920, 1050 }, now, 1920, 1080, false, 1, &shrunk);
    assert(shrunk && b.w == 1856 && b.h == 1044);                              /* exactly 16:9, not 1867x1050 */
    b = layout_preset((struct box){ 0, 0, 1000, 700 }, now, 1366, 768, false, 1, &shrunk);
    assert(shrunk && b.w == 1000 && b.h == 562);                               /* 683:384 would give 683x384: rounded */
    b = layout_preset(area, now, 1920, 1080, false, 2, &shrunk);                /* the screen's pixels, not the layout's */
    assert(!shrunk && b.w == 960 && b.h == 540);
    b = layout_preset(area, now, 1, 1, true, 1, &shrunk);                       /* a ratio: as large as fits */
    assert(!shrunk && b.w == 1410 && b.h == 1410);
    b = layout_preset(area, (struct box){ 2500, 1400, 100, 100 }, 400, 300, false, 1, &shrunk);
    assert(b.x == 2160 && b.y == 1140);
}

int main(void) {
    test_huge_gap();
    test_monocle();
    test_boundary();
    test_border_edges();
    test_drag_edges();
    test_zone_at();
    test_place_floating();
    test_preset();
    puts("layout: ok");
    return 0;
}
