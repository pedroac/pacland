#include "keyfilter.h"
#include <stddef.h>
#include <string.h>
#include <xkbcommon/xkbcommon.h>

#define HELD (sizeof ((struct keyfilter *)0)->held / sizeof ((struct keyfilter *)0)->held[0])
#define RECENT (sizeof ((struct keyfilter *)0)->released / sizeof ((struct keyfilter *)0)->released[0])

void kf_init(struct keyfilter *kf, int slow_ms, int bounce_ms, bool sticky) {
    memset(kf, 0, sizeof *kf);
    kf->slow_ms = slow_ms > 0 ? slow_ms : 0;
    kf->bounce_ms = bounce_ms > 0 ? bounce_ms : 0;
    kf->sticky = sticky;
}

bool kf_active(const struct keyfilter *kf) {
    return kf->slow_ms > 0 || kf->bounce_ms > 0 || kf->sticky;
}

static int find(const struct keyfilter *kf, uint32_t key) {
    for (size_t i = 0; i < HELD; i++)
        if (kf->held[i].state != KF_EMPTY && kf->held[i].key == key) return (int)i;
    return -1;
}

static int add(struct keyfilter *kf, uint32_t key, uint32_t now, uint8_t state, uint8_t mod) {
    for (size_t i = 0; i < HELD; i++)
        if (kf->held[i].state == KF_EMPTY) {
            kf->held[i].key = key;
            kf->held[i].time = now;
            kf->held[i].state = state;
            kf->held[i].mod = mod;
            kf->held[i].chorded = false;
            return (int)i;
        }
    return -1;
}

/* Whether the key was let go less than bounce_ms ago. Times are compared by subtraction: a clock that wraps is fine. */
static bool bounced(const struct keyfilter *kf, uint32_t key, uint32_t now) {
    if (kf->bounce_ms <= 0) return false;
    for (size_t i = 0; i < RECENT; i++)
        if (kf->released[i].time != 0 && kf->released[i].key == key && now - kf->released[i].time < (uint32_t)kf->bounce_ms)
            return true;
    return false;
}

static void remember_release(struct keyfilter *kf, uint32_t key, uint32_t now) {
    if (kf->bounce_ms <= 0) return;
    for (size_t i = 0; i < RECENT; i++)     /* one place for a key: its latest release */
        if (kf->released[i].key == key) { kf->released[i].time = now ? now : 1; return; }
    kf->released[kf->next_released].key = key;
    kf->released[kf->next_released].time = now ? now : 1;   /* 0 means empty */
    kf->next_released = (kf->next_released + 1) % RECENT;
}

bool kf_feed(struct keyfilter *kf, uint32_t key, bool pressed, uint8_t mod, uint32_t now, struct kf_event *out) {
    int i = find(kf, key);
    if (pressed) {
        if (i >= 0) return false;                       /* already down: a repeat of the keyboard's, not a new press */
        if (bounced(kf, key, now)) {
            add(kf, key, now, KF_DROPPED, mod);         /* its release is ignored too; with no room, it is not */
            return false;
        }
        if (kf->slow_ms > 0 && add(kf, key, now, KF_PENDING, mod) >= 0) return false;
        add(kf, key, now, KF_DOWN, mod);                /* with no room it is not tracked: it passes, and so does its release */
    } else {
        if (i >= 0) {
            uint8_t state = kf->held[i].state;
            bool chorded = kf->held[i].chorded;
            kf->held[i].state = KF_EMPTY;
            if (state == KF_PENDING || state == KF_DROPPED) return false;   /* never counted: its release does not either */
            remember_release(kf, key, now);
            *out = (struct kf_event){ key, false, mod, now, mod && !chorded };
            return true;
        }
    }
    *out = (struct kf_event){ key, pressed, mod, now, false };
    return true;
}

unsigned kf_tick(struct keyfilter *kf, uint32_t now, struct kf_event *out, unsigned cap) {
    unsigned n = 0;
    for (size_t i = 0; i < HELD && n < cap; i++)
        if (kf->held[i].state == KF_PENDING && now - kf->held[i].time >= (uint32_t)kf->slow_ms) {
            kf->held[i].state = KF_DOWN;
            out[n++] = (struct kf_event){ kf->held[i].key, true, kf->held[i].mod, now, false };
        }
    return n;
}

int kf_wait(const struct keyfilter *kf, uint32_t now) {
    int best = -1;
    for (size_t i = 0; i < HELD; i++) {
        if (kf->held[i].state != KF_PENDING) continue;
        uint32_t waited = now - kf->held[i].time;
        int left = waited >= (uint32_t)kf->slow_ms ? 0 : kf->slow_ms - (int)waited;
        if (best < 0 || left < best) best = left;
    }
    return best;
}

void kf_accepted(struct keyfilter *kf, const struct kf_event *e) {
    if (!kf->sticky) return;
    if (e->pressed && !e->mod) {
        for (size_t i = 0; i < HELD; i++)               /* a chord: the modifiers held now are not taps */
            if (kf->held[i].state == KF_DOWN && kf->held[i].mod) kf->held[i].chorded = true;
        return;
    }
    if (e->pressed || !e->tap) return;
    for (uint8_t bit = KF_SHIFT; bit <= KF_SUPER; bit = (uint8_t)(bit << 1)) {
        if (!(e->mod & bit)) continue;
        if (kf->locked & bit) kf->locked &= (uint8_t)~bit;                    /* tapped while locked: let go */
        else if (kf->latched & bit) { kf->latched &= (uint8_t)~bit; kf->locked |= bit; }   /* tapped twice: locked */
        else kf->latched |= bit;
    }
}

bool kf_used(struct keyfilter *kf) {
    bool any = kf->latched != 0;
    kf->latched = 0;
    return any;
}

void kf_apply(const struct keyfilter *kf, struct xkb_state *st) {
    static const struct { uint8_t bit; const char *name; } mods[] = {
        { KF_SHIFT, XKB_MOD_NAME_SHIFT }, { KF_CTRL, XKB_MOD_NAME_CTRL }, { KF_ALT, XKB_MOD_NAME_ALT },
        { KF_SUPER, XKB_MOD_NAME_LOGO },
    };
    struct xkb_keymap *map = xkb_state_get_keymap(st);
    xkb_mod_mask_t all = 0, latched = 0, locked = 0;
    for (size_t i = 0; i < sizeof mods / sizeof mods[0]; i++) {
        xkb_mod_index_t index = xkb_keymap_mod_get_index(map, mods[i].name);
        if (index == XKB_MOD_INVALID) continue;      /* a keymap without it: nothing to hold */
        xkb_mod_mask_t mask = (xkb_mod_mask_t)1 << index;
        all |= mask;
        if (kf->latched & mods[i].bit) latched |= mask;
        if (kf->locked & mods[i].bit) locked |= mask;
    }
    xkb_state_update_mask(st, xkb_state_serialize_mods(st, XKB_STATE_MODS_DEPRESSED),
                          (xkb_state_serialize_mods(st, XKB_STATE_MODS_LATCHED) & ~all) | latched,
                          (xkb_state_serialize_mods(st, XKB_STATE_MODS_LOCKED) & ~all) | locked,
                          xkb_state_serialize_layout(st, XKB_STATE_LAYOUT_DEPRESSED),
                          xkb_state_serialize_layout(st, XKB_STATE_LAYOUT_LATCHED),
                          xkb_state_serialize_layout(st, XKB_STATE_LAYOUT_LOCKED));
}
