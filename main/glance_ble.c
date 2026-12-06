#include "glance_ble.h"
#include "glance_tools_ble.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "host/ble_hs.h"
#include "host/ble_store.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdatomic.h>
#include <string.h>

#define DEVICE "Passport-Glance"
#define PERIOD_MS 250
#define RSSI_PERIOD 8
#define FINDER_PERIOD 2
#define PROC_TIMEOUT 32
#define PAIR_TIMEOUT 180
#define FAST_RECONNECT_MS 30000
#define CALL_TICKS (120000 / PERIOD_MS)
#define BAS_LEVEL 0x2a19
static const char *TAG = "glance_ble";
static const ble_uuid128_t ancs = BLE_UUID128_INIT(0xd0,0x00,0x2d,0x12,0x1e,0x4b,0x0f,0xa4,0x99,0x4e,0xce,0xb5,0x31,0xf4,0x05,0x79);
static const ble_uuid128_t ns = BLE_UUID128_INIT(0xbd,0x1d,0xa2,0x99,0xe6,0x25,0x58,0x8c,0xd9,0x42,0x01,0x63,0x0d,0x12,0xbf,0x9f);
static const ble_uuid128_t cp = BLE_UUID128_INIT(0xd9,0xd9,0xaa,0xfd,0xbd,0x9b,0x21,0x98,0xa8,0x49,0xe1,0x45,0xf3,0xd8,0xd1,0x69);
static const ble_uuid128_t ds = BLE_UUID128_INIT(0xfb,0x7b,0x7c,0xce,0x6a,0xb3,0x44,0xbe,0xb5,0x4b,0xd6,0x24,0xe9,0xc6,0xea,0x22);

enum phase { IDLE, GATT_SVC, GATT_CHRS, ANCS_SVC, ANCS_CHRS, DISC_DESC, SUBSCRIBE, READY };
enum target { WATCH, DATA, SOURCE };
struct remote_char { uint16_t val, end, cccd; };
struct queued { uint32_t uid; uint8_t category, flags; bool added, existing, identified; };
struct cached { char id[GLANCE_APP], name[GLANCE_NAME]; };
static struct {
    uint16_t conn, lo, hi, control, ancs_lo, ancs_hi;
    struct remote_char chr[3];
    enum phase phase;
    enum target target;
    unsigned tick, deadline, failures, bars;
    int rssi_q, last_battery;
    bool secured, have_rssi, refresh, bonded, locating, fast_reconnect, repairing;
    int64_t advertising_since, connected_at, source_ready_at;
    glance_proximity_t proximity;
    ble_addr_t peer;
    struct queued queue[GLANCE_MAX], active;
    uint8_t count, name_slot;
    struct cached names[8];
    char query_app[GLANCE_APP];
    uint8_t request; // 0 idle, 1 notice, 2 app display name, 3 call attributes, 4 decline, 5 App ID only
    bool removed, call_label;
    uint8_t call_flags;
    uint32_t uid, call_serial, call_request, call_expiry, write_serial;
    bool call_needs_data, call_without_label;
    glance_call_t call;
    glance_frame_t frame;
} s = {.conn = BLE_HS_CONN_HANDLE_NONE, .last_battery = -1};
static struct ble_npl_callout timer;
static atomic_int battery = -1;
static atomic_bool repair, locate, screen_visible = true, has_bond;
static atomic_uint decline_token, wake_sample_token;
static uint16_t battery_handle;
static uint8_t own_addr;
void ble_store_config_init(void);
static int gap(struct ble_gap_event *ev, void *arg);
static void discover(enum phase phase);
static void subscribe(enum target target);

static int battery_read(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctx, void *arg)
{
    int value = atomic_load(&battery);
    if (value < 0) return BLE_ATT_ERR_UNLIKELY;
    const uint8_t level = (uint8_t)value;
    return os_mbuf_append(ctx->om, &level, 1) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}

static const struct ble_gatt_svc_def local_services[] = {
    {.type = BLE_GATT_SVC_TYPE_PRIMARY, .uuid = BLE_UUID16_DECLARE(0x180f),
     .characteristics = (const struct ble_gatt_chr_def[]) {
         {.uuid = BLE_UUID16_DECLARE(BAS_LEVEL), .access_cb = battery_read,
          .val_handle = &battery_handle,
          .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC | BLE_GATT_CHR_F_NOTIFY},
         {0}
     }},
    {0}
};

