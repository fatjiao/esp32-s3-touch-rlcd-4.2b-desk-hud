/* 从桥接 JSON 提取显示数据，按模型容量限制字符串与序列长度。 */
#include "bridge.h"

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"

#define FIELD(object, key) cJSON_GetObjectItemCaseSensitive((object), (key))

/* 提取。 */
static double number(const cJSON *value)
{
    return cJSON_IsNumber(value) && isfinite(value->valuedouble) ? value->valuedouble : 0;
}

static bool read_float(const cJSON *value, float *out)
{
    double n = number(value);
    if (!cJSON_IsNumber(value) || !isfinite(value->valuedouble) || n < -FLT_MAX || n > FLT_MAX) {
        return false;
    }
    *out = (float)n;
    return true;
}

/* 转换统计计数。 */
static uint64_t count(const cJSON *value)
{
    double n = number(value);
    return n >= 0 && n < 0x1p64 ? (uint64_t)n : 0;
}

/* 将比例转换为整数百分比。 */
static uint8_t percent(const cJSON *value)
{
    double n = number(value);
    return n >= 0 && n <= 100 ? (uint8_t)n : 0;
}

/* 有界复制。 */
static void copy_text(char *out, size_t capacity, const char *src)
{
    if (!src) {
        return;
    }

    size_t length = strlen(src);
    if (length >= capacity) {
        length = capacity - 1;
        while (length > 0 && ((unsigned char)src[length] & 0xc0) == 0x80) {
            --length;
        }
    }
    memcpy(out, src, length);
    out[length] = '\0';
}

static void copy_string(char *out, size_t capacity, const cJSON *value)
{
    copy_text(out, capacity, cJSON_GetStringValue(value));
}

static bool within(const cJSON *value, double min, double max)
{
    return cJSON_IsNumber(value) && value->valuedouble >= min && value->valuedouble <= max;
}

static const char *weather_condition(int code)
{
    if (code == 0) return "Clear";
    if (code <= 3) return "Cloudy";
    if (code <= 48) return "Fog";
    if ((code >= 71 && code <= 77) || code == 85 || code == 86) return "Snow";
    if (code >= 95) return "Storm";
    return "Rain";
}

bool desk_hud_bridge_parse_open_meteo(const char *json, const char *city, const char *city_zh,
                                      desk_hud_weather_t *out)
{
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (!json || !city || !city_zh) return false;
    cJSON *root = cJSON_ParseWithOpts(json, NULL, true);
    const cJSON *current = FIELD(root, "current");
    const cJSON *daily = FIELD(root, "daily");
    const cJSON *temp = FIELD(current, "temperature_2m");
    const cJSON *humidity = FIELD(current, "relative_humidity_2m");
    const cJSON *code = FIELD(current, "weather_code");
    const cJSON *mins = FIELD(daily, "temperature_2m_min");
    const cJSON *maxs = FIELD(daily, "temperature_2m_max");
    const cJSON *low = cJSON_GetArrayItem(mins, 0);
    const cJSON *high = cJSON_GetArrayItem(maxs, 0);
    if (cJSON_IsArray(mins) && cJSON_IsArray(maxs) && within(low, -100, 100) &&
        within(high, -100, 100) && within(temp, -100, 100) && within(humidity, 0, 100) &&
        within(code, 0, 99) && code->valueint == code->valuedouble) {
        out->temp_c = temp->valuedouble;
        out->humidity_pct = humidity->valuedouble;
        out->low_c = low->valuedouble;
        out->high_c = high->valuedouble;
        copy_text(out->city, sizeof(out->city), city);
        copy_text(out->city_zh, sizeof(out->city_zh), city_zh);
        copy_text(out->source, sizeof(out->source), "open-meteo");
        copy_text(out->condition, sizeof(out->condition), weather_condition(code->valueint));
        out->valid = true;
    }
    cJSON_Delete(root);
    return out->valid;
}

#define TEXT(out, key, object) copy_string((out)->key, sizeof((out)->key), FIELD(object, #key))

