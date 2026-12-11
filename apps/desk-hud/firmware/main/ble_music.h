/* 声明 BLE 媒体状态读取、电量更新和遥控接口。 */
#ifndef DESK_HUD_BLE_MUSIC_H
#define DESK_HUD_BLE_MUSIC_H

#include "desk_hud_model.h"
#include "esp_err.h"

/* The application initializes default NVS before starting the BLE host. */
/* 初始化 NimBLE 主机及媒体控制服务。 */
esp_err_t ble_music_init(void);
void ble_music_get_state(desk_hud_music_state_t *out);
void ble_music_command(desk_hud_music_command_t command);
void ble_music_set_battery(uint8_t percent, bool valid);

#endif
