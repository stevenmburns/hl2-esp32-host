#include "encoder.h"

#include "driver/gpio.h"
#include "driver/pulse_cnt.h"
#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "iox.h"
#include "sdkconfig.h"
#include "tuning.h"

static const char *TAG = "encoder";

#define POLL_MS 5
#define BUTTON_STABLE_POLLS 4 // 20 ms of agreement counts as a press or release
#define PCNT_LIMIT 10000      // count accumulates past this in software

typedef struct {
    encoder_pins_t pins;
    encoder_cb_t cb;
    pcnt_unit_handle_t unit;
    tuning_detent_t det;
    tuning_btn_t btn;
} enc_t;

static enc_t s_enc[ENCODER_MAX];
static int s_n;

// Full x4 quadrature decode: each channel counts both edges of its own pin,
// with direction set by the level of the other pin.
static esp_err_t channel(pcnt_unit_handle_t unit, int edge_pin, int level_pin, bool invert)
{
    pcnt_chan_config_t cc = {.edge_gpio_num = edge_pin, .level_gpio_num = level_pin};
    pcnt_channel_handle_t ch;
    ESP_RETURN_ON_ERROR(pcnt_new_channel(unit, &cc, &ch), TAG, "channel");
    pcnt_channel_edge_action_t up = PCNT_CHANNEL_EDGE_ACTION_INCREASE, dn = PCNT_CHANNEL_EDGE_ACTION_DECREASE;
    ESP_RETURN_ON_ERROR(pcnt_channel_set_edge_action(ch, invert ? up : dn, invert ? dn : up), TAG, "edge");
    return pcnt_channel_set_level_action(ch, PCNT_CHANNEL_LEVEL_ACTION_KEEP, PCNT_CHANNEL_LEVEL_ACTION_INVERSE);
}

esp_err_t encoder_add(const encoder_pins_t *pins, const encoder_cb_t *cb)
{
    ESP_RETURN_ON_FALSE(s_n < ENCODER_MAX, ESP_ERR_NO_MEM, TAG, "too many encoders");
    enc_t *e = &s_enc[s_n];
    *e = (enc_t){.pins = *pins, .cb = *cb};
    int a = pins->reverse ? pins->pin_b : pins->pin_a;
    int b = pins->reverse ? pins->pin_a : pins->pin_b;

    // Pull-ups make a bare EC11 (common pin to ground) work without resistors.
    gpio_config_t io = {
        .pin_bit_mask = (1ULL << a) | (1ULL << b) | (pins->pin_sw >= 0 ? 1ULL << pins->pin_sw : 0),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&io), TAG, "gpio");

    pcnt_unit_config_t uc = {.low_limit = -PCNT_LIMIT, .high_limit = PCNT_LIMIT, .flags.accum_count = 1};
    ESP_RETURN_ON_ERROR(pcnt_new_unit(&uc, &e->unit), TAG, "unit");
    // Accumulation across the hardware limits needs watch points on them.
    ESP_RETURN_ON_ERROR(pcnt_unit_add_watch_point(e->unit, PCNT_LIMIT), TAG, "watch hi");
    ESP_RETURN_ON_ERROR(pcnt_unit_add_watch_point(e->unit, -PCNT_LIMIT), TAG, "watch lo");
    pcnt_glitch_filter_config_t gf = {.max_glitch_ns = 10000}; // contact chatter shorter than 10 us
    ESP_RETURN_ON_ERROR(pcnt_unit_set_glitch_filter(e->unit, &gf), TAG, "filter");
    ESP_RETURN_ON_ERROR(channel(e->unit, a, b, false), TAG, "chan A");
    ESP_RETURN_ON_ERROR(channel(e->unit, b, a, true), TAG, "chan B");

    ESP_RETURN_ON_ERROR(pcnt_unit_enable(e->unit), TAG, "enable");
    ESP_RETURN_ON_ERROR(pcnt_unit_clear_count(e->unit), TAG, "clear");
    ESP_RETURN_ON_ERROR(pcnt_unit_start(e->unit), TAG, "start");
    tuning_detent_init(&e->det, CONFIG_HL2_ENC_COUNTS_PER_DETENT, 0);
    tuning_btn_init(&e->btn, POLL_MS, BUTTON_STABLE_POLLS, ENCODER_LONG_MS);
    s_n++;
    if (pins->pin_sw >= 0) {
        ESP_LOGI(TAG, "%s: A=GPIO%d B=GPIO%d SW=GPIO%d", pins->name, a, b, pins->pin_sw);
    } else if (pins->sw_iox_bit >= 0) {
        ESP_LOGI(TAG, "%s: A=GPIO%d B=GPIO%d SW=expander P%d%s", pins->name, a, b, pins->sw_iox_bit,
                 iox_in_ok() ? "" : " (expander missing: no switch)");
    } else {
        ESP_LOGI(TAG, "%s: A=GPIO%d B=GPIO%d, no switch", pins->name, a, b);
    }
    return ESP_OK;
}

static void poll(enc_t *e, uint8_t iox_in)
{
    int count;
    if (pcnt_unit_get_count(e->unit, &count) == ESP_OK) {
        int32_t n = tuning_detent_update(&e->det, count);
        if (n != 0 && e->cb.on_turn) {
            e->cb.on_turn(n);
        }
    }
    int level; // switch closes to ground: 0 = pressed
    if (e->pins.pin_sw >= 0) {
        level = gpio_get_level(e->pins.pin_sw);
    } else if (e->pins.sw_iox_bit >= 0) {
        level = (iox_in >> e->pins.sw_iox_bit) & 1;
    } else {
        return;
    }
    tuning_btn_event_t ev = tuning_btn_update(&e->btn, level);
    if (ev == TUNING_BTN_CLICK && e->cb.on_click) {
        e->cb.on_click();
    } else if (ev == TUNING_BTN_LONG && e->cb.on_long) {
        e->cb.on_long();
    }
}

static void encoder_task(void *arg)
{
    (void)arg;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(POLL_MS));
        uint8_t iox_in = iox_read_inputs(); // one I2C read (if anything changed) for all switches
        for (int i = 0; i < s_n; i++) {
            poll(&s_enc[i], iox_in);
        }
    }
}

esp_err_t encoder_start(void)
{
    if (s_n == 0) {
        return ESP_OK;
    }
    if (xTaskCreatePinnedToCore(encoder_task, "encoder", 3072, NULL, 5, NULL, 0) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "%d encoder(s), %d counts/detent", s_n, CONFIG_HL2_ENC_COUNTS_PER_DETENT);
    return ESP_OK;
}