static void read_weather(const cJSON *data, desk_hud_weather_t *out)
{
    TEXT(out, city, data);
    TEXT(out, city_zh, data);
    TEXT(out, condition, data);
    TEXT(out, source, data);
    out->valid = read_float(FIELD(data, "temp_c"), &out->temp_c);
    read_float(FIELD(data, "humidity_pct"), &out->humidity_pct);
    read_float(FIELD(data, "low_c"), &out->low_c);
    read_float(FIELD(data, "high_c"), &out->high_c);
    out->stale = cJSON_IsTrue(FIELD(data, "stale"));
}

static void read_agent(const cJSON *data, desk_hud_ai_agent_t *out)
{
    TEXT(out, title, data);
    TEXT(out, source, data);
    out->updated_at = count(FIELD(data, "updated_at"));

    const char *state = cJSON_GetStringValue(FIELD(data, "state"));
    if (!state) {
        return;
    }
    if (strcmp(state, "RUNNING") == 0) {
        out->state = DESK_HUD_RUNNING;
    } else if (strcmp(state, "WAIT_INPUT") == 0) {
        out->state = DESK_HUD_WAIT_INPUT;
    } else if (strcmp(state, "DONE") == 0) {
        out->state = DESK_HUD_DONE;
    }
}

static void read_total(const cJSON *data, desk_hud_usage_total_t *out)
{
    out->tokens = count(FIELD(data, "tokens"));
    out->cost_usd = number(FIELD(data, "cost_usd"));
    out->codex_tokens = count(FIELD(data, "codex_tokens"));
    out->antigravity_tokens = count(FIELD(data, "antigravity_tokens"));
    out->codex_pct = percent(FIELD(data, "codex_pct"));
    out->antigravity_pct = percent(FIELD(data, "antigravity_pct"));
}

static bool read_quota_percent(const cJSON *value, uint8_t *out)
{
    if (!cJSON_IsNumber(value) || !(value->valuedouble >= 0 && value->valuedouble <= 100) ||
        value->valuedouble != (uint8_t)value->valuedouble) {
        return false;
    }
    *out = (uint8_t)value->valuedouble;
    return true;
}

static void read_quota(const cJSON *data, desk_hud_quota_agent_t *out)
{
    out->h5_valid = read_quota_percent(FIELD(data, "h5_pct"), &out->h5_pct);
    out->week_valid = read_quota_percent(FIELD(data, "week_pct"), &out->week_pct);
    TEXT(out, h5_reset, data);
    TEXT(out, week_reset, data);
}

static void read_usage(const cJSON *data, desk_hud_usage_t *out)
{
    read_total(FIELD(data, "today"), &out->today);
    read_total(FIELD(data, "week_total"), &out->week_total);
    read_total(FIELD(data, "month"), &out->month);
    const cJSON *day = NULL;
    size_t index = 0;
    cJSON_ArrayForEach(day, FIELD(data, "week")) {
        if (index == DESK_HUD_WEEK_DAYS) {
            break;
        }
        desk_hud_usage_day_t *entry = &out->week[index++];
        TEXT(entry, date, day);
        entry->tokens = count(FIELD(day, "tokens"));
    }

    const cJSON *source = FIELD(data, "source");
    const cJSON *codex = FIELD(source, "codex");
    const cJSON *antigravity = FIELD(source, "antigravity");
    TEXT(&out->source.codex, daily, codex);
    TEXT(&out->source.codex, monthly, codex);
    TEXT(&out->source.antigravity, daily, antigravity);
    TEXT(&out->source.antigravity, monthly, antigravity);

    const cJSON *quota = FIELD(data, "quota");
    read_quota(FIELD(quota, "codex"), &out->quota.codex);
    read_quota(FIELD(quota, "antigravity"), &out->quota.antigravity);
}

