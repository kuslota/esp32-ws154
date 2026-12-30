#pragma once
#include "drive_counters.h"
#include <stdbool.h>

/* Erasing or drawing beside a black pixel that stays black leaves it paler than its surroundings.
 * Once the page rests, those pixels are pushed black again, at most three times until they turn
 * white; there the same pulses are paid back, so the charge stays balanced. */
void kept_black_reset(void);
/* Before the counters take in the new frame. With `on` false, black is only paid back. */
void kept_black_note(drive_counters_t *c, const uint8_t *frame, bool on);
/* After a scan is counted. */
void kept_black_push(drive_counters_t *c, bool on);
