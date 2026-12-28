/* 通过 NimBLE 处理媒体遥控和 Apple Media Service（AMS）曲目信息。 */
#include "ble_music.h"
#include "cJSON.h"

#include <math.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

#define HID_SERVICE_UUID 0x1812
#define HID_INFORMATION_UUID 0x2a4a
#define HID_REPORT_MAP_UUID 0x2a4b
#define HID_CONTROL_POINT_UUID 0x2a4c
#define HID_REPORT_UUID 0x2a4d
#define HID_REPORT_REFERENCE_UUID 0x2908
#define GATT_SERVICE_UUID 0x1801
#define SERVICE_CHANGED_UUID 0x2a05
#define AMS_TRUNCATED 0x01
#define AMS_TEXT_CAPACITY sizeof(((desk_hud_music_state_t *)0)->title)

static const char *TAG = "desk_hud_ble";
static const char device_name[] = "fatjiao DeskHUD";

static const ble_uuid128_t ams_service_uuid = BLE_UUID128_INIT(
    0xdc, 0xf8, 0x55, 0xad, 0x02, 0xc5, 0xf4, 0x8e, 0x3a, 0x43, 0x36, 0x0f, 0x2b, 0x50, 0xd3, 0x89);
static const ble_uuid128_t ams_remote_uuid = BLE_UUID128_INIT(
    0xc2, 0x51, 0xca, 0xf7, 0x56, 0x0e, 0xdf, 0xb8, 0x8a, 0x4a, 0xb1, 0x57, 0xd8, 0x81, 0x3c, 0x9b);
static const ble_uuid128_t ams_update_uuid = BLE_UUID128_INIT(
    0x02, 0xc1, 0x96, 0xba, 0x92, 0xbb, 0x0c, 0x9a, 0x1f, 0x41, 0x8d, 0x80, 0xce, 0xab, 0x7c, 0x2f);
static const ble_uuid128_t ams_attribute_uuid = BLE_UUID128_INIT(
    0xd7, 0xd5, 0xbb, 0x70, 0xa8, 0xa3, 0xab, 0xa6, 0xd8, 0x46, 0xab, 0x23, 0x8c, 0xf3, 0xb2, 0xc6);

enum ams_field {
    AMS_PLAYBACK, AMS_TITLE, AMS_ARTIST, AMS_DURATION, AMS_FIELD_COUNT
};

static const uint8_t ams_fields[AMS_FIELD_COUNT][2] = {
    [AMS_PLAYBACK] = {0, 1}, /* Player, PlaybackInfo */
    [AMS_TITLE] = {2, 2},    /* Track, Title */
    [AMS_ARTIST] = {2, 0},   /* Track, Artist */
    [AMS_DURATION] = {2, 3}, /* Track, Duration */
};

static const uint8_t ams_commands[] = {
    [DESK_HUD_MUSIC_PREVIOUS] = 4,
    [DESK_HUD_MUSIC_PLAY_PAUSE] = 2,
    [DESK_HUD_MUSIC_NEXT] = 3,
    [DESK_HUD_MUSIC_VOLUME_DOWN] = 6,
    [DESK_HUD_MUSIC_VOLUME_UP] = 5,
};

static const uint8_t hid_masks[] = {
    [DESK_HUD_MUSIC_PREVIOUS] = 1 << 0,
    [DESK_HUD_MUSIC_PLAY_PAUSE] = 1 << 1,
    [DESK_HUD_MUSIC_NEXT] = 1 << 2,
    [DESK_HUD_MUSIC_VOLUME_DOWN] = 1 << 3,
    [DESK_HUD_MUSIC_VOLUME_UP] = 1 << 4,
};

static const uint8_t report_map[] = {
    0x05, 0x0c, /* Usage Page (Consumer) */
    0x09, 0x01, /* Usage (Consumer Control) */
    0xa1, 0x01, /* Collection (Application) */
    0x85, 0x01, /* Report ID 1 */
    0x09, 0xb6, /* Scan Previous Track */
    0x09, 0xcd, /* Play/Pause */
    0x09, 0xb5, /* Scan Next Track */
    0x09, 0xea, /* Volume Decrement */
    0x09, 0xe9, /* Volume Increment */
    0x15, 0x00, 0x25, 0x01, /* Logical range 0..1 */
    0x75, 0x01, 0x95, 0x05, 0x81, 0x02, /* Five one-bit controls */
    0x75, 0x03, 0x95, 0x01, 0x81, 0x03, /* Three padding bits */
    0xc0,
};

/* All link and client state is owned by the NimBLE host task. */
static uint16_t music_conn = BLE_HS_CONN_HANDLE_NONE;
#define MAX_PEERS 2
typedef struct {
    uint16_t handle;
    bool active, encrypted, is_pc_data, security_requested, subscribed, track_notify;
} peer_t;

static peer_t peers[MAX_PEERS];
static atomic_uint peer_count;
static atomic_uint pc_conn = BLE_HS_CONN_HANDLE_NONE;
static struct ble_npl_callout security_timer;
static QueueHandle_t pc_data_queue;
static QueueHandle_t pc_lyrics_queue;
static EXT_RAM_BSS_ATTR struct {
    desk_hud_lyrics_t lyrics;
    char title[AMS_TEXT_CAPACITY];
    char artist[sizeof(((desk_hud_music_state_t *)0)->artist)];
} pc_lyrics_sample;
static EXT_RAM_BSS_ATTR struct {
    int64_t last_rx_us;
    desk_hud_ble_pc_data_t data;
} pc_sample;
static EXT_RAM_BSS_ATTR struct {
    char bytes[8192];
    size_t length;
    unsigned next;
    uint8_t seq;
    uint8_t msg_type;
    bool active;
} rx;