static void read_quote(const cJSON *data, desk_hud_quote_t *out)
{
    TEXT(out, symbol, data);
    TEXT(out, source, data);
    out->updated_at = count(FIELD(data, "updated_at"));
    out->stale = cJSON_IsTrue(FIELD(data, "stale"));
    bool has_price = read_float(FIELD(data, "price"), &out->price);
    bool has_change = read_float(FIELD(data, "change_pct"), &out->change_pct);
    out->valid = has_price && has_change;
    bool has_bid = read_float(FIELD(data, "bid"), &out->bid) && out->bid > 0;
    bool has_ask = read_float(FIELD(data, "ask"), &out->ask) && out->ask > 0;
    out->has_book = has_bid && has_ask && !cJSON_IsFalse(FIELD(data, "has_book"));

    const cJSON *point = NULL;
    cJSON_ArrayForEach(point, FIELD(data, "points")) {
        if (out->point_count == DESK_HUD_POINTS_MAX) {
            break;
        }
        if (read_float(point, &out->points[out->point_count])) {
            ++out->point_count;
        }
    }
}

static void read_pc(const cJSON *data, desk_hud_pc_stats_t *out)
{
    out->cpu_valid = read_float(FIELD(data, "cpu_pct"), &out->cpu_pct);
    out->mem_valid = read_float(FIELD(data, "mem_pct"), &out->mem_pct) &&
        read_float(FIELD(data, "mem_used_gb"), &out->mem_used_gb) &&
        read_float(FIELD(data, "mem_total_gb"), &out->mem_total_gb);
    out->disk_valid = read_float(FIELD(data, "disk_pct"), &out->disk_pct) &&
        read_float(FIELD(data, "disk_free_gb"), &out->disk_free_gb);
    const cJSON *uptime = FIELD(data, "uptime_min");
    out->uptime_valid = cJSON_IsNumber(uptime) && uptime->valuedouble >= 0;
    out->uptime_min = count(uptime);
}

/* 从桥接响应提取各页面共用的快照字段。 */
/* 将桥接。 */
bool desk_hud_bridge_parse(const char *json, desk_hud_bridge_data_t *out)
{
    cJSON *root = cJSON_ParseWithOpts(json, NULL, true);
    const cJSON *status = FIELD(root, "ai_status");
    const cJSON *usage = FIELD(root, "ai_usage");
    const cJSON *weather = FIELD(root, "weather");
    const cJSON *market = FIELD(root, "market");
    bool valid = cJSON_IsObject(root) && cJSON_IsBool(FIELD(root, "bridge_online")) &&
                 (cJSON_IsObject(weather) || cJSON_IsNull(weather)) &&
                 cJSON_IsObject(status) && cJSON_IsObject(usage) && cJSON_IsArray(market);

    *out = (desk_hud_bridge_data_t){0};
    if (valid) {
        out->online = cJSON_IsTrue(FIELD(root, "bridge_online"));
        read_weather(weather, &out->weather);
        read_agent(FIELD(status, "codex"), &out->ai_status.codex);
        read_agent(FIELD(status, "antigravity"), &out->ai_status.antigravity);
        read_usage(usage, &out->ai_usage);
        read_pc(FIELD(root, "pc"), &out->pc);

        const cJSON *quote = NULL;
        cJSON_ArrayForEach(quote, market) {
            if (out->market_count == DESK_HUD_MARKET_MAX) {
                break;
            }
            if (cJSON_IsObject(quote)) {
                read_quote(quote, &out->market[out->market_count++]);
            }
        }
    }

    cJSON_Delete(root);
    return valid;
}

/* 校验单根蜡烛的时间标签与价格区间。 */
static bool read_candle(const cJSON *item, bool daily, desk_hud_kline_candle_t *out)
{
    const char *time = cJSON_GetStringValue(FIELD(item, "t"));
    /* 日线接受 MM-DD 并核对月、日范围，分时线接受 HH:MM；四个价格均须可读，最高与最低必须包住开、收盘价。 */
    if (!time || strlen(time) != 5 || time[2] != (daily ? '-' : ':') ||
        time[0] < '0' || time[0] > '2' || time[1] < '0' || time[1] > '9' ||
        (time[0] == '2' && time[1] > '3') ||
        time[3] < '0' || time[3] > '5' || time[4] < '0' || time[4] > '9' ||
        (daily && (atoi(time) < 1 || atoi(time) > 12 || atoi(time + 3) < 1 || atoi(time + 3) > 31)) ||
        !read_float(FIELD(item, "o"), &out->o) || !read_float(FIELD(item, "h"), &out->h) ||
        !read_float(FIELD(item, "l"), &out->l) || !read_float(FIELD(item, "c"), &out->c) ||
        out->l > out->o || out->l > out->c || out->h < out->o || out->h < out->c) {
        return false;
    }
    memcpy(out->t, time, sizeof(out->t));
    return true;
}

