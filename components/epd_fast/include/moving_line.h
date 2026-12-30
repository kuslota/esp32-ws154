#pragma once
#include "drive_counters.h"
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Drives a thin line that keeps redrawing itself, such as a live waveform, so that it leaves no ghost.
 *
 * Ordinary dithered driving always erases with a full change, even where the line only began to darken. Where the
 * line passes often, those extra white pulses charge the panel, and the charge darkens the spot for half a minute
 * once the line is gone. Here each pixel gets at most four pulses beyond balance and forgets one per second, or one
 * every ten seconds once it has forgotten a hundred. What an erase had to hold back is paid one pulse at a time while
 * the pixel rests. When the line stops, every white pixel that was black is pushed white again at growing intervals
 * over 32 seconds; then ordinary driving returns.
 *
 * Any task may call moving_line_set(). The rest belongs to the display's owner. */
void moving_line_set(bool moving, uint32_t now_ms);
bool moving_line_active(void);
void moving_line_end(void);
/* When the next clean-up is due, or 0 when none is waiting. */
uint32_t moving_line_due_ms(void);
/* Before every update: starts and ends the special driving and adds the pulses that are due. */
void moving_line_service(drive_counters_t *c, uint64_t now_us);
/* Instead of drive_counters_prepare() while active, for the default budget of 8 pulses both ways. */
unsigned moving_line_prepare(drive_counters_t *c, const uint8_t *target, uint8_t *black, uint8_t *white, uint64_t now_us);

#ifdef __cplusplus
}
#endif