#define HUD_UUID(id) BLE_UUID128_INIT(0x75, 0x68, 0x6b, 0x73, 0x65, 0x64, 0x4f, 0x9c, \
                                      0xb0, 0x42, 0x05, 0x73, id, 0x00, 0xa1, 0xe7)
static const ble_uuid128_t data_service_uuid = HUD_UUID(1);
static const ble_uuid128_t data_rx_uuid = HUD_UUID(2);
static const ble_uuid128_t track_uuid = HUD_UUID(3);
static uint16_t track_handle;
static atomic_bool track_subscribed;
static struct ble_npl_event track_event;
static EXT_RAM_BSS_ATTR char track_json[320];
static portMUX_TYPE state_lock = portMUX_INITIALIZER_UNLOCKED;
static void reset_link(void);
static void advertise(void);

static peer_t *find_peer(uint16_t handle)
{
    for (unsigned i = 0; i < MAX_PEERS; ++i)
        if (peers[i].active && peers[i].handle == handle) return &peers[i];
    return NULL;
}

bool ble_music_any_connected(void) { return atomic_load(&peer_count) != 0; }
bool ble_music_pc_connected(void) { return atomic_load(&pc_conn) != BLE_HS_CONN_HANDLE_NONE; }

bool ble_music_read_pc_data(desk_hud_ble_pc_data_t *out, int64_t *last_rx_us)
{
    static EXT_RAM_BSS_ATTR typeof(pc_sample) sample;
    if (!out || !last_rx_us || !pc_data_queue || !xQueueReceive(pc_data_queue, &sample, 0)) return false;
    *out = sample.data;
    *last_rx_us = sample.last_rx_us;
    return true;
}

/* 主机任务串行处理分片，结束帧与接收时间一起入队。 */
bool ble_music_read_pc_lyrics(desk_hud_lyrics_t *out, char *title, size_t title_cap,
                              char *artist, size_t artist_cap)
{
    static EXT_RAM_BSS_ATTR typeof(pc_lyrics_sample) sample;
    if (!pc_lyrics_queue || !xQueueReceive(pc_lyrics_queue, &sample, 0)) return false;
    *out = sample.lyrics;
    strlcpy(title, sample.title, title_cap);
    strlcpy(artist, sample.artist, artist_cap);
    return true;
}

static void copy_track(char *out)
{
    portENTER_CRITICAL(&state_lock);
    strcpy(out, track_json);
    portEXIT_CRITICAL(&state_lock);
}

static void notify_track(struct ble_npl_event *event)
{
    if (!track_subscribed || !ble_music_pc_connected()) return;
    char json[sizeof(track_json)];
    copy_track(json);
    struct os_mbuf *om = ble_hs_mbuf_from_flat(json, strlen(json));
    if (om) ble_gatts_notify_custom(pc_conn, track_handle, om);
}

void ble_music_set_track_info(const char *title, const char *artist, bool connected)
{
    char json[sizeof(track_json)] = "{\"connected\":false}";
    if (connected && title && *title) {
        cJSON *root = cJSON_CreateObject();
        if (!root || !cJSON_AddBoolToObject(root, "connected", true) ||
            !cJSON_AddStringToObject(root, "title", title) ||
            !cJSON_AddStringToObject(root, "artist", artist ? artist : "") ||
            !cJSON_PrintPreallocated(root, json, sizeof(json), false))
            strcpy(json, "{\"connected\":false}");
        cJSON_Delete(root);
    }
    portENTER_CRITICAL(&state_lock);
    bool changed = strcmp(track_json, json) != 0;
    if (changed) strcpy(track_json, json);
    portEXIT_CRITICAL(&state_lock);
    if (changed && track_subscribed && ble_music_pc_connected())
        ble_npl_eventq_put(nimble_port_get_dflt_eventq(), &track_event);
}

