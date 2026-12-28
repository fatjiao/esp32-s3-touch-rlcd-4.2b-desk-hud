/* 从桥接 JSON 提取显示数据，按模型容量限制字符串与序列长度。 */
#include "bridge.h"

#include <ctype.h>
#include <float.h>
#include <stdio.h>
#include <time.h>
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

static void read_host_metrics(const cJSON *data, desk_hud_pc_stats_t *out)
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

static void read_pc(const cJSON *data, desk_hud_pc_stats_t *out)
{
    read_host_metrics(data, out);
}

static bool read_server(const cJSON *data, desk_hud_server_stats_t *out)
{
    *out = (desk_hud_server_stats_t){0};
    if (!cJSON_IsObject(data) || cJSON_IsFalse(FIELD(data, "valid"))) return false;
    read_host_metrics(data, &out->host);
    out->load_valid = read_float(FIELD(data, "load_1m"), &out->load_1m) && out->load_1m >= 0;
    out->valid = out->cpu_valid && out->mem_valid && out->disk_valid && out->uptime_valid &&
                 out->load_valid && within(FIELD(data, "cpu_pct"), 0, 100) &&
                 within(FIELD(data, "mem_pct"), 0, 100) && within(FIELD(data, "disk_pct"), 0, 100) &&
                 cJSON_IsString(FIELD(data, "summary")) && cJSON_IsBool(FIELD(data, "all_ok"));
    copy_string(out->summary, sizeof(out->summary), FIELD(data, "summary"));
    out->all_ok = cJSON_IsTrue(FIELD(data, "all_ok"));
    out->stale = cJSON_IsTrue(FIELD(data, "stale"));
    return out->valid;
}

bool desk_hud_bridge_parse_server(const char *json, desk_hud_server_stats_t *out)
{
    if (!json || !out) return false;
    cJSON *root = cJSON_ParseWithOpts(json, NULL, true);
    bool valid = read_server(root, out);
    cJSON_Delete(root);
    return valid;
}

/* 从桥接响应提取各页面共用的快照字段。 */
/* 将桥接。 */
bool desk_hud_bridge_parse_pc_ble(const char *json, desk_hud_ble_pc_data_t *out)
{
    if (!json || !out) return false;
    cJSON *root = cJSON_ParseWithOpts(json, NULL, true);
    const cJSON *status = FIELD(root, "ai_status");
    const cJSON *usage = FIELD(root, "ai_usage");
    const cJSON *pc = FIELD(root, "pc");
    *out = (desk_hud_ble_pc_data_t){0};
    out->unix_time = count(FIELD(root, "unix"));
    out->has_unix = out->unix_time > 0;
    out->has_ai = cJSON_IsString(FIELD(FIELD(status, "codex"), "state")) ||
                  cJSON_IsString(FIELD(FIELD(status, "antigravity"), "state"));
    out->has_usage = cJSON_IsObject(FIELD(usage, "today")) || cJSON_IsObject(FIELD(usage, "week_total")) ||
                     cJSON_IsObject(FIELD(usage, "month")) || cJSON_IsObject(FIELD(usage, "quota"));
    if (out->has_ai) {
        read_agent(FIELD(status, "codex"), &out->ai_status.codex);
        read_agent(FIELD(status, "antigravity"), &out->ai_status.antigravity);
    }
    out->has_server = read_server(FIELD(root, "server"), &out->server);
    if (out->has_usage) read_usage(usage, &out->ai_usage);
    if (cJSON_IsObject(pc)) {
        read_pc(pc, &out->pc);
        out->has_pc = out->pc.cpu_valid || out->pc.mem_valid || out->pc.disk_valid || out->pc.uptime_valid;
    }
    cJSON_Delete(root);
    return out->has_ai || out->has_usage || out->has_pc || out->has_server;
}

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
        read_server(FIELD(root, "server"), &out->server);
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

static bool numeric_field(const char *start, const char *end, float *out)
{
    if (!start || start == end) return false;
    char *tail;
    float value = strtof(start, &tail);
    if (tail == start || !isfinite(value)) return false;
    while (tail < end && isspace((unsigned char)*tail)) ++tail;
    if (tail != end) return false;
    *out = value;
    return true;
}

static bool read_json_float(const cJSON *v, float *out)
{
    const char *s = cJSON_GetStringValue(v);
    return s ? numeric_field(s, s + strlen(s), out) : read_float(v, out);
}

