#!/usr/bin/env python3
"""A line that keeps moving: balanced erasing, pulses paid back, clean-ups after it stops, then ordinary driving."""
from host_build import run

CODE = r'''
#include "moving_line.h"
#include "host_fakes.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

enum { BYTES = SSD1681_FRAME_BYTES, PIXELS = BYTES * 8 };
static drive_counters_t c;
static uint8_t frame[BYTES], black[BYTES], white[BYTES];
static int net[PIXELS];
static uint64_t now = 5000000;

static bool lit(const uint8_t *image, unsigned i) { return image[i / 8] & (0x80u >> (i % 8)); }

static unsigned update(void)
{
    now += 33400;
    moving_line_service(&c, now);
    const unsigned driven = moving_line_active() ? moving_line_prepare(&c, frame, black, white, now)
                                                 : drive_counters_prepare(&c, frame, 8, 8, black, white);
    for (unsigned i = 0; i < PIXELS; ++i) {
        assert(!(lit(black, i) && lit(frame, i)) && !(lit(white, i) && !lit(frame, i)));
        net[i] += lit(white, i) - lit(black, i);
    }
    drive_counters_complete(&c, black, white);
    return driven;
}

static void settle(void) { unsigned n = 0; while (update()) assert(++n < 60); }
static void set(bool moving) { moving_line_set(moving, (uint32_t)(now / 1000)); }

static void blank(void)
{
    memset(frame, 0xff, sizeof(frame)); memset(net, 0, sizeof(net));
    drive_counters_seed(&c, frame);
}

/* A bar of changing height in byte column 10, about 15 times a second. */
static void record(unsigned images)
{
    for (unsigned n = 0; n < images; ++n) {
        memset(frame, 0xff, sizeof(frame));
        const unsigned rows = 5 + (unsigned)rand() % 60;
        for (unsigned y = 100 - rows; y < 100 + rows; ++y) frame[y * 25 + 10] = 0;
        update(); update();
    }
    memset(frame, 0xff, sizeof(frame));
}

static int most(void)
{
    int value = 0;
    for (unsigned i = 0; i < PIXELS; ++i) if (net[i] > value) value = net[i];
    return value;
}

int main(void)
{
    static const unsigned due[] = {500, 2000, 4000, 7000, 11000, 16000, 23000, 32000};
    blank(); srand(3); record(600); settle();
    assert(!moving_line_active() && !moving_line_due_ms());
    const int ordinary = most();

    blank(); srand(3); set(true); record(600);
    assert(moving_line_active() && !moving_line_due_ms());
    assert(most() < ordinary / 2);
    set(false);
    const uint32_t stopped = (uint32_t)(now / 1000) | 1;
    assert(moving_line_due_ms() == stopped + due[0]);
    for (unsigned k = 0; k < 8; ++k) {
        while ((uint32_t)((now + 33400) / 1000) < stopped + due[k]) update();
        assert(moving_line_active() && moving_line_due_ms() == stopped + due[k]);
        if (!k) { settle(); continue; } /* Overlaps the full change of pixels that turned back halfway. */
        assert(!c.pending_pixels);
        int before[PIXELS]; memcpy(before, net, sizeof(net));
        settle();
        for (unsigned i = 0; i < PIXELS; ++i) {
            const bool bar = i % 200 / 8 == 10 && i / 200 >= 36 && i / 200 < 164;
            const int pushed = net[i] - before[i];
            assert(!pushed || (bar && pushed == 4));
            if (bar && i / 200 >= 96 && i / 200 < 104) assert(pushed);
        }
    }
    assert(!moving_line_active() && !moving_line_due_ms()); /* Ordinary driving again. */
    for (unsigned i = 0; i < PIXELS; ++i) if (i % 200 / 8 != 10) assert(!net[i]);

    /* What was already black when the line began, such as a clock, is cleaned up as well. */
    blank(); frame[0] = 0; update(); settle(); set(true); record(50); set(false); settle();
    const int cleared = net[0];
    now += 5000000; update(); settle();
    assert(net[0] > cleared && net[8] == 0);
    moving_line_end();

    /* Ten minutes: what each pixel forgets is limited, or the charge outlasts the clean-ups. */
    blank(); set(true); record(9000);
    assert(most() > 60 && most() <= 100 + 60 + 4 + 8);
    moving_line_end(); set(false);

    /* Held back, then paid while the line is still moving: one pulse to black, five back, three later. */
    blank(); set(true); update();
    memset(frame, 0, sizeof(frame)); update();
    memset(frame, 0xff, sizeof(frame));
    for (unsigned n = 0; n < 6; ++n) update();
    assert(net[0] >= 4 && net[0] <= 5);
    for (unsigned n = 0; n < 200; ++n) update();
    const int paid = net[0];
    for (unsigned n = 0; n < 200; ++n) update();
    assert(paid > 4 && net[0] == paid);

    /* A new line cancels the clean-ups that were left, also halfway through one. */
    set(false); for (unsigned n = 0; n < 17; ++n) update();
    set(true); assert(!moving_line_due_ms());
    record(50); settle(); assert(moving_line_active());
    /* After a long pause in service, one clean-up stands in for all. */
    set(false); now += 60000000; update();
    assert(!moving_line_active()); settle();

    /* Starts with a change half done and may end the same way: every pixel still arrives. */
    blank(); memset(frame, 0, sizeof(frame)); update(); update();
    set(true); update(); memset(frame, 0xff, sizeof(frame)); update();
    moving_line_end(); set(false); assert(!moving_line_due_ms());
    settle(); assert(!moving_line_active() && !c.pending_pixels);

    /* Without memory the line is driven the ordinary way. */
    host_heap_fail_all = true;
    blank(); set(true); record(20); settle();
    assert(!moving_line_active() && !c.pending_pixels);
    set(false); assert(!moving_line_due_ms());
    return 0;
}
'''

run(CODE, modules=['drive_counters.c', 'moving_line.c'])
print('PASS: moving line')
