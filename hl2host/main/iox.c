#include "iox.h"

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "sdkconfig.h"

static const char *TAG = "iox";

#ifdef CONFIG_HL2_IOX

#define I2C_HZ 400000
#define XFER_MS 20

static i2c_master_dev_handle_t s_in, s_out;
static SemaphoreHandle_t s_out_lock;
static uint8_t s_out_shadow = 0xFF; // the PCA8574 powers up with every pin high
static uint8_t s_in_last = 0xFF;
static bool s_in_valid;

static esp_err_t add(i2c_master_bus_handle_t bus, int addr, const char *what, i2c_master_dev_handle_t *dev)
{
    if (i2c_master_probe(bus, addr, XFER_MS) != ESP_OK) {
        ESP_LOGW(TAG, "%s expander not answering at 0x%02x", what, addr);
        return ESP_ERR_NOT_FOUND;
    }
    const i2c_device_config_t dc = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = addr,
        .scl_speed_hz = I2C_HZ,
    };
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(bus, &dc, dev), TAG, "add %s", what);
    ESP_LOGI(TAG, "%s expander at 0x%02x", what, addr);
    return ESP_OK;
}

esp_err_t iox_init(void)
{
    const i2c_master_bus_config_t bc = {
        .i2c_port = -1,
        .sda_io_num = CONFIG_HL2_I2C_PIN_SDA,
        .scl_io_num = CONFIG_HL2_I2C_PIN_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true, // backup only: the modules carry their own pull-ups
    };
    i2c_master_bus_handle_t bus;
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&bc, &bus), TAG, "bus");
    s_out_lock = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(s_out_lock, ESP_ERR_NO_MEM, TAG, "lock");

    if (add(bus, CONFIG_HL2_IOX_IN_ADDR, "input", &s_in) == ESP_OK) {
        // Inputs must be written high (weak pull-up) to be readable.
        const uint8_t all_high = 0xFF;
        if (i2c_master_transmit(s_in, &all_high, 1, XFER_MS) != ESP_OK) {
            ESP_LOGW(TAG, "input expander write failed");
        }
    } else {
        s_in = NULL;
    }
    if (add(bus, CONFIG_HL2_IOX_OUT_ADDR, "output", &s_out) == ESP_OK) {
        uint8_t dummy;
        if (i2c_master_transmit(s_out, &s_out_shadow, 1, XFER_MS) != ESP_OK ||
            i2c_master_receive(s_out, &dummy, 1, XFER_MS) != ESP_OK) { // the read clears its interrupt
            ESP_LOGW(TAG, "output expander write failed");
        }
    } else {
        s_out = NULL;
    }
#if CONFIG_HL2_IOX_PIN_INT >= 0
    const gpio_config_t io = {
        .pin_bit_mask = 1ULL << CONFIG_HL2_IOX_PIN_INT,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE, // open drain, shared by both chips
    };
    ESP_RETURN_ON_ERROR(gpio_config(&io), TAG, "int pin");
#endif
    return ESP_OK;
}

bool iox_in_ok(void) { return s_in != NULL; }
bool iox_out_ok(void) { return s_out != NULL; }

uint8_t iox_read_inputs(void)
{
    if (!s_in) {
        return 0xFF;
    }
#if CONFIG_HL2_IOX_PIN_INT >= 0
    // The line goes low on any input change and is released by a read. Both
    // chips share it, but only the input chip has inputs that change.
    if (s_in_valid && gpio_get_level(CONFIG_HL2_IOX_PIN_INT) != 0) {
        return s_in_last;
    }
#endif
    uint8_t v;
    if (i2c_master_receive(s_in, &v, 1, XFER_MS) == ESP_OK) {
        s_in_last = v;
        s_in_valid = true;
    }
    return s_in_last;
}

esp_err_t iox_set_output(int bit, bool level)
{
    if (!s_out || bit < 0 || bit > 7) {
        return ESP_ERR_INVALID_STATE;
    }
    xSemaphoreTake(s_out_lock, portMAX_DELAY);
    uint8_t v = level ? (uint8_t)(s_out_shadow | (1u << bit)) : (uint8_t)(s_out_shadow & ~(1u << bit));
    esp_err_t err = i2c_master_transmit(s_out, &v, 1, XFER_MS);
    if (err == ESP_OK) {
        s_out_shadow = v;
    }
    xSemaphoreGive(s_out_lock);
    return err;
}

#else // no expanders fitted

esp_err_t iox_init(void)
{
    ESP_LOGI(TAG, "no I/O expanders configured");
    return ESP_OK;
}
bool iox_in_ok(void) { return false; }
bool iox_out_ok(void) { return false; }
uint8_t iox_read_inputs(void) { return 0xFF; }
esp_err_t iox_set_output(int bit, bool level)
{
    (void)bit;
    (void)level;
    return ESP_ERR_INVALID_STATE;
}

#endif