bool desk_hud_bridge_parse_sina_quotes(const char *text, desk_hud_quote_t *rows, uint8_t *count,
                                       const desk_hud_quote_t *prev, uint8_t prev_count)
{
    static const char *const keys[] = {"hf_NQ","hf_ES","hf_BTC","hf_GC","hf_HSI","nf_IF0","nf_IM0"};
    static const char *const symbols[] = {"NQ","ES","BTC","GC","HSI","IF","IM"};
    bool fresh = false;
    *count = 0;
    for (size_t i = 0; i < sizeof(keys)/sizeof(keys[0]) && *count < DESK_HUD_MARKET_MAX; ++i) {
        char prefix[32];
        snprintf(prefix, sizeof(prefix), "var hq_str_%s=\"", keys[i]);
        const char *p = strstr(text, prefix);
        float values[27] = {0};
        if (p) {
            p += strlen(prefix);
            const char *end = p + strcspn(p, "\"\r\n");
            if (end[0] == '"' && end[1] == ';') {
                for (int j = 0; j < 27 && p < end; ++j) {
                    const char *comma = memchr(p, ',', end - p);
                    numeric_field(p, comma ? comma : end, &values[j]);
                    if (!comma) break;
                    p = comma + 1;
                }
            }
        }
        const desk_hud_quote_t *old = NULL;
        for (int j = 0; j < prev_count; ++j)
            if (prev[j].valid && !strcmp(prev[j].symbol, symbols[i])) old = &prev[j];
        bool inner = keys[i][0] == 'n';
        float settle = inner ? values[14] : values[7];
        if (inner && settle <= 0) settle = values[13];
        desk_hud_quote_t q = {0};
        q.bid = values[inner ? 16 : 2];
        q.ask = values[inner ? 26 : 3];
        q.has_book = q.bid > 0 && q.ask > 0;
        q.price = !inner && q.has_book ? q.bid * .5f + q.ask * .5f : values[inner ? 3 : 0];
        if (q.price <= 0 || settle <= 0) {
            if (old) {
                rows[*count] = *old;
                rows[(*count)++].stale = true;
            }
            continue;
        }
        q.valid = true;
        strcpy(q.symbol, symbols[i]);
        strcpy(q.source, "sina");
        q.change_pct = 100 * (q.price / settle - 1);
        if (old && old->point_count) {
            size_t limit = DESK_HUD_POINTS_MAX < 16 ? DESK_HUD_POINTS_MAX : 16;
            bool append = fabsf(q.price - old->price) > 1e-4f;
            q.point_count = old->point_count < limit - append ? old->point_count : limit - append;
            memcpy(q.points, old->points + old->point_count - q.point_count, q.point_count * sizeof(float));
            if (append) q.points[q.point_count++] = q.price;
        } else {
            q.points[0] = settle;
            q.points[1] = values[inner ? 2 : 5];
            q.points[2] = values[inner ? 1 : 4];
            q.points[3] = q.price;
            q.point_count = 4;
        }
        rows[(*count)++] = q;
        fresh = true;
    }
    return fresh;
}

static void begin_chart(desk_hud_kline_t *out, const char *symbol, const char *interval)
{
    out->count = 0;
    out->stale = false;
    copy_text(out->symbol, sizeof(out->symbol), symbol);
    copy_text(out->interval, sizeof(out->interval), interval);
}

static void append_bar(desk_hud_kline_t *out, const desk_hud_kline_candle_t *bar)
{
    if (bar->l <= 0 || bar->l > fminf(bar->o, bar->c) || bar->h < fmaxf(bar->o, bar->c)) return;
    if (out->count == DESK_HUD_KLINE_MAX_CANDLES) {
        --out->count;
        memmove(out->candles, out->candles + 1, out->count * sizeof(*bar));
    }
    out->candles[out->count++] = *bar;
}

static bool time_label(const char *s, bool daily, char out[6])
{
    if (!s) return false;
    if (strlen(s) >= 10 && s[4] == '-') {
        if (!daily && (s[10] != ' ' && s[10] != 'T')) return false;
        s += daily ? 5 : 11;
    }
    if (strlen(s) < 5 || s[2] != (daily ? '-' : ':') ||
        strspn(s, "0123456789") != 2 || strspn(s+3, "0123456789") < 2) return false;
    int a = (s[0]-'0')*10+s[1]-'0', b = (s[3]-'0')*10+s[4]-'0';
    if (daily ? (a < 1 || a > 12 || b < 1 || b > 31) : (a > 23 || b > 59)) return false;
    memcpy(out, s, 5);
    out[5] = 0;
    return true;
}

