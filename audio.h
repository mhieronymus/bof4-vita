// SPDX-License-Identifier: MIT
#ifndef BOF_AUDIO_H
#define BOF_AUDIO_H
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

// All counts are stereo frames at 44.1 kHz. The SDL device lock protects
// the producer from the playback callback. Never block in the callback.
enum { CAPACITY = 24576, PRIME = 5120, LOW = 3072, TARGET = 4608,
       BATTLE_TARGET = 9216, LOAD_TARGET = 19456 };

// Keep the normal ~104 ms queue outside transitions. The European disc
// can take ~157 ms on battle entry and drain ~390 ms over the first
// few ticks of a cold field load.
// Build the reserve gradually, leaving space for the next stereo batch.
static inline int audio_correction(unsigned queued, int target) {
    int correction = ((int)queued - target)*2;
    int limit = target == LOAD_TARGET ? 2000 : 1500;
    return correction < -limit ? -limit : correction > 1500 ? 1500 : correction;
}
typedef struct {
    int16_t samples[CAPACITY * 2];
    unsigned head, queued, underruns;
    bool playing;
} AudioBuffer;

static inline unsigned enqueue(AudioBuffer *b, const int16_t *src, unsigned n) {
    unsigned tail = (b->head + b->queued) % CAPACITY;
    if (n > CAPACITY - b->queued) n = CAPACITY - b->queued;
    unsigned first = n < CAPACITY - tail ? n : CAPACITY - tail;
    memcpy(b->samples + 2*tail, src, first*4);
    if (first < n) memcpy(b->samples, src + 2*first, (n-first)*4);
    b->queued += n;
    return n;
}

static inline void play_audio(AudioBuffer *b, uint8_t *dst, unsigned n) {
    if (!b->playing && b->queued >= PRIME) b->playing = true;
    unsigned take = b->playing ? (b->queued < n ? b->queued : n) : 0;
    unsigned first = take < CAPACITY - b->head ? take : CAPACITY - b->head;
    memcpy(dst, b->samples + 2*b->head, first*4);
    if (first < take) memcpy(dst + first*4, b->samples, (take-first)*4);
    b->head = (b->head + take) % CAPACITY;
    b->queued -= take;
    if (take < n) {
        memset(dst + take*4, 0, (n-take)*4);
        if (b->playing) b->underruns++;
        b->playing = false;
    }
}
#endif