/* 将行情响应转换为有界蜡烛数组。 */
/* 确认标的和全部蜡烛合法后返回整批行情。 */
bool desk_hud_bridge_parse_kline(const char *json, const char *symbol, desk_hud_kline_t *out)
{
    cJSON *root = cJSON_ParseWithOpts(json, NULL, true);
    const char *response_symbol = cJSON_GetStringValue(FIELD(root, "symbol"));
    const char *interval = cJSON_GetStringValue(FIELD(root, "interval"));
    const cJSON *stale = FIELD(root, "stale");
    const cJSON *candles = FIELD(root, "candles");
    int length = cJSON_GetArraySize(candles);
    /* 要求响应标的匹配、周期为 5m 或 1d、stale 为布尔值，并将整批数量限制在 1–84。 */
    bool valid = response_symbol && strcmp(response_symbol, symbol) == 0 &&
                 strlen(symbol) < sizeof(out->symbol) && interval && (!strcmp(interval, "5m") || !strcmp(interval, "1d")) &&
                 cJSON_IsBool(stale) && cJSON_IsArray(candles) &&
                 length > 0 && length <= DESK_HUD_KLINE_MAX_CANDLES;

    out->count = 0;
    if (valid) {
        const cJSON *item = NULL;
        cJSON_ArrayForEach(item, candles) {
            /* 坏蜡烛会使整批失效，清零计数以免展示校验失败前的部分数据。 */
            if (!read_candle(item, !strcmp(interval, "1d"), &out->candles[out->count])) {
                valid = false;
                out->count = 0;
                break;
            }
            ++out->count;
        }
        TEXT(out, symbol, root);
        TEXT(out, interval, root);
        out->stale = cJSON_IsTrue(stale);
    }

    cJSON_Delete(root);
    return valid;
}

/* 将歌词整理为时间戳和正文偏移索引。 */
/* 校验歌词行序、容量和文本后建立毫秒索引。 */
bool desk_hud_bridge_parse_lyrics(const char *json, desk_hud_lyrics_t *out)
{
    cJSON *root = cJSON_ParseWithOpts(json, NULL, true);
    const cJSON *lines = FIELD(root, "lines");
    bool valid = cJSON_IsArray(lines);
    size_t used = 0;
    out->count = 0;

    const cJSON *line = NULL;
    cJSON_ArrayForEach(line, lines) {
        if (!valid) break;
        const cJSON *timestamp = FIELD(line, "ms");
        double ms = number(timestamp);
        const char *text = cJSON_GetStringValue(FIELD(line, "text"));
        size_t length = text ? strlen(text) + 1 : 0;
        /* 时间戳须为 uint32 范围内的整数毫秒且不倒退。文本不能为空，行表和含终止符的正文必须同时装得下。 */
        if (!cJSON_IsNumber(timestamp) || !isfinite(timestamp->valuedouble) ||
            ms < 0 || ms > UINT32_MAX || (double)(uint32_t)ms != ms || length < 2 ||
            (out->count > 0 && ms < out->ms[out->count - 1])) {
            out->count = 0;
            valid = false;
            break;
        }
        if (out->count == DESK_HUD_LYRICS_MAX_LINES || length > sizeof(out->text) - used) {
            break;
        }
        out->ms[out->count] = (uint32_t)ms;
        /* 索引存正文池的字节偏移；每行连同终止符复制，UI 可直接定位并读取该行。 */
        out->offset[out->count++] = (uint16_t)used;
        memcpy(out->text + used, text, length);
        used += length;
    }
    cJSON_Delete(root);
    return valid;
}