static int data_write(uint16_t handle, uint16_t attr, struct ble_gatt_access_ctxt *ctx, void *arg)
{
    if (ctx->op == BLE_GATT_ACCESS_OP_READ_CHR && attr == track_handle) {
        char json[sizeof(track_json)];
        copy_track(json);
        return os_mbuf_append(ctx->om, json, strlen(json)) ? BLE_ATT_ERR_INSUFFICIENT_RES : 0;
    }
    peer_t *peer = find_peer(handle);
    if (!peer || (ble_music_pc_connected() && pc_conn != handle)) return BLE_ATT_ERR_UNLIKELY;
    peer->is_pc_data = true;
    pc_conn = handle;
    track_subscribed = peer->track_notify;
    if (music_conn == handle) {
        reset_link();
        advertise();
        ble_npl_callout_reset(&security_timer, ble_npl_time_ms_to_ticks32(1500));
    }
    uint8_t h[4];
    int n = OS_MBUF_PKTLEN(ctx->om) - (int)sizeof(h);
    if (n <= 0 || os_mbuf_copydata(ctx->om, 0, sizeof(h), h)) goto invalid;
    if (h[1] & 1) {
        if (h[0] != 1 && h[0] != 2) goto invalid;
        rx.msg_type = h[0];
        rx.active = true;
        rx.seq = h[2];
        rx.next = rx.length = 0;
    }
    if (!rx.active || h[0] != rx.msg_type || h[1] > 3 || rx.seq != h[2] || rx.next != h[3] ||
        rx.length + n >= sizeof(rx.bytes) || os_mbuf_copydata(ctx->om, 4, n, rx.bytes + rx.length) ||
        memchr(rx.bytes + rx.length, 0, n)) goto invalid;
    rx.length += n;
    ++rx.next;
    if (h[1] & 2) {
        rx.active = false;
        rx.bytes[rx.length] = 0;
        if (rx.msg_type == 1) {
            if (!desk_hud_bridge_parse_pc_ble(rx.bytes, &pc_sample.data)) goto invalid;
            pc_sample.last_rx_us = esp_timer_get_time();
            xQueueOverwrite(pc_data_queue, &pc_sample);
        } else {
            if (!desk_hud_bridge_parse_lyrics(rx.bytes, &pc_lyrics_sample.lyrics)) goto invalid;
            cJSON *root = cJSON_Parse(rx.bytes);
            if (!root) goto invalid;
            const char *title = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "title"));
            const char *artist = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "artist"));
            strlcpy(pc_lyrics_sample.title, title ? title : "", sizeof(pc_lyrics_sample.title));
            strlcpy(pc_lyrics_sample.artist, artist ? artist : "", sizeof(pc_lyrics_sample.artist));
            cJSON_Delete(root);
            xQueueOverwrite(pc_lyrics_queue, &pc_lyrics_sample);
        }
    }
    return 0;
invalid:
    rx.active = false;
    return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
}

static uint8_t own_addr_type;
static uint16_t report_handle;
static bool encrypted;
static bool hid_subscribed;
static bool hid_suspended;
static QueueHandle_t command_queue;
static struct ble_npl_event command_event;

static struct {
    uint16_t service_changed, update, attribute, remote;
    uint8_t remote_properties;
    bool busy, refresh;
    unsigned pending_fields;
    enum ams_field reading;
    bool read_current;
    char read_buffer[AMS_TEXT_CAPACITY];
    size_t read_len;
} ams;

static struct {
    bool watch_service_changed;
    /* 服务起止句柄限定特征搜索范围；通知值句柄和 CCCD 分别用于辨认通知及开启订阅。 */
    uint16_t service_start, service_end, notify_handle, dsc_end, cccd;
} discovery;

static desk_hud_music_state_t music_state;
static int64_t playback_updated_us;
static double playback_rate;
static uint8_t battery_level;

void ble_store_config_init(void);

/* 复制媒体快照，并按距上次通知的时间插值播放进度。 */
void ble_music_get_state(desk_hud_music_state_t *out)
{
    /* 保存与播放快照配套的更新时间（微秒），两次 AMS 通知之间据此估算当前位置。 */
    int64_t updated_us;
    double rate;
    portENTER_CRITICAL(&state_lock);
    *out = music_state;
    updated_us = playback_updated_us;
    rate = playback_rate;
    portEXIT_CRITICAL(&state_lock);

    if (out->playing) {
        double elapsed = out->elapsed_ms + (esp_timer_get_time() - updated_us) * rate / 1000.0;
        out->elapsed_ms = elapsed > 0 ? (int64_t)elapsed : 0;
    }
}

/* 将电池百分比及有效性同步到蓝牙服务。 */
void ble_music_set_battery(uint8_t percent, bool valid)
{
    portENTER_CRITICAL(&state_lock);
    battery_level = valid && percent <= 100 ? percent : 0;
    portEXIT_CRITICAL(&state_lock);
}

static void clear_music(bool connected)
{
    portENTER_CRITICAL(&state_lock);
    music_state = (desk_hud_music_state_t){.connected = connected};
    playback_rate = 0;
    playback_updated_us = 0;
    portEXIT_CRITICAL(&state_lock);
}

/* Keep only complete UTF-8 characters in the fixed-size model. */
/* 将字符串结束位置退到完整。 */
static void utf8_terminate(char *value, size_t length)
{
    size_t pos = 0;
    while (pos < length) {
        unsigned char first = (unsigned char)value[pos];
        size_t width = 1;
        if ((first & 0xe0) == 0xc0) {
            width = 2;
        } else if ((first & 0xf0) == 0xe0) {
            width = 3;
        } else if ((first & 0xf8) == 0xf0) {
            width = 4;
        }
        if (width > length - pos) {
            break;
        }
        pos += width;
    }
    value[pos] = '\0';
}

