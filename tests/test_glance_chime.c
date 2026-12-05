#include "glance_chime.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv)
{
    int16_t small[GLANCE_TONE_BLOCK], whole[GLANCE_TONE_RATE];
    if (argc == 2 && !strcmp(argv[1], "--pcm")) {
        for (unsigned tone = 0; tone < GLANCE_TONE_COUNT; ++tone) {
            const size_t count = glance_chime_render(tone, 0, whole, GLANCE_TONE_RATE);
            if (fwrite(whole, sizeof(*whole), count, stdout) != count) return 1;
            memset(whole, 0, sizeof(whole));
            if (fwrite(whole, sizeof(*whole), GLANCE_TONE_RATE - count, stdout) != GLANCE_TONE_RATE - count) return 1;
        }
        return 0;
    }
    assert(!glance_chime_render(GLANCE_TONE_COUNT, 0, small, GLANCE_TONE_BLOCK));
    assert(!glance_chime_render(0, 0, small, 0));
    for (unsigned tone = 0; tone < GLANCE_TONE_COUNT; ++tone) {
        const size_t total = glance_chime_render(tone, 0, whole, GLANCE_TONE_RATE);
        assert(total >= GLANCE_TONE_RATE * 3 / 10 && total <= GLANCE_TONE_RATE * 6 / 10);
        assert(whole[0] == 0 && whole[total - 1] == 0);
        unsigned peak = 0;
        for (unsigned pos = 0; pos < total;) {
            const size_t n = glance_chime_render(tone, pos, small, GLANCE_TONE_BLOCK - 1);
            assert(n && n <= GLANCE_TONE_BLOCK - 1 && pos + n <= total);
            assert(!memcmp(small, whole + pos, n * sizeof(*small)));
            for (unsigned i = 0; i < n; ++i) {
                const unsigned level = abs(small[i]);
                if (level > peak) peak = level;
            }
            pos += n;
        }
        assert(!glance_chime_render(tone, total, small, GLANCE_TONE_BLOCK));
        assert(peak >= 12000 && peak <= 24000);
        printf("Glance chime %u: %zu ms, peak %u PCM\n", tone + 1, total * 1000 / GLANCE_TONE_RATE, peak);
    }
    puts("Glance chimes: PASS");
    return 0;
}