static void minute_bars(const cJSON *rows, desk_hud_kline_t *out)
{
    const cJSON *row;
    char previous_date[11] = "";
    cJSON_ArrayForEach(row, rows) {
        desk_hud_kline_candle_t bar = {0};
        const cJSON *price = NULL;
        const char *stamp = NULL, *date = NULL;
        if (cJSON_IsArray(row)) {
            price = cJSON_GetArrayItem(row, 1);
            stamp = cJSON_GetStringValue(cJSON_GetArrayItem(row, 0));
            if (stamp && strlen(stamp) == 10 && stamp[4] == '-') {
                date = stamp;
                const cJSON *field;
                cJSON_ArrayForEach(field, row) {
                    if (time_label(cJSON_GetStringValue(field), false, bar.t)) {
                        stamp = field->valuestring;
                        if (field == price) price = field->next;
                        break;
                    }
                }
            }
        } else {
            const char *keys[] = {"datetime","time","t","d"};
            for (size_t i = 0; i < 4 && !stamp; ++i)
                stamp = cJSON_GetStringValue(FIELD(row, keys[i]));
            date = cJSON_GetStringValue(FIELD(row, "date"));
            price = FIELD(row,"p");
            if (!price) price = FIELD(row,"price");
            if (!price) price = FIELD(row,"c");
        }
        if (!time_label(stamp, false, bar.t) || !read_json_float(price, &bar.c) || bar.c <= 0) continue;
        if (strlen(stamp) >= 10 && stamp[4] == '-') date = stamp;
        char day[11] = "";
        if (date) snprintf(day, sizeof(day), "%.10s", date);
        bar.t[4] = bar.t[4] < '5' ? '0' : '5';
        desk_hud_kline_candle_t *last = out->count ? &out->candles[out->count-1] : NULL;
        if (last && !strcmp(last->t, bar.t) && !strcmp(day, previous_date)) {
            last->h = fmaxf(last->h, bar.c);
            last->l = fminf(last->l, bar.c);
            last->c = bar.c;
        } else {
            bar.o = bar.l = bar.h = bar.c;
            append_bar(out, &bar);
            strcpy(previous_date, day);
        }
    }
}

bool desk_hud_bridge_parse_sina_kline(const char *jsonp, const char *symbol, const char *interval,
                                      desk_hud_kline_t *out)
{
    begin_chart(out, symbol, interval);
    const char *p = jsonp + strspn(jsonp, " \t\r\n");
    if (!strncmp(p, "/*", 2)) {
        p = strstr(p+2, "*/");
        if (!p) return false;
        p += 2;
    }
    const char *open = strchr(p, '('), *close = strrchr(p, ')');
    if (!open || !close || close <= open) return false;
    const char *tail;
    cJSON *root = cJSON_ParseWithLengthOpts(open+1, close-open-1, &tail, false);
    if (!root) return false;
    while (tail < close && isspace((unsigned char)*tail)) ++tail;
    if (tail == close && cJSON_IsArray(root)) {
        const cJSON *row;
        cJSON_ArrayForEach(row, root) {
            desk_hud_kline_candle_t bar;
            if (time_label(cJSON_GetStringValue(FIELD(row,"d")), !strcmp(interval,"1d"), bar.t) &&
                read_json_float(FIELD(row,"o"), &bar.o) && read_json_float(FIELD(row,"h"), &bar.h) &&
                read_json_float(FIELD(row,"l"), &bar.l) && read_json_float(FIELD(row,"c"), &bar.c))
                append_bar(out, &bar);
        }
    } else if (tail == close) {
        const cJSON *rows = FIELD(root,"minLine_1d");
        if (!rows) rows = FIELD(FIELD(FIELD(root,"result"),"data"),"minLine_1d");
        if (cJSON_IsArray(rows)) minute_bars(rows, out);
    }
    cJSON_Delete(root);
    return out->count > 0;
}

