#include "kept_black.h"
#include "esp_heap_caps.h"
#include <string.h>

enum { ROW = 25, ROWS = SSD1681_FRAME_BYTES / ROW, FULL_PLANE = 3 };

typedef struct {
    uint32_t faded[DRIVE_WORDS], pushing[DRIVE_WORDS], owed[2][DRIVE_WORDS]; /* owed counts pushes, 0 to 3. */
    uint8_t changed[SSD1681_FRAME_BYTES], wide[SSD1681_FRAME_BYTES];
} kept_t;

static kept_t *kept;

void kept_black_reset(void) { if (kept) memset(kept, 0, sizeof(*kept)); }

static uint32_t active_pixels(const drive_counters_t *c, unsigned word)
{
    return c->count[0][word] | c->count[1][word] | c->count[2][word] | c->count[3][word];
}

void kept_black_note(drive_counters_t *c, const uint8_t *frame, bool on)
{
    if ((!on && !kept) || !memcmp(c->target, frame, SSD1681_FRAME_BYTES)) return;
    if (!kept) kept = heap_caps_calloc(1, sizeof(*kept), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!kept) return;
    const uint8_t *old = (const uint8_t *)c->target;
    for (unsigned i = 0; i < SSD1681_FRAME_BYTES; ++i) kept->changed[i] = (uint8_t)(old[i] ^ frame[i]);
    for (unsigned i = 0; i < SSD1681_FRAME_BYTES; ++i) {
        const uint8_t b = kept->changed[i], left = i % ROW ? kept->changed[i - 1] : 0, right = i % ROW < ROW - 1 ? kept->changed[i + 1] : 0;
        kept->wide[i] = (uint8_t)(b | b << 1 | b >> 1 | left << 7 | right >> 7);
    }
    for (unsigned word = 0; word < DRIVE_WORDS; ++word) {
        uint32_t next, changed, near = 0;
        memcpy(&next, frame + word * 4, 4);
        memcpy(&changed, kept->changed + word * 4, 4);
        for (int row = -1; row <= 1; ++row) for (unsigned i = 0; i < 4; ++i) {
            const int at = (int)(word * 4 + i) + row * ROW;
            if (at >= 0 && at < SSD1681_FRAME_BYTES) near |= (uint32_t)kept->wide[at] << (i * 8);
        }
        /* A push that was cut off is not part of the change that cuts it. */
        const uint32_t cut = changed & kept->pushing[word];
        for (unsigned plane = 0; plane < 4; ++plane) c->count[plane][word] &= ~cut;
        kept->pushing[word] &= ~cut;
        if (on) kept->faded[word] |= near & ~changed & ~next;
        kept->faded[word] &= ~next;
    }
}

void kept_black_push(drive_counters_t *c, bool on)
{
    if (!kept || c->pending_pixels) return;
    uint32_t left = 0;
    for (unsigned word = 0; word < DRIVE_WORDS; ++word) {
        const uint32_t white = c->target[word], idle = ~active_pixels(c, word);
        uint32_t *one = &kept->owed[0][word], *two = &kept->owed[1][word];
        const uint32_t black = kept->faded[word] & ~white & idle & ~(*one & *two), pay = (*one | *two) & white & idle;
        const uint32_t carry = *one & black, borrow = ~*one & pay;
        *one ^= black | pay;
        *two ^= carry | borrow;
        kept->faded[word] = 0;
        kept->pushing[word] = black | pay;
        c->count[FULL_PLANE][word] |= black | pay;
        c->pending_pixels += (unsigned)__builtin_popcount(black | pay);
        left |= *one | *two;
    }
    if (on || left || c->pending_pixels) return;
    heap_caps_free(kept);
    kept = NULL;
}
