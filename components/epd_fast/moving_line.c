#include "moving_line.h"
#include "esp_heap_caps.h"
#include <stdatomic.h>
#include <string.h>

enum { FULL_PULSES = 8, LIMIT = 4, FORGET_US = 1000000, FORGET_FREELY = 100, THEN_EVERY_US = 10000000, SCAN_US = 33334, PAY_BACK_MS = 100 };

typedef struct { uint16_t after_ms; uint8_t plane; } clean_up_t; /* Drives 1 << plane pulses. */
static const clean_up_t clean_ups[] = {{500, 3}, {2000, 2}, {4000, 2}, {7000, 2}, {11000, 2}, {16000, 2}, {23000, 2}, {32000, 2}};
#define CLEAN_UPS (sizeof(clean_ups) / sizeof(*clean_ups))

typedef struct {
    int8_t excess; /* White pulses beyond balance. */
    uint8_t planned_extra : 4; /* Of the pulses still counted, these come last and are not yet in excess. */
    uint8_t withheld : 4; /* What the last change lacked for a full one. */
    int16_t forgotten; /* Forgotten pulses still charge the panel, so their sum is limited too. */
    uint32_t forget_from_us;
} pixel_t;

typedef struct {
    pixel_t pixels[DRIVE_WORDS * 32];
    uint32_t cut_short[DRIVE_WORDS], cleaning[DRIVE_WORDS], inked[DRIVE_WORDS], owed[DRIVE_WORDS];
    uint64_t started_us;
    uint32_t paid_ms, stop_served;
    int allowance; /* Of forgotten pulses, for each pixel. */
    unsigned stage;
    bool changed;
} line_t;

static line_t *line;
static atomic_bool moving, unavailable;
static atomic_uint stopped_ms;

void moving_line_set(bool now_moving, uint32_t now_ms)
{
    if (now_moving) atomic_store(&unavailable, false);
    else atomic_store(&stopped_ms, now_ms | 1);
    atomic_store(&moving, now_moving);
}

bool moving_line_active(void) { return line != NULL; }

void moving_line_end(void)
{
    heap_caps_free(line);
    line = NULL;
}

static void begin(const drive_counters_t *c, uint64_t now_us)
{
    if (atomic_load(&unavailable)) return;
    line = heap_caps_calloc(1, sizeof(*line), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!line) { atomic_store(&unavailable, true); return; }
    line->started_us = now_us;
    line->allowance = FORGET_FREELY;
    for (unsigned word = 0; word < DRIVE_WORDS; ++word) line->inked[word] = ~c->target[word];
    for (unsigned i = 0; i < DRIVE_WORDS * 32; ++i) line->pixels[i].forget_from_us = (uint32_t)now_us;
}

static uint32_t active_pixels(const drive_counters_t *c, unsigned word)
{
    return c->count[0][word] | c->count[1][word] | c->count[2][word] | c->count[3][word];
}

static inline int clamp(int value, int low, int high)
{
    return value < low ? low : value > high ? high : value;
}

static void forget(pixel_t *p, uint32_t now_us)
{
    const int32_t elapsed = (int32_t)(now_us - p->forget_from_us);
    if (elapsed < FORGET_US) return;
    const int units = elapsed / FORGET_US;
    p->forget_from_us += (uint32_t)units * FORGET_US;
    const int most = p->excess > 0 ? clamp(line->allowance - p->forgotten, 0, p->excess)
                                   : clamp(line->allowance + p->forgotten, 0, -p->excess);
    const int forgets = (units < most ? units : most) * (p->excess > 0 ? 1 : -1);
    p->excess = (int8_t)(p->excess - forgets);
    p->forgotten = (int16_t)(p->forgotten + forgets);
}

/* The pulses for a pixel that changes with some of its last plan still to send. */
static inline unsigned plan(pixel_t *p, unsigned remaining, bool to_white, uint32_t now_us)
{
    const int extra_left = (int)(remaining < p->planned_extra ? remaining : p->planned_extra);
    const int distance_left = (int)remaining - extra_left, extra_sent = p->planned_extra - extra_left;
    p->excess = (int8_t)(p->excess + (to_white ? -extra_sent : extra_sent));
    forget(p, now_us);
    /* Extras that were never sent are not distance: counting them would shorten the way back. */
    const int distance = FULL_PULSES - distance_left;
    const int extra = clamp(LIMIT - (to_white ? p->excess : -p->excess), 0, distance_left);
    /* Balance has nothing to forget; its clock starts when the first extra pulse is due. */
    if (extra && !p->excess) p->forget_from_us = now_us + (uint32_t)distance * SCAN_US;
    p->planned_extra = (uint8_t)extra;
    p->withheld = (uint8_t)(distance_left - extra);
    return (unsigned)(distance + extra);
}

static void change(drive_counters_t *c, unsigned word, uint32_t changed, uint32_t target, uint32_t now_us)
{
    const uint32_t old[4] = {c->count[0][word], c->count[1][word], c->count[2][word], c->count[3][word]};
    uint32_t next[4] = {old[0] & ~changed, old[1] & ~changed, old[2] & ~changed, old[3] & ~changed};
    line->owed[word] &= ~changed;
    for (uint32_t left = changed; left; left &= left - 1) {
        const unsigned bit = (unsigned)__builtin_ctz(left);
        const unsigned remaining = ((old[0] >> bit) & 1u) | ((old[1] >> bit) & 1u) << 1 |
                                   ((old[2] >> bit) & 1u) << 2 | ((old[3] >> bit) & 1u) << 3;
        pixel_t *p = &line->pixels[word * 32u + bit];
        const uint32_t pulses = plan(p, remaining, (target >> bit) & 1u, now_us);
        for (unsigned plane = 0; plane < 4; ++plane) next[plane] |= ((pulses >> plane) & 1u) << bit;
        if (p->withheld) line->owed[word] |= 1u << bit;
    }
    for (unsigned plane = 0; plane < 4; ++plane) c->count[plane][word] = next[plane];
}

