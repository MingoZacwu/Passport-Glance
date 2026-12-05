#include "glance_tools_ble.h"
#include "esp_log.h"
#include <stdatomic.h>
#include <string.h>

#define UUID16 BLE_UUID16_DECLARE
#define ENC_READ (BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC)

const ble_uuid128_t glance_ams_uuid = BLE_UUID128_INIT(0xdc,0xf8,0x55,0xad,0x02,0xc5,0xf4,0x8e,0x3a,0x43,0x36,0x0f,0x2b,0x50,0xd3,0x89);
static const ble_uuid128_t remote_command = BLE_UUID128_INIT(0xc2,0x51,0xca,0xf7,0x56,0x0e,0xdf,0xb8,0x8a,0x4a,0xb1,0x57,0xd8,0x81,0x3c,0x9b);
static const ble_uuid128_t entity_update = BLE_UUID128_INIT(0x02,0xc1,0x96,0xba,0x92,0xbb,0x0c,0x9a,0x1f,0x41,0x8d,0x80,0xce,0xab,0x7c,0x2f);
static const ble_uuid128_t entity_attribute = BLE_UUID128_INIT(0xd7,0xd5,0xbb,0x70,0xa8,0xa3,0xab,0xa6,0xd8,0x46,0xab,0x23,0x8c,0xf3,0xb2,0xc6);

static const char *TAG = "glance_tools";
static atomic_uint tool_mode, command;
static atomic_bool shutter, pause_music;
static uint16_t hid_input;
static bool hid_subscribed, hid_release, secure;
static uint16_t connection = BLE_HS_CONN_HANDLE_NONE;
static unsigned current_tool;
static uint8_t hid_value;

// Consumer-only report: Volume Increment is the only bit that can be sent.
static const uint8_t report_map[] = {
    0x05,0x0c, 0x09,0x01, 0xa1,0x01, 0x85,0x01, 0x15,0x00, 0x25,0x01,
    0x75,0x01, 0x95,0x01, 0x09,0xe9, 0x81,0x02, 0x75,0x07, 0x95,0x01, 0x81,0x03, 0xc0,
};
static const uint8_t hid_info[] = {0x11,0x01,0x00,0x02};
static const uint8_t hid_ref[] = {1, 1}; // report ID, Input Report

static int hid_access(uint16_t c, uint16_t a, struct ble_gatt_access_ctxt *ctx, void *arg)
{
    const uint8_t *bytes = arg;
    size_t len = bytes == report_map ? sizeof(report_map) : bytes == hid_info ? sizeof(hid_info) :
                 bytes == hid_ref ? sizeof(hid_ref) : 1;
    if (!bytes) {
        uint8_t control;
        if (OS_MBUF_PKTLEN(ctx->om) != 1 || os_mbuf_copydata(ctx->om, 0, 1, &control) || control > 1)
            return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        return 0;
    }
    return os_mbuf_append(ctx->om, bytes, len) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}

static const struct ble_gatt_svc_def hid[] = {
    {.type = BLE_GATT_SVC_TYPE_PRIMARY, .uuid = UUID16(0x1812),
     .characteristics = (const struct ble_gatt_chr_def[]) {
        {.uuid = UUID16(0x2a4a), .access_cb = hid_access, .arg = (void *)hid_info, .flags = ENC_READ},
        {.uuid = UUID16(0x2a4b), .access_cb = hid_access, .arg = (void *)report_map, .flags = ENC_READ},
        {.uuid = UUID16(0x2a4c), .access_cb = hid_access, .flags = BLE_GATT_CHR_F_WRITE_NO_RSP | BLE_GATT_CHR_F_WRITE_ENC},
        {.uuid = UUID16(0x2a4d), .access_cb = hid_access, .arg = &hid_value, .val_handle = &hid_input,
         .flags = ENC_READ | BLE_GATT_CHR_F_NOTIFY,
         .descriptors = (struct ble_gatt_dsc_def[]) {
             {.uuid = UUID16(0x2908), .att_flags = BLE_ATT_F_READ | BLE_ATT_F_READ_ENC,
              .access_cb = hid_access, .arg = (void *)hid_ref}, {0}
         }}, {0}
    }}, {0}
};

int glance_tools_register(void)
{
    int rc = ble_gatts_count_cfg(hid);
    return rc ? rc : ble_gatts_add_svcs(hid);
}

void glance_tools_enable(unsigned mode)
{
    const unsigned previous = atomic_exchange(&tool_mode, mode);
    if (previous != mode) {
        if (previous == TOOLS_MUSIC) atomic_store(&pause_music, true);
        atomic_store(&shutter, false);
        atomic_store(&command, 0);
    }
}
void glance_tools_shutter(void) { if (atomic_load(&tool_mode) == TOOLS_CAMERA) atomic_store(&shutter, true); }
void glance_tools_command(unsigned cmd) { if (cmd < MEDIA_COMMANDS && atomic_load(&tool_mode) == TOOLS_MUSIC) atomic_store(&command, cmd + 1); }

