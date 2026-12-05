#include "glance_tools.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_resume_metadata(void)
{
    // On re-entry iOS may send the artist first, with neither app nor title.
    glance_media_t media = {0};
    const uint8_t artist[] = {2, 0, 0, 'A'};
    assert(glance_media_field(&media, artist, sizeof(artist)) && !strcmp(media.artist, "A"));
    assert(!glance_media_missing(&media, MEDIA_TRACK_ARTIST));
    assert(glance_media_missing(&media, MEDIA_APP_NAME) && glance_media_missing(&media, MEDIA_TRACK_TITLE));

    // Recovery reads are converted to the same entity/attribute/value format;
    // the initial app name must not invalidate track metadata already received.
    const uint8_t title[] = {glance_media_keys[MEDIA_TRACK_TITLE][0], glance_media_keys[MEDIA_TRACK_TITLE][1], 0, 'T'};
    const uint8_t app[] = {glance_media_keys[MEDIA_APP_NAME][0], glance_media_keys[MEDIA_APP_NAME][1], 0, 'Q', 'Q'};
    assert(glance_media_field(&media, title, sizeof(title)));
    assert(glance_media_field(&media, app, sizeof(app)));
    assert(!strcmp(media.app, "QQ") && !strcmp(media.title, "T") && !strcmp(media.artist, "A"));
    assert(!glance_media_missing(&media, MEDIA_APP_NAME) && !glance_media_missing(&media, MEDIA_TRACK_TITLE));
    assert(glance_media_missing(&media, MEDIA_PLAYBACK));
    assert(glance_media_field(&media, app, sizeof(app)) && !strcmp(media.title, "T"));

    const uint8_t changed_app[] = {0, 0, 0, 'X'};
    assert(glance_media_field(&media, changed_app, sizeof(changed_app)));
    assert(!strcmp(media.app, "X") && !*media.title && !*media.artist);
}

int main(void)
{
    test_resume_metadata();
    const uint8_t commands[] = {MEDIA_PREV, MEDIA_NEXT, MEDIA_PLAY, MEDIA_PAUSE, MEDIA_UP, 13, 255};
    glance_media_t media = {.commands = glance_media_commands(commands, sizeof(commands))};
    assert(media.commands == ((1u << MEDIA_PREV) | (1u << MEDIA_NEXT) | (1u << MEDIA_PLAY) |
                              (1u << MEDIA_PAUSE) | (1u << MEDIA_UP)));
    const uint8_t playback[] = {0, 1, 0, '1', ',', '1', ',', '0'};
    assert(glance_media_field(&media, playback, sizeof(playback)) && media.playback == 2);
    assert(!glance_media_field(&media, playback, 4));
    assert(glance_media_play_command(&media) == MEDIA_PAUSE);
    media.commands = 1u << MEDIA_TOGGLE;
    assert(glance_media_play_command(&media) == MEDIA_TOGGLE);
    media.commands = 0;
    assert(glance_media_play_command(&media) == -1);
    const uint8_t title[] = {2, 2, 1, 'A', 0xf0, 0x9f, 0x98, 0x80};
    assert(glance_media_field(&media, title, sizeof(title)) && !strcmp(media.title, "A"));
    const uint8_t app[] = {0, 0, 0, 'X'};
    assert(glance_media_field(&media, app, sizeof(app)) && !strcmp(media.app, "X") && !strcmp(media.title, "A"));
    assert(!glance_media_field(&media, title, 2));
    const uint8_t absent[] = {0, 0, 0};
    assert(glance_media_field(&media, absent, sizeof(absent)) && !*media.app && !media.playback);
    puts("Glance tools: PASS");
}