static void pay_back(drive_counters_t *c, uint32_t now_us)
{
    for (unsigned word = 0; word < DRIVE_WORDS; ++word) {
        uint32_t push = 0;
        for (uint32_t left = line->owed[word] & ~active_pixels(c, word); left; left &= left - 1) {
            const unsigned bit = (unsigned)__builtin_ctz(left);
            pixel_t *p = &line->pixels[word * 32u + bit];
            const int toward = (c->target[word] >> bit) & 1u ? 1 : -1;
            p->excess = (int8_t)(p->excess + toward * p->planned_extra);
            p->planned_extra = 0;
            forget(p, now_us);
            if (p->excess * toward >= LIMIT) continue;
            if (!p->excess) p->forget_from_us = now_us;
            p->planned_extra = 1;
            push |= 1u << bit;
            if (!--p->withheld) line->owed[word] &= ~(1u << bit);
        }
        c->count[0][word] |= push;
        c->pending_pixels += (unsigned)__builtin_popcount(push);
    }
}

uint32_t moving_line_due_ms(void)
{
    if (!line || atomic_load(&moving)) return 0;
    const uint32_t stopped = atomic_load(&stopped_ms);
    return stopped + clean_ups[stopped == line->stop_served ? line->stage : 0].after_ms;
}

static void clean_up(drive_counters_t *c, uint32_t now_ms)
{
    const uint32_t stopped = atomic_load(&stopped_ms);
    if (stopped != line->stop_served) {
        line->stop_served = stopped;
        line->stage = 0;
        memset(line->owed, 0, sizeof(line->owed));
    }
    if ((int32_t)(now_ms - stopped - clean_ups[line->stage].after_ms) < 0) return;
    const unsigned plane = clean_ups[line->stage].plane;
    /* After a pause in service, one clean-up replaces all that were missed. */
    while (line->stage < CLEAN_UPS && (int32_t)(now_ms - stopped - clean_ups[line->stage].after_ms) >= 0) ++line->stage;
    for (unsigned word = 0; word < DRIVE_WORDS; ++word) {
        const uint32_t push = line->inked[word] & c->target[word] & ~active_pixels(c, word);
        c->count[plane][word] |= push;
        line->cleaning[word] |= push;
        line->cut_short[word] &= ~push;
        c->pending_pixels += (unsigned)__builtin_popcount(push);
    }
    if (line->stage == CLEAN_UPS) moving_line_end();
}

void moving_line_service(drive_counters_t *c, uint64_t now_us)
{
    const uint32_t now_ms = (uint32_t)(now_us / 1000);
    const bool now_moving = atomic_load(&moving);
    if (now_moving && !line) begin(c, now_us);
    if (!line) return;
    line->allowance = FORGET_FREELY + clamp((int)((now_us - line->started_us) / THEN_EVERY_US), 0, INT16_MAX - 1000);
    if (!now_moving) clean_up(c, now_ms);
    else if (now_ms - line->paid_ms >= PAY_BACK_MS) {
        line->paid_ms = now_ms;
        pay_back(c, (uint32_t)now_us);
    }
}

unsigned moving_line_prepare(drive_counters_t *c, const uint8_t *target, uint8_t *black, uint8_t *white, uint64_t now_us)
{
    unsigned pending = 0;
    for (unsigned word = 0; word < DRIVE_WORDS; ++word) {
        uint32_t next;
        memcpy(&next, target + word * sizeof(next), sizeof(next));
        const uint32_t changed = next ^ c->target[word];
        line->cleaning[word] &= active_pixels(c, word);
        if (changed) {
            line->inked[word] |= changed & ~next;
            /* A clean-up that was cut off is not part of the pixel's own plan. */
            for (unsigned plane = 0; plane < 4; ++plane) c->count[plane][word] &= ~(changed & line->cleaning[word]);
            line->cut_short[word] |= active_pixels(c, word) & changed;
            line->cleaning[word] &= ~changed;
            line->changed = true;
            change(c, word, changed, next, (uint32_t)now_us);
            c->target[word] = next;
        }
        pending += (unsigned)__builtin_popcount(active_pixels(c, word));
    }
    /* Once the whole picture rests, pixels that turned back halfway get a full change toward where they are. */
    if (!pending && line->changed) {
        line->changed = false;
        for (unsigned word = 0; word < DRIVE_WORDS; ++word) {
            const uint32_t push = line->cut_short[word];
            line->cut_short[word] = 0;
            line->cleaning[word] |= push;
            c->count[3][word] |= push;
            pending += (unsigned)__builtin_popcount(push);
        }
    }
    for (unsigned word = 0; word < DRIVE_WORDS; ++word) {
        const uint32_t active = active_pixels(c, word), b = active & ~c->target[word], w = active & c->target[word];
        memcpy(black + word * sizeof(b), &b, sizeof(b));
        memcpy(white + word * sizeof(w), &w, sizeof(w));
    }
    c->pending_pixels = pending;
    return pending;
}
