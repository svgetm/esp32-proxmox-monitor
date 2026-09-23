#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_io_spi.h"
#include "esp_log.h"
#include "lvgl.h"
#include "src/font/lv_font_fmt_txt.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "display.h"

#define W 320
#define H 172
#define PANEL_W 172
#define PANEL_H 320
static const char *TAG = "display";
static uint16_t fb[W * H] __attribute__((aligned(4)));
static esp_lcd_panel_io_handle_t panel_io;
static SemaphoreHandle_t transfer_done;
static int brightness_percent = 50;
static bool backlight_ready;
static bool display_awake;
static lv_obj_t *cpu_chart;
static lv_obj_t *ram_chart;
static lv_obj_t *cpu_value;
static lv_obj_t *ram_value;
static lv_obj_t *storage_value;
static lv_obj_t *network_chart;
static lv_display_t *chart_display;
static lv_display_t *storage_display;
static lv_display_t *network_display;
static lv_chart_series_t *cpu_series;
static lv_chart_series_t *ram_series;
static lv_chart_series_t *rx_series;
static lv_chart_series_t *tx_series;
static bool charts_ready;
static bool storage_text_ready;
static bool network_chart_ready;
static uint32_t chart_version;
static uint8_t chart_draw_buffer[280 * 12 * 2] __attribute__((aligned(4)));
static uint8_t storage_draw_buffer[280 * 10 * 2] __attribute__((aligned(4)));
static uint8_t network_draw_buffer[280 * 8 * 2] __attribute__((aligned(4)));

static bool on_color_done(esp_lcd_panel_io_handle_t io,
                          esp_lcd_panel_io_event_data_t *event, void *user_ctx)
{
    BaseType_t wake = pdFALSE;
    xSemaphoreGiveFromISR(transfer_done, &wake);
    return wake == pdTRUE;
}

static void put_pixel(uint16_t *pixels, int x, int y, uint16_t color)
{
    if (x < 0 || x >= W || y < 0 || y >= H) return;
    pixels[(PANEL_H - 1 - x) * PANEL_W + y] = color;
}

static const lv_font_t *ui_font(int scale)
{
    if (scale >= 6) return &lv_font_montserrat_40;
    if (scale >= 4) return &lv_font_montserrat_28;
    if (scale >= 3) return &lv_font_montserrat_20;
    return &lv_font_montserrat_14;
}

static int text_width(const char *text, const lv_font_t *font)
{
    int width = 0;
    for (const unsigned char *p = (const unsigned char *)text; *p; ++p)
        width += lv_font_get_glyph_width(font, *p, p[1]);
    return width;
}

static void blend_glyph_pixel(uint16_t *pixels, int x, int y,
                              uint16_t foreground, uint8_t coverage)
{
    if (!coverage || x < 0 || x >= W || y < 0 || y >= H) return;
    size_t index = (PANEL_H - 1 - x) * PANEL_W + y;
    uint16_t background = __builtin_bswap16(pixels[index]);
    int inverse = 15 - coverage;
    uint16_t red = (((background >> 11) & 31) * inverse +
                    ((foreground >> 11) & 31) * coverage + 7) / 15;
    uint16_t green = (((background >> 5) & 63) * inverse +
                      ((foreground >> 5) & 63) * coverage + 7) / 15;
    uint16_t blue = ((background & 31) * inverse +
                     (foreground & 31) * coverage + 7) / 15;
    pixels[index] = __builtin_bswap16((red << 11) | (green << 5) | blue);
}

static void draw_font_text(uint16_t *pixels, int x, int y, const char *text,
                           const lv_font_t *font, uint16_t color)
{
    for (const unsigned char *p = (const unsigned char *)text; *p; ++p) {
        lv_font_glyph_dsc_t glyph;
        if (!lv_font_get_glyph_dsc(font, &glyph, *p, p[1])) continue;
        if (glyph.box_w && glyph.box_h && glyph.format == LV_FONT_GLYPH_FORMAT_A4) {
            const lv_font_fmt_txt_dsc_t *font_data = glyph.resolved_font->dsc;
            const lv_font_fmt_txt_glyph_dsc_t *glyph_data =
                &font_data->glyph_dsc[glyph.gid.index];
            const uint8_t *bitmap = font_data->glyph_bitmap + glyph_data->bitmap_index;
            int left = x + glyph.ofs_x;
            int top = y + font->line_height - font->base_line - glyph.box_h - glyph.ofs_y;
            for (int row = 0; row < glyph.box_h; ++row) {
                for (int col = 0; col < glyph.box_w; ++col) {
                    int pixel = row * glyph.box_w + col;
                    uint8_t packed = bitmap[pixel / 2];
                    uint8_t coverage = pixel & 1 ? packed & 15 : packed >> 4;
                    blend_glyph_pixel(pixels, left + col, top + row, color, coverage);
                }
            }
        }
        x += glyph.adv_w;
    }
}

static void chart_flush(lv_display_t *disp, const lv_area_t *area, uint8_t *pixels)
{
    const uint16_t *source = (const uint16_t *)pixels;
    int width = area->x2 - area->x1 + 1;
    bool storage = disp == storage_display;
    bool network = disp == network_display;
    for (int y = area->y1; y <= area->y2; ++y) {
        if (!storage && !network && y < 25) continue;
        for (int x = area->x1; x <= area->x2; ++x) {
            if (!storage && !network && x >= 124 && x < 156) continue;
            uint16_t color = source[(y - area->y1) * width + x - area->x1];
            put_pixel(fb, 20 + x, (storage ? 55 : network ? 103 : 49) + y,
                      __builtin_bswap16(color));
        }
    }
    lv_display_flush_ready(disp);
}