struct channel { uint16_t value, end, cccd; };
enum step { OFF, SERVICE, CHARS, DESC, SUB_REMOTE, DORMANT, ENABLE_ENTITY,
            REGISTER_PLAYER, REGISTER_TRACK, ACTIVE, SUSPEND, RETRY };
static struct {
    enum step step;
    uint16_t start, end, attribute_handle;
    struct channel channel[2];
    unsigned index, retry_tick, tick, generation;
    unsigned snapshot_next, snapshot_field;
    uint8_t commands;
    bool invalidated, started, entity_may_notify, pause_requested, snapshot_stale;
    glance_media_t media;
} ams;

static void publish(void)
{
    glance_media_changed(&ams.media, secure && hid_subscribed);
}

static void reset_ams(void)
{
    unsigned generation = ams.generation + 1;
    unsigned tick = ams.tick;
    memset(&ams, 0, sizeof(ams));
    ams.generation = generation;
    ams.tick = ams.retry_tick = tick;
}

void glance_tools_reset(uint16_t conn)
{
    connection = conn;
    hid_subscribed = hid_release = secure = false;
    hid_value = 0;
    current_tool = TOOLS_OFF;
    atomic_store(&pause_music, false);
    atomic_store(&command, 0);
    atomic_store(&shutter, false);
    reset_ams();
    publish();
}

void glance_tools_service_change(unsigned lo, unsigned hi)
{
    if (!ams.start || (lo <= ams.end && hi >= ams.start)) ams.invalidated = true;
}

static bool matches(uint16_t conn, void *arg)
{
    return secure && conn == connection && (unsigned)(uintptr_t)arg == ams.generation;
}
static void *serial(void) { return (void *)(uintptr_t)ams.generation; }

static bool music_visible(void)
{
    return atomic_load(&tool_mode) == TOOLS_MUSIC && !ams.pause_requested && !atomic_load(&pause_music);
}

static bool snapshot_current(void)
{
    return music_visible() && !ams.invalidated && !ams.snapshot_stale &&
        glance_media_missing(&ams.media, ams.snapshot_field);
}

static int snapshot_read(uint16_t conn, const struct ble_gatt_error *err, struct ble_gatt_attr *attr, void *arg)
{
    if (!matches(conn, arg)) return 0;
    ams.started = false;
    if (err->status || !attr || !attr->om || !snapshot_current()) return 0;

    // Entity Attribute returns the raw value, unlike an Entity Update notification.
    const uint8_t *key = glance_media_keys[ams.snapshot_field];
    uint8_t bytes[3 + GLANCE_TITLE] = {key[0], key[1], 0};
    size_t n = OS_MBUF_PKTLEN(attr->om);
    if (n > sizeof(bytes) - 3) n = sizeof(bytes) - 3;
    if (n && !os_mbuf_copydata(attr->om, 0, n, bytes + 3) && glance_media_field(&ams.media, bytes, n + 3)) publish();
    return 0;
}

static int snapshot_selected(uint16_t conn, const struct ble_gatt_error *err, struct ble_gatt_attr *attr, void *arg)
{
    if (!matches(conn, arg)) return 0;
    if (err->status || !snapshot_current() || ble_gattc_read(conn, ams.attribute_handle, snapshot_read, arg))
        ams.started = false;
    return 0;
}

static void snapshot_missing(void)
{
    if (!ams.attribute_handle) return;
    while (ams.snapshot_next < MEDIA_FIELDS) {
        const unsigned field = ams.snapshot_next++;
        if (!glance_media_missing(&ams.media, field)) continue;
        ams.snapshot_field = field;
        ams.snapshot_stale = false;
        ams.started = !ble_gattc_write_flat(connection, ams.attribute_handle, glance_media_keys[field], 2,
                                           snapshot_selected, serial());
        return; // At most one attempt per field, only on this entry to the music page.
    }
}

static void retry(void)
{
    reset_ams();
    ams.step = RETRY;
    ams.retry_tick = ams.tick + 32;
    publish();
}

static void retry_config(void)
{
    // An enable or registration can fail after iOS started sending updates.
    // Keep the handles so we can still turn off the Entity Update CCCD.
    ams.step = ams.entity_may_notify ? SUSPEND : DORMANT;
    ams.started = false;
    ams.retry_tick = ams.tick + 32;
    ams.media = (glance_media_t){0};
    publish();
}

