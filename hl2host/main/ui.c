#include "ui.h"

#include <math.h>
#include <stdio.h>

#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_lcd_gc9a01.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "iox.h"
#include "sdkconfig.h"

static const char *TAG = "ui";

#define LCD_HOST SPI2_HOST
#define LCD_RES 240

// S-meter arc range, dBFS
#define METER_MIN_DBFS (-130)
#define METER_MAX_DBFS (-10)
#define FLASH_MS 1500

static lv_obj_t *s_freq;
static lv_obj_t *s_unit;
static lv_obj_t *s_link;
static lv_obj_t *s_stats;
static lv_obj_t *s_meter;
static lv_obj_t *s_dec;    // FT8/FT4: two decode lines
static lv_obj_t *s_status; // FT8/FT4: slot time and count

static void apply_timer(lv_timer_t *t);

#ifdef CONFIG_HL2_LCD_MIRROR_X
#define LCD_MIRROR_X true
#else
#define LCD_MIRROR_X false
#endif
#ifdef CONFIG_HL2_LCD_MIRROR_Y
#define LCD_MIRROR_Y true
#else
#define LCD_MIRROR_Y false
#endif

static esp_err_t panel_init(esp_lcd_panel_io_handle_t *io, esp_lcd_panel_handle_t *panel)
{
    const spi_bus_config_t bus = {
        .sclk_io_num = CONFIG_HL2_LCD_PIN_SCLK,
        .mosi_io_num = CONFIG_HL2_LCD_PIN_MOSI,
        .miso_io_num = -1,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = LCD_RES * 40 * sizeof(uint16_t),
    };
    ESP_RETURN_ON_ERROR(spi_bus_initialize(LCD_HOST, &bus, SPI_DMA_CH_AUTO), TAG, "spi bus");

#if CONFIG_HL2_LCD_PIN_RST < 0
    // Hardware reset through the output expander when there is one; the
    // panel driver then adds its software reset either way.
    if (iox_out_ok()) {
        iox_set_output(IOX_OUT_LCD_RST, false);
        vTaskDelay(pdMS_TO_TICKS(10));
        iox_set_output(IOX_OUT_LCD_RST, true);
        vTaskDelay(pdMS_TO_TICKS(120));
    }
#endif

    esp_lcd_panel_io_spi_config_t io_cfg =
        GC9A01_PANEL_IO_SPI_CONFIG(CONFIG_HL2_LCD_PIN_CS, CONFIG_HL2_LCD_PIN_DC, NULL, NULL);
    io_cfg.pclk_hz = CONFIG_HL2_LCD_SPI_MHZ * 1000 * 1000;
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)LCD_HOST, &io_cfg, io), TAG,
                        "panel io");

    const esp_lcd_panel_dev_config_t dev = {
        .reset_gpio_num = CONFIG_HL2_LCD_PIN_RST,
#if CONFIG_HL2_LCD_BGR
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_BGR,
#else
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
#endif
        .bits_per_pixel = 16,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_gc9a01(*io, &dev, panel), TAG, "gc9a01");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(*panel), TAG, "reset");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(*panel), TAG, "init");
#if CONFIG_HL2_LCD_INVERT_COLORS
    ESP_RETURN_ON_ERROR(esp_lcd_panel_invert_color(*panel, true), TAG, "invert");
#endif
    ESP_RETURN_ON_ERROR(esp_lcd_panel_disp_on_off(*panel, true), TAG, "on");
    return ESP_OK;
}

static lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, lv_color_t color, lv_align_t align, int y)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, color, 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(l, "");
    lv_obj_align(l, align, 0, y);
    return l;
}

