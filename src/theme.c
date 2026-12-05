/* Colors. One accent; every other color is derived from it and from `contrast`. */
#include <math.h>

#include "server.h"
#include "tunables.h"

static bool high(void) { return srv.config.contrast == CONTRAST_HIGH; }

static struct theme_color rgb(uint32_t c) {
    return (struct theme_color){ ((c >> 16) & 255) / 255.f, ((c >> 8) & 255) / 255.f, (c & 255) / 255.f, 1 };
}

static struct theme_color mix(struct theme_color a, struct theme_color b, float t) {
    return (struct theme_color){ a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, 1 };
}

/* The accent with its hue turned for window group `group` (0 = none): the same saturation and brightness.
 * Hues near red are skipped, they are what an urgent window looks like. */
static struct theme_color accent_of(int group) {
    struct theme_color a = rgb(srv.config.accent);
    if (group <= 0) return a;
    float mx = fmaxf(a.r, fmaxf(a.g, a.b)), mn = fminf(a.r, fminf(a.g, a.b)), d = mx - mn;
    if (d < 0.01f) return a;                         /* a gray accent has no hue to turn */
    float h = mx == a.r ? fmodf((a.g - a.b) / d + 6, 6) : mx == a.g ? (a.b - a.r) / d + 2 : (a.r - a.g) / d + 4;
    h = fmodf(h * 60 + (float)group * GROUP_HUE_STEP, 360);
    if (h < 30 || h >= 330) h = fmodf(h + 60, 360);
    float s = d / mx, v = mx, x = 1 - fabsf(fmodf(h / 60, 2) - 1);
    float r = 0, g = 0, b = 0;
    switch ((int)(h / 60)) {
    case 0: r = 1; g = x; break;
    case 1: r = x; g = 1; break;
    case 2: g = 1; b = x; break;
    case 3: g = x; b = 1; break;
    case 4: r = x; b = 1; break;
    default: r = 1; b = x; break;
    }
    float m = 1 - s;                                 /* back from hue, saturation and brightness */
    return (struct theme_color){ v * (r * s + m), v * (g * s + m), v * (b * s + m), 1 };
}

void theme_focus(struct theme_color *c, int group) {
    *c = high() ? (struct theme_color){ 1, 1, 1, 1 } : accent_of(group);
}

void theme_neutral(struct theme_color *c, int group) {
    if (high()) { *c = (struct theme_color){ 0, 0, 0, 1 }; return; }
    /* a dark gray with a hint of the accent, or of the hue of its group */
    *c = mix((struct theme_color){ 0.17f, 0.17f, 0.18f, 1 }, accent_of(group), group > 0 ? GROUP_TINT : 0.12f);
}

void theme_urgent(struct theme_color *c) {
    if (high()) { *c = (struct theme_color){ 1, 0.35f, 0.35f, 1 }; return; }
    *c = mix((struct theme_color){ 0.86f, 0.22f, 0.25f, 1 }, rgb(srv.config.accent), 0.1f);
}

void theme_outline(struct theme_color *c) {
    *c = (struct theme_color){ 0.02f, 0.02f, 0.03f, 1 };
}

void theme_text_on(const struct theme_color *bg, struct theme_color *text) {
    float l = 0.2126f * bg->r + 0.7152f * bg->g + 0.0722f * bg->b;
    if (high()) *text = l > 0.5f ? (struct theme_color){ 0, 0, 0, 1 } : (struct theme_color){ 1, 1, 1, 1 };
    else *text = l > 0.6f ? (struct theme_color){ 0.05f, 0.05f, 0.07f, 1 } : (struct theme_color){ 0.96f, 0.96f, 0.98f, 1 };
}

void theme_preview(struct theme_color *c) {
    struct theme_color f;
    theme_focus(&f, 0);
    *c = (struct theme_color){ f.r * 0.4f, f.g * 0.4f, f.b * 0.4f, 0.4f };   /* premultiplied, ~40 % opaque */
}

int theme_border_width(void) {
    int w = srv.config.border_width;
    if (high() && w > 0 && w < 4) w = 4;
    return w;
}
