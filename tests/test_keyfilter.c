#include "../src/keyfilter.h"
#include <assert.h>
#include <stdio.h>
#include <xkbcommon/xkbcommon.h>

static struct kf_event ev;

static bool press(struct keyfilter *kf, uint32_t key, uint32_t now, uint8_t mod) { return kf_feed(kf, key, true, mod, now, &ev); }
static bool release(struct keyfilter *kf, uint32_t key, uint32_t now, uint8_t mod) { return kf_feed(kf, key, false, mod, now, &ev); }

/* A key tapped as a modifier is tapped: pressed, then let go, and acted on as the caller does. */
static void tap(struct keyfilter *kf, uint32_t key, uint32_t now, uint8_t mod) {
    assert(press(kf, key, now, mod));
    kf_accepted(kf, &ev);
    assert(release(kf, key, now + 20, mod));
    kf_accepted(kf, &ev);
}

static void test_off(void) {
    struct keyfilter kf;
    kf_init(&kf, 0, 0, false);
    assert(!kf_active(&kf));
    assert(press(&kf, 30, 100, 0) && ev.key == 30 && ev.pressed && ev.time == 100);
    assert(release(&kf, 30, 110, 0) && !ev.pressed);
    assert(press(&kf, 30, 111, 0));                  /* nothing is ignored */
    kf_init(&kf, -5, -1, false);                      /* a negative is off, not a huge wait */
    assert(!kf_active(&kf) && kf.slow_ms == 0 && kf.bounce_ms == 0);
    assert(kf_wait(&kf, 0) == -1);
}

static void test_bounce(void) {
    struct keyfilter kf;
    kf_init(&kf, 0, 100, false);
    assert(kf_active(&kf));
    assert(press(&kf, 30, 1000, 0) && release(&kf, 30, 1050, 0));
    assert(!press(&kf, 30, 1100, 0));                 /* 50 ms after the release: a bounce */
    assert(!release(&kf, 30, 1120, 0));               /* ...and its release is ignored too */
    assert(press(&kf, 31, 1100, 0));                  /* another key is not */
    assert(release(&kf, 31, 1105, 0));
    assert(press(&kf, 30, 1400, 0));                  /* long enough after: a new press */
    assert(release(&kf, 30, 1500, 0));
    assert(press(&kf, 30, 1600, 0) && release(&kf, 30, 1650, 0));   /* exactly 100 ms after the release: counts */

    /* A bounce does not extend the wait: it is counted from the release that counted. */
    kf_init(&kf, 0, 100, false);
    press(&kf, 30, 1000, 0); release(&kf, 30, 1010, 0);
    assert(!press(&kf, 30, 1050, 0)); assert(!release(&kf, 30, 1060, 0));
    assert(press(&kf, 30, 1115, 0));

    /* The clock may wrap. */
    kf_init(&kf, 0, 100, false);
    press(&kf, 30, 0xFFFFFFF0u, 0); release(&kf, 30, 0xFFFFFFF8u, 0);
    assert(!press(&kf, 30, 0x20, 0));                 /* 40 ms later, across the wrap */
    release(&kf, 30, 0x30, 0);
    assert(press(&kf, 30, 0x200, 0));

    /* A release at time 0 is a release. */
    kf_init(&kf, 0, 100, false);
    press(&kf, 30, 0, 0); release(&kf, 30, 0, 0);
    assert(!press(&kf, 30, 50, 0));
}

static void test_slow(void) {
    struct keyfilter kf;
    struct kf_event out[4];
    kf_init(&kf, 300, 0, false);
    assert(!press(&kf, 30, 1000, 0));                 /* waits */
    assert(kf_wait(&kf, 1000) == 300 && kf_wait(&kf, 1100) == 200 && kf_wait(&kf, 1300) == 0);
    assert(kf_tick(&kf, 1299, out, 4) == 0);
    assert(kf_tick(&kf, 1300, out, 4) == 1 && out[0].key == 30 && out[0].pressed && out[0].time == 1300);
    assert(kf_tick(&kf, 1400, out, 4) == 0 && kf_wait(&kf, 1400) == -1);   /* once */
    assert(release(&kf, 30, 1500, 0) && !ev.pressed);

    /* Let go too soon: nothing, neither the press nor the release. */
    assert(!press(&kf, 31, 2000, 0));
    assert(!release(&kf, 31, 2100, 0));
    assert(kf_tick(&kf, 3000, out, 4) == 0 && kf_wait(&kf, 3000) == -1);

    /* Two waiting; the cap holds. */
    assert(!press(&kf, 40, 5000, 0) && !press(&kf, 41, 5000, 0));
    assert(kf_tick(&kf, 5300, out, 1) == 1);          /* only one fits */
    assert(kf_tick(&kf, 5300, out, 1) == 1);          /* the other next time */
    assert(kf_tick(&kf, 5300, out, 0) == 0);
    release(&kf, 40, 5400, 0); release(&kf, 41, 5400, 0);

    /* The wait is the nearest of the waiting keys. */
    assert(!press(&kf, 50, 6000, 0) && !press(&kf, 51, 6100, 0));
    assert(kf_wait(&kf, 6150) == 150);
    release(&kf, 50, 6200, 0); release(&kf, 51, 6200, 0);

    /* A key repeat of the keyboard's, while held, is not a new press. */
    assert(!press(&kf, 60, 7000, 0));
    assert(!press(&kf, 60, 7010, 0));
    assert(kf_tick(&kf, 7300, out, 4) == 1);
    assert(!press(&kf, 60, 7400, 0));
    release(&kf, 60, 7500, 0);

    /* With bounce keys too: a tap too short is not a release that counts. */
    kf_init(&kf, 300, 100, false);
    press(&kf, 30, 100, 0); release(&kf, 30, 150, 0);
    assert(!press(&kf, 30, 160, 0));                  /* the short tap left no release to bounce from: only slow */
    assert(kf_tick(&kf, 460, out, 4) == 1);
    assert(release(&kf, 30, 500, 0));
    assert(!press(&kf, 30, 550, 0));                  /* 50 ms after one that counted: a bounce, not a wait */
    assert(kf_wait(&kf, 550) == -1);
    release(&kf, 30, 560, 0);
}

