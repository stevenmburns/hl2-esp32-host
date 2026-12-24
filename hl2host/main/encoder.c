#include "encoder.h"

#include "driver/gpio.h"
#include "driver/pulse_cnt.h"
#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include "tuning.h"

static const char *TAG = "encoder";

#define POLL_MS 5
#define BUTTON_STABLE_POLLS 4 // 20 ms of agreement counts as a press or release
#define PCNT_LIMIT 10000      // count accumulates past this in software

#ifdef CONFIG_HL2_ENC_REVERSE
#define PIN_A CONFIG_HL2_ENC_PIN_B
#define PIN_B CONFIG_HL2_ENC_PIN_A
#else
#define PIN_A CONFIG_HL2_ENC_PIN_A
#define PIN_B CONFIG_HL2_ENC_PIN_B
#endif

static pcnt_unit_handle_t s_unit;
static encoder_cb_t s_cb;

// Full x4 quadrature decode: each channel counts both edges of its own pin,
// with direction set by the level of the other pin.
static esp_err_t channel(int edge_pin, int level_pin, bool invert)
{
    pcnt_chan_config_t cc = {.edge_gpio_num = edge_pin, .level_gpio_num = level_pin};
    pcnt_channel_handle_t ch;
    ESP_RETURN_ON_ERROR(pcnt_new_channel(s_unit, &cc, &ch), TAG, "channel");
    pcnt_channel_edge_action_t up = PCNT_CHANNEL_EDGE_ACTION_INCREASE, dn = PCNT_CHANNEL_EDGE_ACTION_DECREASE;
    ESP_RETURN_ON_ERROR(pcnt_channel_set_edge_action(ch, invert ? up : dn, invert ? dn : up), TAG, "edge");
    return pcnt_channel_set_level_action(ch, PCNT_CHANNEL_LEVEL_ACTION_KEEP, PCNT_CHANNEL_LEVEL_ACTION_INVERSE);
}

static void encoder_task(void *arg)
{
    (void)arg;
    int count = 0;
    pcnt_unit_get_count(s_unit, &count);
    tuning_detent_t det;
    tuning_detent_init(&det, CONFIG_HL2_ENC_COUNTS_PER_DETENT, count);

    tuning_btn_t btn; // switch closes to ground: 0 = pressed
    tuning_btn_init(&btn, POLL_MS, BUTTON_STABLE_POLLS, ENCODER_LONG_MS);
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(POLL_MS));
        if (pcnt_unit_get_count(s_unit, &count) == ESP_OK) {
            int32_t n = tuning_detent_update(&det, count);
            if (n != 0 && s_cb.on_turn) {
                s_cb.on_turn(n);
            }
        }
        tuning_btn_event_t ev = tuning_btn_update(&btn, gpio_get_level(CONFIG_HL2_ENC_PIN_SW));
        if (ev == TUNING_BTN_CLICK && s_cb.on_click) {
            s_cb.on_click();
        } else if (ev == TUNING_BTN_LONG && s_cb.on_long) {
            s_cb.on_long();
        }
    }
}

esp_err_t encoder_start(const encoder_cb_t *cb)
{
    s_cb = *cb;
    // Pull-ups make a bare EC11 (common pin to ground) work without resistors.
    gpio_config_t io = {
        .pin_bit_mask = (1ULL << PIN_A) | (1ULL << PIN_B) | (1ULL << CONFIG_HL2_ENC_PIN_SW),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&io), TAG, "gpio");

    pcnt_unit_config_t uc = {.low_limit = -PCNT_LIMIT, .high_limit = PCNT_LIMIT, .flags.accum_count = 1};
    ESP_RETURN_ON_ERROR(pcnt_new_unit(&uc, &s_unit), TAG, "unit");
    // Accumulation across the hardware limits needs watch points on them.
    ESP_RETURN_ON_ERROR(pcnt_unit_add_watch_point(s_unit, PCNT_LIMIT), TAG, "watch hi");
    ESP_RETURN_ON_ERROR(pcnt_unit_add_watch_point(s_unit, -PCNT_LIMIT), TAG, "watch lo");
    pcnt_glitch_filter_config_t gf = {.max_glitch_ns = 10000}; // contact chatter shorter than 10 us
    ESP_RETURN_ON_ERROR(pcnt_unit_set_glitch_filter(s_unit, &gf), TAG, "filter");
    ESP_RETURN_ON_ERROR(channel(PIN_A, PIN_B, false), TAG, "chan A");
    ESP_RETURN_ON_ERROR(channel(PIN_B, PIN_A, true), TAG, "chan B");

    ESP_RETURN_ON_ERROR(pcnt_unit_enable(s_unit), TAG, "enable");
    ESP_RETURN_ON_ERROR(pcnt_unit_clear_count(s_unit), TAG, "clear");
    ESP_RETURN_ON_ERROR(pcnt_unit_start(s_unit), TAG, "start");
    if (xTaskCreatePinnedToCore(encoder_task, "encoder", 3072, NULL, 5, NULL, 0) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "A=GPIO%d B=GPIO%d SW=GPIO%d, %d counts/detent", PIN_A, PIN_B, CONFIG_HL2_ENC_PIN_SW,
             CONFIG_HL2_ENC_COUNTS_PER_DETENT);
    return ESP_OK;
}
