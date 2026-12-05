#include "glance_tools.h"
#include <string.h>

uint8_t glance_media_commands(const uint8_t *bytes, size_t len)
{
    uint8_t mask = 0;
    for (size_t i = 0; i < len; ++i) if (bytes[i] < MEDIA_COMMANDS) mask |= 1u << bytes[i];
    return mask;
}

const uint8_t glance_media_keys[MEDIA_FIELDS][2] = {
    [MEDIA_APP_NAME] = {0, 0}, [MEDIA_TRACK_TITLE] = {2, 2},
    [MEDIA_TRACK_ARTIST] = {2, 0}, [MEDIA_PLAYBACK] = {0, 1},
};

bool glance_media_missing(const glance_media_t *media, unsigned field)
{
    switch (field) {
    case MEDIA_APP_NAME: return !media->app[0];
    case MEDIA_TRACK_TITLE: return !media->title[0];
    case MEDIA_TRACK_ARTIST: return !media->artist[0];
    case MEDIA_PLAYBACK: return !media->playback;
    default: return false;
    }
}

bool glance_media_field(glance_media_t *media, const uint8_t *bytes, size_t len)
{
    if (len < 3) return false;
    const uint8_t entity = bytes[0], attribute = bytes[1];
    if (entity == 0 && attribute == 1) {
        if (len < 6 || bytes[4] != ',' || bytes[3] < '0' || bytes[3] > '3') return false;
        media->playback = (bytes[3] == '0') ? 1 : 2;
        return true;
    }
    char value[GLANCE_TITLE];
    char *dst;
    size_t cap;
    if (entity == 0 && attribute == 0) { dst = media->app; cap = sizeof(media->app); }
    else if (entity == 2 && attribute == 0) { dst = media->artist; cap = sizeof(media->artist); }
    else if (entity == 2 && attribute == 2) { dst = media->title; cap = sizeof(media->title); }
    else return false;
    glance_utf8(value, cap, bytes + 3, len - 3);
    glance_strip_emoji(value);
    // A first name is not a player change: track fields can arrive before it.
    if (entity == 0 && media->app[0] && strcmp(value, media->app)) {
        media->title[0] = media->artist[0] = '\0';
        if (!value[0]) media->playback = 0;
    }
    strcpy(dst, value);
    return true;
}

int glance_media_play_command(const glance_media_t *media)
{
    const unsigned direct = media->playback == 2 ? MEDIA_PAUSE : MEDIA_PLAY;
    if (media->playback && (media->commands & (1u << direct))) return direct;
    if (media->commands & (1u << MEDIA_TOGGLE)) return MEDIA_TOGGLE;
    if (!media->playback && (media->commands & (1u << MEDIA_PLAY))) return MEDIA_PLAY;
    return -1;
}
