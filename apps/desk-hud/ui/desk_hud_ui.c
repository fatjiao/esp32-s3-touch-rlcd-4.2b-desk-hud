#include "desk_hud_ui.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#ifndef DESK_HUD_FONT_CLOCK
#if LV_FONT_MONTSERRAT_48
#define DESK_HUD_FONT_CLOCK (&lv_font_montserrat_48)
#else
#define DESK_HUD_FONT_CLOCK LV_FONT_DEFAULT
#endif
#endif

#define PAGE_COUNT 6

static const char *const pages[] = {"HOME", "AI LIVE", "USAGE", "MARKET", "PC", "EXT IO"};
static const char *const tabs[] = {"1 HM", "2 AI", "3 US", "4 MK", "5 PC", "6 IO"};
static const char *const weekdays[] = {"MON", "TUE", "WED", "THU", "FRI", "SAT", "SUN"};

static struct {
    lv_obj_t *root, *view, *tiles[PAGE_COUNT], *nav[PAGE_COUNT], *page_tag, *pill, *wifi, *battery;
    lv_obj_t *clock, *seconds, *date, *outdoor, *indoor, *home_ai, *home_market;
    lv_obj_t *cards[2], *ai_names[2], *ai_states[2], *titles[2], *updates[2], *bridge;
    lv_obj_t *period, *tokens, *cost, *shares[2], *fills[2], *bars[7], *days[7];
    lv_obj_t *rows[DESK_HUD_MARKET_MAX], *symbols[DESK_HUD_MARKET_MAX];
    lv_obj_t *prices[DESK_HUD_MARKET_MAX], *changes[DESK_HUD_MARKET_MAX];
    lv_obj_t *overlay, *detail_title, *detail_price, *detail_range, *line;
    lv_obj_t *pc_value[3], *pc_fill[3], *uptime;
    lv_obj_t *io_buttons[DESK_HUD_EXT_IO_COUNT][4], *io_readings[DESK_HUD_EXT_IO_COUNT];
    desk_hud_ext_io_cb_t io_callback;
    lv_point_precise_t points[DESK_HUD_POINTS_MAX];
    desk_hud_snapshot_t data;
    uint8_t page, selected;
    bool month;
} ui;

static void invert(lv_obj_t *obj, bool inverted)
{
    lv_obj_set_style_bg_color(obj, inverted ? lv_color_black() : lv_color_white(), 0);
    lv_obj_set_style_text_color(obj, inverted ? lv_color_white() : lv_color_black(), 0);
}

static lv_obj_t *box(lv_obj_t *parent, int x, int y, int w, int h, int border)
{
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(obj, lv_color_black(), 0);
    lv_obj_set_style_border_width(obj, border, 0);
    lv_obj_set_style_border_post(obj, true, 0);
    invert(obj, false);
    return obj;
}

static lv_obj_t *label(lv_obj_t *parent, int x, int y, int w, const char *text)
{
    lv_obj_t *obj = lv_label_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_width(obj, w);
    lv_label_set_long_mode(obj, LV_LABEL_LONG_DOT);
    lv_label_set_text(obj, text);
    return obj;
}

