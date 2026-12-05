#include "../src/tree.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char names[] = "ABCDEFG";
static char *N(char c) { return &names[c - 'A']; }

static struct tnode *build(const char *letters) {
    struct tnode *r = NULL;
    for (; *letters; letters++) r = tree_add(r, N(*letters));
    return r;
}
static const char *fmt(struct tnode *r) {
    static char buf[128];
    tree_format(r, buf, sizeof buf);
    return buf;
}
static void weights3(struct tnode *r, double a, double b, double c) {
    r->kid[0]->w = a; r->kid[1]->w = b; r->kid[2]->w = c;
}
static struct box at(struct tnode *r, char c) {
    struct box b = { 0, 0, 0, 0 };
    assert(tree_rect(r, (struct box){ 0, 0, 1000, 600 }, 0, N(c), &b));
    return b;
}
#define EQ(r, s) do { if (strcmp(fmt(r), s)) { printf("%s != %s (line %d)\n", fmt(r), s, __LINE__); assert(0); } } while (0)
static bool near(int a, int b) { return a - b <= 1 && b - a <= 1; }

static void test_add_remove(void) {
    struct tnode *r = build("ABC");
    EQ(r, "(A B C)");
    assert(near(at(r, 'B').w, 333));
    r = tree_remove(r, N('B'));
    EQ(r, "(A C)");
    assert(near(at(r, 'A').w, 500));
    r = tree_remove(r, N('A'));
    EQ(r, "C");
    r = tree_remove(r, N('C'));
    assert(!r);
}

static void test_add_best(void) {
    struct box area = { 0, 0, 1000, 600 };
    struct tnode *r = NULL;
    r = tree_add_best(r, N('A'), area, 0);
    r = tree_add_best(r, N('B'), area, 0);
    EQ(r, "(A B)");                                          /* a wide screen: side by side */
    r = tree_add_best(r, N('C'), area, 0);                   /* 500x600 each: taller, so stack */
    EQ(r, "([A C] B)");
    r = tree_add_best(r, N('D'), area, 0);                   /* B is the largest and taller than wide */
    EQ(r, "([A C] [B D])");
    assert(near(at(r, 'A').w, 500) && near(at(r, 'A').h, 300) && near(at(r, 'D').h, 300));
    tree_free(r);

    /* B wide: 200 | 800 on 1000x600, so the new window goes beside B */
    r = build("AB");
    r->kid[0]->w = 0.2; r->kid[1]->w = 0.8;
    r = tree_add_best(r, N('C'), area, 0);
    EQ(r, "(A B C)");
    assert(near(at(r, 'A').w, 200) && near(at(r, 'B').w, 400) && near(at(r, 'C').w, 400));
    tree_free(r);

    /* B tall: 400 | 600 on 1000x1500, so the new window goes below B */
    struct box tall = { 0, 0, 1000, 1500 };
    r = build("AB");
    r->kid[0]->w = 0.4; r->kid[1]->w = 0.6;
    r = tree_add_best(r, N('C'), tall, 0);
    EQ(r, "(A [B C])");
    assert(near(at(r, 'A').w, 400) && near(at(r, 'B').w, 600));
    tree_free(r);
}

static void test_row_swap_insert(void) {
    struct tnode *r = build("ABC");
    weights3(r, 0.2, 0.3, 0.5);
    r = tree_drop(r, N('C'), N('A'), DROP_SWAP);            /* places keep their sizes */
    EQ(r, "(C B A)");
    assert(near(at(r, 'C').w, 200) && near(at(r, 'A').w, 500));
    tree_free(r);

    r = build("ABC");
    weights3(r, 0.2, 0.3, 0.5);
    r = tree_drop(r, N('C'), N('A'), DROP_COL_LEFT);        /* CAB, every window keeps its size */
    EQ(r, "(C A B)");
    assert(near(at(r, 'C').w, 500) && near(at(r, 'A').w, 200) && near(at(r, 'B').w, 300));
    tree_free(r);
}

static void test_row_to_stack(void) {
    /* ABC, drag A to the top of B or B to the bottom of A: the same layout */
    struct tnode *r = build("ABC");
    r = tree_drop(r, N('A'), N('B'), DROP_ABOVE);
    EQ(r, "([A B] C)");
    assert(near(at(r, 'C').w, 333) && near(at(r, 'A').w, 667) && near(at(r, 'B').h, 300));
    tree_free(r);
    r = build("ABC");
    r = tree_drop(r, N('B'), N('A'), DROP_BELOW);
    EQ(r, "([A B] C)");
    tree_free(r);

    /* sizes: a < b < c; C onto the top of A. B keeps its width; C and A share a + c */
    r = build("ABC");
    weights3(r, 0.2, 0.3, 0.5);
    r = tree_drop(r, N('C'), N('A'), DROP_ABOVE);
    EQ(r, "([C A] B)");
    assert(near(at(r, 'B').w, 300) && near(at(r, 'C').w, 700) && near(at(r, 'A').w, 700));
    assert(near(at(r, 'C').h, 300) && near(at(r, 'A').h, 300));
    tree_free(r);

    /* C onto the top of B: A is untouched */
    r = build("ABC");
    weights3(r, 0.2, 0.3, 0.5);
    r = tree_drop(r, N('C'), N('B'), DROP_ABOVE);
    EQ(r, "(A [C B])");
    assert(near(at(r, 'A').w, 200) && near(at(r, 'C').w, 800) && near(at(r, 'B').w, 800));
    tree_free(r);
}