static int wrote(uint16_t conn, const struct ble_gatt_error *err, struct ble_gatt_attr *attr, void *arg)
{
    if (!matches(conn, arg)) return 0;
    ams.started = false;
    if (err->status) {
        if (ams.step == SUB_REMOTE) retry();
        else retry_config();
        return 0;
    }
    switch (ams.step) {
    case SUB_REMOTE:
        ams.step = DORMANT;
        ams.retry_tick = ams.tick;
        break;
    case ENABLE_ENTITY: ams.step = REGISTER_PLAYER; break;
    case REGISTER_PLAYER: ams.step = REGISTER_TRACK; break;
    case REGISTER_TRACK: ams.step = ACTIVE; break;
    case SUSPEND:
        ams.entity_may_notify = ams.pause_requested = false;
        ams.step = DORMANT;
        break;
    default: break;
    }
    return 0;
}

static void next_descriptor(void);

static int descriptor(uint16_t conn, const struct ble_gatt_error *err, uint16_t chr, const struct ble_gatt_dsc *dsc, void *arg)
{
    if (!matches(conn, arg) || ams.step != DESC) return 0;
    struct channel *c = &ams.channel[ams.index];
    if (!err->status) {
        if (ble_uuid_u16(&dsc->uuid.u) == BLE_GATT_DSC_CLT_CFG_UUID16) c->cccd = dsc->handle;
    } else if (err->status == BLE_HS_EDONE && c->cccd) {
        if (ams.index == 0) {
            ams.index = 1;
            next_descriptor();
        } else {
            const uint8_t enable[] = {1, 0};
            ams.step = SUB_REMOTE;
            if (ble_gattc_write_flat(conn, ams.channel[0].cccd, enable, sizeof(enable), wrote, serial())) retry();
        }
    } else retry();
    return 0;
}

static void next_descriptor(void)
{
    struct channel *c = &ams.channel[ams.index];
    ams.step = DESC;
    if (!c->value || c->end <= c->value || ble_gattc_disc_all_dscs(connection, c->value, c->end, descriptor, serial())) retry();
}

static int characteristic(uint16_t conn, const struct ble_gatt_error *err, const struct ble_gatt_chr *chr, void *arg)
{
    if (!matches(conn, arg) || ams.step != CHARS) return 0;
    if (!err->status) {
        for (unsigned i = 0; i < 2; ++i)
            if (ams.channel[i].value && chr->def_handle > ams.channel[i].value && chr->def_handle <= ams.channel[i].end)
                ams.channel[i].end = chr->def_handle - 1;
        int idx = !ble_uuid_cmp(&chr->uuid.u, &remote_command.u) ? 0 :
                  !ble_uuid_cmp(&chr->uuid.u, &entity_update.u) ? 1 : -1;
        if (idx >= 0) ams.channel[idx] = (struct channel){.value = chr->val_handle, .end = ams.end};
        else if (!ble_uuid_cmp(&chr->uuid.u, &entity_attribute.u) &&
                 (chr->properties & BLE_GATT_CHR_PROP_READ) && (chr->properties & BLE_GATT_CHR_PROP_WRITE))
            ams.attribute_handle = chr->val_handle;
    } else if (err->status == BLE_HS_EDONE) { ams.index = 0; next_descriptor(); }
    else retry();
    return 0;
}

static int service(uint16_t conn, const struct ble_gatt_error *err, const struct ble_gatt_svc *svc, void *arg)
{
    if (!matches(conn, arg) || ams.step != SERVICE) return 0;
    if (!err->status) { ams.start = svc->start_handle; ams.end = svc->end_handle; }
    else if (err->status == BLE_HS_EDONE && ams.start) {
        ams.step = CHARS;
        if (ble_gattc_disc_all_chrs(conn, ams.start, ams.end, characteristic, serial())) retry();
    } else retry();
    return 0;
}

static bool hid_send(uint8_t keys)
{
    struct os_mbuf *om = ble_hs_mbuf_from_flat(&keys, 1);
    if (!om || ble_gatts_notify_custom(connection, hid_input, om)) return false;
    hid_value = keys;
    return true;
}