void glance_ble_battery(int percent)
{
    atomic_store(&battery, percent >= 0 && percent <= 100 ? percent : -1);
}

void glance_ble_repair(void) { atomic_store(&repair, true); }
void glance_ble_find_phone(bool enabled) { atomic_store(&locate, enabled); }
void glance_ble_screen_visible(bool visible) { atomic_store(&screen_visible, visible); }
void glance_ble_wake_check(uint32_t token) { atomic_store(&wake_sample_token, token); }
bool glance_ble_has_bond(void) { return atomic_load(&has_bond); }
void glance_ble_decline(uint32_t token) { atomic_store(&decline_token, token); }

static void end_call(void)
{
    if (!s.call.token) return;
    s.call = (glance_call_t){0};
    s.call_needs_data = false;
    glance_call_changed(&s.call);
}

static void report(void)
{
    glance_link(s.conn == BLE_HS_CONN_HANDLE_NONE ? (s.bonded ? GLANCE_CONNECT : GLANCE_PAIR) :
                s.phase == READY && !s.refresh ? GLANCE_READY : GLANCE_AUTHORIZE, s.bars, false);
}

static void advertise(void)
{
    if (s.conn != BLE_HS_CONN_HANDLE_NONE || ble_gap_adv_active()) return;
    const ble_uuid16_t services[] = {BLE_UUID16_INIT(0x180f), BLE_UUID16_INIT(0x1812)};
    struct ble_hs_adv_fields fields = {.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP,
        .sol_uuids128 = &ancs, .sol_num_uuids128 = 1,
        .uuids16 = services, .num_uuids16 = 2, .uuids16_is_complete = 1,
        .appearance = GLANCE_HID_APPEARANCE, .appearance_is_present = 1};
    // The legacy payload is full (31 bytes); solicit AMS in the scan response.
    struct ble_hs_adv_fields scan = {.name = (const uint8_t *)"Passport-G", .name_len = sizeof("Passport-G") - 1,
        .sol_uuids128 = &glance_ams_uuid, .sol_num_uuids128 = 1};
    const bool fast = s.bonded && s.fast_reconnect;
    const bool slow = s.bonded && !fast;
    struct ble_gap_adv_params param = {.conn_mode = BLE_GAP_CONN_MODE_UND,
                                      .disc_mode = BLE_GAP_DISC_MODE_GEN,
                                      .itvl_min = slow ? 800 : 160,
                                      .itvl_max = slow ? 1120 : 240};
    int rc = ble_gap_adv_set_fields(&fields);
    if (!rc) rc = ble_gap_adv_rsp_set_fields(&scan);
    if (!rc) rc = ble_gap_adv_start(own_addr, NULL, fast ? FAST_RECONNECT_MS : BLE_HS_FOREVER, &param, gap, NULL);
    if (rc) ESP_LOGW(TAG, "Advertising: %d", rc);
    else {
        s.fast_reconnect = false;
        s.advertising_since = esp_timer_get_time();
        ESP_LOGI(TAG, "Advertising: %s", fast ? "fast reconnect" : slow ? "background reconnect" : "pairing");
    }
}

static void clear_ancs(void)
{
    end_call();
    atomic_store(&decline_token, 0);
    s.count = s.request = s.name_slot = 0;
    s.query_app[0] = '\0';
    memset(s.names, 0, sizeof(s.names));
    memset(s.queue, 0, sizeof(s.queue));
    memset(&s.frame, 0, sizeof(s.frame));
    glance_link(GLANCE_AUTHORIZE, s.bars, true);
}

static void stalled(void)
{
    s.phase = IDLE;
    s.deadline = s.tick + 12;
    report();
}

static bool current(uint16_t conn) { return s.conn == conn && s.secured; }

static void phase(enum phase p)
{
    s.phase = p;
    s.deadline = s.tick + PROC_TIMEOUT;
}

