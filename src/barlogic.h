/* The parts of the window bars that need neither cairo nor Wayland, so that tests can run them. */
#ifndef BARLOGIC_H
#define BARLOGIC_H

#include <stdbool.h>
#include <stddef.h>
#include "tunables.h"

/* Freed pixel blocks, kept for the next draw. A block is taken if it is big enough and not more than
 * four times what is needed; blocks are rounded up to PIX_POOL_STEP bytes. */
#define PIX_POOL_STEP 65536
struct pix_pool {
    struct { void *data; size_t size; } e[BAR_POOL];
    int n;
    size_t bytes;               /* held by the blocks kept */
};
void *pix_pool_take(struct pix_pool *p, size_t need, size_t *size);   /* NULL if out of memory */
void pix_pool_give(struct pix_pool *p, void *data, size_t size);      /* freed if the pool is full (by count or by BAR_POOL_BYTES) */
void pix_pool_clear(struct pix_pool *p);

/* The width of a text, in the units of max_w below. */
typedef double (*bar_measure)(void *ctx, const char *text);

/* The title cut to fit max_w, with an ellipsis if it was cut. The same cut is the answer for any width from
 * *from up to (not including) *to, so the caller can keep it. Cuts only at whole UTF-8 characters. */
void bar_fit_title(bar_measure measure, void *ctx, const char *text, double max_w, char *out, size_t size,
                   double *from, double *to);

/* What of a drawn buffer (cur_w x cur_h logical pixels, sc buffer pixels per logical pixel) is shown when there
 * is room for want_w: it is cropped, never scaled, and never made wider. */
struct bar_crop {
    int w, h;                   /* the size on the screen */
    bool cropped;
    double src_w, src_h;        /* the part of the buffer, in buffer pixels, if cropped */
};
struct bar_crop bar_lead_crop(int want_w, int cur_w, int cur_h, double sc);

#endif