/* 将 AMS 实体属性更新映射为播放器或曲目信息。 */
/* 把对应实体字段应用到播放状态或曲目元数据。 */
static void apply_ams_field(enum ams_field field, char *text, size_t len)
{
    utf8_terminate(text, len);
    if (field == AMS_PLAYBACK) {
        char *end;
        long state = strtol(text, &end, 10);
        if (end == text || *end != ',' || state < 0 || state > 3) {
            return;
        }
        const char *rate_start = end + 1;
        double rate = strtod(rate_start, &end);
        if (end == rate_start || *end != ',' || !isfinite(rate) || fabs(rate) > 100) {
            return;
        }
        const char *elapsed_start = end + 1;
        double elapsed = strtod(elapsed_start, &end);
        if (end == elapsed_start || *end != '\0' || !isfinite(elapsed) ||
            elapsed < 0 || elapsed > INT32_MAX) {
            return;
        }
        int64_t now = esp_timer_get_time();
        portENTER_CRITICAL(&state_lock);
        playback_rate = state ? rate : 0;
        playback_updated_us = now;
        music_state.elapsed_ms = (int64_t)(elapsed * 1000);
        music_state.playing = state != 0;
        portEXIT_CRITICAL(&state_lock);
    } else if (field == AMS_DURATION) {
        char *end;
        double duration = strtod(text, &end);
        bool valid = end != text && *end == '\0' && isfinite(duration) &&
                     duration > 0 && duration <= INT32_MAX;
        portENTER_CRITICAL(&state_lock);
        music_state.duration_ms = valid ? (int64_t)(duration * 1000) : 0;
        portEXIT_CRITICAL(&state_lock);
    } else {
        portENTER_CRITICAL(&state_lock);
        char *target = field == AMS_TITLE ? music_state.title : music_state.artist;
        memcpy(target, text, strlen(text) + 1);
        portEXIT_CRITICAL(&state_lock);
    }
}

static int append_value(struct os_mbuf *out, const void *value, uint16_t length)
{
    return os_mbuf_append(out, value, length) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}

static int hid_access(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt *ctx, void *arg)
{
    if (ctx->op == BLE_GATT_ACCESS_OP_READ_DSC) {
        const uint8_t reference[] = {1, 1}; /* Report ID 1, Input Report */
        return append_value(ctx->om, reference, sizeof(reference));
    }

    switch (ble_uuid_u16(ctx->chr->uuid)) {
    case HID_INFORMATION_UUID: {
        const uint8_t info[] = {0x11, 0x01, 0, 0x02}; /* HID 1.11, normally connectable */
        return append_value(ctx->om, info, sizeof(info));
    }
    case HID_REPORT_MAP_UUID:
        return append_value(ctx->om, report_map, sizeof(report_map));
    case HID_REPORT_UUID: {
        const uint8_t idle = 0;
        return append_value(ctx->om, &idle, sizeof(idle));
    }
    case HID_CONTROL_POINT_UUID: {
        uint8_t request;
        if (OS_MBUF_PKTLEN(ctx->om) != 1 || os_mbuf_copydata(ctx->om, 0, 1, &request) != 0 || request > 1) {
            return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        }
        if (conn_handle == music_conn) hid_suspended = request == 0;
        return 0;
    }
    case 0x2a19: { /* Battery Level */
        portENTER_CRITICAL(&state_lock);
        uint8_t level = battery_level;
        portEXIT_CRITICAL(&state_lock);
        return append_value(ctx->om, &level, sizeof(level));
    }
    case 0x2a24: /* Model Number String */
        return append_value(ctx->om, device_name, sizeof(device_name) - 1);
    default:
        return BLE_ATT_ERR_UNLIKELY;
    }
}

static const struct ble_gatt_svc_def services[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY, .uuid = &data_service_uuid.u,
        .characteristics = (const struct ble_gatt_chr_def[]){
            {.uuid = &data_rx_uuid.u, .access_cb = data_write,
             .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP},
            {.uuid = &track_uuid.u, .access_cb = data_write, .val_handle = &track_handle,
             .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY},
            {0},
        },
    },
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = BLE_UUID16_DECLARE(HID_SERVICE_UUID),
        .characteristics = (const struct ble_gatt_chr_def[]){
            {.uuid = BLE_UUID16_DECLARE(HID_INFORMATION_UUID), .access_cb = hid_access,
             .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC},
            {.uuid = BLE_UUID16_DECLARE(HID_REPORT_MAP_UUID), .access_cb = hid_access,
             .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC},
            {.uuid = BLE_UUID16_DECLARE(HID_CONTROL_POINT_UUID), .access_cb = hid_access,
             .flags = BLE_GATT_CHR_F_WRITE_NO_RSP | BLE_GATT_CHR_F_WRITE_ENC},
            {.uuid = BLE_UUID16_DECLARE(HID_REPORT_UUID), .access_cb = hid_access,
             .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC | BLE_GATT_CHR_F_NOTIFY,
             .val_handle = &report_handle,
             .descriptors = (struct ble_gatt_dsc_def[]){
                 {.uuid = BLE_UUID16_DECLARE(HID_REPORT_REFERENCE_UUID), .access_cb = hid_access,
                  .att_flags = BLE_ATT_F_READ | BLE_ATT_F_READ_ENC},
                 {0},
             }},
            {0},
        },
    },
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = BLE_UUID16_DECLARE(0x180f), /* Battery */
        .characteristics = (const struct ble_gatt_chr_def[]){
            {.uuid = BLE_UUID16_DECLARE(0x2a19), .access_cb = hid_access,
             .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC},
            {0},
        },
    },
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = BLE_UUID16_DECLARE(0x180a), /* Device Information */
        .characteristics = (const struct ble_gatt_chr_def[]){
            {.uuid = BLE_UUID16_DECLARE(0x2a24), .access_cb = hid_access, .flags = BLE_GATT_CHR_F_READ},
            {0},
        },
    },
    {0},
};

/* 串行推进待处理的。 */
static void ams_continue(void);
/* 从对端服务发现开始建立。 */
static void discover_peer(bool service_changed);