static void subscription_done(enum target target, bool ok)
{
    if (target == WATCH) discover(ANCS_SVC);
    else if (!ok) stalled();
    else if (target == DATA) subscribe(SOURCE);
    else {
        s.source_ready_at = esp_timer_get_time();
        s.phase = READY;
        s.failures = 0;
        ESP_LOGI(TAG, "Notifications ready +%ld ms after BLE connection",
                 (long)((s.source_ready_at - s.connected_at) / 1000));
        report();
    }
}

static int written(uint16_t conn, const struct ble_gatt_error *err, struct ble_gatt_attr *attr, void *arg)
{
    if (current(conn) && s.phase == SUBSCRIBE) subscription_done(s.target, err->status == 0);
    return 0;
}

static int descriptor(uint16_t conn, const struct ble_gatt_error *err, uint16_t chr,
                      const struct ble_gatt_dsc *dsc, void *arg)
{
    if (!current(conn) || s.phase != DISC_DESC) return 0;
    struct remote_char *c = &s.chr[s.target];
    if (err->status == 0) {
        if (ble_uuid_u16(&dsc->uuid.u) == BLE_GATT_DSC_CLT_CFG_UUID16) c->cccd = dsc->handle;
    } else if (err->status == BLE_HS_EDONE && c->cccd) {
        uint8_t data[] = {s.target == WATCH ? 2 : 1, 0};
        phase(SUBSCRIBE);
        if (ble_gattc_write_flat(conn, c->cccd, data, sizeof(data), written, NULL)) subscription_done(s.target, false);
    } else subscription_done(s.target, false);
    return 0;
}

static void subscribe(enum target target)
{
    const struct remote_char *c = &s.chr[target];
    s.target = target;
    phase(DISC_DESC);
    if (!c->val || c->end <= c->val || ble_gattc_disc_all_dscs(s.conn, c->val, c->end, descriptor, NULL)) {
        subscription_done(target, false);
    }
}

static int characteristic(uint16_t conn, const struct ble_gatt_error *err, const struct ble_gatt_chr *c, void *arg)
{
    if (!current(conn) || (s.phase != GATT_CHRS && s.phase != ANCS_CHRS)) return 0;
    bool gatt = s.phase == GATT_CHRS;
    if (err->status == 0) {
        for (int i = gatt ? WATCH : DATA; i <= (gatt ? WATCH : SOURCE); ++i) {
            struct remote_char *ref = &s.chr[i];
            if (ref->val && c->def_handle > ref->val && c->def_handle <= ref->end) ref->end = c->def_handle - 1;
        }
        int item = -1;
        if (gatt && ble_uuid_u16(&c->uuid.u) == 0x2a05) item = WATCH;
        else if (!gatt && !ble_uuid_cmp(&c->uuid.u, &ds.u)) item = DATA;
        else if (!gatt && !ble_uuid_cmp(&c->uuid.u, &ns.u)) item = SOURCE;
        else if (!gatt && !ble_uuid_cmp(&c->uuid.u, &cp.u)) s.control = c->val_handle;
        if (item >= 0) s.chr[item] = (struct remote_char){.val = c->val_handle, .end = s.hi};
    } else if (err->status == BLE_HS_EDONE && gatt) subscribe(WATCH);
    else if (err->status == BLE_HS_EDONE && s.control && s.chr[DATA].val && s.chr[SOURCE].val) subscribe(DATA);
    else if (gatt) discover(ANCS_SVC);
    else stalled();
    return 0;
}

static int service(uint16_t conn, const struct ble_gatt_error *err, const struct ble_gatt_svc *svc, void *arg)
{
    if (!current(conn) || (s.phase != GATT_SVC && s.phase != ANCS_SVC)) return 0;
    bool gatt = s.phase == GATT_SVC;
    if (err->status == 0) { s.lo = svc->start_handle; s.hi = svc->end_handle; }
    else if (err->status == BLE_HS_EDONE && s.lo) {
        if (!gatt) { s.ancs_lo = s.lo; s.ancs_hi = s.hi; }
        phase(gatt ? GATT_CHRS : ANCS_CHRS);
        if (ble_gattc_disc_all_chrs(conn, s.lo, s.hi, characteristic, NULL)) stalled();
    } else if (gatt) discover(ANCS_SVC);
    else stalled();
    return 0;
}

