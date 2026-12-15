#pragma once
#include "gray_plan.h"

/* Doses for the pixels one recovery starts or releases in this update. Masks are
 * native 160x144 packed images using the low bit of each two-bit field. */
typedef struct {
    const uint8_t *launched, *released;
    const uint8_t *returning[2]; /* released one and two updates ago */
    uint8_t black, light_halves, dark_halves;
} gray_doses_t;

typedef struct { uint8_t *black, *white, *follow_black, *follow_white; } gray_scans_t;

/* Adjusts a pair of scans straight after the planner prepared it. Views that don't show a 160x144 game are left alone. */
void gray_doses_apply(gray_plan_t *p, const gray_doses_t *d, const gray_scans_t *s);

/* Applies to the next paired update only: later ones must not refill a partly delivered dose. Borrows the masks. */
void fast_display_set_gray_doses(gray_doses_t doses);
