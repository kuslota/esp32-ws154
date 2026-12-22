#!/usr/bin/env python3
"""White correction drives resting white pixels once per update inside an existing dithered scan."""
from host_build import run

CODE = r'''
#include "fast_display.h"
#include "host_fakes.h"
#include "host_panel.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

static ssd1681_handle_t d = (ssd1681_handle_t)1;
static uint8_t frame[5000], active[5000];
static bool enabled;
static unsigned driven_scans, corrections, last_correction_scan;

/* Every scan drives only pixels toward the frame's own color; unchanged ones only in a correction. */
static void check_scan(const uint8_t *black, const uint8_t *white)
{
    bool drives = false, corrects = false;
    for (unsigned i = 0; i < 5000; ++i) {
        assert(!(black[i] & frame[i]) && !(white[i] & (uint8_t)~frame[i]));
        assert(!(black[i] & (uint8_t)~active[i])); /* Resting black pixels are never driven. */
        drives |= black[i] || white[i];
        corrects |= (white[i] & (uint8_t)~active[i]) != 0;
    }
    driven_scans += drives;
    if (!corrects) return;
    assert(enabled && !memcmp(white, frame, sizeof(frame)));
    ++corrections;
    last_correction_scan = host_panel.scans;
}

static void begin(display_mode_t mode, bool correction)
{
    host_fakes_reset(); host_panel_reset();
    fast_display_set_white_correction(false);
    fast_display_set_white_correction(correction);
    enabled = correction; driven_scans = corrections = last_correction_scan = 0;
    memset(frame, 0xff, sizeof(frame)); memset(frame + 1000, 0, 500);
    assert(!fast_display_set_dither_pulses(8, 8));
    assert(!fast_display_full(d, frame, mode));
    host_panel.before_scan = mode == DISPLAY_DITHERED ? check_scan : NULL;
}

/* Inverts some bytes; they stay "active" until the frame settles. */
static void change(unsigned first, unsigned count)
{
    for (unsigned i = first; i < first + count; ++i) { frame[i] ^= 0xff; active[i] = 0xff; }
}

static void scan(void) { assert(!fast_display_update(d, frame)); }

static void settle(void)
{
    while (fast_display_pending(d)) scan();
    assert(!memcmp(host_panel.physical, frame, sizeof(frame)));
    memset(active, 0, sizeof(active));
}

static void isolated_updates(void)
{
    static int64_t starts[2][9];
    for (unsigned on = 0; on < 2; ++on) {
        begin(DISPLAY_DITHERED, on);
        for (unsigned n = 1; n <= 20; ++n) {
            change(2000, 300); scan(); settle();
            /* Always eight pulses and the HOLD ending; the last pulse carries the correction. */
            assert(host_panel.scans == 9 * n && driven_scans == 8 * n && host_panel.scan_hold[9 * n - 1]);
            assert(corrections == (on ? n : 0) && last_correction_scan == (on ? 9 * n - 2 : 0));
        }
        scan(); assert(host_panel.scans == 180); /* An unchanged frame starts no scan. */
        memcpy(starts[on], host_panel.scan_start, sizeof(starts[on]));
    }
    assert(!memcmp(starts[0], starts[1], sizeof(starts[0]))); /* Same timing. */
}

/* New frames replace unsettled ones, as in fast scrolling: the rate stays one in eight drive scans. */
static void superseded_updates(void)
{
    begin(DISPLAY_DITHERED, true);
    srand(5);
    for (unsigned n = 0; n < 400; ++n) {
        change((unsigned)rand() % 4500, 1 + (unsigned)rand() % 400);
        for (unsigned scans = 1 + (unsigned)rand() % 9; scans--;) scan();
        if (rand() % 6 == 0) settle();
    }
    settle();
    assert(corrections > 100 && corrections == driven_scans / 8);
}

static void shorter_pulses(void)
{
    begin(DISPLAY_DITHERED, true);
    assert(!fast_display_set_dither_pulses(4, 3));
    change(2000, 300); scan(); settle();
    assert(host_panel.scans == 5 && corrections == 1 && last_correction_scan == 3);
    assert(!fast_display_set_dither_pulses(8, 8));
}

static void restarts(void)
{
    begin(DISPLAY_DITHERED, true);
    change(2000, 300);
    for (unsigned i = 0; i < 5; ++i) scan();
    /* A full refresh and switching it off each start the count anew. */
    assert(!fast_display_full(d, frame, DISPLAY_DITHERED)); memset(active, 0, sizeof(active));
    change(2000, 300);
    for (unsigned i = 0; i < 7; ++i) scan();
    assert(!corrections);
    fast_display_set_white_correction(false); fast_display_set_white_correction(true);
    scan(); settle();
    assert(!corrections);
    fast_display_set_white_correction(enabled = false);
    for (unsigned n = 0; n < 10; ++n) { change(2000, 300); scan(); settle(); }
    assert(!corrections);
}

static uint64_t trace;
static void hash_masks(const uint8_t *black, const uint8_t *white)
{
    for (unsigned i = 0; i < 5000; ++i) trace = (trace ^ (uint64_t)(black[i] << 8 | white[i])) * 1099511628211u;
}

static void other_modes(void)
{
    uint64_t traces[2];
    for (unsigned on = 0; on < 2; ++on) {
        trace = 1469598103934665603u;
        begin(DISPLAY_GRAYSCALE, on);
        host_panel.before_scan = hash_masks;
        for (unsigned n = 0; n < 5; ++n) { change(2000, 300); scan(); while (fast_display_pending(d)) scan(); }
        assert(host_panel.scans);
        traces[on] = trace;
    }
    assert(traces[0] == traces[1]);
    begin(DISPLAY_STANDARD, true);
    change(2000, 300); scan(); settle();
    assert(host_panel.stock_partials == 1 && !host_panel.scans);
}

int main(void)
{
    isolated_updates();
    superseded_updates();
    shorter_pulses();
    restarts();
    other_modes();
    return 0;
}
'''

run(CODE, modules=['fast_display.c', 'gray_doses.c', 'gray_plan.c', 'gray_plan_parallel.c', 'drive_counters.c'],
    fakes=['host_panel.c'])
print('PASS: one white correction per eight drive scans, resting white only, no added scan or delay; '
      'off by default, reset by a full refresh, no effect on grayscale or Standard')