static void discover(enum phase p)
{
    s.lo = s.hi = 0;
    if (p == ANCS_SVC) {
        s.ancs_lo = s.ancs_hi = s.control = 0;
        s.chr[DATA] = s.chr[SOURCE] = (struct remote_char){0};
    }
    phase(p);
    if (ble_gattc_disc_svc_by_uuid(s.conn, p == GATT_SVC ? BLE_UUID16_DECLARE(0x1801) : &ancs.u, service, NULL)) stalled();
}

static struct queued pending_remove(uint32_t uid)
{
    for (unsigned i = 0; i < s.count; ++i) {
        if (s.queue[i].uid == uid) {
            const struct queued previous = s.queue[i];
            --s.count;
            memmove(s.queue + i, s.queue + i + 1, (s.count - i) * sizeof(s.queue[0]));
            return previous;
        }
    }
    return (struct queued){0};
}

static void from_source(const uint8_t data[8])
{
    uint32_t uid = data[4] | ((uint32_t)data[5] << 8) | ((uint32_t)data[6] << 16) | ((uint32_t)data[7] << 24);
    if (data[0] > 2) return;
    const bool added = data[0] == 0;
    const bool existing = added && glance_ancs_is_history(data[1], s.phase == READY,
                                                         esp_timer_get_time() - s.source_ready_at);
    struct queued previous = pending_remove(uid);
    if ((s.request == 1 || s.request == 5) && !s.removed && s.active.uid == uid) {
        previous = s.active;
        s.removed = true; // Consume the stale response without presenting it.
    }
    if (s.call.token && s.call.uid == uid && (data[0] == 2 || data[2] != GLANCE_INCOMING_CALL)) end_call();
    if (data[0] != 2 && data[2] == GLANCE_INCOMING_CALL) {
        if (added && !existing && (!s.call.token || s.call.uid != uid)) {
            if (!++s.call_serial) ++s.call_serial;
            s.call = (glance_call_t){.token = s.call_serial, .uid = uid};
            glance_tools_enable(TOOLS_OFF);
            s.call_expiry = s.tick + CALL_TICKS;
            s.call_flags = 0;
        }
        if (s.call.token && s.call.uid == uid) {
            bool changed_action = (data[1] ^ s.call_flags) & GLANCE_ANCS_NEGATIVE;
            s.call_flags = data[1];
            s.call.audible = !(data[1] & GLANCE_ANCS_SILENT);
            if (s.call.action == CALL_CHECKING || (changed_action && s.call.action < CALL_SENDING))
                s.call.action = (s.call_flags & GLANCE_ANCS_NEGATIVE) ? CALL_CHECKING : CALL_NO_ACTION;
            s.call_needs_data = true;
            s.call_without_label = false;
            glance_call_changed(&s.call);
        }
        return; // A live call is an overlay, not an inbox item.
    }
    if (data[0] == 2 || !glance_needs_attributes(data[2])) {
        glance_gone(uid);
    } else {
        if (s.count == GLANCE_MAX) {
            --s.count;
            memmove(s.queue, s.queue + 1, s.count * sizeof(s.queue[0]));
        }
        s.queue[s.count++] = (struct queued){.uid = uid, .category = data[2], .flags = data[1],
            .added = added || previous.added, .existing = added ? existing : previous.existing};
    }
}

static void remember_name(const char *app, const char *name)
{
    struct cached *entry = &s.names[s.name_slot++ % (sizeof(s.names)/sizeof(s.names[0]))];
    strcpy(entry->id, app);
    strcpy(entry->name, name);
    if (*name) glance_app_name(app, name);
}

static void failed_request(void);