static int ams_long_read_cb(uint16_t conn, const struct ble_gatt_error *error,
                            struct ble_gatt_attr *attr, void *arg)
{
    if (conn != music_conn || !encrypted) {
        return BLE_HS_EDONE;
    }
    if (error->status == 0) {
        if (attr->offset < sizeof(ams.read_buffer) - 1) {
            size_t count = OS_MBUF_PKTLEN(attr->om);
            size_t capacity = sizeof(ams.read_buffer) - 1 - attr->offset;
            if (count > capacity) {
                count = capacity;
            }
            if (os_mbuf_copydata(attr->om, 0, count, ams.read_buffer + attr->offset) == 0) {
                ams.read_len = attr->offset + count;
            }
        }
        return 0;
    }
    if (error->status == BLE_HS_EDONE && ams.read_current) {
        apply_ams_field(ams.reading, ams.read_buffer, ams.read_len);
    }
    ams.busy = false;
    ams_continue();
    return 0;
}

static int ams_select_field_cb(uint16_t conn, const struct ble_gatt_error *error,
                               struct ble_gatt_attr *attr, void *arg)
{
    if (conn == music_conn && encrypted &&
        (error->status != 0 || ble_gattc_read_long(conn, ams.attribute, 0, ams_long_read_cb, NULL) != 0)) {
        ams.busy = false;
        ams_continue();
    }
    return 0;
}

/* 串行推进待处理的。 */
static void ams_continue(void)
{
    if (!encrypted || ams.busy) {
        return;
    }
    if (ams.refresh) {
        ams.refresh = false;
        ams.update = ams.attribute = ams.remote = 0;
        ams.pending_fields = 0;
        clear_music(hid_subscribed);
        discover_peer(false);
        return;
    }
    for (int i = 0; i < AMS_FIELD_COUNT; ++i) {
        unsigned bit = 1U << i;
        if ((ams.pending_fields & bit) != 0) {
            ams.pending_fields &= ~bit;
            ams.reading = i;
            ams.read_len = 0;
            ams.read_current = true;
            if (ble_gattc_write_flat(music_conn, ams.attribute, ams_fields[i], sizeof(ams_fields[i]),
                                     ams_select_field_cb, NULL) == 0) {
                ams.busy = true;
                return;
            }
        }
    }
}

/* 处理手机推送的 AMS 属性变化。 */
/* 解析。 */
static void receive_ams_update(const struct os_mbuf *om)
{
    uint8_t header[3];
    int length = OS_MBUF_PKTLEN(om);
    if (length < sizeof(header) || os_mbuf_copydata(om, 0, sizeof(header), header) != 0) {
        return;
    }
    for (int i = 0; i < AMS_FIELD_COUNT; ++i) {
        if (header[0] != ams_fields[i][0] || header[1] != ams_fields[i][1]) {
            continue;
        }
        unsigned bit = 1U << i;
        ams.pending_fields &= ~bit;
        if (ams.reading == i) {
            ams.read_current = false; /* A newer notification supersedes an in-flight read. */
        }
        if ((header[2] & AMS_TRUNCATED) && ams.attribute != 0) {
            ams.pending_fields |= bit;
            ams_continue();
        } else {
            char value[AMS_TEXT_CAPACITY];
            size_t count = length - sizeof(header);
            if (count >= sizeof(value)) {
                count = sizeof(value) - 1;
            }
            if (os_mbuf_copydata(om, sizeof(header), count, value) == 0) {
                apply_ams_field(i, value, count);
            }
        }
        return;
    }
}

static int ams_track_requested_cb(uint16_t conn, const struct ble_gatt_error *error,
                                  struct ble_gatt_attr *attr, void *arg)
{
    if (conn == music_conn && encrypted) {
        if (error->status != 0) {
            ESP_LOGW(TAG, "AMS track subscription failed (%d)", error->status);
        }
        ams.busy = false;
        ams_continue();
    }
    return 0;
}

static int ams_player_requested_cb(uint16_t conn, const struct ble_gatt_error *error,
                                   struct ble_gatt_attr *attr, void *arg)
{
    if (conn != music_conn || !encrypted) {
        return 0;
    }
    if (error->status != 0) {
        ESP_LOGW(TAG, "AMS player subscription failed (%d)", error->status);
    }
    const uint8_t track_request[] = {ams_fields[AMS_TITLE][0], ams_fields[AMS_TITLE][1],
                                     ams_fields[AMS_ARTIST][1], ams_fields[AMS_DURATION][1]};
    int rc = ble_gattc_write_flat(conn, ams.update, track_request, sizeof(track_request),
                                  ams_track_requested_cb, NULL);
    if (rc != 0) {
        ams.busy = false;
        ams_continue();
    }
    return 0;
}

static void discovery_done(void)
{
    if (discovery.watch_service_changed) {
        discover_peer(false);
    } else {
        ams.busy = false;
        ams_continue();
    }
}

/* 在通知订阅完成后继续配置媒体属性。 */
static int subscribe_cb(uint16_t conn, const struct ble_gatt_error *error, struct ble_gatt_attr *attr, void *arg)
{
    if (conn != music_conn || !encrypted) {
        return 0;
    }
    if (error->status == 0) {
        if (discovery.watch_service_changed) {
            ams.service_changed = discovery.notify_handle;
        } else {
            portENTER_CRITICAL(&state_lock);
            music_state.connected = true;
            portEXIT_CRITICAL(&state_lock);
            ams.update = discovery.notify_handle;
            if (ble_gattc_write_flat(conn, ams.update, ams_fields[AMS_PLAYBACK], sizeof(ams_fields[AMS_PLAYBACK]),
                                     ams_player_requested_cb, NULL) == 0) {
                return 0;
            }
        }
    }
    discovery_done();
    return 0;
}