static lv_obj_t *create_metric_label(lv_obj_t *parent, int x, int y, int width,
                                      uint32_t color, const char *initial)
{
    lv_obj_t *label = lv_label_create(parent);
    if (!label) return NULL;
    lv_obj_set_pos(label, x, y);
    lv_obj_set_width(label, width);
    lv_obj_set_style_text_font(label, &lv_font_montserrat_32, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(label, initial);
    return label;
}

static lv_obj_t *create_chart(lv_obj_t *parent, int x, uint32_t rgb888,
                              lv_chart_series_t **series)
{
    lv_obj_t *chart = lv_chart_create(parent);
    if (!chart) return NULL;
    lv_obj_set_pos(chart, x, 63);
    lv_obj_set_size(chart, 124, 32);
    lv_obj_set_style_bg_color(chart, lv_color_hex(0x101418), 0);
    lv_obj_set_style_border_width(chart, 0, 0);
    lv_obj_set_style_radius(chart, 0, 0);
    lv_obj_set_style_pad_all(chart, 0, 0);
    lv_obj_set_style_line_width(chart, 2, LV_PART_ITEMS);
    lv_obj_set_style_size(chart, 0, 0, LV_PART_INDICATOR);
    lv_chart_set_type(chart, LV_CHART_TYPE_LINE);
    lv_chart_set_point_count(chart, 24);
    lv_chart_set_range(chart, LV_CHART_AXIS_PRIMARY_Y, 0, 100);
    lv_chart_set_div_line_count(chart, 3, 0);
    lv_obj_set_style_line_color(chart, lv_color_hex(0x33404a), LV_PART_MAIN);
    lv_chart_set_update_mode(chart, LV_CHART_UPDATE_MODE_SHIFT);
    *series = lv_chart_add_series(chart, lv_color_hex(rgb888), LV_CHART_AXIS_PRIMARY_Y);
    if (!*series) return NULL;
    lv_chart_set_all_value(chart, *series, 0);
    return chart;
}

static void charts_init(void)
{
    lv_init();
    chart_display = lv_display_create(280, 96);
    if (!chart_display) return;
    lv_display_set_color_format(chart_display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_flush_cb(chart_display, chart_flush);
    lv_display_set_buffers(chart_display, chart_draw_buffer, NULL,
                           sizeof(chart_draw_buffer), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_obj_t *screen = lv_display_get_screen_active(chart_display);
    lv_obj_set_style_bg_color(screen, lv_color_hex(0x101418), 0);
    lv_obj_set_style_border_width(screen, 0, 0);
    lv_obj_set_style_pad_all(screen, 0, 0);
    lv_obj_remove_flag(screen, LV_OBJ_FLAG_SCROLLABLE);
    cpu_value = create_metric_label(screen, 0, 26, 124, 0xffffff, "--%");
    ram_value = create_metric_label(screen, 156, 26, 124, 0xffffff, "--%");
    cpu_chart = create_chart(screen, 0, 0x00df80, &cpu_series);
    ram_chart = create_chart(screen, 156, 0x00c8ef, &ram_series);
    charts_ready = cpu_chart && ram_chart && cpu_value && ram_value;
    if (!charts_ready) ESP_LOGE(TAG, "LVGL charts unavailable");
    else ESP_LOGI(TAG, "LVGL CPU/RAM charts ready");

    storage_display = lv_display_create(280, 44);
    if (!storage_display) return;
    lv_display_set_color_format(storage_display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_flush_cb(storage_display, chart_flush);
    lv_display_set_buffers(storage_display, storage_draw_buffer, NULL,
                           sizeof(storage_draw_buffer), LV_DISPLAY_RENDER_MODE_PARTIAL);
    screen = lv_display_get_screen_active(storage_display);
    lv_obj_set_style_bg_color(screen, lv_color_hex(0x101418), 0);
    lv_obj_set_style_pad_all(screen, 0, 0);
    storage_value = create_metric_label(screen, 0, 2, 280, 0xffa400, "--%");
    storage_text_ready = storage_value != NULL;
    if (!storage_text_ready) ESP_LOGE(TAG, "LVGL storage label unavailable");

    network_display = lv_display_create(280, 43);
    if (!network_display) return;
    lv_display_set_color_format(network_display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_flush_cb(network_display, chart_flush);
    lv_display_set_buffers(network_display, network_draw_buffer, NULL,
                           sizeof(network_draw_buffer), LV_DISPLAY_RENDER_MODE_PARTIAL);
    screen = lv_display_get_screen_active(network_display);
    lv_obj_set_style_bg_color(screen, lv_color_hex(0x101418), 0);
    lv_obj_set_style_pad_all(screen, 0, 0);
    lv_obj_remove_flag(screen, LV_OBJ_FLAG_SCROLLABLE);
    network_chart = lv_chart_create(screen);
    if (!network_chart) return;
    lv_obj_set_size(network_chart, 280, 43);
    lv_obj_set_style_bg_color(network_chart, lv_color_hex(0x101418), 0);
    lv_obj_set_style_border_width(network_chart, 0, 0);
    lv_obj_set_style_radius(network_chart, 0, 0);
    lv_obj_set_style_pad_all(network_chart, 0, 0);
    lv_obj_set_style_line_width(network_chart, 2, LV_PART_ITEMS);
    lv_obj_set_style_size(network_chart, 0, 0, LV_PART_INDICATOR);
    lv_obj_set_style_line_color(network_chart, lv_color_hex(0x33404a), LV_PART_MAIN);
    lv_chart_set_type(network_chart, LV_CHART_TYPE_LINE);
    lv_chart_set_point_count(network_chart, NETWORK_HISTORY_POINTS);
    lv_chart_set_range(network_chart, LV_CHART_AXIS_PRIMARY_Y, 0, 100);
    lv_chart_set_div_line_count(network_chart, 3, 0);
    rx_series = lv_chart_add_series(network_chart, lv_color_hex(0x00df80), LV_CHART_AXIS_PRIMARY_Y);
    tx_series = lv_chart_add_series(network_chart, lv_color_hex(0x00c8ef), LV_CHART_AXIS_PRIMARY_Y);
    network_chart_ready = rx_series && tx_series;
    if (!network_chart_ready) ESP_LOGE(TAG, "LVGL network chart unavailable");
    else ESP_LOGI(TAG, "LVGL network chart ready");
}

static void update_network_chart(const server_model_t *model)
{
    float max_rate = 0;
    unsigned count = model->net_history_count;
    if (count > NETWORK_HISTORY_POINTS) count = NETWORK_HISTORY_POINTS;
    for (unsigned i = 0; i < count; ++i) {
        if ((model->net_history_valid[i] & NETWORK_RX_VALID) &&
            model->net_rx_history[i] > max_rate) max_rate = model->net_rx_history[i];
        if ((model->net_history_valid[i] & NETWORK_TX_VALID) &&
            model->net_tx_history[i] > max_rate) max_rate = model->net_tx_history[i];
    }
    unsigned offset = NETWORK_HISTORY_POINTS - count;
    for (unsigned i = 0; i < NETWORK_HISTORY_POINTS; ++i) {
        int32_t rx = LV_CHART_POINT_NONE;
        int32_t tx = LV_CHART_POINT_NONE;
        if (i >= offset) {
            unsigned sample = i - offset;
            if (model->net_history_valid[sample] & NETWORK_RX_VALID)
                rx = max_rate > 0 ? (int32_t)(model->net_rx_history[sample] * 100.0f / max_rate + 0.5f) : 0;
            if (model->net_history_valid[sample] & NETWORK_TX_VALID)
                tx = max_rate > 0 ? (int32_t)(model->net_tx_history[sample] * 100.0f / max_rate + 0.5f) : 0;
        }
        lv_chart_set_value_by_id(network_chart, rx_series, i, rx);
        lv_chart_set_value_by_id(network_chart, tx_series, i, tx);
    }
}

static void format_display_rate(char *out, size_t size, float bytes_s)
{
    if (bytes_s >= 1000000000) snprintf(out, size, "%.1f GB/S", bytes_s / 1000000000);
    else if (bytes_s >= 1000000) snprintf(out, size, "%.1f MB/S", bytes_s / 1000000);
    else if (bytes_s >= 1000) snprintf(out, size, "%.1f KB/S", bytes_s / 1000);
    else snprintf(out, size, "%.0f B/S", bytes_s);
}

static void fill_rect(uint16_t *pixels, int x, int y, int width, int height, uint16_t rgb565)
{
    uint16_t color = __builtin_bswap16(rgb565);
    for (int yy = y; yy < y + height; ++yy)
        for (int xx = x; xx < x + width; ++xx)
            put_pixel(pixels, xx, yy, color);
}

static void fill_round_rect(uint16_t *pixels, int x, int y, int width, int height,
                            int radius, uint16_t rgb565)
{
    for (int row = 0; row < height; ++row) {
        int edge = row < height / 2 ? row : height - 1 - row;
        int inset = 0;
        if (edge < radius) {
            int dy = radius - 1 - edge;
            int limit = (radius - 1) * (radius - 1);
            while (inset < radius) {
                int dx = radius - 1 - inset;
                if (dx * dx + dy * dy <= limit) break;
                ++inset;
            }
        }
        fill_rect(pixels, x + inset, y + row, width - inset * 2, 1, rgb565);
    }
}

static void draw_card(uint16_t *pixels, int x, int y, int width, int height,
                      uint16_t accent)
{
    fill_round_rect(pixels, x, y, width, height, 6, 0x2945);
    fill_round_rect(pixels, x + 1, y + 1, width - 2, height - 2, 5, 0x10a3);
    fill_rect(pixels, x + 2, y + 9, 3, height - 18, accent);
}

static void stroke_rect(uint16_t *pixels, int x, int y, int width, int height,
                        uint16_t color)
{
    fill_rect(pixels, x, y, width, 1, color);
    fill_rect(pixels, x, y + height - 1, width, 1, color);
    fill_rect(pixels, x, y, 1, height, color);
    fill_rect(pixels, x + width - 1, y, 1, height, color);
}

static void draw_page_icon(uint16_t *pixels, ui_page_t page, int x, int y,
                           uint16_t color)
{
    switch (page) {
    case UI_DASHBOARD:
        stroke_rect(pixels, x, y, 16, 7, color);
        stroke_rect(pixels, x, y + 9, 16, 7, color);
        fill_rect(pixels, x + 3, y + 3, 2, 2, color);
        fill_rect(pixels, x + 3, y + 12, 2, 2, color);
        break;
    case UI_CPU:
        stroke_rect(pixels, x + 2, y + 2, 12, 12, color);
        fill_rect(pixels, x + 5, y + 5, 6, 6, color);
        for (int i = 4; i <= 10; i += 3) {
            fill_rect(pixels, x, y + i, 2, 1, color);
            fill_rect(pixels, x + 14, y + i, 2, 1, color);
            fill_rect(pixels, x + i, y, 1, 2, color);
            fill_rect(pixels, x + i, y + 14, 1, 2, color);
        }
        break;
    case UI_STORAGE:
        stroke_rect(pixels, x, y, 16, 16, color);
        stroke_rect(pixels, x + 3, y + 3, 10, 7, color);
        fill_rect(pixels, x + 11, y + 12, 2, 2, color);
        break;
    case UI_GUESTS:
        stroke_rect(pixels, x, y, 13, 11, color);
        stroke_rect(pixels, x + 3, y + 5, 13, 11, color);
        break;
    case UI_NETWORK:
        fill_rect(pixels, x + 3, y + 4, 10, 1, color);
        fill_rect(pixels, x + 7, y + 5, 1, 7, color);
        fill_rect(pixels, x, y + 2, 4, 4, color);
        fill_rect(pixels, x + 12, y + 2, 4, 4, color);
        fill_rect(pixels, x + 6, y + 12, 4, 4, color);
        break;
    case UI_DEVICE:
        stroke_rect(pixels, x + 3, y, 10, 16, color);
        fill_rect(pixels, x + 6, y + 13, 4, 1, color);
        break;
    default:
        break;
    }
}

static void draw_chevron(uint16_t *pixels, int x, int y, bool right)
{
    uint16_t color = __builtin_bswap16(0x07ff);
    for (int i = 0; i < 6; ++i) {
        int xx = x + (right ? i : 5 - i);
        put_pixel(pixels, xx, y + i, color);
        put_pixel(pixels, xx, y + 10 - i, color);
    }
}

static void draw_text_advanced(uint16_t *fb, int x, int y, const char *s,
                               int scale, uint16_t rgb565)
{
    draw_font_text(fb, x, y, s, ui_font(scale), rgb565);
}

static void draw_text_color(uint16_t *fb, int x, int y, const char *s, int scale,
                            uint16_t rgb565)
{
    draw_text_advanced(fb, x, y, s, scale, rgb565);
}

static void draw_text(uint16_t *fb, int x, int y, const char *s, int scale)
{
    draw_text_color(fb, x, y, s, scale, 0xffff);
}

static void draw_bar(uint16_t *fb, int x, int y, int width, int height,
                     float percent, uint16_t rgb565)
{
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    int filled = (int)(width * percent / 100);
    for (int yy = y; yy < y + height; ++yy)
        for (int xx = x; xx < x + width; ++xx)
            put_pixel(fb, xx, yy, __builtin_bswap16(xx - x < filled ? rgb565 : 0x2104));
}

static void draw_center_text(uint16_t *fb, int y, const char *text, int scale)
{
    int width = text_width(text, ui_font(scale));
    draw_text(fb, width < W ? (W - width) / 2 : 8, y, text, scale);
}

static void draw_center_text_color(uint16_t *fb, int y, const char *text,
                                   int scale, uint16_t color)
{
    int width = text_width(text, ui_font(scale));
    draw_text_color(fb, width < W ? (W - width) / 2 : 8, y, text, scale, color);
}

static void draw_center_text_in(uint16_t *fb, int x, int width, int y,
                                const char *text, int scale, uint16_t color)
{
    int label_width = text_width(text, ui_font(scale));
    draw_text_color(fb, x + (width - label_width) / 2, y, text, scale, color);
}

static void draw_host_large(uint16_t *fb, int y, const char *host)
{
    const lv_font_t *font = &lv_font_montserrat_36;
    if (text_width(host, font) > 280) font = &lv_font_montserrat_32;
    if (text_width(host, font) > 280) font = &lv_font_montserrat_28;
    if (text_width(host, font) > 280) font = &lv_font_montserrat_20;
    int width = text_width(host, font);
    draw_font_text(fb, (W - width) / 2, y + (36 - font->line_height) / 2,
                   host, font, 0xffff);
}

static const char *state_name(server_state_t state)
{
    switch (state) {
    case SERVER_CONFIG: return "BOOT";
    case SERVER_WIFI: return "WIFI";
    case SERVER_TIME: return "TIME";
    case SERVER_CONNECTING: return "API";
    case SERVER_ONLINE: return "LIVE";
    case SERVER_STALE: return "STALE";
    default: return "OFFLINE";
    }
}

static void draw_screen(uint16_t *fb, ui_page_t page, const server_model_t *model)
{
    uint16_t background = __builtin_bswap16(0x0841);
    for (int i = 0; i < W * H; ++i) fb[i] = background;
    fill_round_rect(fb, 10, 7, 300, 31, 6, 0x2945);
    fill_round_rect(fb, 11, 8, 298, 29, 5, 0x1082);
    uint16_t page_color = page == UI_CPU || page == UI_GUESTS || page == UI_NETWORK ?
                          0x07e0 : page == UI_STORAGE ? 0xfd20 : 0x07ff;
    draw_page_icon(fb, page, 20, 15, page_color);
    draw_text_color(fb, 48, 16,
                    page == UI_DASHBOARD ? "GETLAB" : ui_page_name(page), 2, 0xffff);
    const char *state = state_name(model->state);
    int status_x = W - 18 - text_width(state, ui_font(3));
    uint16_t status_color = model->state == SERVER_ONLINE ? 0x07e0 :
                            model->state == SERVER_STALE ? 0xfd20 : 0xf800;
    fill_round_rect(fb, status_x - 6, 10, W - status_x - 4, 25, 5, status_color);
    fill_round_rect(fb, status_x - 5, 11, W - status_x - 6, 23, 4, 0x1082);
    draw_text_color(fb, status_x, 12, state, 3, status_color);
    char line[64];
    if (!model->last_update_us) {
        draw_card(fb, 8, 42, 304, 110, 0x07ff);
        const char *message = model->state == SERVER_CONFIG ? "LOAD CONFIG" :
                              model->state == SERVER_WIFI ? "CONNECT WIFI" :
                              model->state == SERVER_TIME ? "SYNC TIME" :
                              "CONNECT API";
        draw_center_text(fb, model->state == SERVER_CONFIG ? 73 : 65, message, 3);
        if (model->state == SERVER_CONFIG) {
            draw_center_text_color(fb, 106, "DEVICE SETTINGS", 2, 0x7bef);
        } else if (model->state == SERVER_WIFI && model->wifi_ssid[0]) {
            snprintf(line, sizeof(line), "%.24s", model->wifi_ssid);
            draw_center_text_color(fb, 106, line, 3, 0x7bef);
        } else if (model->host[0] &&
            (model->state == SERVER_CONNECTING || model->state == SERVER_OFFLINE)) {
            snprintf(line, sizeof(line), "%.16s", model->host);
            draw_center_text_color(fb, 106, line, 3, 0x7bef);
        }
    } else if (page == UI_DASHBOARD) {
        draw_card(fb, 8, 42, 304, 110, 0x07ff);
        const char *ip_label = "IP";
        const int ip_badge_x = 18;
        const int ip_text_x = 49;
        const int ip_badge_width = ip_text_x - ip_badge_x +
                                   text_width(ip_label, ui_font(3)) + 10;
        fill_round_rect(fb, ip_badge_x, 48, ip_badge_width, 22, 5, 0x2148);
        draw_page_icon(fb, UI_NETWORK, 25, 51, 0x67ff);
        draw_text_color(fb, ip_text_x, 47, ip_label, 3, 0x67ff);
        snprintf(line, sizeof(line), "%.16s", model->host);
        draw_host_large(fb, 71, line);
        fill_rect(fb, 20, 116, 280, 2, 0x67ff);
        const char *node_label = "NODE";
        const int node_badge_x = 18;
        const int node_text_x = 48;
        const int node_badge_width = node_text_x - node_badge_x +
                                     text_width(node_label, ui_font(3)) + 6;
        const int node_value_x = node_badge_x + node_badge_width + 4;
        fill_round_rect(fb, node_badge_x, 121, node_badge_width, 25, 5, 0x2943);
        draw_page_icon(fb, UI_DASHBOARD, 24, 125, 0xffc0);
        const int node_label_y = 121;
        draw_text_color(fb, node_text_x, node_label_y, node_label, 3, 0xffc0);
        snprintf(line, sizeof(line), "%.10s", model->node);
        const lv_font_t *node_font = &lv_font_montserrat_28;
        if (text_width(line, node_font) > 300 - node_value_x)
            node_font = &lv_font_montserrat_20;
        if (text_width(line, node_font) > 300 - node_value_x)
            node_font = &lv_font_montserrat_14;
        const int node_baseline = node_label_y + ui_font(3)->line_height - ui_font(3)->base_line;
        const int node_value_y = node_baseline - node_font->line_height + node_font->base_line;
        draw_font_text(fb, node_value_x, node_value_y, line, node_font, 0xffff);
    } else if (page == UI_CPU) {
        float ram_pct = model->ram_total ? 100.0f * model->ram_used / model->ram_total : 0;
        draw_card(fb, 8, 42, 148, 110, 0x07e0);
        draw_card(fb, 164, 42, 148, 110, 0x07ff);
        draw_text_color(fb, 22, 51, "CPU", 3, 0x07e0);
        draw_text_color(fb, 178, 51, "RAM", 3, 0x07ff);
        if (!charts_ready) {
            snprintf(line, sizeof(line), "%.0f%%", model->cpu_percent);
            draw_text_color(fb, 22, 78, line, 4, 0xffff);
            snprintf(line, sizeof(line), "%.0f%%", ram_pct);
            draw_text_color(fb, 178, 78, line, 4, 0xffff);
            draw_bar(fb, 20, 116, 124, 9, model->cpu_percent, 0x07e0);
            draw_bar(fb, 176, 116, 124, 9, ram_pct, 0x07ff);
            snprintf(line, sizeof(line), "LOAD %.2f", model->load_one);
            draw_text(fb, 20, 134, line, 2);
            snprintf(line, sizeof(line), "%.0f/%.0f GB",
                     model->ram_used / 1073741824.0, model->ram_total / 1073741824.0);
            draw_text(fb, 176, 134, line, 2);
        }
    } else if (page == UI_STORAGE) {
        float root_pct = model->root_total ? 100.0f * model->root_used / model->root_total : 0;
        draw_card(fb, 8, 42, 304, 110, 0xfd20);
        if (!storage_text_ready) {
            snprintf(line, sizeof(line), "%.0f%%", root_pct);
            draw_center_text_color(fb, 54, line, 6, 0xfd20);
        }
        draw_bar(fb, 20, 108, 280, 11, root_pct, 0xfd20);
        snprintf(line, sizeof(line), "%.1f/%.1f GB",
                 model->root_used / 1073741824.0, model->root_total / 1073741824.0);
        draw_center_text(fb, 126, line, 3);
    } else if (page == UI_GUESTS) {
        draw_card(fb, 8, 42, 304, 52, 0x07e0);
        draw_card(fb, 8, 98, 304, 54, 0x07ff);
        snprintf(line, sizeof(line), "VM %u/%u", model->vm_running, model->vm_total);
        draw_center_text_color(fb, 53, line, 4, 0x07e0);
        snprintf(line, sizeof(line), "CT %u/%u", model->ct_running, model->ct_total);
        draw_center_text_color(fb, 110, line, 4, 0x07ff);
    } else if (page == UI_NETWORK) {
        draw_card(fb, 8, 42, 304, 52, 0x07e0);
        draw_card(fb, 8, 98, 304, 54, 0x07ff);
        draw_text_color(fb, 22, 45, "RX", 2, 0x07e0);
        draw_text_color(fb, 178, 45, "TX", 2, 0x07ff);
        fill_rect(fb, 160, 51, 1, 34, 0x2945);
        if (model->net_available && model->net_rx_available)
            format_display_rate(line, sizeof(line), model->net_rx_bytes_s);
        else snprintf(line, sizeof(line), "N/A");
        draw_font_text(fb, 22, 66, line, ui_font(3), 0xffff);
        if (model->net_available && model->net_tx_available)
            format_display_rate(line, sizeof(line), model->net_tx_bytes_s);
        else snprintf(line, sizeof(line), "N/A");
        draw_font_text(fb, 178, 66, line, ui_font(3), 0xffff);
        if (!network_chart_ready || !model->net_history_count)
            draw_center_text(fb, 110, "NO HISTORY", 3);
    } else if (page == UI_DEVICE) {
        draw_card(fb, 8, 42, 304, 32, 0x07ff);
        draw_card(fb, 8, 79, 304, 32, 0x07e0);
        draw_card(fb, 8, 116, 304, 36, 0xfd20);
        snprintf(line, sizeof(line), "%.16s", model->ip[0] ? model->ip : "N/A");
        draw_center_text_color(fb, 47, line, 3, 0x07ff);
        snprintf(line, sizeof(line), "WIFI %d DBM", model->wifi_rssi);
        draw_center_text_color(fb, 85, line, 3, 0x07e0);
        snprintf(line, sizeof(line), "API %d MS", model->api_latency_ms);
        draw_center_text_color(fb, 122, line, 3, 0xfd20);
    }
    draw_chevron(fb, 22, 159, false);
    draw_chevron(fb, 292, 159, true);
    int dots_x = (W - UI_PAGE_COUNT * 24) / 2;
    for (int p = 0; p < UI_PAGE_COUNT; ++p) {
        fill_rect(fb, dots_x + p * 24 + (p == page ? 0 : 5), 162,
                  p == page ? 16 : 5, 5, p == page ? 0x07ff : 0x4208);
    }
}

void display_show_page(ui_page_t page, const server_model_t *model)
{
    if (!panel_io || !transfer_done || !display_awake || !model || page >= UI_PAGE_COUNT) return;
    xSemaphoreTake(transfer_done, portMAX_DELAY);
    if (charts_ready && model->last_update_us && model->version != chart_version) {
        int cpu = (int)model->cpu_percent;
        int ram = model->ram_total ? (int)(100.0 * model->ram_used / model->ram_total) : 0;
        if (cpu < 0) cpu = 0;
        if (cpu > 100) cpu = 100;
        if (ram < 0) ram = 0;
        if (ram > 100) ram = 100;
        lv_chart_set_next_value(cpu_chart, cpu_series, cpu);
        lv_chart_set_next_value(ram_chart, ram_series, ram);
        chart_version = model->version;
    }
    if (model->last_update_us && charts_ready && page == UI_CPU) {
        char value[16];
        snprintf(value, sizeof(value), "%.0f%%", model->cpu_percent);
        lv_label_set_text(cpu_value, value);
        double ram = model->ram_total ? 100.0 * model->ram_used / model->ram_total : 0;
        snprintf(value, sizeof(value), "%.0f%%", ram);
        lv_label_set_text(ram_value, value);
    }
    if (model->last_update_us && storage_text_ready && page == UI_STORAGE) {
        double used = model->root_total ?
                      100.0 * model->root_used / model->root_total : 0;
        char value[16];
        snprintf(value, sizeof(value), "%.0f%%", used);
        lv_label_set_text(storage_value, value);
    }
    if (model->last_update_us && network_chart_ready && page == UI_NETWORK &&
        model->net_history_count)
        update_network_chart(model);
    draw_screen(fb, page, model);
    if (model->last_update_us && charts_ready && page == UI_CPU) {
        lv_obj_invalidate(lv_display_get_screen_active(chart_display));
        lv_refr_now(chart_display);
    }
    if (model->last_update_us && storage_text_ready && page == UI_STORAGE) {
        lv_obj_invalidate(lv_display_get_screen_active(storage_display));
        lv_refr_now(storage_display);
    }
    if (model->last_update_us && network_chart_ready && page == UI_NETWORK &&
        model->net_history_count) {
        lv_obj_invalidate(lv_display_get_screen_active(network_display));
        lv_refr_now(network_display);
    }
    esp_err_t err = esp_lcd_panel_io_tx_color(panel_io, 0x2C, fb, sizeof(fb));
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Page transfer failed: %s", esp_err_to_name(err));
        xSemaphoreGive(transfer_done);
    }
}

static void send_special_screen(void)
{
    esp_err_t err = esp_lcd_panel_io_tx_color(panel_io, 0x2C, fb, sizeof(fb));
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Screen transfer failed: %s", esp_err_to_name(err));
        xSemaphoreGive(transfer_done);
    }
}

void display_show_setup(const char *ssid, const char *password)
{
    if (!panel_io || !transfer_done || !ssid || !password) return;
    xSemaphoreTake(transfer_done, portMAX_DELAY);
    fill_rect(fb, 0, 0, W, H, 0x0841);
    draw_page_icon(fb, UI_NETWORK, 18, 13, 0x07ff);
    draw_text_color(fb, 43, 10, "GETLAB SETUP", 3, 0xffff);
    draw_card(fb, 8, 40, 304, 108, 0x07ff);
    draw_text_color(fb, 22, 45, "CONNECT TO", 2, 0x7bef);
    draw_center_text_color(fb, 61, ssid, 3, 0x07ff);
    draw_text_color(fb, 22, 85, "PASSWORD", 2, 0x7bef);
    draw_center_text_color(fb, 98, password, 3, 0xffff);
    fill_rect(fb, 20, 122, 280, 1, 0x2945);
    draw_center_text_color(fb, 125, "OPEN 192.168.4.1", 3, 0x07e0);
    draw_center_text(fb, 154, "WAITING FOR SETUP", 2);
    send_special_screen();
}

void display_show_setup_complete(void)
{
    if (!panel_io || !transfer_done) return;
    xSemaphoreTake(transfer_done, portMAX_DELAY);
    fill_rect(fb, 0, 0, W, H, 0x0841);
    draw_card(fb, 8, 24, 304, 124, 0x07e0);
    draw_center_text_color(fb, 53, "SETUP COMPLETE", 4, 0x07e0);
    draw_center_text(fb, 100, "RESTARTING", 3);
    send_special_screen();
}

void display_show_setup_method(void)
{
    if (!panel_io || !transfer_done) return;
    xSemaphoreTake(transfer_done, portMAX_DELAY);
    fill_rect(fb, 0, 0, W, H, 0x0841);
    draw_center_text_color(fb, 7, "SETUP METHOD", 3, 0x07ff);
    fill_round_rect(fb, 8, 39, 148, 119, 7, 0x18e4);
    fill_round_rect(fb, 164, 39, 148, 119, 7, 0x18e4);
    fill_rect(fb, 16, 47, 3, 103, 0x07e0);
    fill_rect(fb, 172, 47, 3, 103, 0xffc0);
    draw_center_text_in(fb, 8, 148, 52, "DEVICE", 2, 0x07e0);
    draw_center_text_in(fb, 164, 148, 52, "ACCESS POINT", 2, 0xffc0);
    fill_rect(fb, 27, 78, 110, 1, 0x2945);
    fill_rect(fb, 183, 78, 110, 1, 0x2945);
    draw_center_text_in(fb, 8, 148, 91, "SELECT WIFI", 2, 0xffff);
    draw_center_text_in(fb, 8, 148, 115, "ON DISPLAY", 2, 0x7bef);
    draw_center_text_in(fb, 164, 148, 91, "OPEN SETUP", 2, 0xffff);
    draw_center_text_in(fb, 164, 148, 115, "IN BROWSER", 2, 0x7bef);
    send_special_screen();
}

void display_show_wifi_list(const char names[][33], const int8_t *rssi, size_t count)
{
    if (!panel_io || !transfer_done) return;
    xSemaphoreTake(transfer_done, portMAX_DELAY);
    fill_rect(fb, 0, 0, W, H, 0x0841);
    draw_center_text_color(fb, 8, "SELECT WIFI", 3, 0x07ff);
    for (size_t i = 0; i < count && i < 4; ++i) {
        int y = 36 + (int)i * 30;
        fill_round_rect(fb, 10, y, 300, 26, 5, 0x18e4);
        char line[40];
        snprintf(line, sizeof(line), "%.22s  %d", names[i], rssi[i]);
        draw_text(fb, 20, y + 3, line, 2);
    }
    draw_center_text_color(fb, 158, "SWIPE DOWN TO RESCAN", 2, 0x7bef);
    send_special_screen();
}

void display_show_wifi_keyboard(const char *ssid, const char *password, unsigned layout)
{
    if (!panel_io || !transfer_done) return;
    xSemaphoreTake(transfer_done, portMAX_DELAY);
    fill_rect(fb, 0, 0, W, H, 0x0841);
    (void)ssid;
    size_t length = strlen(password);
    const char *visible = length > 12 ? password + length - 12 : password;
    fill_round_rect(fb, 2, 1, 58, 31, 4, 0x2945);
    fill_round_rect(fb, 260, 1, 58, 31, 4, 0x0640);
    draw_text(fb, 7, 8, "CANCEL", 2);
    draw_text(fb, 278, 8, "OK", 2);
    int password_width = text_width(visible, ui_font(2));
    draw_text_color(fb, 160 - password_width / 2, 8, visible, 2, 0x07ff);
    static const char *layout_names[] = {"abc", "ABC", "123", "SYM"};
    for (int row = 0; row < 4; ++row) {
        for (int column = 0; column < 3; ++column) {
            int cell_left = column * W / 3;
            int cell_right = (column + 1) * W / 3;
            int x = cell_left + 2;
            int y = 35 + row * 34;
            int width = cell_right - cell_left - 4;
            fill_round_rect(fb, x, y, width, 31, 4, 0x2945);
            char label[16];
            if (row == 3 && column == 0) snprintf(label, sizeof(label), "* %s", layout_names[layout % 4]);
            else if (row == 3 && column == 2) snprintf(label, sizeof(label), "# DEL");
            else {
                unsigned key = row == 3 ? 0 : (unsigned)(row * 3 + column + 1);
                const char *group = ui_keyboard_group(layout % 4, key);
                if (layout % 4 == 2) snprintf(label, sizeof(label), "%s", group);
                else snprintf(label, sizeof(label), "%u %.9s", key, group);
            }
            int label_width = text_width(label, ui_font(2));
            draw_text(fb, x + (width - label_width) / 2, y + 4, label, 2);
        }
    }
    send_special_screen();
}

void display_show_web_setup(const char *ip)
{
    if (!panel_io || !transfer_done || !ip) return;
    xSemaphoreTake(transfer_done, portMAX_DELAY);
    fill_rect(fb, 0, 0, W, H, 0x0841);
    draw_card(fb, 8, 24, 304, 124, 0x07e0);
    draw_center_text_color(fb, 46, "WIFI CONNECTED", 3, 0x07e0);
    draw_center_text(fb, 82, "OPEN IN BROWSER", 2);
    char url[40];
    snprintf(url, sizeof(url), "http://%s", ip);
    draw_center_text_color(fb, 108, url, 3, 0x07ff);
    send_special_screen();
}

void display_show_reset_confirmation(unsigned proxmox_taps, unsigned factory_taps)
{
    if (!panel_io || !transfer_done) return;
    xSemaphoreTake(transfer_done, portMAX_DELAY);
    fill_rect(fb, 0, 0, W, H, 0x0841);
    draw_center_text_color(fb, 9, "CONFIGURATION", 3, 0xfd20);
    fill_round_rect(fb, 5, 43, 98, 112, 6, 0x18e4);
    fill_round_rect(fb, 111, 43, 98, 112, 6, 0x18e4);
    fill_round_rect(fb, 217, 43, 98, 112, 6, 0x18e4);
    fill_rect(fb, 15, 50, 78, 3, 0x07ff);
    fill_rect(fb, 121, 50, 78, 3, 0xffc0);
    fill_rect(fb, 227, 50, 78, 3, 0xf800);
    draw_center_text_in(fb, 5, 98, 62, "CANCEL", 2, 0x07ff);
    draw_center_text_in(fb, 111, 98, 62, "PROXMOX", 2, 0xffc0);
    draw_center_text_in(fb, 217, 98, 62, "FACTORY", 2, 0xffff);
    fill_rect(fb, 22, 89, 64, 1, 0x2945);
    fill_rect(fb, 128, 89, 64, 1, 0x2945);
    fill_rect(fb, 234, 89, 64, 1, 0x2945);
    draw_center_text_in(fb, 5, 98, 100, "KEEP ALL", 2, 0xbdf7);
    draw_center_text_in(fb, 111, 98, 100, "KEEP WIFI", 2, 0xbdf7);
    draw_center_text_in(fb, 217, 98, 100, "ERASE ALL", 2, 0xbdf7);
    draw_center_text_in(fb, 5, 98, 126, "EXIT", 3, 0x07ff);
    char count[8];
    snprintf(count, sizeof(count), "%u/5", proxmox_taps > 5 ? 5 : proxmox_taps);
    draw_center_text_in(fb, 111, 98, 126, count, 3, 0xffc0);
    snprintf(count, sizeof(count), "%u/5", factory_taps > 5 ? 5 : factory_taps);
    draw_center_text_in(fb, 217, 98, 126, count, 3, 0xf800);
    send_special_screen();
}

static esp_err_t set_backlight_duty(uint32_t duty)
{
    esp_err_t err = ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, duty);
    if (err == ESP_OK) err = ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
    return err;
}

esp_err_t display_set_awake(bool awake)
{
    if (!panel_io || !transfer_done || !backlight_ready) return ESP_ERR_INVALID_STATE;
    if (awake == display_awake) return ESP_OK;
    xSemaphoreTake(transfer_done, portMAX_DELAY);
    esp_err_t err;
    uint32_t saved_duty = (brightness_percent * 1023 + 50) / 100;
    if (awake) {
        err = esp_lcd_panel_io_tx_param(panel_io, 0x29, NULL, 0);
        if (err == ESP_OK) err = set_backlight_duty(saved_duty);
    } else {
        err = set_backlight_duty(0);
        if (err == ESP_OK) {
            err = esp_lcd_panel_io_tx_param(panel_io, 0x28, NULL, 0);
            if (err != ESP_OK) set_backlight_duty(saved_duty);
        }
    }
    if (err == ESP_OK) {
        display_awake = awake;
        ESP_LOGI(TAG, "Display %s (brightness %d%%)", awake ? "awake" : "off",
                 brightness_percent);
    } else {
        ESP_LOGE(TAG, "Display %s failed: %s", awake ? "wake" : "off",
                 esp_err_to_name(err));
    }
    xSemaphoreGive(transfer_done);
    return err;
}

void display_prepare_restart(void)
{
    if (backlight_ready) set_backlight_duty(0);
    if (panel_io) {
        if (transfer_done) xSemaphoreTake(transfer_done, pdMS_TO_TICKS(500));
        esp_lcd_panel_io_tx_param(panel_io, 0x28, NULL, 0);
        esp_lcd_panel_io_tx_param(panel_io, 0x10, NULL, 0);
        vTaskDelay(pdMS_TO_TICKS(120));
    }
    gpio_set_level(GPIO_NUM_22, 0);
    vTaskDelay(pdMS_TO_TICKS(20));
    ESP_LOGI(TAG, "LCD prepared for restart");
}

int display_adjust_brightness(int delta_percent)
{
    if (!backlight_ready) return brightness_percent;
    int next = brightness_percent + delta_percent;
    if (next < 10) next = 10;
    if (next > 100) next = 100;
    if (next == brightness_percent) return next;
    uint32_t duty = (next * 1023 + 50) / 100;
    esp_err_t err = set_backlight_duty(duty);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Brightness change failed: %s", esp_err_to_name(err));
        return brightness_percent;
    }
    brightness_percent = next;
    ESP_LOGI(TAG, "Brightness %d%% (LEDC duty %lu)", brightness_percent,
             (unsigned long)duty);
    return brightness_percent;
}

static esp_err_t init_jd9853(esp_lcd_panel_io_handle_t io)
{
    static const struct {
        uint8_t cmd;
        uint8_t len;
        uint8_t data[32];
    } commands[] = {
        {0xDF, 2, {0x98, 0x53}},
        {0xDF, 2, {0x98, 0x53}},
        {0xB2, 1, {0x23}},
        {0xB7, 4, {0x00, 0x47, 0x00, 0x6F}},
        {0xBB, 6, {0x1C, 0x1A, 0x55, 0x73, 0x63, 0xF0}},
        {0xC0, 2, {0x44, 0xA4}},
        {0xC1, 1, {0x16}},
        {0xC3, 8, {0x7D, 0x07, 0x14, 0x06, 0xCF, 0x71, 0x72, 0x77}},
        {0xC4, 12, {0x00, 0x00, 0xA0, 0x79, 0x0B, 0x0A,
                    0x16, 0x79, 0x0B, 0x0A, 0x16, 0x82}},
        {0xC8, 32, {0x3F, 0x32, 0x29, 0x29, 0x27, 0x2B, 0x27, 0x28,
                    0x28, 0x26, 0x25, 0x17, 0x12, 0x0D, 0x04, 0x00,
                    0x3F, 0x32, 0x29, 0x29, 0x27, 0x2B, 0x27, 0x28,
                    0x28, 0x26, 0x25, 0x17, 0x12, 0x0D, 0x04, 0x00}},
        {0xD0, 5, {0x04, 0x06, 0x6B, 0x0F, 0x00}},
        {0xD7, 2, {0x00, 0x30}},
        {0xE6, 1, {0x14}},
        {0xDE, 1, {0x01}},
        {0xB7, 5, {0x03, 0x13, 0xEF, 0x35, 0x35}},
        {0xC1, 3, {0x14, 0x15, 0xC0}},
        {0xC2, 2, {0x06, 0x3A}},
        {0xC4, 2, {0x72, 0x12}},
        {0xBE, 1, {0x00}},
        {0xDE, 1, {0x02}},
        {0xE5, 3, {0x00, 0x02, 0x00}},
        {0xE5, 3, {0x01, 0x02, 0x00}},
        {0xDE, 1, {0x00}},
        {0x35, 1, {0x00}},
        {0x3A, 1, {0x05}},
        {0x2A, 4, {0x00, 0x22, 0x00, 0xCD}},
        {0x2B, 4, {0x00, 0x00, 0x01, 0x3F}},
        {0xDE, 1, {0x02}},
        {0xE5, 3, {0x00, 0x02, 0x00}},
        {0xDE, 1, {0x00}},
    };
    esp_err_t err = esp_lcd_panel_io_tx_param(io, 0x11, NULL, 0);
    if (err != ESP_OK) return err;
    vTaskDelay(pdMS_TO_TICKS(120));
    err = esp_lcd_panel_io_tx_param(io, 0x36, (uint8_t[]){0x00}, 1);
    if (err != ESP_OK) return err;
    for (unsigned i = 0; i < sizeof(commands) / sizeof(commands[0]); i++) {
        err = esp_lcd_panel_io_tx_param(io, commands[i].cmd,
                                        commands[i].data, commands[i].len);
        if (err != ESP_OK) return err;
    }
    err = esp_lcd_panel_io_tx_param(io, 0x29, NULL, 0);
    if (err != ESP_OK) return err;
    err = esp_lcd_panel_io_tx_param(io, 0x21, NULL, 0);
    if (err != ESP_OK) return err;
    err = esp_lcd_panel_io_tx_param(io, 0x36, (uint8_t[]){0x00}, 1);
    if (err != ESP_OK) return err;
    return esp_lcd_panel_io_tx_param(io, 0x29, NULL, 0);
}

#define CHECK(step, call) do { \
    esp_err_t e = (call); \
    if (e != ESP_OK) { \
        while (1) { \
            ESP_LOGE(TAG, "%s failed: %s", step, esp_err_to_name(e)); \
            vTaskDelay(pdMS_TO_TICKS(2000)); \
        } \
    } \
    ESP_LOGI(TAG, "%s OK", step); \
} while (0)