static void from_data(struct os_mbuf *mbuf, uint16_t len)
{
    if (!s.request || s.request == 4) return;
    if (len > sizeof(s.frame.bytes) - s.frame.len ||
        os_mbuf_copydata(mbuf, 0, len, s.frame.bytes + s.frame.len)) { failed_request(); return; }
    s.frame.len += len;
    if (s.request == 3) {
        glance_notice_t notice = {0};
        char label[GLANCE_CALL_LABEL] = {0};
        int rc = s.call_label ? glance_decode_call(&s.frame, s.uid, &notice, label) :
            glance_decode_notice(&s.frame, s.uid, &notice);
        if (rc == 1 && s.call.token == s.call_request) {
            memcpy(s.call.caller, notice.title, sizeof(s.call.caller));
            if (s.call.action < CALL_SENDING) {
                const bool has_action = (s.call_flags & GLANCE_ANCS_NEGATIVE) != 0;
                s.call.action = !has_action ? CALL_NO_ACTION :
                    !s.call_label && !s.call_without_label ? CALL_CHECKING :
                    s.call_label && glance_decline_label(label) ? CALL_CAN_DECLINE : CALL_UNCONFIRMED;
            }
            glance_call_changed(&s.call);
        }
        if (rc < 0) failed_request();
        else if (rc > 0) s.request = 0;
    } else if (s.request == 5) {
        char app[GLANCE_APP];
        const int rc = glance_decode_app(&s.frame, s.uid, app);
        if (rc < 0) failed_request();
        else if (rc > 0) {
            if (!s.removed) {
                if (glance_blocks_app(s.active.category, app)) glance_gone(s.uid);
                else {
                    // Resume the same notification first; call requests still take precedence.
                    if (s.count == GLANCE_MAX) --s.count;
                    memmove(s.queue + 1, s.queue, s.count++ * sizeof(s.queue[0]));
                    s.active.identified = true;
                    s.queue[0] = s.active;
                }
            }
            s.request = 0;
        }
    } else if (s.request == 1) {
        glance_notice_t notice = {.uid = s.uid, .category = s.active.category};
        int rc = glance_decode_notice(&s.frame, s.uid, &notice);
        if (rc == 1 && !s.removed) {
            bool cached = !notice.app[0];
            for (unsigned i = 0; !cached && i < sizeof(s.names)/sizeof(s.names[0]); ++i) {
                if (!strcmp(s.names[i].id, notice.app)) {
                    strcpy(notice.name, s.names[i].name);
                    cached = true;
                }
            }
            if (glance_notice_received(&notice, s.active.added, s.active.flags, s.active.existing) && !cached)
                strcpy(s.query_app, notice.app);
        }
        if (rc < 0) failed_request();
        else if (rc > 0) s.request = 0;
    } else {
        char name[GLANCE_NAME] = {0};
        int rc = glance_decode_name(&s.frame, s.query_app, name);
        if (rc != 0) {
            remember_name(s.query_app, rc == 1 ? name : "");
            s.query_app[0] = '\0';
            s.request = 0;
        }
    }
}

static void failed_request(void)
{
    if ((s.request == 1 || s.request == 5) && !s.removed && s.active.added) {
        glance_notice_t notice = {.uid = s.uid, .category = s.active.category};
        glance_notice_received(&notice, true, s.active.flags, s.active.existing);
    }
    if (s.request == 2) {
        remember_name(s.query_app, "");
        s.query_app[0] = '\0';
    }
    if (s.request == 3 && s.call_label && s.call.token && s.call.token == s.call_request) {
        // Some providers omit/reject the action-label attribute; still try the caller text.
        s.call_needs_data = true;
        s.call_without_label = true;
        if (s.call.action < CALL_SENDING) {
            s.call.action = (s.call_flags & GLANCE_ANCS_NEGATIVE) ? CALL_UNCONFIRMED : CALL_NO_ACTION;
            glance_call_changed(&s.call);
        }
    }
    if (s.request == 4 && s.call.token && s.call.token == s.call_request) {
        s.call.action = CALL_FAILED;
        glance_call_changed(&s.call);
    }
    s.request = 0;
}

static int cp_done(uint16_t conn, const struct ble_gatt_error *err, struct ble_gatt_attr *attr, void *arg)
{
    if (!current(conn) || !s.request || (uint32_t)(uintptr_t)arg != s.write_serial) return 0;
    if (s.request == 4) {
        if (err->status) failed_request();
        else {
            s.request = 0;
            if (s.call.token && s.call.token == s.call_request) {
                s.call.action = CALL_SENT;
                glance_call_changed(&s.call);
            }
        }
    } else if (err->status) failed_request();
    return 0;
}