/* 在通知特征的描述符中定位。 */
static int descriptor_cb(uint16_t conn, const struct ble_gatt_error *error,
                         uint16_t value_handle, const struct ble_gatt_dsc *desc, void *arg)
{
    if (conn != music_conn || !encrypted) {
        return BLE_HS_EDONE;
    }
    if (error->status == 0) {
        if (ble_uuid_u16(&desc->uuid.u) == BLE_GATT_DSC_CLT_CFG_UUID16) {
            discovery.cccd = desc->handle;
        }
        return 0;
    }
    if (error->status == BLE_HS_EDONE && discovery.cccd != 0) {
        const uint8_t cccd[2] = {discovery.watch_service_changed ? 2 : 1, 0};
        if (ble_gattc_write_flat(conn, discovery.cccd, cccd, sizeof(cccd), subscribe_cb, NULL) == 0) {
            return 0;
        }
    }
    discovery_done();
    return 0;
}

/* 按。 */
static int characteristic_cb(uint16_t conn, const struct ble_gatt_error *error,
                             const struct ble_gatt_chr *chr, void *arg)
{
    if (conn != music_conn || !encrypted) {
        return BLE_HS_EDONE;
    }
    if (error->status == 0) {
        if (discovery.notify_handle != 0 && discovery.dsc_end == 0) {
            discovery.dsc_end = chr->def_handle - 1;
        }
        if (discovery.watch_service_changed) {
            if (ble_uuid_u16(&chr->uuid.u) == SERVICE_CHANGED_UUID) {
                discovery.notify_handle = chr->val_handle;
            }
        } else if (ble_uuid_cmp(&chr->uuid.u, &ams_update_uuid.u) == 0) {
            discovery.notify_handle = chr->val_handle;
        } else if (ble_uuid_cmp(&chr->uuid.u, &ams_attribute_uuid.u) == 0) {
            ams.attribute = chr->val_handle;
        } else if (ble_uuid_cmp(&chr->uuid.u, &ams_remote_uuid.u) == 0) {
            ams.remote = chr->val_handle;
            ams.remote_properties = chr->properties;
        }
        return 0;
    }
    uint16_t end = discovery.dsc_end ? discovery.dsc_end : discovery.service_end;
    if (error->status == BLE_HS_EDONE && discovery.notify_handle != 0 && end > discovery.notify_handle &&
        ble_gattc_disc_all_dscs(conn, discovery.notify_handle, end, descriptor_cb, NULL) == 0) {
        return 0;
    }
    discovery_done();
    return 0;
}

/* 处理服务发现结果，确定后续特征搜索的句柄范围。 */
static int service_cb(uint16_t conn, const struct ble_gatt_error *error,
                      const struct ble_gatt_svc *service, void *arg)
{
    if (conn != music_conn || !encrypted) {
        return BLE_HS_EDONE;
    }
    if (error->status == 0) {
        discovery.service_start = service->start_handle;
        discovery.service_end = service->end_handle;
        return 0;
    }
    if (error->status == BLE_HS_EDONE && discovery.service_start != 0 &&
        ble_gattc_disc_all_chrs(conn, discovery.service_start, discovery.service_end,
                               characteristic_cb, NULL) == 0) {
        return 0;
    }
    discovery_done();
    return 0;
}

/* 查找远端媒体服务及其 GATT 特征。 */
/* 从对端服务发现开始建立。 */
static void discover_peer(bool service_changed)
{
    discovery.watch_service_changed = service_changed;
    discovery.service_start = 0;
    discovery.service_end = 0;
    discovery.notify_handle = 0;
    discovery.dsc_end = 0;
    discovery.cccd = 0;
    const ble_uuid_t *uuid = service_changed ? BLE_UUID16_DECLARE(GATT_SERVICE_UUID) : &ams_service_uuid.u;
    ams.busy = true;
    if (ble_gattc_disc_svc_by_uuid(music_conn, uuid, service_cb, NULL) != 0) {
        discovery_done();
    }
}

static int mtu_cb(uint16_t conn, const struct ble_gatt_error *error, uint16_t mtu, void *arg)
{
    if (conn == music_conn && encrypted) {
        discover_peer(true);
    }
    return 0;
}

static int send_hid(uint8_t report)
{
    struct os_mbuf *om = ble_hs_mbuf_from_flat(&report, sizeof(report));
    return om ? ble_gatts_notify_custom(music_conn, report_handle, om) : BLE_HS_ENOMEM;
}

/* 将待发送的媒体按键命令交给蓝牙链路。 */
static void dispatch_commands(struct ble_npl_event *event)
{
    desk_hud_music_command_t command;
    while (xQueueReceive(command_queue, &command, 0) == pdTRUE) {
        if (!encrypted) {
            continue;
        }
        if (hid_subscribed && !hid_suspended && send_hid(hid_masks[command]) == 0) {
            int rc = send_hid(0);
            if (rc != 0) {
                ESP_LOGW(TAG, "HID release failed (%d)", rc);
            }
        } else if (ams.remote != 0) {
            uint8_t key = ams_commands[command];
            if ((ams.remote_properties & BLE_GATT_CHR_PROP_WRITE) != 0) {
                ble_gattc_write_flat(music_conn, ams.remote, &key, sizeof(key), NULL, NULL);
            } else if ((ams.remote_properties & BLE_GATT_CHR_PROP_WRITE_NO_RSP) != 0) {
                ble_gattc_write_no_rsp_flat(music_conn, ams.remote, &key, sizeof(key));
            }
        }
    }
}

