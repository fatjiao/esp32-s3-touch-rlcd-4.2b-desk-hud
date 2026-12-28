/* 声明 BLE 媒体状态读取、电量更新和遥控接口。 */
#ifndef DESK_HUD_BLE_MUSIC_H
#define DESK_HUD_BLE_MUSIC_H

#include "bridge.h"
#include "esp_err.h"

/* The application initializes default NVS before starting the BLE host. */
/* 初始化 NimBLE 主机及媒体控制服务。 */
/* 启动。 */
esp_err_t ble_music_init(void);
/* 复制媒体快照，并按距上次通知的时间插值播放进度。 */
void ble_music_get_state(desk_hud_music_state_t *out);
/* 向蓝牙主机投递媒体操作。 */
void ble_music_command(desk_hud_music_command_t command);
/* 将电池百分比及有效性同步到蓝牙服务。 */
void ble_music_set_battery(uint8_t percent, bool valid);

/* 读取最近一帧电脑快照及其接收时间。 */
bool ble_music_read_pc_data(desk_hud_ble_pc_data_t *out, int64_t *last_rx_us);
bool ble_music_pc_connected(void);
void ble_music_set_track_info(const char *title, const char *artist, bool connected);
bool ble_music_read_pc_lyrics(desk_hud_lyrics_t *out, char *title, size_t title_cap,
                              char *artist, size_t artist_cap);
bool ble_music_any_connected(void);

#endif