void display_init(void)
{
    const gpio_config_t backlight_gpio = {
        .pin_bit_mask = 1ULL << 23, .mode = GPIO_MODE_OUTPUT
    };
    CHECK("backlight GPIO", gpio_config(&backlight_gpio));
    const ledc_timer_config_t timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE, .duty_resolution = LEDC_TIMER_10_BIT,
        .timer_num = LEDC_TIMER_0, .freq_hz = 5000, .clk_cfg = LEDC_AUTO_CLK
    };
    CHECK("backlight timer", ledc_timer_config(&timer));
    const ledc_channel_config_t channel = {
        .gpio_num = 23, .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_0, .intr_type = LEDC_INTR_DISABLE,
        .timer_sel = LEDC_TIMER_0, .duty = 0, .hpoint = 0
    };
    CHECK("backlight channel", ledc_channel_config(&channel));
    CHECK("backlight duty", ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 511));
    CHECK("backlight 50%", ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0));
    backlight_ready = true;

    const spi_bus_config_t bus = {
        .mosi_io_num = 2, .miso_io_num = -1, .sclk_io_num = 1,
        .quadwp_io_num = -1, .quadhd_io_num = -1,
        .max_transfer_sz = W * H * sizeof(uint16_t)
    };
    CHECK("SPI bus", spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO));
    const esp_lcd_panel_io_spi_config_t io_config = {
        .cs_gpio_num = 14, .dc_gpio_num = 15, .spi_mode = 0,
        .pclk_hz = 20 * 1000 * 1000, .trans_queue_depth = 1,
        .lcd_cmd_bits = 8, .lcd_param_bits = 8
    };
    esp_lcd_panel_io_handle_t io = NULL;
    CHECK("LCD SPI IO", esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI2_HOST,
                                                  &io_config, &io));
    transfer_done = xSemaphoreCreateBinary();
    if (!transfer_done) {
        ESP_LOGE(TAG, "No memory for LCD transfer semaphore");
        return;
    }
    esp_lcd_panel_io_callbacks_t callbacks = {.on_color_trans_done = on_color_done};
    CHECK("LCD transfer callback", esp_lcd_panel_io_register_event_callbacks(io, &callbacks, NULL));
    const gpio_config_t reset_gpio = {
        .pin_bit_mask = 1ULL << 22, .mode = GPIO_MODE_OUTPUT
    };
    CHECK("LCD reset GPIO", gpio_config(&reset_gpio));
    CHECK("LCD reset low", gpio_set_level(GPIO_NUM_22, 0));
    vTaskDelay(pdMS_TO_TICKS(20));
    CHECK("LCD reset high", gpio_set_level(GPIO_NUM_22, 1));
    vTaskDelay(pdMS_TO_TICKS(120));
    CHECK("JD9853 init", init_jd9853(io));

    CHECK("column window", esp_lcd_panel_io_tx_param(io, 0x2A,
          (uint8_t[]){0x00, 0x22, 0x00, 0xCD}, 4));
    CHECK("row window", esp_lcd_panel_io_tx_param(io, 0x2B,
          (uint8_t[]){0x00, 0x00, 0x01, 0x3F}, 4));
    panel_io = io;
    display_awake = true;
    xSemaphoreGive(transfer_done);
    charts_init();
    static server_model_t initial;
    server_model_get(&initial);
    display_show_page(UI_DASHBOARD, &initial);
    ESP_LOGI(TAG, "JD9853 320x172 landscape UI ready");
}
