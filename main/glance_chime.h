#pragma once
#include <stddef.h>
#include <stdint.h>

#define GLANCE_TONE_COUNT 3
#define GLANCE_TONE_RATE 16000
#define GLANCE_TONE_BLOCK 80

// Notification chimes use independent, overlapping notes. Render mono PCM in
// blocks; returns the number of samples written, or zero at the end.
size_t glance_chime_render(unsigned tone, unsigned offset, int16_t *pcm, size_t capacity);