static void next_request(void)
{
    uint8_t cmd[GLANCE_APP + 2];
    size_t n;
    const uint32_t token = atomic_exchange(&decline_token, 0);
    if (glance_call_can_decline(&s.call, token) && (s.call_flags & GLANCE_ANCS_NEGATIVE)) {
        const uint32_t uid = s.call.uid;
        const uint8_t req[] = {2, uid, uid >> 8, uid >> 16, uid >> 24, 1};
        memcpy(cmd, req, sizeof(req));
        n = sizeof(req);
        s.call_request = token;
        s.call.action = CALL_SENDING;
        s.request = 4;
        glance_call_changed(&s.call);
    } else if (s.call.token && s.call_needs_data) {
        const uint32_t uid = s.uid = s.call.uid;
        s.call_request = s.call.token;
        s.call_needs_data = false;
        s.call_label = !s.call_without_label && (s.call_flags & GLANCE_ANCS_NEGATIVE);
        const uint8_t req[] = {0, uid, uid >> 8, uid >> 16, uid >> 24, 0,
                               1, GLANCE_TITLE - 1, 0, 3, GLANCE_BODY - 1, 0, 7};
        n = sizeof(req) - !s.call_label;
        memcpy(cmd, req, n);
        s.request = 3;
    } else if (s.query_app[0]) {
        size_t len = strlen(s.query_app) + 1;
        cmd[0] = 1;
        memcpy(cmd + 1, s.query_app, len);
        cmd[1 + len] = 0;
        n = len + 2;
        s.request = 2;
    } else if (s.count) {
        s.active = s.queue[0];
        uint32_t uid = s.uid = s.active.uid;
        pending_remove(uid);
        s.removed = false;
        if (!glance_needs_attributes(s.active.category)) { glance_gone(uid); return; }
        const bool id_only = !s.active.identified && glance_has_app_rules();
        const uint8_t req[] = {0, uid, uid >> 8, uid >> 16, uid >> 24, 0,
                               1, GLANCE_TITLE - 1, 0, 3, GLANCE_BODY - 1, 0};
        n = id_only ? 6 : sizeof(req);
        memcpy(cmd, req, n);
        s.request = id_only ? 5 : 1;
    } else return;
    s.frame.len = 0;
    s.deadline = s.tick + PROC_TIMEOUT;
    int rc;
    void *seq = (void *)(uintptr_t)++s.write_serial;
    if (n <= (size_t)(ble_att_mtu(s.conn) - 3)) {
        rc = ble_gattc_write_flat(s.conn, s.control, cmd, n, cp_done, seq);
    } else {
        struct os_mbuf *om = ble_hs_mbuf_from_flat(cmd, n);
        rc = om ? ble_gattc_write_long(s.conn, s.control, 0, om, cp_done, seq) : BLE_HS_ENOMEM;
    }
    if (rc) failed_request();
}

static void refresh_bond(void)
{
    int count = 0;
    s.bonded = ble_store_util_bonded_peers(&s.peer, &count, 1) == 0 && count > 0;
    atomic_store(&has_bond, s.bonded);
}

static void disconnect(void)
{
    if (s.conn != BLE_HS_CONN_HANDLE_NONE) ble_gap_terminate(s.conn, BLE_ERR_REM_USER_CONN_TERM);
}