static void test_nested(void) {
    struct tnode *r = build("ABC");
    r = tree_drop(r, N('A'), N('B'), DROP_ABOVE);           /* ([A B] C) */
    r = tree_drop(r, N('C'), N('A'), DROP_ABOVE);           /* C leaves; the column takes its width; three rows */
    EQ(r, "[C A B]");
    assert(near(at(r, 'C').h, 200) && near(at(r, 'A').h, 200) && near(at(r, 'B').h, 200));
    assert(near(at(r, 'A').w, 1000));
    tree_free(r);

    /* A to the left of C in ([A B] C): B takes the free place, then A goes before C */
    r = build("ABC");
    r = tree_drop(r, N('A'), N('B'), DROP_ABOVE);
    r = tree_drop(r, N('A'), N('C'), DROP_COL_LEFT);
    EQ(r, "(B A C)");
    tree_free(r);

    /* C to the left of A in ([A B] C): B stretches under both, A and C share the top */
    r = build("ABC");
    r = tree_drop(r, N('A'), N('B'), DROP_ABOVE);
    r = tree_drop(r, N('C'), N('A'), DROP_COL_LEFT);
    EQ(r, "[(C A) B]");
    assert(near(at(r, 'B').w, 1000) && near(at(r, 'C').h, 300));
    tree_free(r);
}

static void test_rows(void) {
    /* build rows by dropping: (A B C) -> A above B -> then C below that stack */
    struct tnode *r = build("ABC");
    r = tree_drop(r, N('B'), N('C'), DROP_ABOVE);           /* (A [B C]) */
    EQ(r, "(A [B C])");
    r = tree_drop(r, N('A'), N('B'), DROP_ABOVE);           /* A above B: [A B C] */
    EQ(r, "[A B C]");
    r->kid[0]->w = 0.5; r->kid[1]->w = 0.25; r->kid[2]->w = 0.25;
    r = tree_drop(r, N('C'), N('B'), DROP_COL_RIGHT);       /* [A (B C)] */
    EQ(r, "[A (B C)]");
    assert(near(at(r, 'A').h, 300) && near(at(r, 'B').h, 300) && near(at(r, 'C').h, 300));
    assert(near(at(r, 'B').w, 500) && near(at(r, 'C').w, 500));
    r = tree_drop(r, N('C'), N('A'), DROP_COL_RIGHT);       /* C keeps its width; A takes the rest */
    EQ(r, "[(A C) B]");
    assert(near(at(r, 'A').w, 500) && near(at(r, 'C').w, 500) && near(at(r, 'A').h, 300) && near(at(r, 'C').h, 300));
    assert(near(at(r, 'B').w, 1000) && near(at(r, 'B').h, 300));
    tree_free(r);
}

static void test_edge(void) {
    struct tnode *r = build("ABC");
    struct tedge e;
    struct box area = { 0, 0, 1000, 600 };
    assert(tree_edge_at(r, area, 0, 3, 333, 100, &e));
    assert(e.cols && e.i == 0);
    tree_set_edge(&e, 200);
    assert(near(at(r, 'A').w, 200));
    assert(near(at(r, 'C').w, 333));                         /* only the pair changes */
    assert(!tree_edge_at(r, area, 0, 3, 100, 100, &e));
    tree_free(r);
}

static void test_resize(void) {
    struct tnode *r = build("ABC");
    struct box area = { 0, 0, 1000, 600 };
    assert(tree_resize(r, area, 0, N('A'), true, 100));           /* the edge after A moves right */
    assert(near(at(r, 'A').w, 433) && near(at(r, 'B').w, 233) && near(at(r, 'C').w, 333));
    assert(tree_resize(r, area, 0, N('C'), true, -100));          /* C is last: its left edge moves left */
    assert(near(at(r, 'B').w, 133) && near(at(r, 'C').w, 433));
    assert(tree_resize(r, area, 0, N('A'), true, -10000));        /* never below a tenth of the pair */
    assert(near(at(r, 'A').w, 57));
    assert(!tree_resize(r, area, 0, N('A'), false, 50));          /* no rows to resize */
    tree_free(r);
}

static struct tnode *parse(const char **s);
static void test_edge_corner(void) {
    const char *d = "(A [B C])";
    struct tnode *r = parse(&d);
    struct tedge e[2];
    struct box area = { 0, 0, 1000, 600 };
    assert(tree_edges_at(r, area, 0, 3, 500, 300, e) == 2);      /* the crossing: both boundaries */
    assert(e[0].cols != e[1].cols);
    for (int i = 0; i < 2; i++) tree_set_edge(&e[i], e[i].cols ? 400 : 200);
    assert(near(at(r, 'A').w, 400) && near(at(r, 'B').h, 200));
    assert(tree_edges_at(r, area, 0, 3, 100, 300, e) == 0);
    tree_free(r);
}