/* 向蓝牙主机投递媒体操作。 */
void ble_music_command(desk_hud_music_command_t command)
{
    if ((unsigned)command < sizeof(hid_masks) && command_queue &&
        xQueueSend(command_queue, &command, 0) == pdTRUE) {
        ble_npl_eventq_put(nimble_port_get_dflt_eventq(), &command_event);
    }
}

static int gap_event(struct ble_gap_event *event, void *arg);

/* 在。 */
static void advertise(void)
{
    if (peer_count >= MAX_PEERS) return;
    if (ble_gap_adv_active()) ble_gap_adv_stop();
    const ble_uuid16_t hid = BLE_UUID16_INIT(HID_SERVICE_UUID);
    /* 传统主广播上限 31 字节：标志 3、完整设备名 fatjiao DeskHUD 16、HID UUID 4、外观 4，共 27 字节（含字段头）。 */
    struct ble_hs_adv_fields fields = {
        .flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP,
        .name = (const uint8_t *)device_name,
        .name_len = sizeof(device_name) - 1,
        .name_is_complete = 1,
        .uuids16 = &hid,
        .num_uuids16 = 1,
        .uuids16_is_complete = 1,
        .appearance = BLE_SVC_GAP_APPEARANCE_GEN_HID,
        .appearance_is_present = 1,
    };
    /* 128 位 AMS 服务请求 UUID 单独占 18 字节，放到扫描响应，避免主广播超长。 */
    struct ble_hs_adv_fields scan_response = {
        .sol_uuids128 = &ams_service_uuid,
        .sol_num_uuids128 = 1,
    };
    if (music_conn != BLE_HS_CONN_HANDLE_NONE) {
        fields.num_uuids16 = fields.uuids16_is_complete = fields.appearance_is_present = 0;
        fields.uuids16 = NULL;
        scan_response = (struct ble_hs_adv_fields){
            .uuids128 = &data_service_uuid, .num_uuids128 = 1, .uuids128_is_complete = 1,
        };
    }
    struct ble_gap_adv_params params = {
        .conn_mode = BLE_GAP_CONN_MODE_UND,
        .disc_mode = BLE_GAP_DISC_MODE_GEN,
    };
    int rc = ble_gap_adv_set_fields(&fields);
    if (rc == 0) {
        rc = ble_gap_adv_rsp_set_fields(&scan_response);
    }
    if (rc == 0) {
        rc = ble_gap_adv_start(own_addr_type, NULL, BLE_HS_FOREVER, &params, gap_event, NULL);
    }
    if (rc != 0 && rc != BLE_HS_EALREADY) {
        ESP_LOGW(TAG, "BLE advertising failed (%d)", rc);
    }
}

/* 清理随当前蓝牙连接失效的状态。 */
static void reset_link(void)
{
    music_conn = BLE_HS_CONN_HANDLE_NONE;
    encrypted = hid_subscribed = hid_suspended = false;
    memset(&ams, 0, sizeof(ams));
    xQueueReset(command_queue);
    clear_music(false);
}

static void select_music(peer_t *peer)
{
    if (peer->is_pc_data || !peer->encrypted || music_conn != BLE_HS_CONN_HANDLE_NONE) return;
    music_conn = peer->handle;
    encrypted = true;
    hid_subscribed = peer->subscribed;
    clear_music(hid_subscribed);
    if (ble_gattc_exchange_mtu(music_conn, mtu_cb, NULL) != 0) discover_peer(true);
    advertise();
}

/* 给电脑预留首次写入时间，再向其余对端发起配对。 */
static void delayed_security(struct ble_npl_event *event)
{
    for (unsigned i = 0; i < MAX_PEERS && music_conn == BLE_HS_CONN_HANDLE_NONE; ++i) {
        peer_t *peer = &peers[i];
        if (!peer->active || peer->is_pc_data) continue;
        if (peer->encrypted) select_music(peer);
        else if (!peer->security_requested) {
            int rc = ble_gap_security_initiate(peer->handle);
            peer->security_requested = rc == 0 || rc == BLE_HS_EALREADY;
        }
    }
}