static void poll(struct ble_npl_event *ev)
{
    ++s.tick;
    if (atomic_exchange(&repair, false)) {
        s.repairing = s.conn != BLE_HS_CONN_HANDLE_NONE;
        glance_phone_link(false, true);
        if (s.bonded && ble_store_util_delete_peer(&s.peer)) ESP_LOGW(TAG, "Could not clear Passport bond");
        refresh_bond();
        disconnect();
    }
    const bool locating = atomic_load(&locate);
    if (locating != s.locating) {
        s.locating = locating;
        s.proximity = (glance_proximity_t){0};
        glance_signal((glance_distance_t){0});
    }
    const bool visible = atomic_load(&screen_visible);
    const uint32_t token = visible ? atomic_load(&wake_sample_token) : 0;
    const bool sample_guard = token && s.secured && s.bonded && !s.repairing;
    if (token && !sample_guard) glance_phone_sample(token, GLANCE_RSSI_UNKNOWN, esp_timer_get_time());
    if (s.conn == BLE_HS_CONN_HANDLE_NONE) {
        if (s.tick % RSSI_PERIOD == 0) { advertise(); report(); }
    } else if (!s.secured && s.tick == s.deadline) {
        disconnect();
    } else if (s.secured) {
        const bool sample_status = (s.locating || visible) &&
            s.tick % (s.locating ? FINDER_PERIOD : RSSI_PERIOD) == 0;
        if (sample_status || sample_guard) {
            int8_t rssi;
            const bool valid = !ble_gap_conn_rssi(s.conn, &rssi) && rssi < 0 && rssi >= -127;
            if (sample_guard) glance_phone_sample(token, valid ? rssi : GLANCE_RSSI_UNKNOWN, esp_timer_get_time());
            if (sample_status) {
                if (valid) {
                    s.rssi_q = s.have_rssi ? (s.rssi_q * 3 + rssi * 4) / 4 : rssi * 4;
                    s.have_rssi = true;
                    s.bars = glance_bars(s.rssi_q / 4);
                } else { s.bars = 0; s.have_rssi = false; }
                if (s.locating) glance_signal(glance_proximity_sample(&s.proximity, valid ? rssi : GLANCE_RSSI_UNKNOWN));
                report();
            }
        }
        if (s.tick % RSSI_PERIOD == 0) {
            const int level = atomic_load(&battery);
            if (level != s.last_battery) {
                s.last_battery = level;
                if (level >= 0) ble_gatts_chr_updated(battery_handle);
            }
        }
        if (s.refresh && (s.phase == READY || s.phase == IDLE)) {
            s.refresh = false;
            clear_ancs();
            discover(ANCS_SVC);
        } else if (s.phase == READY) {
            if (s.call.token && s.tick == s.call_expiry) end_call();
            if (s.request && s.tick == s.deadline) failed_request();
            else if (!s.request) next_request();
        } else if (s.phase == IDLE && s.tick == s.deadline) {
            if (s.failures < 5) { ++s.failures; discover(ANCS_SVC); }
            else { s.failures = 0; s.deadline = s.tick + 120; }
        } else if (s.phase != IDLE && s.tick == s.deadline) disconnect();
    }
    glance_tools_poll(s.conn, s.secured, (s.phase == READY && !s.request && !s.refresh) || s.phase == IDLE, s.tick);
    ble_npl_callout_reset(&timer, ble_npl_time_ms_to_ticks32(PERIOD_MS));
}

static int gap(struct ble_gap_event *ev, void *arg)
{
    struct ble_gap_conn_desc desc;
    glance_tools_gap(ev);
    switch (ev->type) {
    case BLE_GAP_EVENT_ADV_COMPLETE:
        // Start the low-rate profile when the bounded fast window expires.
        if (ev->adv_complete.reason == BLE_HS_ETIMEOUT) advertise();
        break;
    case BLE_GAP_EVENT_CONNECT:
        if (ev->connect.status) break;
        s.conn = ev->connect.conn_handle;
        s.connected_at = esp_timer_get_time();
        ESP_LOGI(TAG, "BLE connected +%ld ms into advertising phase",
                 (long)((s.connected_at - s.advertising_since) / 1000));
        glance_tools_reset(s.conn);
        s.deadline = s.tick + PAIR_TIMEOUT;
        report();
        int rc = ble_gap_security_initiate(s.conn);
        if (rc && rc != BLE_HS_EALREADY) disconnect();
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        glance_phone_link(false, s.repairing);
        s.repairing = false;
        s.fast_reconnect = s.secured;
        clear_ancs();
        s.conn = BLE_HS_CONN_HANDLE_NONE;
        glance_tools_reset(s.conn);
        s.bars = s.failures = 0;
        s.last_battery = -1;
        s.proximity = (glance_proximity_t){0};
        glance_signal((glance_distance_t){0});
        s.secured = s.have_rssi = s.refresh = false;
        s.phase = IDLE;
        memset(s.chr, 0, sizeof(s.chr));
        refresh_bond();
        report();
        advertise();
        break;
    case BLE_GAP_EVENT_ENC_CHANGE:
        if (s.repairing) break;
        if (ev->enc_change.status || ble_gap_conn_find(s.conn, &desc) || !desc.sec_state.encrypted ||
            (s.bonded && ble_addr_cmp(&s.peer, &desc.peer_id_addr))) { disconnect(); break; }
        if (!s.secured) {
            s.secured = true;
            glance_phone_link(true, false);
            ESP_LOGI(TAG, "BLE encrypted +%ld ms after connection",
                     (long)((esp_timer_get_time() - s.connected_at) / 1000));
            refresh_bond();
            // 45–60 ms, two optional skipped events; iPhone may choose other parameters.
            const struct ble_gap_upd_params savings = {
                .itvl_min = 36, .itvl_max = 48, .latency = 2, .supervision_timeout = 400,
            };
            int update = ble_gap_update_params(s.conn, &savings);
            if (update) ESP_LOGD(TAG, "Connection parameter request: %d", update);
            ble_gattc_exchange_mtu(s.conn, NULL, NULL);
            discover(GATT_SVC);
        }
        break;
    case BLE_GAP_EVENT_REPEAT_PAIRING:
        return BLE_GAP_REPEAT_PAIRING_IGNORE;
    case BLE_GAP_EVENT_NOTIFY_RX: {
        if (!current(ev->notify_rx.conn_handle)) break;
        const uint16_t attr = ev->notify_rx.attr_handle;
        struct os_mbuf *om = ev->notify_rx.om;
        uint16_t len = OS_MBUF_PKTLEN(om);
        if (attr == s.chr[WATCH].val && len == 4) {
            uint8_t range[4];
            if (!os_mbuf_copydata(om, 0, 4, range)) {
                unsigned lo = range[0] | (range[1] << 8), hi = range[2] | (range[3] << 8);
                glance_tools_service_change(lo, hi);
                if (!s.ancs_lo || (lo <= s.ancs_hi && hi >= s.ancs_lo)) s.refresh = true;
            }
        } else if (!s.refresh && attr == s.chr[SOURCE].val && len == 8 &&
                   (s.phase == READY || (s.phase == SUBSCRIBE && s.target == SOURCE))) {
            uint8_t src[8];
            if (!os_mbuf_copydata(om, 0, 8, src)) from_source(src);
        } else if (!s.refresh && attr == s.chr[DATA].val) from_data(om, len);
        break;
    }
    default: break;
    }
    return 0;
}