static void test_sticky(void) {
    struct keyfilter kf;
    kf_init(&kf, 0, 0, true);
    assert(kf_active(&kf));

    /* A tap holds the modifier for one key. */
    tap(&kf, 42, 1000, KF_SHIFT);
    assert(kf.latched == KF_SHIFT && kf.locked == 0);
    assert(press(&kf, 30, 1100, 0));
    kf_accepted(&kf, &ev);
    assert(kf.latched == KF_SHIFT);                   /* still held while that key is acted on... */
    assert(kf_used(&kf) && kf.latched == 0);          /* ...and let go after it */
    assert(!kf_used(&kf));
    release(&kf, 30, 1200, 0);

    /* Twice locks it; a third tap lets go. */
    tap(&kf, 42, 2000, KF_SHIFT);
    tap(&kf, 42, 2100, KF_SHIFT);
    assert(kf.locked == KF_SHIFT && kf.latched == 0);
    assert(press(&kf, 30, 2200, 0)); kf_accepted(&kf, &ev);
    assert(!kf_used(&kf) && kf.locked == KF_SHIFT);   /* a locked one stays */
    release(&kf, 30, 2250, 0);
    tap(&kf, 42, 2300, KF_SHIFT);
    assert(kf.locked == 0 && kf.latched == 0);

    /* More than one, and each on its own. */
    tap(&kf, 42, 3000, KF_SHIFT);
    tap(&kf, 29, 3100, KF_CTRL);
    assert(kf.latched == (KF_SHIFT | KF_CTRL));
    assert(kf_used(&kf) && kf.latched == 0);

    /* A modifier used in a chord is not a tap. */
    assert(press(&kf, 42, 4000, KF_SHIFT)); kf_accepted(&kf, &ev);
    assert(press(&kf, 30, 4050, 0)); kf_accepted(&kf, &ev);
    assert(release(&kf, 30, 4100, 0)); kf_accepted(&kf, &ev);
    assert(release(&kf, 42, 4150, KF_SHIFT) && !ev.tap); kf_accepted(&kf, &ev);
    assert(kf.latched == 0 && kf.locked == 0);

    /* A tap used for something else (the launcher opened) holds nothing. */
    assert(press(&kf, 125, 5000, KF_SUPER)); kf_accepted(&kf, &ev);
    assert(release(&kf, 125, 5050, KF_SUPER) && ev.tap);
    ev.tap = false;
    kf_accepted(&kf, &ev);
    assert(kf.latched == 0);

    /* With sticky keys off, a tap is only a tap. */
    kf_init(&kf, 0, 0, false);
    tap(&kf, 42, 6000, KF_SHIFT);
    assert(kf.latched == 0 && kf.locked == 0 && !kf_used(&kf));
}

static void test_sticky_with_slow(void) {
    struct keyfilter kf;
    struct kf_event out[4];
    kf_init(&kf, 200, 0, true);
    /* The tap counts only once it was held long enough. */
    assert(!press(&kf, 42, 1000, KF_SHIFT));
    assert(kf_tick(&kf, 1200, out, 4) == 1);
    kf_accepted(&kf, &out[0]);
    assert(release(&kf, 42, 1250, KF_SHIFT) && ev.tap);
    kf_accepted(&kf, &ev);
    assert(kf.latched == KF_SHIFT);
    /* A brush too short is no tap. */
    assert(!press(&kf, 29, 2000, KF_CTRL) && !release(&kf, 29, 2050, KF_CTRL));
    assert(kf.latched == KF_SHIFT);
}

