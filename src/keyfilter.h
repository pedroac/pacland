#ifndef PACLAND_KEYFILTER_H
#define PACLAND_KEYFILTER_H
/* Keyboard help for people who cannot press keys quickly, together or lightly: slow keys, bounce keys and sticky
 * keys. No wlroots here: keys go in as they were pressed and the keys to act on come out, so the rules can be tested
 * without a display (see input.c for how they are used).
 *
 *  - slow keys: a key counts only when it was held for slow_ms, so keys brushed by accident are ignored;
 *  - bounce keys: a key pressed again within bounce_ms of its release is ignored, for a hand that shakes;
 *  - sticky keys: tapping Shift, Ctrl, Alt or the logo key holds it for the next key (once); tapping it twice holds
 *    it until it is tapped again (locked). A modifier used in a chord (held while another key goes down) is not a tap.
 *
 * Everything is fixed in size and fails open: with more keys than the tables hold, the extra ones pass unfiltered. */

#include <stdbool.h>
#include <stdint.h>

#define KF_SHIFT 1
#define KF_CTRL  2
#define KF_ALT   4
#define KF_SUPER 8

struct kf_event {
    uint32_t key;     /* as the caller named it (a keycode) */
    bool pressed;
    uint8_t mod;      /* the KF_ bit if the key is a modifier, else 0 */
    uint32_t time;    /* ms, on the clock the caller feeds */
    bool tap;         /* the release of a modifier that was pressed and let go with no key between: sticky keys act on it */
};

enum kf_state { KF_EMPTY, KF_PENDING, KF_DOWN, KF_DROPPED };

struct keyfilter {
    int slow_ms, bounce_ms;        /* 0: off */
    bool sticky;
    struct {
        uint32_t key, time;
        uint8_t state, mod;
        bool chorded;              /* a key went down while this one was held: not a tap */
    } held[32];
    struct { uint32_t key, time; } released[16];   /* the latest releases, newest last (a ring) */
    unsigned next_released;
    uint8_t latched, locked;       /* sticky: the modifiers held for the next key, and until tapped again */
};

void kf_init(struct keyfilter *kf, int slow_ms, int bounce_ms, bool sticky);

/* Whether any filter is on. When none is, keys should not come through here at all. */
bool kf_active(const struct keyfilter *kf);

/* A key went down or up at `now`. Returns true and fills `out` if it counts now; false if it is ignored or waits
 * (slow keys: it comes out of kf_tick later). `mod` is the KF_ bit of the key, or 0. */
bool kf_feed(struct keyfilter *kf, uint32_t key, bool pressed, uint8_t mod, uint32_t now, struct kf_event *out);

/* The presses that have been held long enough by `now`, up to `cap`. */
unsigned kf_tick(struct keyfilter *kf, uint32_t now, struct kf_event *out, unsigned cap);

/* Milliseconds until the next waiting press counts, 0 if it is due, -1 if none waits. */
int kf_wait(const struct keyfilter *kf, uint32_t now);

/* A key that counted is acted on: sticky keys follow it. Call it for each event kf_feed or kf_tick gave, after setting
 * e->tap to false if the tap was used for something else (the launcher opened, say). */
void kf_accepted(struct keyfilter *kf, const struct kf_event *e);

struct xkb_state;
/* Puts the sticky modifiers in an xkb state as latched (held for one key) and locked (held until tapped), and takes the
 * ones that are not sticky any more out. What the keys being held did to the state is kept. Call it after every
 * kf_accepted and kf_used; the state is then what is told to the clients and what bindings are matched against. */
void kf_apply(const struct keyfilter *kf, struct xkb_state *st);

/* A key or a button went down and was acted on: the modifiers held for one key are let go. Returns whether any was. */
bool kf_used(struct keyfilter *kf);

#endif