static void synchronized(void)
{
    if (ble_hs_util_ensure_addr(0) || ble_hs_id_infer_auto(0, &own_addr)) {
        glance_link(GLANCE_BT_ERROR, 0, true);
        return;
    }
    refresh_bond();
    s.fast_reconnect = s.bonded;
    report();
    advertise();
    ble_npl_callout_reset(&timer, ble_npl_time_ms_to_ticks32(PERIOD_MS));
}

static void host_reset(int reason)
{
    ble_npl_callout_stop(&timer);
    glance_phone_link(false, s.repairing);
    s.repairing = false;
    s.conn = BLE_HS_CONN_HANDLE_NONE;
    glance_tools_reset(s.conn);
    s.bars = s.failures = 0;
    s.proximity = (glance_proximity_t){0};
    glance_signal((glance_distance_t){0});
    s.secured = s.have_rssi = s.refresh = false;
    s.phase = IDLE;
    memset(s.chr, 0, sizeof(s.chr));
    clear_ancs();
    glance_link(GLANCE_BT_ERROR, 0, true);
}

static void host(void *arg)
{
    nimble_port_run();
    vTaskDelete(NULL);
}

esp_err_t glance_ble_start(void)
{
    esp_err_t err = nimble_port_init();
    if (err != ESP_OK) return err;
    ble_svc_gap_init();
    ble_svc_gatt_init();
    if (ble_svc_gap_device_name_set(DEVICE) || ble_svc_gap_device_appearance_set(GLANCE_HID_APPEARANCE) ||
        ble_gatts_count_cfg(local_services) || ble_gatts_add_svcs(local_services) || glance_tools_register()) {
        nimble_port_deinit();
        return ESP_FAIL;
    }
    ble_hs_cfg.sync_cb = synchronized;
    ble_hs_cfg.reset_cb = host_reset;
    ble_hs_cfg.sm_io_cap = BLE_HS_IO_NO_INPUT_OUTPUT;
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_store_config_init();
    ble_npl_callout_init(&timer, nimble_port_get_dflt_eventq(), poll, NULL);
    if (xTaskCreate(host, "glance_ble", NIMBLE_HS_STACK_SIZE, NULL, 5, NULL) != pdPASS) {
        nimble_port_deinit();
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