/* Over the dragged window itself, a drag points at what would be there if it were gone. */
/* "(A B)" columns, "[A B]" rows, equal shares: a layout written out */
static struct tnode *parse(const char **s) {
    struct tnode *n = calloc(1, sizeof *n);
    n->w = 1;
    if (**s == '(' || **s == '[') {
        char close = **s == '(' ? ')' : ']';
        n->axis = **s == '(' ? TAXIS_COLS : TAXIS_ROWS;
        (*s)++;
        while (**s != close) {
            if (**s == ' ') { (*s)++; continue; }
            struct tnode *k = parse(s);
            n->kid = realloc(n->kid, (size_t)(n->n + 1) * sizeof *n->kid);
            n->kid[n->n++] = k;
            k->parent = n;
        }
        (*s)++;
        for (int i = 0; i < n->n; i++) n->kid[i]->w = 1.0 / n->n;
    } else {
        n->leaf = true;
        n->p = N(**s);
        (*s)++;
    }
    return n;
}

/* the layout after dropping `from` at (x, y) in a 1000x600 area; "-" if nothing changes */
static const char *drop(const char *layout, char from, int x, int y) {
    static char out[128];
    struct tnode *r = parse(&layout);
    struct tnode *d = tree_drop_point(r, (struct box){ 0, 0, 1000, 600 }, 0, N(from), x, y);
    if (d) { tree_format(d, out, sizeof out); tree_free(d); }
    else strcpy(out, "-");
    tree_free(r);
    return out;
}
#define DROP(layout, from, x, y, want) do { const char *g_ = drop(layout, from, x, y); \
    if (strcmp(g_, want)) { printf("%s: %c at %d,%d gives %s, not %s (line %d)\n", layout, from, x, y, g_, want, __LINE__); fflush(stdout); assert(0); } } while (0)

static void test_drop_point(void) {
    /* AD/EE: D on the left cell of E; E fills what D left, or D keeps it when it was over that cell */
    DROP("[(A D) E]", 'D', 250, 450, "([A D] E)");
    DROP("[(D A) E]", 'D', 250, 450, "(D [A E])");
    DROP("[(A D) E]", 'D', 750, 450, "([A E] D)");
    DROP("[(A D) E]", 'D', 500, 450, "[(A E) D]");                  /* the middle of E swaps */
    /* B|AD/B|EE */
    DROP("(B [(A D) E])", 'D', 505, 150, "(B [(D A) E])");           /* between B and A: D beside A only */
    DROP("(B [(A D) E])", 'D', 505, 450, "(B [A (D E)])");           /* between B and E: beside E only */
    DROP("(B [(A D) E])", 'D', 501, 285, "(B D [A E])");             /* at the +: a column of its own */
    /* BAD over EEE: between the rows */
    DROP("[(B A D) E]", 'D', 500, 305, "[(B A) D E]");
    DROP("[(B A D) E]", 'D', 800, 295, "[(B A) D E]");               /* the same from the other side */
    /* BA|E over D: between A and E */
    DROP("(B [(A E) D])", 'D', 745, 150, "(B A D E)");
    /* B pushed to the top of its own column */
    DROP("(B [(A D) E])", 'B', 250, 5, "[(B A D) E]");
    /* AB/CB: B pushed down to the bottom right cell, A takes the top */
    DROP("([A C] B)", 'B', 750, 595, "[A (C B)]");
    DROP("([A C] B)", 'B', 750, 5, "[(A B) C]");
    /* on its own cells: pushed into the one under the pointer, the rest goes to the window beside it */
    DROP("([A C] B)", 'B', 750, 450, "[A (C B)]");
    DROP("([A C] B)", 'B', 750, 150, "[(A B) C]");
    DROP("([A C] B)", 'B', 750, 300, "-");
    DROP("[(A B) C]", 'C', 250, 450, "([A C] B)");
    DROP("[(A B) C]", 'C', 750, 450, "(A [B C])");
    /* AB over CC: C over A, and on its own top */
    DROP("[(A B) C]", 'C', 250, 150, "[(C B) A]");
    DROP("[(A B) C]", 'C', 250, 295, "[(C B) A]");                   /* the side that faces C swaps too */
    DROP("[(A B) C]", 'C', 5, 150, "(C A B)");
    DROP("[(A B) C]", 'C', 495, 150, "(A C B)");
    DROP("[(A B) C]", 'C', 250, 5, "([C A] B)");
    DROP("[(A B) C]", 'C', 250, 305, "([A C] B)");
    DROP("[(A B) C]", 'C', 750, 305, "(A [B C])");
    DROP("[(A B) C]", 'C', 495, 305, "(A C B)");
    DROP("[(A B) C]", 'C', 500, 450, "-");                           /* its own middle */
}

int main(void) {
    test_add_remove();
    test_add_best();
    test_row_swap_insert();
    test_row_to_stack();
    test_nested();
    test_rows();
    test_edge();
    test_resize();
    test_edge_corner();
    test_drop_point();
    puts("tree: ok");
    return 0;
}