static int gap_event(struct ble_gap_event *event, void *arg)
{
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT: {
        if (!event->connect.status) {
            uint16_t handle = event->connect.conn_handle;
            if (peer_count >= MAX_PEERS) {
                ble_gap_terminate(handle, BLE_ERR_REM_USER_CONN_TERM);
                break;
            }
            for (unsigned i = 0; i < MAX_PEERS; ++i) {
                if (peers[i].active) continue;
                peers[i] = (peer_t){.handle = handle, .active = true};
                ++peer_count;
                break;
            }
            struct ble_gap_upd_params params = {
                .itvl_min = 36, .itvl_max = 72, .latency = 2, .supervision_timeout = 400,
            };
            ble_gap_update_params(handle, &params);
            ble_npl_callout_reset(&security_timer, ble_npl_time_ms_to_ticks32(1500));
        }
        advertise();
        break;
    }
    case BLE_GAP_EVENT_DISCONNECT: {
        uint16_t handle = event->disconnect.conn.conn_handle;
        peer_t *peer = find_peer(handle);
        if (peer) {
            peer->active = false;
            --peer_count;
        }
        if (handle == pc_conn) {
            track_subscribed = false;
            pc_conn = BLE_HS_CONN_HANDLE_NONE;
            rx.active = false;
        }
        if (handle == music_conn) {
            reset_link();
            ble_npl_callout_reset(&security_timer, ble_npl_time_ms_to_ticks32(1500));
        }
        advertise();
        break;
    }
    case BLE_GAP_EVENT_ADV_COMPLETE:
        if (!ble_gap_adv_active()) advertise();
        break;
    case BLE_GAP_EVENT_ENC_CHANGE: {
        uint16_t handle = event->enc_change.conn_handle;
        peer_t *peer = find_peer(handle);
        struct ble_gap_conn_desc desc;
        if (!peer) break;
        peer->encrypted = !event->enc_change.status && !ble_gap_conn_find(handle, &desc) && desc.sec_state.encrypted;
        if (peer->encrypted) select_music(peer);
        else if (!peer->is_pc_data) ble_gap_terminate(handle, BLE_ERR_REM_USER_CONN_TERM);
        break;
    }
    case BLE_GAP_EVENT_SUBSCRIBE: {
        peer_t *peer = find_peer(event->subscribe.conn_handle);
        if (peer && event->subscribe.attr_handle == track_handle)
            peer->track_notify = event->subscribe.cur_notify;
        if (peer && peer->handle == pc_conn) track_subscribed = peer->track_notify;
        if (peer && event->subscribe.attr_handle == report_handle) {
            peer->subscribed = event->subscribe.cur_notify;
            if (peer->handle == music_conn) {
                hid_subscribed = peer->subscribed;
                portENTER_CRITICAL(&state_lock);
                music_state.connected = hid_subscribed || ams.update;
                portEXIT_CRITICAL(&state_lock);
            }
        }
        break;
    }
    case BLE_GAP_EVENT_NOTIFY_RX:
        if (encrypted && event->notify_rx.conn_handle == music_conn) {
            uint16_t handle = event->notify_rx.attr_handle;
            if (ams.service_changed != 0 && handle == ams.service_changed) {
                ams.refresh = true;
                ams_continue();
            } else if (ams.update != 0 && handle == ams.update) {
                receive_ams_update(event->notify_rx.om);
            }
        }
        break;
    default:
        break;
    }
    return 0;
}

static void host_sync(void)
{
    int rc = ble_hs_util_ensure_addr(0);
    if (rc == 0) {
        rc = ble_hs_id_infer_auto(0, &own_addr_type);
    }
    if (rc == 0) {
        advertise();
    } else {
        ESP_LOGW(TAG, "BLE identity unavailable (%d)", rc);
    }
}

static void host_reset(int reason)
{
    ESP_LOGW(TAG, "BLE host reset (%d)", reason);
    reset_link();
    memset(peers, 0, sizeof(peers));
    peer_count = 0;
    pc_conn = BLE_HS_CONN_HANDLE_NONE;
    track_subscribed = false;
    rx.active = false;
}

static void host_task(void *arg)
{
    nimble_port_run();
    nimble_port_freertos_deinit();
}

/* 初始化 NimBLE 主机及媒体控制服务。 */
/* 启动。 */
esp_err_t ble_music_init(void)
{
    if (command_queue != NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = nimble_port_init();
    if (err != ESP_OK) {
        return err;
    }

    ble_hs_cfg.reset_cb = host_reset;
    ble_hs_cfg.sync_cb = host_sync;
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
    ble_hs_cfg.sm_io_cap = BLE_HS_IO_NO_INPUT_OUTPUT;
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;

    ble_svc_gap_init();
    ble_svc_gatt_init();
    int rc = ble_svc_gap_device_name_set(device_name);
    if (rc == 0) {
        rc = ble_svc_gap_device_appearance_set(BLE_SVC_GAP_APPEARANCE_GEN_HID);
    }
    if (rc == 0) {
        rc = ble_gatts_count_cfg(services);
    }
    if (rc == 0) {
        rc = ble_gatts_add_svcs(services);
    }
    if (rc != 0) {
        ESP_LOGW(TAG, "BLE services could not be registered (%d)", rc);
        nimble_port_deinit();
        return ESP_FAIL;
    }

    command_queue = xQueueCreate(8, sizeof(desk_hud_music_command_t));
    pc_data_queue = xQueueCreateWithCaps(1, sizeof(pc_sample), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    pc_lyrics_queue = xQueueCreateWithCaps(1, sizeof(pc_lyrics_sample), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!command_queue || !pc_data_queue || !pc_lyrics_queue) {
        if (command_queue) vQueueDelete(command_queue);
        if (pc_data_queue) vQueueDeleteWithCaps(pc_data_queue);
        if (pc_lyrics_queue) vQueueDeleteWithCaps(pc_lyrics_queue);
        command_queue = pc_data_queue = pc_lyrics_queue = NULL;
        nimble_port_deinit();
        return ESP_ERR_NO_MEM;
    }
    ble_npl_callout_init(&security_timer, nimble_port_get_dflt_eventq(), delayed_security, NULL);
    ble_store_config_init();
    ble_npl_event_init(&command_event, dispatch_commands, NULL);
    strcpy(track_json, "{}");
    ble_npl_event_init(&track_event, notify_track, NULL);
    nimble_port_freertos_init(host_task);
    return ESP_OK;
}
