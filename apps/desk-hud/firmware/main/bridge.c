#include "bridge.h"

#include <float.h>
#include <math.h>
#include <string.h>

#include "cJSON.h"

#define FIELD(object, key) cJSON_GetObjectItemCaseSensitive((object), (key))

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

static uint64_t count(const cJSON *value)
{
    double n = number(value);
    return n >= 0 && n < 0x1p64 ? (uint64_t)n : 0;
}

static uint8_t percent(const cJSON *value)
{
    double n = number(value);
    return n >= 0 && n <= 100 ? (uint8_t)n : 0;
}

static void copy_string(char *out, size_t capacity, const cJSON *value)
{
    const char *src = cJSON_GetStringValue(value);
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

static void read_usage(const cJSON *data, desk_hud_usage_t *out)
{
    read_total(FIELD(data, "today"), &out->today);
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
