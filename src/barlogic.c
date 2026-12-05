#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "barlogic.h"
#include "utf8.h"

void *pix_pool_take(struct pix_pool *p, size_t need, size_t *size) {
    int best = -1;
    for (int i = 0; i < p->n; i++)
        if (p->e[i].size >= need && p->e[i].size <= 4 * need && (best < 0 || p->e[i].size < p->e[best].size)) best = i;
    if (best >= 0) {
        void *d = p->e[best].data;
        *size = p->e[best].size;
        p->bytes -= *size;
        p->e[best] = p->e[--p->n];
        return d;
    }
    *size = (need + PIX_POOL_STEP - 1) / PIX_POOL_STEP * PIX_POOL_STEP;
    return malloc(*size);
}

void pix_pool_give(struct pix_pool *p, void *data, size_t size) {
    if (p->n < BAR_POOL && p->bytes + size <= BAR_POOL_BYTES) {
        p->e[p->n].data = data; p->e[p->n].size = size; p->n++;
        p->bytes += size;
    }
    else free(data);
}

void pix_pool_clear(struct pix_pool *p) {
    for (int i = 0; i < p->n; i++) free(p->e[i].data);
    p->n = 0;
    p->bytes = 0;
}

void bar_fit_title(bar_measure measure, void *ctx, const char *text, double max_w, char *out, size_t size,
                   double *from, double *to) {
    snprintf(out, size, "%s", text);
    double full = measure(ctx, out);
    if (full <= max_w) { *from = full; *to = INFINITY; return; }
    /* binary search for the longest prefix that fits with the ellipsis: the width only grows with
     * the length, so this is a few measurements, not one per character cut */
    size_t lo = 0, hi = strlen(out), best = 0, n = strlen(out);
    double best_adv = -INFINITY;
    bool found = false;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        size_t len = utf8_boundary(out, mid);     /* a whole UTF-8 character */
        char tmp[300];
        snprintf(tmp, sizeof tmp, "%.*s\xE2\x80\xA6", (int)(len < 296 ? len : 296), out);
        double a = measure(ctx, tmp);
        if (a <= max_w) { best = len; best_adv = a; found = true; lo = mid + 1; }
        else hi = mid;
    }
    /* the next longer cut is the first that does not fit: the answer holds until max_w reaches it */
    size_t next = best + 1;
    while (next < n && ((unsigned char)out[next] & 0xC0) == 0x80) next++;
    *from = best_adv;
    *to = full;
    if (found && next < n) {
        char tmp[300];
        snprintf(tmp, sizeof tmp, "%.*s\xE2\x80\xA6", (int)(next < 296 ? next : 296), out);
        double a = measure(ctx, tmp);
        if (a < *to) *to = a;
    } else if (!found) {
        double a = measure(ctx, "\xE2\x80\xA6");
        if (a < *to) *to = a;
    }
    if (!found) { out[0] = 0; return; }
    char tmp[300];
    snprintf(tmp, sizeof tmp, "%.*s\xE2\x80\xA6", (int)(best < 296 ? best : 296), out);
    snprintf(out, size, "%s", tmp);
}

struct bar_crop bar_lead_crop(int want_w, int cur_w, int cur_h, double sc) {
    struct bar_crop c = { .w = want_w < cur_w ? want_w : cur_w, .h = cur_h };
    if (c.w < 1) c.w = 1;
    if (c.w < cur_w) {
        c.cropped = true;
        c.src_w = c.w * sc;
        c.src_h = ceil(cur_h * sc);
    }
    return c;
}
