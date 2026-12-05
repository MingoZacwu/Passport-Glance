#pragma once
#include "glance_model.h"

// Values defined by Apple's Media Service RemoteCommandID.
enum { MEDIA_PLAY, MEDIA_PAUSE, MEDIA_TOGGLE, MEDIA_NEXT, MEDIA_PREV, MEDIA_UP, MEDIA_DOWN, MEDIA_COMMANDS };
enum { TOOLS_OFF, TOOLS_CAMERA, TOOLS_MUSIC };
enum { MEDIA_APP_NAME, MEDIA_TRACK_TITLE, MEDIA_TRACK_ARTIST, MEDIA_PLAYBACK, MEDIA_FIELDS };
extern const uint8_t glance_media_keys[MEDIA_FIELDS][2]; // AMS entity, attribute
typedef struct {
    uint8_t commands; // bit set for each command reported by the player
    uint8_t playback; // 0 unknown, 1 paused, 2 playing
    bool ready;
    char app[GLANCE_NAME], title[GLANCE_TITLE], artist[GLANCE_NAME];
} glance_media_t;

void glance_tools_enable(unsigned mode);
void glance_tools_shutter(void);
void glance_tools_command(unsigned cmd);
void glance_media_changed(const glance_media_t *media, bool shutter_ready);
uint8_t glance_media_commands(const uint8_t *bytes, size_t len);
bool glance_media_field(glance_media_t *media, const uint8_t *bytes, size_t len);
bool glance_media_missing(const glance_media_t *media, unsigned field);
int glance_media_play_command(const glance_media_t *media);