void glance_tools_gap(const struct ble_gap_event *e)
{
    if (e->type == BLE_GAP_EVENT_SUBSCRIBE && e->subscribe.conn_handle == connection && e->subscribe.attr_handle == hid_input) {
        hid_subscribed = e->subscribe.cur_notify;
        if (!hid_subscribed) { hid_value = 0; hid_release = false; }
        ESP_LOGI(TAG, "HID report subscription: %s (reason %u)", hid_subscribed ? "enabled" : "disabled",
                 (unsigned)e->subscribe.reason);
        publish();
    } else if (e->type == BLE_GAP_EVENT_NOTIFY_RX && secure && e->notify_rx.conn_handle == connection && !ams.invalidated) {
        const uint16_t handle = e->notify_rx.attr_handle;
        const bool music = music_visible();
        const bool commands = handle == ams.channel[0].value;
        const bool metadata = music && handle == ams.channel[1].value &&
            (ams.step == ENABLE_ENTITY || ams.step == REGISTER_PLAYER || ams.step == REGISTER_TRACK || ams.step == ACTIVE);
        if (!commands && !metadata) return;
        uint8_t bytes[GLANCE_TITLE + 4];
        size_t n = OS_MBUF_PKTLEN(e->notify_rx.om);
        if (n > sizeof(bytes)) n = sizeof(bytes);
        if (n && os_mbuf_copydata(e->notify_rx.om, 0, n, bytes)) return;
        if (commands) {
            // iOS reports changes, not a readable snapshot. Cache only the mask
            // off-page, without waking the UI or subscribing to track updates.
            ams.commands = glance_media_commands(bytes, n);
            if (music && ams.step == ACTIVE) { ams.media.commands = ams.commands; publish(); }
        } else if (n >= 3) {
            const bool pending_read = ams.step == ACTIVE && ams.started;
            const bool known_player = bytes[0] == 0 && bytes[1] == 0 && ams.media.app[0];
            if (glance_media_field(&ams.media, bytes, n)) {
                // A push received after starting a snapshot takes precedence,
                // even if the push explicitly clears the field.
                const uint8_t *key = glance_media_keys[ams.snapshot_field];
                if (pending_read && (known_player || (bytes[0] == key[0] && bytes[1] == key[1])))
                    ams.snapshot_stale = true;
                publish();
            }
        }
    }
}

static void write_entity(uint8_t entity)
{
    const uint8_t request[] = {entity, 0, entity == 0 ? 1 : 2};
    ams.started = true;
    if (ble_gattc_write_flat(connection, ams.channel[1].value, request, sizeof(request), wrote, serial())) retry_config();
}

static void entity_notifications(bool enable)
{
    const uint8_t cccd[] = {enable, 0};
    ams.step = enable ? ENABLE_ENTITY : SUSPEND;
    if (enable) ams.snapshot_next = 0;
    ams.started = true;
    if (ble_gattc_write_flat(connection, ams.channel[1].cccd, cccd, sizeof(cccd), wrote, serial())) retry_config();
    else if (enable) ams.entity_may_notify = true;
}

void glance_tools_poll(uint16_t conn, bool encrypted, bool idle, unsigned tick)
{
    if (conn != connection) return;
    if (encrypted != secure) { secure = encrypted; publish(); }
    if (!secure) return;
    ams.tick = tick;
    const unsigned mode = atomic_load(&tool_mode);
    if (ams.invalidated) { reset_ams(); publish(); }
    if (hid_release) {
        if (hid_send(0)) hid_release = false;
    } else if (atomic_exchange(&shutter, false) && mode == TOOLS_CAMERA && hid_subscribed) {
        hid_release = hid_send(1);
        if (!hid_release) ESP_LOGW(TAG, "Could not send HID shutter press");
    }

    if (mode == TOOLS_CAMERA && current_tool != TOOLS_CAMERA && !hid_subscribed) {
        struct ble_gap_conn_desc desc;
        if (!ble_gap_conn_find(conn, &desc))
            ESP_LOGI(TAG, "HID report not subscribed (bonded=%u, authenticated=%u)",
                     (unsigned)desc.sec_state.bonded, (unsigned)desc.sec_state.authenticated);
    }
    if (atomic_exchange(&pause_music, false)) {
        ams.pause_requested = ams.entity_may_notify;
        ams.media = (glance_media_t){0};
        ams.retry_tick = tick;
        publish();
    }
    current_tool = mode;
    if (!idle || ams.started || (int32_t)(tick - ams.retry_tick) < 0) return;
    if (ams.step == SUSPEND || ams.pause_requested ||
        (mode != TOOLS_MUSIC && ams.entity_may_notify)) {
        entity_notifications(false);
        return;
    }
    if (mode != TOOLS_MUSIC) return;
    if (ams.step == OFF || ams.step == RETRY) {
        ams.step = SERVICE;
        if (ble_gattc_disc_svc_by_uuid(conn, &glance_ams_uuid.u, service, serial())) retry();
    } else if (ams.step == DORMANT) {
        entity_notifications(true);
    } else if (ams.step == REGISTER_PLAYER || ams.step == REGISTER_TRACK) {
        write_entity(ams.step == REGISTER_PLAYER ? 0 : 2);
    } else if (ams.step == ACTIVE) {
        if (!ams.media.ready) {
            ams.media.ready = true;
            ams.media.commands = ams.commands;
            publish();
        }
        const unsigned cmd = atomic_exchange(&command, 0);
        if (cmd && (ams.commands & (1u << (cmd - 1)))) {
            uint8_t value = cmd - 1;
            ble_gattc_write_flat(conn, ams.channel[0].value, &value, 1, NULL, NULL);
        } else if (music_visible()) snapshot_missing();
    }
}
