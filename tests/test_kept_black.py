#!/usr/bin/env python3
"""Black beside a change is pushed again, at most three times, and paid back in white."""
from host_build import run

CODE = r'''
#include "kept_black.h"
#include <assert.h>
#include <string.h>

static drive_counters_t c;
static _Alignas(4) uint8_t frame[SSD1681_FRAME_BYTES], black[SSD1681_FRAME_BYTES], white[SSD1681_FRAME_BYTES];
static int net[200][200];
static bool on = true;

static void count(const uint8_t *image, int by)
{
    for (unsigned i = 0; i < SSD1681_FRAME_BYTES; ++i)
        for (unsigned b = 0; image[i] && b < 8; ++b)
            if (image[i] & (0x80u >> b)) net[i / 25][i % 25 * 8 + b] += by;
}

static unsigned step(void)
{
    kept_black_note(&c, frame, on);
    const unsigned driven = drive_counters_prepare(&c, frame, 8, 8, black, white);
    count(black, -1); count(white, 1);
    drive_counters_complete(&c, black, white);
    kept_black_push(&c, on);
    return driven;
}

static void settle(void) { unsigned n = 0; while (step()) assert(++n < 60); }

static void dot(unsigned x, unsigned y, bool on)
{
    const uint8_t bit = (uint8_t)(0x80u >> (x % 8));
    if (on) frame[y * 25 + x / 8] &= (uint8_t)~bit; else frame[y * 25 + x / 8] |= bit;
}

int main(void)
{
    memset(frame, 0xff, sizeof(frame));
    drive_counters_seed(&c, frame);
    dot(63, 50, true); dot(63, 51, true); dot(199, 51, true); dot(100, 50, true);
    settle();
    assert(net[50][63] == -8 && net[51][63] == -8);

    /* A neighbour across a byte border; the end of a row is no neighbour of the next one's start. */
    dot(64, 50, true); dot(0, 52, true); settle();
    assert(net[50][63] == -16 && net[51][63] == -16 && net[50][64] == -8);
    assert(net[50][100] == -8 && net[51][199] == -8);
    for (unsigned n = 0; n < 6; ++n) { dot(64, 50, n & 1); settle(); }
    assert(net[50][63] == -32 && net[50][64] == -8);

    memset(frame, 0xff, sizeof(frame)); settle();
    for (unsigned y = 0; y < 200; ++y) for (unsigned x = 0; x < 200; ++x) assert(!net[y][x]);

    /* A push that is cut off does not shorten the change that follows. */
    dot(63, 50, true); settle(); dot(64, 50, true);
    for (unsigned n = 0; n < 11; ++n) step();
    dot(63, 50, false);
    const int before = net[50][63];
    for (unsigned n = 0; n < 8; ++n) step();
    assert(net[50][63] == before + 8);

    /* Switched off: what is owed is still paid back, and nothing new is pushed. */
    memset(frame, 0xff, sizeof(frame)); settle(); memset(net, 0, sizeof(net));
    dot(63, 50, true); settle(); dot(64, 50, true); settle(); on = false;
    dot(62, 50, true); settle();
    assert(net[50][63] == -16 && net[50][64] == -8);
    memset(frame, 0xff, sizeof(frame)); settle();
    assert(!net[50][63] && !net[50][64] && !net[50][62]);
    dot(63, 50, true); settle(); dot(64, 50, true); settle();
    assert(net[50][63] == -8);
    return 0;
}
'''

run(CODE, modules=['drive_counters.c', 'kept_black.c'])
print('PASS: kept black')