static void test_limits(void) {
    struct keyfilter kf;
    kf_init(&kf, 0, 50, true);
    /* More keys than the table holds: the others pass, press and release, unfiltered. */
    for (uint32_t k = 1; k <= 100; k++) assert(press(&kf, k, 1000, 0));
    for (uint32_t k = 1; k <= 100; k++) assert(release(&kf, k, 1010, 0));
    /* With slow keys on and no room to wait, a press passes rather than being lost. */
    kf_init(&kf, 300, 0, false);
    for (uint32_t k = 1; k <= 32; k++) assert(!press(&kf, k, 1000, 0));
    assert(press(&kf, 99, 1000, 0));
    assert(release(&kf, 99, 1010, 0));
    /* A release of a key never seen passes (it went down before the filter was on). */
    assert(release(&kf, 5000, 1010, 0));
    /* Odd keycodes. */
    kf_init(&kf, 0, 0, true);
    assert(press(&kf, 0, 5, 0) && release(&kf, 0, 6, 0));
    assert(press(&kf, UINT32_MAX, 5, 0) && release(&kf, UINT32_MAX, 6, 0));
    /* A modifier that was never released does not latch anything. */
    assert(press(&kf, 42, 7, KF_SHIFT)); kf_accepted(&kf, &ev);
    assert(kf.latched == 0);
}

/* The sticky modifiers in a real xkb state: what the clients and the bindings will see. */
static void test_xkb(void) {
    struct xkb_context *ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    struct xkb_rule_names names = { .layout = "us" };
    struct xkb_keymap *map = xkb_keymap_new_from_names(ctx, &names, XKB_KEYMAP_COMPILE_NO_FLAGS);
    if (!map) { puts("keyfilter: no xkb keymap here, xkb part skipped"); xkb_context_unref(ctx); return; }
    struct xkb_state *st = xkb_state_new(map);
    const uint32_t A = 38 + 0, SHIFT = 50, CTRL = 37;   /* xkb keycodes: evdev + 8 */
    struct keyfilter kf;
    kf_init(&kf, 0, 0, true);

    assert(xkb_state_key_get_one_sym(st, A) == XKB_KEY_a);
    /* Shift tapped: the key after it is a capital, as it would be if Shift were held. */
    xkb_state_update_key(st, SHIFT, XKB_KEY_DOWN);
    xkb_state_update_key(st, SHIFT, XKB_KEY_UP);
    assert(xkb_state_key_get_one_sym(st, A) == XKB_KEY_a);        /* let go: nothing without the filter */
    kf.latched = KF_SHIFT;
    kf_apply(&kf, st);
    assert(xkb_state_mod_name_is_active(st, XKB_MOD_NAME_SHIFT, XKB_STATE_MODS_EFFECTIVE) > 0);
    assert(xkb_state_key_get_one_sym(st, A) == XKB_KEY_A);
    xkb_state_update_key(st, A, XKB_KEY_DOWN);
    xkb_state_update_key(st, A, XKB_KEY_UP);
    assert(xkb_state_key_get_one_sym(st, A) == XKB_KEY_A);        /* keys do not let it go: the filter does */
    kf.latched = 0;
    kf_apply(&kf, st);
    assert(xkb_state_key_get_one_sym(st, A) == XKB_KEY_a);
    assert(xkb_state_mod_name_is_active(st, XKB_MOD_NAME_SHIFT, XKB_STATE_MODS_EFFECTIVE) == 0);

    /* Locked: it stays through keys; Ctrl latched too is in the effective mods; each goes by itself. */
    kf.locked = KF_SHIFT; kf.latched = KF_CTRL;
    kf_apply(&kf, st);
    assert(xkb_state_mod_name_is_active(st, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0);
    assert(xkb_state_serialize_mods(st, XKB_STATE_MODS_LATCHED) != 0 && xkb_state_serialize_mods(st, XKB_STATE_MODS_LOCKED) != 0);
    kf.latched = 0;
    kf_apply(&kf, st);
    assert(xkb_state_mod_name_is_active(st, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) == 0);
    assert(xkb_state_key_get_one_sym(st, A) == XKB_KEY_A);        /* still locked */

    /* A key held down is kept: Ctrl held for real stays held when the sticky ones change. */
    kf.locked = 0;
    kf_apply(&kf, st);
    xkb_state_update_key(st, CTRL, XKB_KEY_DOWN);
    kf.latched = KF_SHIFT;
    kf_apply(&kf, st);
    assert(xkb_state_mod_name_is_active(st, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_DEPRESSED) > 0);
    kf.latched = 0;
    kf_apply(&kf, st);
    assert(xkb_state_mod_name_is_active(st, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_DEPRESSED) > 0);
    xkb_state_update_key(st, CTRL, XKB_KEY_UP);
    assert(xkb_state_mod_name_is_active(st, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) == 0);

    xkb_state_unref(st);
    xkb_keymap_unref(map);
    xkb_context_unref(ctx);
}

int main(void) {
    test_off();
    test_bounce();
    test_slow();
    test_sticky();
    test_sticky_with_slow();
    test_limits();
    test_xkb();
    puts("keyfilter: ok");
    return 0;
}
