#pragma once

#include "bridge.h"
#include "esp_err.h"

esp_err_t desk_hud_network_start(void);
bool desk_hud_network_connected(void);
bool desk_hud_network_take_time_sync(void);
bool desk_hud_network_read_bridge(desk_hud_bridge_data_t *out);
