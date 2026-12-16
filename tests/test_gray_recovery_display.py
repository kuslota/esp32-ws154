"""Recover grays through the real display path and count the pulses the panel gets."""
from host_build import run, DISPLAY_MODULES

CODE = r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "fast_display.h"
#include "gray_default_profile.h"
#include "gray_plan.h"
#include "gray_recovery.h"
#include "host_fakes.h"
#include "host_panel.h"

enum { UPDATES = 90, RESTS = 30, PICTURES = 200 };
static uint8_t panel[SSD1681_FRAME_BYTES], game[GRAY_RECOVERY_BYTES], shown[GRAY_RECOVERY_BYTES], full[GAME_VIEW_MAX_BYTES];
static unsigned blacks[GRAY_PIXELS], whites[GRAY_PIXELS];
static bool counting;
static unsigned preset_black; /* the preset's own dose from either gray to black */

static void count_scan(const uint8_t *black, const uint8_t *white)
{
    for (unsigned i = 0; counting && i < GRAY_PIXELS; ++i) {
        const uint8_t bit = 128u >> (i % 8);
        blacks[i] += (black[i / 8] & bit) != 0;
        whites[i] += (white[i / 8] & bit) != 0;
    }
}

static void show(ssd1681_handle_t d, game_view_t view)
{
    if (view.width == 160) fast_display_set_gray_game(shown);
    else fast_display_set_gray_game_view(game_view_scale(shown), view);
    assert(fast_display_update(d, panel) == ESP_OK);
}

static void open_panel(const uint8_t *image, game_view_t view)
{
    host_fakes_reset(); host_panel_reset();
    host_panel.before_scan = count_scan;
    gray_profile_t profile = gray_recovery_profile(*gray_default_profile());
    if (preset_black) profile.tuning.dose[1][0] = profile.tuning.dose[2][0] = (uint8_t)preset_black;
    assert(!fast_display_set_gray_config(&profile.tuning) && !fast_display_set_gray_adaptive(&profile.adaptive));
    assert(!fast_display_set_gray_immediate(profile.immediate) && !fast_display_set_gray_holds(gray_profile_holds(&profile)));
    memset(blacks, 0, sizeof blacks); memset(whites, 0, sizeof whites);
    memset(panel, 0xff, sizeof panel);
    fast_display_set_gray_game_view(image, view);
    ssd1681_handle_t d;
    assert(!ssd1681_create(NULL, &d) && !ssd1681_enable_continuous_play(d) && !ssd1681_power_on(d));
    assert(fast_display_full(d, panel, DISPLAY_GRAYSCALE) == ESP_OK);
}

typedef enum { FULL_PANEL, OFF_PANEL, NO_GAME } not_a_game_t;

/* Keeps the panel busy with something that isn't a game image while recovery runs on one. */
static unsigned play_without_game(not_a_game_t kind, bool recover)
{
    const game_view_t view = kind == FULL_PANEL ? GAME_VIEW_FULL : kind == NO_GAME ? GAME_VIEW_FILL : (game_view_t){0, 100, 200, 180};
    const uint8_t *const image = kind == NO_GAME ? NULL : full;
    counting = true;
    memset(full, 0, sizeof full);
    open_panel(image, view);
    memset(game, 0xff, sizeof game);
    gray_recovery_t *recovery = recover ? gray_recovery_create(game, gray_recovery_quality(), false) : NULL;
    unsigned launches = 0;
    for (unsigned n = 0; n < PICTURES; ++n) {
        memset(shown, n / 40 % 2 ? 0x55 : 0xaa, sizeof shown);
        if (recovery) launches += gray_recovery_frame(recovery, shown);
        for (unsigned i = 0; i < sizeof full; ++i) full[i] = (uint8_t[]){0, 0x55, 0xaa, 0xff}[(i + n) / 3 % 4];
        for (unsigned i = 0; i < sizeof panel; ++i) panel[i] = (i + n) / 5 % 2 ? 0xff : 0;
        fast_display_set_gray_game_view(image, view);
        assert(fast_display_update((ssd1681_handle_t)1, panel) == ESP_OK);
    }
    gray_recovery_destroy(recovery);
    return launches;
}

static void left_alone(not_a_game_t kind)
{
    static unsigned plain_blacks[GRAY_PIXELS], plain_whites[GRAY_PIXELS];
    assert(!play_without_game(kind, false));
    memcpy(plain_blacks, blacks, sizeof blacks); memcpy(plain_whites, whites, sizeof whites);
    assert(play_without_game(kind, true));
    assert(!memcmp(plain_blacks, blacks, sizeof blacks) && !memcmp(plain_whites, whites, sizeof whites));
}