bool desk_hud_bridge_parse_yahoo_kline(const char *json, const char *symbol, const char *interval,
                                       desk_hud_kline_t *out)
{
    begin_chart(out, symbol, interval);
    cJSON *root = cJSON_Parse(json);
    const cJSON *result = cJSON_GetArrayItem(FIELD(FIELD(root,"chart"),"result"),0);
    const cJSON *quote = cJSON_GetArrayItem(FIELD(FIELD(result,"indicators"),"quote"),0);
    const cJSON *ts = FIELD(result,"timestamp"), *opens = FIELD(quote,"open"), *highs = FIELD(quote,"high"),
                *lows = FIELD(quote,"low"), *closes = FIELD(quote,"close");
    if (cJSON_IsArray(ts) && cJSON_IsArray(opens) && cJSON_IsArray(highs) &&
        cJSON_IsArray(lows) && cJSON_IsArray(closes)) {
        for (ts=ts->child, opens=opens->child, highs=highs->child, lows=lows->child, closes=closes->child;
             ts && opens && highs && lows && closes;
             ts=ts->next, opens=opens->next, highs=highs->next, lows=lows->next, closes=closes->next) {
            desk_hud_kline_candle_t bar;
            if (!cJSON_IsNumber(ts) || !(ts->valuedouble >= 0 && ts->valuedouble <= 253402214399.) ||
                !read_json_float(opens,&bar.o) || !read_json_float(highs,&bar.h) ||
                !read_json_float(lows,&bar.l) || !read_json_float(closes,&bar.c)) continue;
            time_t local = (time_t)ts->valuedouble + 8*3600;
            struct tm tm;
            if (gmtime_r(&local,&tm) &&
                strftime(bar.t,sizeof(bar.t),!strcmp(interval,"1d") ? "%m-%d" : "%H:%M",&tm))
                append_bar(out,&bar);
        }
    }
    cJSON_Delete(root);
    return out->count > 0;
}

bool desk_hud_bridge_parse_lrc(const char *lrc, desk_hud_lyrics_t *out)
{
    size_t used = 0;
    out->count = 0;
    while (lrc && *lrc && out->count < DESK_HUD_LYRICS_MAX_LINES) {
        const char *line = lrc, *end = line + strcspn(line,"\r\n");
        lrc = end + strspn(end,"\r\n");
        if (*line != '[') continue;
        const char *p = line + 1;
        size_t digits = strspn(p,"0123456789");
        if (!digits || digits > 5 || p[digits] != ':') continue;
        uint64_t ms = strtoul(p,NULL,10) * 60000ULL;
        p += digits + 1;
        if (strspn(p,"0123456789") != 2 || p[0] > '5') continue;
        ms += strtoul(p,NULL,10) * 1000;
        p += 2;
        if (*p == '.' || *p == ':') {
            digits = strspn(++p,"0123456789");
            if (!digits || digits > 3) continue;
            ms += strtoul(p,NULL,10) * (digits == 1 ? 100 : digits == 2 ? 10 : 1);
            p += digits;
        }
        if (*p++ != ']' || ms > UINT32_MAX || (out->count && ms < out->ms[out->count-1])) continue;
        while (p < end && isspace((unsigned char)*p)) ++p;
        while (end > p && isspace((unsigned char)end[-1])) --end;
        size_t len = end - p;
        if (!len) continue;
        if (len >= sizeof(out->text)-used) break;
        out->ms[out->count] = ms;
        out->offset[out->count++] = used;
        memcpy(out->text+used,p,len);
        used += len;
        out->text[used++] = 0;
    }
    return out->count > 0;
}

bool desk_hud_bridge_parse_netease_search_id(const char *json, char *song_id, size_t cap)
{
    cJSON *root = cJSON_Parse(json);
    const cJSON *id = FIELD(cJSON_GetArrayItem(FIELD(FIELD(root,"result"),"songs"),0),"id");
    bool ok = cJSON_IsNumber(id) && id->valuedouble >= 1 && id->valuedouble < 0x1p53 &&
              floor(id->valuedouble) == id->valuedouble;
    int len = ok ? snprintf(song_id, cap, "%.0f", id->valuedouble) : 0;
    cJSON_Delete(root);
    return len > 0 && (size_t)len < cap;
}

bool desk_hud_bridge_parse_netease_lyric(const char *json, desk_hud_lyrics_t *out)
{
    cJSON *root = cJSON_Parse(json);
    bool ok = desk_hud_bridge_parse_lrc(cJSON_GetStringValue(FIELD(FIELD(root,"lrc"),"lyric")),out);
    cJSON_Delete(root);
    return ok;
}

bool desk_hud_bridge_parse_lrclib_search(const char *json, desk_hud_lyrics_t *out)
{
    cJSON *root = cJSON_Parse(json);
    out->count = 0;
    const cJSON *item;
    if (cJSON_IsArray(root)) {
        cJSON_ArrayForEach(item, root) {
            if (desk_hud_bridge_parse_lrc(cJSON_GetStringValue(FIELD(item,"syncedLyrics")),out)) break;
        }
    }
    cJSON_Delete(root);
    return out->count > 0;
}
