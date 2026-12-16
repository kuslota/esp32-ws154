#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "game_view.h"
#include "gray_profile.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Once part of a grayscale game stops moving, its grays are taken to black and back so old ghosts fade. */

#define GRAY_RECOVERY_BYTES (GAME_VIEW_PACKED_ROW * 144)

/* Returns count half pulses: 5 is 2.5. */
typedef struct {
    uint8_t black_pulses, light_halves, dark_halves, groups, tile_edge;
    bool keep_paths;
} gray_recovery_tuning_t;

static inline const gray_recovery_tuning_t *gray_recovery_quality(void)
{
#ifdef WS154_PANEL_GDEM0189T61
    static const gray_recovery_tuning_t tuning = {.black_pulses = 6, .light_halves = 6, .dark_halves = 4,
                                                 .groups = 8, .tile_edge = 8, .keep_paths = false};
#else
    static const gray_recovery_tuning_t tuning = {.black_pulses = 4, .light_halves = 7, .dark_halves = 3,
                                                 .groups = 8, .tile_edge = 8, .keep_paths = false};
#endif
    return &tuning;
}

static inline const gray_recovery_tuning_t *gray_recovery_balanced(void)
{
    static const gray_recovery_tuning_t tuning = {.black_pulses = 2, .light_halves = 5, .dark_halves = 2,
                                                 .groups = 8, .tile_edge = 8, .keep_paths = false};
    return &tuning;
}

static inline bool gray_recovery_tuning_valid(const gray_recovery_tuning_t *t)
{
    return (t->black_pulses == 1 || t->black_pulses == 2 || t->black_pulses == 4 || t->black_pulses == 6) &&
           t->light_halves >= 4 && t->light_halves <= 8 && t->dark_halves >= 2 && t->dark_halves <= 4 &&
           (t->groups == 2 || t->groups == 4 || t->groups == 8 || t->groups == 16) &&
           (t->tile_edge == 8 || t->tile_edge == 16);
}

static inline bool gray_recovery_tuning_equal(const gray_recovery_tuning_t *a, const gray_recovery_tuning_t *b)
{
    return a->black_pulses == b->black_pulses && a->light_halves == b->light_halves && a->dark_halves == b->dark_halves &&
           a->groups == b->groups && a->tile_edge == b->tile_edge && a->keep_paths == b->keep_paths;
}

/* Recovery counts on two black scans per slot from either gray. The saved preset may not use them. */
static inline gray_profile_t gray_recovery_profile(gray_profile_t profile)
{
    profile.immediate = true;
    profile.holds_lo &= (uint8_t)~(1u << 4);
    profile.holds_hi &= (uint8_t)~1u;
    return profile;
}

typedef struct gray_recovery gray_recovery_t;

/* `packed` is the 160x144 image on screen now. One per display; needs the panel set up with
 * gray_recovery_profile(). NULL for an invalid tuning or without memory (about 135 KB, PSRAM). */
gray_recovery_t *gray_recovery_create(const uint8_t *packed, const gray_recovery_tuning_t *tuning, bool scene_refresh);

/* Call for every image slot, also when the game drew nothing new, before handing `packed` to the display.
 * Pass a fresh copy of the game's image each time: this blackens pixels in it. True when an area starts recovering. */
bool gray_recovery_frame(gray_recovery_t *recovery, uint8_t *packed);
void gray_recovery_destroy(gray_recovery_t *recovery);

#ifdef __cplusplus
}
#endif
