// SPDX-License-Identifier: MIT
#ifndef BOF_PACING_H
#define BOF_PACING_H
#include <stdint.h>

// Two source-over draws should contribute equally and leave the same
// amount of the previous picture visible as a single draw at `alpha`.
// The second draw covers part of the first, so compensate the first.
static inline unsigned first_sample_alpha(unsigned alpha) {
    unsigned second = alpha / 2;
    return ((alpha - second)*255 + (255 - second)/2) / (255 - second);
}

// Output time never advances the PS1 clock. Skip expired deadlines if
// the renderer stalls instead of trying to present several frames at once.
static inline uint64_t next_output(uint64_t due, uint64_t now, unsigned fps) {
    unsigned period = (1000000 + fps/2) / fps;
    if (!due || now - due >= period) return now + period;
    return due + period;
}

// Use the measured number of emulated ticks between source pictures.
// Drop history on long holds, menus, movie frames and changes of framing.
static inline unsigned mix_weight(uint64_t age, unsigned span, unsigned fps) {
    if (fps < 30 || span > 80000 || span * fps <= 1010000 || age >= span)
        return 255;
    return (age*255 + span/2) / span;
}
#endif