static void click(lv_obj_t *obj, lv_event_cb_t callback, uintptr_t value)
{
    lv_obj_add_flag(obj, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(obj, callback, LV_EVENT_CLICKED, (void *)value);
}

static void hide(lv_obj_t *obj, bool hidden)
{
    if (hidden) lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_remove_flag(obj, LV_OBJ_FLAG_HIDDEN);
}

static const char *state_name(desk_hud_ai_state_t state)
{
    switch (state) {
        case DESK_HUD_RUNNING: return "RUNNING";
        case DESK_HUD_WAIT_INPUT: return "WAIT INPUT";
        case DESK_HUD_DONE: return "DONE";
        default: return "IDLE";
    }
}

static bool active(desk_hud_ai_state_t state)
{
    return state == DESK_HUD_RUNNING || state == DESK_HUD_WAIT_INPUT;
}

static void title_text(lv_obj_t *obj, const char *title)
{
#ifdef DESK_HUD_FONT_CN
    lv_label_set_text(obj, title);
#else
    char ascii[121];
    size_t out = 0;
    for (size_t i = 0; title[i] && out < sizeof(ascii) - 1; i++) {
        unsigned char ch = (unsigned char)title[i];
        if (ch < 128) ascii[out++] = (char)ch;
        else if ((ch & 0xc0) != 0x80) ascii[out++] = '?';
    }
    ascii[out] = '\0';
    lv_label_set_text(obj, ascii);
#endif
}

static void render_home(void)
{
    const desk_hud_snapshot_t *d = &ui.data;
    const char *time = d->clock.time[0] ? d->clock.time : "--:--:--";
    lv_label_set_text_fmt(ui.clock, "%.5s", time);
    lv_label_set_text(ui.seconds, strlen(time) == 8 ? time + 6 : "--");
    lv_label_set_text_fmt(ui.date, "%s   %s", d->clock.date[0] ? d->clock.date : "----/--/--",
                          d->clock.weekday < 7 && d->clock.date[0] ? weekdays[d->clock.weekday] : "");
#ifdef DESK_HUD_FONT_CN
    const char *city = d->weather.city_zh[0] ? d->weather.city_zh : d->weather.city;
#else
    const char *city = d->weather.city;
#endif
    if (d->weather.valid) {
        lv_label_set_text_fmt(ui.outdoor, "OUTDOOR %s\n%.1f C  %s\n%.0f to %.0f C\nRH %.0f%%%s",
                              city, d->weather.temp_c, d->weather.condition,
                              d->weather.low_c, d->weather.high_c, d->weather.humidity_pct,
                              d->weather.stale ? " CACHE" : "");
    } else lv_label_set_text_fmt(ui.outdoor, "OUTDOOR %s\n-- C\nRH --%%", city);
    if (d->indoor.valid) {
        lv_label_set_text_fmt(ui.indoor, "INDOOR SHTC3\n%.1f C\nRH %.0f%%",
                              d->indoor.temp_c, d->indoor.humidity_pct);
    } else lv_label_set_text(ui.indoor, "INDOOR SHTC3\n-- C\nRH --%");
    char ticker[80] = "";
    size_t used = 0;
    unsigned shown = 0;
    for (unsigned pass = 0; pass < 2 && shown < 2; pass++) {
        for (unsigned i = 0; i < d->market_count && i < DESK_HUD_MARKET_MAX && shown < 2; i++) {
            const desk_hud_quote_t *q = &d->market[i];
            if (!q->valid || q->stale != (pass == 1)) continue;
            used += (size_t)snprintf(ticker + used, sizeof(ticker) - used, "%s%s %+.2f%%%s",
                                     shown ? "\n" : "", q->symbol, q->change_pct, q->stale ? " *" : "");
            shown++;
        }
    }
    lv_label_set_text(ui.home_market, shown ? ticker : "WATCHLIST >\nQuotes unavailable");
}

static void render_ai(void)
{
    const desk_hud_snapshot_t *d = &ui.data;
    const desk_hud_ai_agent_t *agents[] = {&d->ai_status.codex, &d->ai_status.antigravity};
    unsigned lead = agents[1]->state == DESK_HUD_WAIT_INPUT ||
                    (!active(agents[0]->state) && agents[1]->state != DESK_HUD_IDLE);
    const char *names[] = {"CODEX", "ANTIGRAVITY"};
    for (unsigned i = 0; i < 2; i++) {
        const desk_hud_ai_agent_t *agent = agents[i];
        bool highlighted = active(agent->state);
        invert(ui.cards[i], highlighted);
        lv_color_t text_color = highlighted ? lv_color_white() : lv_color_black();
        lv_obj_set_style_text_color(ui.ai_names[i], text_color, 0);
        lv_obj_set_style_text_color(ui.ai_states[i], text_color, 0);
        lv_obj_set_style_text_color(ui.titles[i], text_color, 0);
        lv_obj_set_style_text_color(ui.updates[i], text_color, 0);
        lv_label_set_text(ui.ai_states[i], state_name(agent->state));
        title_text(ui.titles[i], agent->title[0] ? agent->title : "No task reported");
        uint64_t age = d->clock.unix_time > agent->updated_at ? d->clock.unix_time - agent->updated_at : 0;
        if (agent->updated_at) {
            lv_label_set_text_fmt(ui.updates[i], "Updated %" PRIu64 "s ago  %s", age, agent->source);
        } else lv_label_set_text(ui.updates[i], "--");
    }
    lv_label_set_text_fmt(ui.pill, "%s %s", names[lead], state_name(agents[lead]->state));
    invert(ui.pill, active(agents[lead]->state));
    lv_label_set_text_fmt(ui.home_ai, "AI STATUS >\n%s %s", names[lead], state_name(agents[lead]->state));
    lv_label_set_text(ui.bridge, d->bridge_online ? "PC Bridge ONLINE" : "PC Bridge OFFLINE");
}

static void render_usage(void)
{
    const desk_hud_usage_t *usage = &ui.data.ai_usage;
    const desk_hud_usage_total_t *total = ui.month ? &usage->month : &usage->today;
    lv_label_set_text(ui.period, ui.month ? "MONTH / tap for TODAY" : "TODAY / tap for MONTH");
    if (total->tokens >= 1000000) {
        lv_label_set_text_fmt(ui.tokens, "%.2fM tok", (double)total->tokens / 1000000);
    } else lv_label_set_text_fmt(ui.tokens, "%" PRIu64 " tok", total->tokens);
    lv_label_set_text_fmt(ui.cost, "$%.2f USD", total->cost_usd);
    unsigned shares[] = {total->codex_pct, total->antigravity_pct};
    const char *names[] = {"CODEX", "ANTIGRAVITY"};
    for (unsigned i = 0; i < 2; i++) {
        unsigned pct = shares[i] <= 100 ? shares[i] : 100;
        lv_label_set_text_fmt(ui.shares[i], "%s   %u%%", names[i], pct);
        lv_obj_set_width(ui.fills[i], 166 * pct / 100);
        hide(ui.fills[i], pct == 0);
    }
    uint64_t peak = 0;
    for (unsigned i = 0; i < 7; i++) {
        if (usage->week[i].tokens > peak) peak = usage->week[i].tokens;
    }
    for (unsigned i = 0; i < 7; i++) {
        int height = peak ? (int)(76.0 * (double)usage->week[i].tokens / (double)peak) : 0;
        lv_obj_set_height(ui.bars[i], height);
        lv_obj_set_y(ui.bars[i], 103 - height);
        hide(ui.bars[i], height == 0);
        lv_label_set_text(ui.days[i], usage->week[i].date[0] ? usage->week[i].date + 5 : "--");
    }
}

static void render_detail(void)
{
    if (ui.selected >= ui.data.market_count || ui.selected >= DESK_HUD_MARKET_MAX) {
        hide(ui.overlay, true);
        return;
    }
    const desk_hud_quote_t *quote = &ui.data.market[ui.selected];
    lv_label_set_text_fmt(ui.detail_title, "%s%s", quote->symbol, quote->stale ? "  (STALE)" : "");
    if (quote->valid) {
        lv_label_set_text_fmt(ui.detail_price, "%.2f   %+.2f%%", quote->price, quote->change_pct);
    } else lv_label_set_text(ui.detail_price, "--");
    unsigned count = quote->point_count;
    if (count < 2 || count > DESK_HUD_POINTS_MAX) {
        hide(ui.line, true);
        lv_label_set_text(ui.detail_range, "Intraday data unavailable");
        return;
    }
    float low = quote->points[0], high = low;
    for (unsigned i = 1; i < count; i++) {
        if (quote->points[i] < low) low = quote->points[i];
        if (quote->points[i] > high) high = quote->points[i];
    }
    for (unsigned i = 0; i < count; i++) {
        ui.points[i].x = 10 + (350 * i / (count - 1));
        ui.points[i].y = high > low ? 116 - (int)(105 * (quote->points[i] - low) / (high - low)) : 64;
    }
    lv_line_set_points(ui.line, ui.points, count);
    hide(ui.line, false);
    lv_label_set_text_fmt(ui.detail_range, "Range %.2f - %.2f", low, high);
}

static void render_market(void)
{
    int pitch = ui.data.market_count == DESK_HUD_MARKET_MAX ? 29 : 31;
    for (unsigned i = 0; i < DESK_HUD_MARKET_MAX; i++) {
        const desk_hud_quote_t *q = &ui.data.market[i];
        hide(ui.rows[i], i >= ui.data.market_count);
        lv_obj_set_y(ui.rows[i], 18 + (int)i * pitch);
        lv_label_set_text_fmt(ui.symbols[i], "%s%s", q->symbol, q->stale ? " *" : "");
        if (q->valid) {
            lv_label_set_text_fmt(ui.prices[i], "%.2f", q->price);
            lv_label_set_text_fmt(ui.changes[i], "%+.2f%%", q->change_pct);
        } else {
            lv_label_set_text(ui.prices[i], "--");
            lv_label_set_text(ui.changes[i], "--");
        }
        invert(ui.changes[i], q->valid && q->change_pct > 0);
    }
    if (!lv_obj_has_flag(ui.overlay, LV_OBJ_FLAG_HIDDEN)) render_detail();
}

static void render_pc(void)
{
    const desk_hud_pc_stats_t *pc = &ui.data.pc;
    const float values[] = {pc->cpu_pct, pc->mem_pct, pc->disk_pct};
    const bool valid[] = {pc->cpu_valid, pc->mem_valid, pc->disk_valid};
    for (unsigned i = 0; i < 3; i++) {
        float pct = values[i] < 0 ? 0 : values[i] > 100 ? 100 : values[i];
        lv_obj_set_width(ui.pc_fill[i], (int)(3.56f * pct + 0.5f));
        hide(ui.pc_fill[i], !valid[i] || pct < 0.15f);
        if (!valid[i]) lv_label_set_text(ui.pc_value[i], "--");
    }
    if (valid[0]) lv_label_set_text_fmt(ui.pc_value[0], "%.1f%%", pc->cpu_pct);
    if (valid[1]) lv_label_set_text_fmt(ui.pc_value[1], "%.1f%%   %.1f/%.1f GB",
                                       pc->mem_pct, pc->mem_used_gb, pc->mem_total_gb);
    if (valid[2]) lv_label_set_text_fmt(ui.pc_value[2], "%.1f%%   %.1f GB free",
                                       pc->disk_pct, pc->disk_free_gb);
    if (pc->uptime_valid) {
        lv_label_set_text_fmt(ui.uptime, "UPTIME   %" PRIu64 "h %02" PRIu64 "m",
                              pc->uptime_min / 60, pc->uptime_min % 60);
    } else lv_label_set_text(ui.uptime, "UPTIME   --");
}

static void render_io_row(unsigned row)
{
    const desk_hud_ext_io_t *io = &ui.data.ext_io[row];
    for (unsigned mode = 0; mode < 4; mode++) {
        invert(ui.io_buttons[row][mode], mode == io->mode);
    }
    lv_obj_t *reading = ui.io_readings[row];
    switch (io->mode) {
        case DESK_HUD_IO_HIGH: lv_label_set_text(reading, "3.3V"); break;
        case DESK_HUD_IO_ADC:
            if (io->adc_valid) lv_label_set_text_fmt(reading, "%u mV", (unsigned)io->adc_mv);
            else lv_label_set_text(reading, "-- mV");
            break;
        case DESK_HUD_IO_PWM:
            lv_label_set_text_fmt(reading, "%u%%", (unsigned)io->pwm_duty_pct);
            break;
        default: lv_label_set_text(reading, "0V"); break;
    }
}

static void select_io(lv_event_t *event)
{
    uintptr_t index = (uintptr_t)lv_event_get_user_data(event);
    unsigned row = index / 4;
    desk_hud_io_mode_t mode = index % 4;
    desk_hud_ext_io_t *io = &ui.data.ext_io[row];
    if (mode == io->mode && mode != DESK_HUD_IO_PWM) return;
    uint8_t duty = 0;
    if (mode == DESK_HUD_IO_PWM) {
        duty = io->mode == mode ? (io->pwm_duty_pct == 75 ? 25 : io->pwm_duty_pct + 25) : 50;
    }
    if (ui.io_callback) ui.io_callback(desk_hud_ext_pins[row], mode, duty);
    *io = (desk_hud_ext_io_t){.mode = mode, .pwm_duty_pct = duty};
    render_io_row(row);
}

static void page_marker(uint8_t page)
{
    ui.page = page;
    lv_label_set_text(ui.page_tag, pages[page]);
    for (unsigned i = 0; i < PAGE_COUNT; i++) invert(ui.nav[i], i == page);
    hide(ui.overlay, true);
}

static void tile_changed(lv_event_t *event)
{
    (void)event;
    lv_obj_t *tile = lv_tileview_get_tile_active(ui.view);
    for (uint8_t i = 0; i < PAGE_COUNT; i++) {
        if (tile == ui.tiles[i]) page_marker(i);
    }
}

static void jump(lv_event_t *event)
{
    desk_hud_ui_set_page((uintptr_t)lv_event_get_user_data(event));
}

static void toggle_period(lv_event_t *event)
{
    (void)event;
    ui.month = !ui.month;
    render_usage();
}

static void open_quote(lv_event_t *event)
{
    ui.selected = (uintptr_t)lv_event_get_user_data(event);
    hide(ui.overlay, false);
    render_detail();
}

static void close_quote(lv_event_t *event)
{
    (void)event;
    hide(ui.overlay, true);
}

static void build_home(lv_obj_t *tile)
{
    lv_obj_t *clock = box(tile, 10, 8, 222, 186, 2);
    label(clock, 8, 8, 196, "WORK DESK HUD");
    ui.clock = label(clock, 8, 64, 202, "");
    lv_obj_set_style_text_font(ui.clock, DESK_HUD_FONT_CLOCK, 0);
    ui.seconds = label(clock, 181, 111, 28, "");
    box(clock, 8, 150, 202, 2, 1);
    ui.date = label(clock, 8, 158, 202, "");
    lv_obj_t *env = box(tile, 240, 8, 150, 186, 2);
    ui.outdoor = label(env, 8, 7, 132, "");
    box(env, 8, 98, 130, 2, 1);
    ui.indoor = label(env, 8, 107, 132, "");
#ifdef DESK_HUD_FONT_CN
    lv_obj_set_style_text_font(ui.outdoor, DESK_HUD_FONT_CN, 0);
#endif
    lv_obj_t *ai = box(tile, 10, 200, 186, 44, 2);
    lv_obj_t *market = box(tile, 204, 200, 186, 44, 2);
    ui.home_ai = label(ai, 7, 5, 172, "");
    ui.home_market = label(market, 7, 5, 172, "");
    click(ai, jump, 1);
    click(market, jump, 3);
}

static void build_ai(lv_obj_t *tile)
{
    const char *names[] = {"CODEX", "ANTIGRAVITY"};
    for (unsigned i = 0; i < 2; i++) {
        lv_obj_t *card = ui.cards[i] = box(tile, 10, 8 + 91 * i, 380, 85, 2);
        ui.ai_names[i] = label(card, 9, 8, 220, names[i]);
        ui.ai_states[i] = label(card, 240, 8, 128, "");
        lv_obj_set_style_text_align(ui.ai_states[i], LV_TEXT_ALIGN_RIGHT, 0);
        ui.titles[i] = label(card, 9, 33, 356, "");
#ifdef DESK_HUD_FONT_CN
        lv_obj_set_style_text_font(ui.titles[i], DESK_HUD_FONT_CN, 0);
#endif
        ui.updates[i] = label(card, 9, 58, 356, "");
    }
    ui.bridge = label(box(tile, 10, 191, 380, 35, 2), 9, 8, 356, "");
}

static void build_usage(lv_obj_t *tile)
{
    lv_obj_t *total = box(tile, 10, 8, 186, 83, 2);
    click(total, toggle_period, 0);
    ui.period = label(total, 7, 6, 171, "");
    ui.tokens = label(total, 7, 31, 171, "");
    ui.cost = label(total, 7, 56, 171, "");
    lv_obj_t *shares = box(tile, 204, 8, 186, 83, 2);
    for (unsigned i = 0; i < 2; i++) {
        ui.shares[i] = label(shares, 7, 5 + i * 36, 171, "");
        lv_obj_t *track = box(shares, 7, 23 + i * 36, 170, 11, 1);
        ui.fills[i] = box(track, 2, 2, 0, 7, 0);
        invert(ui.fills[i], true);
    }
    lv_obj_t *chart = box(tile, 10, 97, 380, 147, 2);
    label(chart, 9, 7, 360, "LAST 7 DAYS / ccusage");
    box(chart, 9, 103, 360, 1, 1);
    for (unsigned i = 0; i < 7; i++) {
        ui.bars[i] = box(chart, 12 + 51 * i, 103, 44, 0, 0);
        invert(ui.bars[i], true);
        ui.days[i] = label(chart, 11 + 51 * i, 116, 49, "");
        lv_obj_set_style_text_align(ui.days[i], LV_TEXT_ALIGN_CENTER, 0);
    }
}

static void build_market(lv_obj_t *tile)
{
    label(tile, 10, 0, 380, "WATCHLIST   * STALE   TAP FOR INTRADAY");
    for (unsigned i = 0; i < DESK_HUD_MARKET_MAX; i++) {
        lv_obj_t *row = ui.rows[i] = box(tile, 10, 18 + i * 29, 380, 27, 2);
        ui.symbols[i] = label(row, 8, 4, 133, "");
        ui.prices[i] = label(row, 141, 4, 121, "");
        ui.changes[i] = label(row, 271, 3, 99, "");
        lv_obj_set_style_text_align(ui.changes[i], LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_bg_opa(ui.changes[i], LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(ui.changes[i], 1, 0);
        lv_obj_set_style_border_color(ui.changes[i], lv_color_black(), 0);
        click(row, open_quote, i);
    }
    ui.overlay = box(ui.root, 0, 28, 400, 250, 0);
    lv_obj_add_flag(ui.overlay, LV_OBJ_FLAG_CLICKABLE);
    ui.detail_title = label(ui.overlay, 10, 11, 380, "");
    ui.detail_price = label(ui.overlay, 10, 40, 380, "");
    lv_obj_t *frame = box(ui.overlay, 10, 68, 380, 132, 2);
    ui.line = lv_line_create(frame);
    lv_obj_set_style_line_color(ui.line, lv_color_black(), 0);
    lv_obj_set_style_line_width(ui.line, 2, 0);
    ui.detail_range = label(ui.overlay, 10, 220, 266, "");
    lv_obj_t *close = box(ui.overlay, 286, 210, 104, 32, 1);
    invert(close, true);
    lv_obj_t *caption = label(close, 9, 7, 88, "CLOSE");
    lv_obj_set_style_text_color(caption, lv_color_white(), 0);
    click(close, close_quote, 0);
    hide(ui.overlay, true);
}

static void build_pc(lv_obj_t *tile)
{
    const char *names[] = {"CPU", "MEMORY", "C: DRIVE"};
    for (unsigned i = 0; i < 3; i++) {
        lv_obj_t *row = box(tile, 10, 8 + 60 * i, 380, 54, 2);
        label(row, 9, 5, 105, names[i]);
        ui.pc_value[i] = label(row, 114, 5, 255, "");
        lv_obj_set_style_text_align(ui.pc_value[i], LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_t *track = box(row, 9, 27, 362, 19, 2);
        ui.pc_fill[i] = box(track, 3, 3, 0, 13, 0);
        invert(ui.pc_fill[i], true);
    }
    ui.uptime = label(box(tile, 10, 188, 380, 56, 2), 9, 19, 360, "");
}

static void build_io(lv_obj_t *tile)
{
    const char *modes[] = {"LOW", "HIGH", "ADC", "PWM"};
    for (unsigned row = 0; row < DESK_HUD_EXT_IO_COUNT; row++) {
        lv_obj_t *card = box(tile, 10, 8 + 60 * row, 380, 54, 2);
        lv_obj_t *name = label(card, 7, 18, 46, "");
        lv_label_set_text_fmt(name, "IO%u", (unsigned)desk_hud_ext_pins[row]);
        for (unsigned mode = 0; mode < 4; mode++) {
            bool disabled = desk_hud_ext_pins[row] == 17 && mode == DESK_HUD_IO_ADC;
            lv_obj_t *button = box(card, 54 + 61 * mode, 8, 57, 38, 1);
            lv_obj_t *caption = label(button, 1, disabled ? 12 : 9, 55, disabled ? "NO ADC" : modes[mode]);
#if LV_FONT_MONTSERRAT_16
            if (!disabled) lv_obj_set_style_text_font(caption, &lv_font_montserrat_16, 0);
#endif
#if LV_FONT_MONTSERRAT_12
            if (disabled) lv_obj_set_style_text_font(caption, &lv_font_montserrat_12, 0);
#endif
            lv_obj_set_style_text_align(caption, LV_TEXT_ALIGN_CENTER, 0);
            ui.io_buttons[row][mode] = button;
            if (!disabled) click(button, select_io, row * 4 + mode);
        }
        ui.io_readings[row] = label(card, 300, 18, 70, "");
        lv_obj_set_style_text_align(ui.io_readings[row], LV_TEXT_ALIGN_RIGHT, 0);
    }
}

static void root_deleted(lv_event_t *event)
{
    (void)event;
    memset(&ui, 0, sizeof(ui));
}

void desk_hud_ui_init(lv_obj_t *parent)
{
    if (!parent) return;
    if (ui.root) lv_obj_delete(ui.root);
    ui.root = box(parent, 0, 0, 400, 300, 0);
    lv_obj_add_event_cb(ui.root, root_deleted, LV_EVENT_DELETE, NULL);
    lv_obj_set_style_text_font(ui.root, LV_FONT_DEFAULT, 0);
    lv_obj_t *tag_box = box(ui.root, 6, 3, 74, 20, 0);
    invert(tag_box, true);
    ui.page_tag = label(tag_box, 2, 1, 70, "");
    lv_obj_set_style_text_align(ui.page_tag, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(ui.page_tag, lv_color_white(), 0);
#if LV_FONT_MONTSERRAT_16
    lv_obj_set_style_text_font(ui.page_tag, &lv_font_montserrat_16, 0);
#endif
    ui.pill = label(ui.root, 84, 3, 160, "");
    lv_obj_set_height(ui.pill, 20);
    lv_label_set_long_mode(ui.pill, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_pad_hor(ui.pill, 4, 0);
    lv_obj_set_style_pad_top(ui.pill, 2, 0);
    lv_obj_set_style_border_width(ui.pill, 1, 0);
    lv_obj_set_style_border_color(ui.pill, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(ui.pill, LV_OPA_COVER, 0);
    click(ui.pill, jump, 1);
    ui.wifi = label(ui.root, 248, 5, 76, "");
    lv_obj_set_height(ui.wifi, 18);
    lv_label_set_long_mode(ui.wifi, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_align(ui.wifi, LV_TEXT_ALIGN_RIGHT, 0);
    ui.battery = label(ui.root, 326, 5, 68, "");
    lv_obj_set_height(ui.battery, 18);
    lv_label_set_long_mode(ui.battery, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_align(ui.battery, LV_TEXT_ALIGN_RIGHT, 0);
    box(ui.root, 0, 26, 400, 2, 1);

    ui.view = lv_tileview_create(ui.root);
    lv_obj_set_pos(ui.view, 0, 28);
    lv_obj_set_size(ui.view, 400, 250);
    lv_obj_set_style_bg_color(ui.view, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(ui.view, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(ui.view, 0, 0);
    lv_obj_set_style_pad_all(ui.view, 0, 0);
    lv_obj_set_style_radius(ui.view, 0, 0);
    lv_obj_set_scrollbar_mode(ui.view, LV_SCROLLBAR_MODE_OFF);
    for (unsigned i = 0; i < PAGE_COUNT; i++) {
        lv_dir_t dirs = i == 0 ? LV_DIR_RIGHT : i == PAGE_COUNT - 1 ? LV_DIR_LEFT : LV_DIR_HOR;
        ui.tiles[i] = lv_tileview_add_tile(ui.view, i, 0, dirs);
        lv_obj_set_style_bg_color(ui.tiles[i], lv_color_white(), 0);
        lv_obj_set_style_bg_opa(ui.tiles[i], LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(ui.tiles[i], 0, 0);
        lv_obj_set_style_pad_all(ui.tiles[i], 0, 0);
        lv_obj_set_style_radius(ui.tiles[i], 0, 0);
        lv_obj_remove_flag(ui.tiles[i], LV_OBJ_FLAG_SCROLLABLE);
    }
    build_home(ui.tiles[0]);
    build_ai(ui.tiles[1]);
    build_usage(ui.tiles[2]);
    build_market(ui.tiles[3]);
    build_pc(ui.tiles[4]);
    build_io(ui.tiles[5]);
    box(ui.root, 0, 278, 400, 2, 1);
    for (unsigned i = 0; i < PAGE_COUNT; i++) {
        ui.nav[i] = label(ui.root, 2 + 66 * i, 280, 64, tabs[i]);
        lv_obj_set_height(ui.nav[i], 19);
        lv_obj_set_style_pad_top(ui.nav[i], 1, 0);
        lv_obj_set_style_bg_opa(ui.nav[i], LV_OPA_COVER, 0);
        lv_obj_set_style_text_align(ui.nav[i], LV_TEXT_ALIGN_CENTER, 0);
#if LV_FONT_MONTSERRAT_16
        lv_obj_set_style_text_font(ui.nav[i], &lv_font_montserrat_16, 0);
#endif
        click(ui.nav[i], jump, i);
    }
    lv_obj_add_event_cb(ui.view, tile_changed, LV_EVENT_VALUE_CHANGED, NULL);
    desk_hud_ui_set_page(0);
    desk_hud_ui_update(&ui.data);
}

void desk_hud_ui_update(const desk_hud_snapshot_t *data)
{
    if (!ui.root || !data) return;
    if (data != &ui.data) ui.data = *data;
    lv_label_set_text(ui.wifi, !data->device.wifi_valid ? "WiFi --" :
                      data->device.wifi_connected ? "WiFi OK" : "WiFi OFF");
    if (data->device.battery_valid) {
        lv_label_set_text_fmt(ui.battery, "BAT %u%%", (unsigned)data->device.battery_pct);
    } else lv_label_set_text(ui.battery, "BAT --");
    render_home();
    render_ai();
    render_usage();
    render_market();
    render_pc();
    for (unsigned i = 0; i < DESK_HUD_EXT_IO_COUNT; i++) render_io_row(i);
}

void desk_hud_ui_set_page(uint8_t page)
{
    if (!ui.root || page >= PAGE_COUNT) return;
    lv_obj_update_layout(ui.view);
    lv_tileview_set_tile_by_index(ui.view, page, 0, LV_ANIM_OFF);
    page_marker(page);
}

void desk_hud_ui_next_page(void)
{
    desk_hud_ui_set_page((ui.page + 1) % PAGE_COUNT);
}

uint8_t desk_hud_ui_get_page(void)
{
    return ui.page;
}

void desk_hud_ui_set_ext_io_cb(desk_hud_ext_io_cb_t callback)
{
    ui.io_callback = callback;
}