/* Draws light gray over dark gray, lets it settle, then counts only what recovery adds. */
static unsigned play(const gray_recovery_tuning_t *tuning, game_view_t view, bool scene)
{
    const ssd1681_handle_t d = (ssd1681_handle_t)1;
    counting = false;
    open_panel(NULL, view);
    memset(game, 0xff, sizeof game);
    gray_recovery_t *recovery = tuning ? gray_recovery_create(game, tuning, scene) : NULL;
    assert(!tuning == !recovery);
    memset(game, 0x55, sizeof game / 2);
    memset(game + sizeof game / 2, 0xaa, sizeof game / 2);
    unsigned launches = 0;
    for (unsigned n = 0; n < UPDATES; ++n) {
        memcpy(shown, game, sizeof shown);
        const bool launched = recovery && gray_recovery_frame(recovery, shown);
        if (launched && !launches) {
            assert(!fast_display_pending(d));
            counting = true;
        }
        launches += launched;
        show(d, view);
    }
    assert(!fast_display_pending(d) && !memcmp(shown, game, sizeof shown));
    gray_recovery_destroy(recovery);
    for (unsigned n = 0; n < RESTS; ++n) show(d, view);
    return launches;
}

static void check_pulses(const gray_recovery_tuning_t *t, game_view_t view)
{
    for (unsigned y = 0; y < 200; ++y)
        for (unsigned x = 0; x < 200; ++x) {
            const unsigned i = y * 200 + x;
            const bool inside = x >= view.x && x < view.x + view.width && y >= view.y && y < view.y + view.height;
            if (!inside) { assert(!blacks[i] && !whites[i]); continue; }
            const unsigned halves = y < view.y + view.height / 2 ? t->light_halves : t->dark_halves, half = halves & 1;
            /* A half step adds one black pulse right before the last white one. */
            assert(blacks[i] == t->black_pulses + half && whites[i] == halves / 2);
        }
}

static bool no_memory(size_t size, unsigned caps) { (void)size; (void)caps; return true; }

int main(void)
{
    const gray_recovery_tuning_t *const built_in[] = {gray_recovery_balanced(), gray_recovery_quality()};
    const game_view_t views[] = {GAME_VIEW_CLASSIC, GAME_VIEW_FILL};
    for (unsigned v = 0; v < 2; ++v)
        for (unsigned k = 0; k < 2; ++k)
            for (unsigned scene = 0; scene < 2; ++scene) {
                assert(gray_recovery_tuning_valid(built_in[k]));
                const unsigned launches = play(built_in[k], views[v], scene);
                assert(launches);
                check_pulses(built_in[k], views[v]);
            }
    assert(!play(NULL, GAME_VIEW_CLASSIC, false));

    gray_recovery_tuning_t single = *gray_recovery_balanced();
    single.black_pulses = 1;
    const gray_recovery_tuning_t *const every[] = {&single, gray_recovery_balanced(), gray_recovery_quality()};
    for (preset_black = 1; preset_black <= GRAY_DOSE_MAX; ++preset_black)
        for (unsigned k = 0; k < 3; ++k) {
            assert(play(every[k], GAME_VIEW_CLASSIC, false));
            check_pulses(every[k], GAME_VIEW_CLASSIC);
        }
    preset_black = 0;

    left_alone(FULL_PANEL);
    left_alone(OFF_PANEL);
    left_alone(NO_GAME);

    gray_recovery_tuning_t bad = *gray_recovery_balanced();
    bad.groups = 3;
    assert(!gray_recovery_create(game, &bad, false));
    host_heap_fail_hook = no_memory;
    assert(!gray_recovery_create(game, gray_recovery_balanced(), false));
    host_heap_fail_hook = NULL;
    gray_recovery_destroy(NULL);

    gray_profile_t custom = *gray_default_profile();
    custom.immediate = 0;
    custom.holds_hi = custom.holds_lo = 255;
    const gray_profile_t paired = gray_recovery_profile(custom);
    assert(paired.immediate && gray_profile_holds(&paired) == (0xffffu & ~0x110u));
    puts("PASS: exact recovery pulses in both game views whatever the preset doses; none without a game image on the panel");
}
'''

for panel in ([], ['WS154_PANEL_GDEM0189T61=1']):
    run(CODE, modules=[*DISPLAY_MODULES, 'gray_recovery.c'], fakes=['host_panel.c'], optimize='-O2', defines=panel)
