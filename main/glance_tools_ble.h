#pragma once
#include "glance_tools.h"
#include "host/ble_hs.h"

#define GLANCE_HID_APPEARANCE 0x03c0 // GAP Generic Human Interface Device

extern const ble_uuid128_t glance_ams_uuid;
int glance_tools_register(void);
// All of these run on the NimBLE host task.
void glance_tools_reset(uint16_t conn);
void glance_tools_service_change(unsigned lo, unsigned hi);
void glance_tools_gap(const struct ble_gap_event *event);
void glance_tools_poll(uint16_t conn, bool encrypted, bool idle, unsigned tick);
