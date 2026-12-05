#include "glance_chime.h"

// Original notification motifs, voiced for a small mono speaker. Start and
// duration are in 5 ms blocks, frequency in Hz, level in PCM sample units.
typedef struct { uint16_t hz, level; uint8_t start, duration; } note_t;
typedef struct {
    uint16_t overtone; // Frequency ratio in hundredths.
    uint8_t color;     // Overtone strength, decays faster than the fundamental.
    note_t notes[4];
} chime_t;

static const chime_t chimes[] = {
    {250, 46, {{784, 7900, 0, 28}, {659, 7500, 15, 33}, {523, 7200, 33, 54}}}, // 松木
    {300, 62, {{659, 7200, 0, 27}, {880, 7900, 14, 27}, {1109, 7000, 28, 34}, {880, 5300, 45, 44}}}, // 木语
    {200, 48, {{784, 5950, 0, 61}, {988, 6200, 11, 64}, {1175, 6200, 24, 76}}}, // 微光
    [GLANCE_TONE_DISCONNECT] = {200, 45, {{1047, 5000, 2, 16}, {698, 4900, 33, 48}}},
};

// One quarter-wave (signed Q8 after reflection); no FPU or PCM assets needed.
static const uint16_t quarter[] = {
    0, 6, 13, 19, 25, 31, 38, 44, 50, 56, 62, 68, 74, 80, 86, 92,
    98, 104, 109, 115, 121, 126, 132, 137, 142, 147, 152, 158, 162, 167, 172, 177,
    181, 185, 190, 194, 198, 202, 206, 209, 213, 216, 220, 223, 226, 229, 231, 234,
    237, 239, 241, 243, 245, 247, 248, 250, 251, 252, 253, 254, 255, 255, 256, 256, 256,
};

static int32_t wave(unsigned phase)
{
    const unsigned quadrant = (phase >> 14) & 3;
    const unsigned i = (phase >> 8) & 63;
    const int32_t value = quarter[quadrant & 1 ? 64 - i : i];
    return quadrant & 2 ? -value : value;
}

size_t glance_chime_render(unsigned tone, unsigned offset, int16_t *pcm, size_t capacity)
{
    if (tone >= sizeof(chimes) / sizeof(chimes[0]) || !capacity) return 0;
    const chime_t *chime = &chimes[tone];
    unsigned length = 0;
    for (unsigned i = 0; i < 4 && chime->notes[i].duration; ++i) {
        unsigned end = (chime->notes[i].start + chime->notes[i].duration) * GLANCE_TONE_BLOCK;
        if (end > length) length = end;
    }
    if (offset >= length) return 0;
    unsigned count = length - offset;
    if (capacity < count) count = capacity;
    for (unsigned j = 0; j < count; ++j) pcm[j] = 0;

    for (unsigned i = 0; i < 4 && chime->notes[i].duration; ++i) {
        const note_t *note = &chime->notes[i];
        const unsigned start = note->start * GLANCE_TONE_BLOCK;
        const unsigned frames = note->duration * GLANCE_TONE_BLOCK;
        const unsigned first = offset > start ? offset : start;
        const unsigned end = offset + count < start + frames ? offset + count : start + frames;
        if (first >= end) continue;
        const unsigned step = ((uint32_t)note->hz * 65536u + GLANCE_TONE_RATE / 2) / GLANCE_TONE_RATE;
        const unsigned harmonic_step = step * chime->overtone / 100;
        unsigned fundamental = (first - start) * step, harmonic = (first - start) * harmonic_step;
        for (unsigned frame = first; frame < end; ++frame) {
            const unsigned age = frame - start;
            const unsigned remain = (frames - age) * 256u / frames;
            const unsigned attack = age < GLANCE_TONE_BLOCK ? age * 256u / GLANCE_TONE_BLOCK : 256u;
            const int32_t level = note->level * ((remain * remain) >> 8) * attack / 65536u;
            const int32_t accent = wave(harmonic) * (int32_t)((chime->color * remain) >> 8) / 256;
            pcm[frame - offset] += (wave(fundamental) + accent) * level / 256;
            fundamental += step;
            harmonic += harmonic_step;
        }
    }
    // Apply a shared makeup gain to the synthesized voices; the original alarm PCM is separate.
    for (unsigned j = 0; j < count; ++j) {
        const int32_t boosted = (int32_t)pcm[j] * 2;
        pcm[j] = boosted > INT16_MAX ? INT16_MAX : boosted < INT16_MIN ? INT16_MIN : boosted;
    }
    return count;
}