static void build_screen(void)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);

    // Signal-level arc around the lower edge (S-meter).
    s_meter = lv_arc_create(scr);
    lv_obj_set_size(s_meter, 232, 232);
    lv_obj_center(s_meter);
    lv_arc_set_bg_angles(s_meter, 135, 45);
    lv_arc_set_range(s_meter, METER_MIN_DBFS, METER_MAX_DBFS);
    lv_arc_set_value(s_meter, METER_MIN_DBFS);
    lv_obj_remove_style(s_meter, NULL, LV_PART_KNOB);
    lv_obj_set_clickable(s_meter, false);
    lv_obj_set_style_arc_width(s_meter, 8, LV_PART_MAIN);
    lv_obj_set_style_arc_width(s_meter, 8, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(s_meter, lv_color_hex(0x202830), LV_PART_MAIN);
    lv_obj_set_style_arc_color(s_meter, lv_color_hex(0x30C060), LV_PART_INDICATOR);

    s_link = label(scr, &lv_font_montserrat_16, lv_color_hex(0x8090A0), LV_ALIGN_CENTER, -58);
    s_freq = label(scr, &lv_font_montserrat_36, lv_color_white(), LV_ALIGN_CENTER, -8);
    s_unit = label(scr, &lv_font_montserrat_16, lv_color_hex(0x8090A0), LV_ALIGN_CENTER, 26);
    lv_label_set_text(s_unit, "MHz");
    s_stats = label(scr, &lv_font_montserrat_14, lv_color_hex(0x8090A0), LV_ALIGN_CENTER, 60);

    // Digital modes. Text must stay inside the meter arc (radius ~105 px):
    // the second decode line has about 150 px, the status line about 110.
    s_dec = label(scr, &lv_font_montserrat_14, lv_color_hex(0xE0E0E0), LV_ALIGN_CENTER, 56);
    lv_obj_set_width(s_dec, 190);
    lv_obj_set_style_text_align(s_dec, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(s_dec, LV_LABEL_LONG_CLIP);
    s_status = label(scr, &lv_font_montserrat_14, lv_color_hex(0x8090A0), LV_ALIGN_CENTER, 90);
    lv_obj_set_hidden(s_dec, true);
    lv_obj_set_hidden(s_status, true);

    lv_timer_create(apply_timer, 50, NULL);
}

esp_err_t ui_init(void)
{
    esp_lcd_panel_io_handle_t io;
    esp_lcd_panel_handle_t panel;
    ESP_RETURN_ON_ERROR(panel_init(&io, &panel), TAG, "panel");

    lvgl_port_cfg_t port = ESP_LVGL_PORT_INIT_CONFIG();
    port.task_affinity = 0; // keep drawing off the radio core
    ESP_RETURN_ON_ERROR(lvgl_port_init(&port), TAG, "lvgl port");

    const lvgl_port_display_cfg_t disp = {
        .io_handle = io,
        .panel_handle = panel,
        .buffer_size = LCD_RES * 40,
        .double_buffer = true,
        .hres = LCD_RES,
        .vres = LCD_RES,
        .monochrome = false,
        .color_format = LV_COLOR_FORMAT_RGB565,
        .rotation = {
            .swap_xy = false,
            .mirror_x = LCD_MIRROR_X,
            .mirror_y = LCD_MIRROR_Y,
        },
        .flags = {.buff_dma = true, .swap_bytes = true},
    };
    if (lvgl_port_add_disp(&disp) == NULL) {
        ESP_LOGE(TAG, "lvgl_port_add_disp failed");
        return ESP_FAIL;
    }

    if (!lvgl_port_lock(0)) {
        return ESP_FAIL;
    }
    build_screen();
    lvgl_port_unlock();
    ui_set_link(UI_LINK_WIFI);
    ESP_LOGI(TAG, "display up");
    return ESP_OK;
}

// ---- Cross-task state -------------------------------------------------------
// Setters run on the radio task and must never wait for LVGL, so they only
// record values under a spinlock; apply_timer (LVGL task, core 0) draws them.

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static struct {
    bool freq_dirty, link_dirty, stream_dirty, step_dirty, mode_dirty, ftx_dirty, flash_dirty, muted;
    char flash[32];
    uint32_t freq_hz, step_hz;
    radio_mode_t mode;
    char status[32], line1[48], line2[48];
    ui_link_t link;
    float pkt_per_s, dbfs;
    uint32_t lost_per_s;
} s_pending;

void ui_set_freq(uint32_t hz)
{
    taskENTER_CRITICAL(&s_mux);
    s_pending.freq_hz = hz;
    s_pending.freq_dirty = true;
    taskEXIT_CRITICAL(&s_mux);
}

void ui_set_step(uint32_t hz)
{
    taskENTER_CRITICAL(&s_mux);
    s_pending.step_hz = hz;
    s_pending.step_dirty = true;
    taskEXIT_CRITICAL(&s_mux);
}

void ui_set_link(ui_link_t link)
{
    taskENTER_CRITICAL(&s_mux);
    s_pending.link = link;
    s_pending.link_dirty = true;
    taskEXIT_CRITICAL(&s_mux);
}

void ui_set_stream(float pkt_per_s, uint32_t lost_per_s, float dbfs)
{
    taskENTER_CRITICAL(&s_mux);
    s_pending.pkt_per_s = pkt_per_s;
    s_pending.lost_per_s = lost_per_s;
    s_pending.dbfs = dbfs;
    s_pending.stream_dirty = true;
    taskEXIT_CRITICAL(&s_mux);
}

void ui_set_mode(radio_mode_t mode)
{
    taskENTER_CRITICAL(&s_mux);
    s_pending.mode = mode;
    s_pending.mode_dirty = true;
    taskEXIT_CRITICAL(&s_mux);
}

void ui_set_ftx(const char *status, const char *line1, const char *line2)
{
    taskENTER_CRITICAL(&s_mux);
    snprintf(s_pending.status, sizeof(s_pending.status), "%s", status);
    snprintf(s_pending.line1, sizeof(s_pending.line1), "%s", line1);
    snprintf(s_pending.line2, sizeof(s_pending.line2), "%s", line2);
    s_pending.ftx_dirty = true;
    taskEXIT_CRITICAL(&s_mux);
}

void ui_flash(const char *text)
{
    taskENTER_CRITICAL(&s_mux);
    snprintf(s_pending.flash, sizeof(s_pending.flash), "%s", text);
    s_pending.flash_dirty = true;
    taskEXIT_CRITICAL(&s_mux);
}

void ui_set_muted(bool muted)
{
    taskENTER_CRITICAL(&s_mux);
    s_pending.muted = muted;
    s_pending.link_dirty = true;
    taskEXIT_CRITICAL(&s_mux);
}

static void draw_freq(uint32_t hz)
{
    // 14200000 -> "14.200.000"
    lv_label_set_text_fmt(s_freq, "%lu.%03lu.%03lu", (unsigned long)(hz / 1000000),
                          (unsigned long)(hz / 1000 % 1000), (unsigned long)(hz % 1000));
}

static void draw_unit(radio_mode_t mode, uint32_t hz)
{
    if (mode != RADIO_SSB) {
        lv_label_set_text_fmt(s_unit, "MHz    %s", radio_mode_name(mode));
    } else if (hz >= 1000) {
        lv_label_set_text_fmt(s_unit, "MHz    step %lu kHz", (unsigned long)(hz / 1000));
    } else {
        lv_label_set_text_fmt(s_unit, "MHz    step %lu Hz", (unsigned long)hz);
    }
}

static void draw_mode(radio_mode_t mode)
{
    bool digital = mode != RADIO_SSB;
    if (digital) {
        lv_obj_set_hidden(s_stats, true);
        lv_obj_set_hidden(s_dec, false);
        lv_obj_set_hidden(s_status, false);
        lv_label_set_text(s_dec, "");
        lv_label_set_text(s_status, "waiting for a slot");
    } else {
        lv_obj_set_hidden(s_stats, false);
        lv_obj_set_hidden(s_dec, true);
        lv_obj_set_hidden(s_status, true);
    }
}

static void draw_link_label(ui_link_t link, bool muted)
{
    static const char *const text[] = {
        [UI_LINK_WIFI] = "joining WiFi",
        [UI_LINK_SEARCHING] = "looking for HL2",
        [UI_LINK_BUSY] = "HL2 busy",
        [UI_LINK_STREAMING] = "HL2  RX",
    };
    static const uint32_t color[] = {
        [UI_LINK_WIFI] = 0xC0A030,
        [UI_LINK_SEARCHING] = 0xC0A030,
        [UI_LINK_BUSY] = 0xD04040,
        [UI_LINK_STREAMING] = 0x30C060,
    };
    lv_label_set_text_fmt(s_link, "%s%s", text[link], muted ? "  MUTE" : "");
    lv_obj_set_style_text_color(s_link, lv_color_hex(muted ? 0xD04040 : color[link]), 0);
}

static void draw_link(ui_link_t link, bool muted)
{
    draw_link_label(link, muted);
    if (link != UI_LINK_STREAMING) {
        lv_label_set_text(s_stats, "");
        lv_arc_set_value(s_meter, METER_MIN_DBFS);
    }
}

static void draw_stream(float pkt_per_s, uint32_t lost_per_s, float dbfs)
{
    const char *loss = lost_per_s ? "  LOSS" : "";
    if (dbfs > -150.0f) {
        lv_label_set_text_fmt(s_stats, "%d dBFS   %d pkt/s%s", (int)lroundf(dbfs), (int)lroundf(pkt_per_s), loss);
    } else {
        lv_label_set_text_fmt(s_stats, "%d pkt/s%s", (int)lroundf(pkt_per_s), loss);
    }
    int v = (int)lroundf(dbfs);
    v = v < METER_MIN_DBFS ? METER_MIN_DBFS : v > METER_MAX_DBFS ? METER_MAX_DBFS : v;
    lv_arc_set_value(s_meter, v);
}

static void apply_timer(lv_timer_t *t)
{
    (void)t;
    taskENTER_CRITICAL(&s_mux);
    typeof(s_pending) p = s_pending;
    s_pending.freq_dirty = s_pending.link_dirty = s_pending.stream_dirty = s_pending.step_dirty = false;
    s_pending.mode_dirty = s_pending.ftx_dirty = s_pending.flash_dirty = false;
    taskEXIT_CRITICAL(&s_mux);
    // A flash takes over the link line; when it expires the line is redrawn.
    static uint32_t flash_until;
    static bool flashing;
    uint32_t now = lv_tick_get();
    if (p.flash_dirty) {
        lv_label_set_text(s_link, p.flash);
        lv_obj_set_style_text_color(s_link, lv_color_white(), 0);
        flash_until = now + FLASH_MS;
        flashing = true;
    } else if (flashing && (int32_t)(now - flash_until) >= 0) {
        flashing = false;
        draw_link_label(p.link, p.muted);
    }
    if (p.freq_dirty) {
        draw_freq(p.freq_hz);
    }
    if (p.mode_dirty) {
        draw_mode(p.mode);
    }
    if (p.step_dirty || p.mode_dirty) {
        draw_unit(p.mode, p.step_hz);
    }
    if (p.ftx_dirty && p.mode != RADIO_SSB) {
        lv_label_set_text(s_status, p.status);
        lv_label_set_text_fmt(s_dec, "%s\n%s", p.line1, p.line2);
    }
    if (p.link_dirty) {
        draw_link(p.link, p.muted);
        if (flashing) {
            lv_label_set_text(s_link, p.flash);
            lv_obj_set_style_text_color(s_link, lv_color_white(), 0);
        }
    }
    if (p.stream_dirty && p.link == UI_LINK_STREAMING) {
        draw_stream(p.pkt_per_s, p.lost_per_s, p.dbfs);
    }
}
