#include "i2c_bus.h"

#include "esp_check.h"
#include "sdkconfig.h"

static const char *TAG = "i2c_bus";

static i2c_master_bus_handle_t s_bus;

esp_err_t i2c_bus_get(i2c_master_bus_handle_t *bus)
{
    if (!s_bus) {
        const i2c_master_bus_config_t bc = {
            .i2c_port = -1,
            .sda_io_num = CONFIG_HL2_I2C_PIN_SDA,
            .scl_io_num = CONFIG_HL2_I2C_PIN_SCL,
            .clk_source = I2C_CLK_SRC_DEFAULT,
            .glitch_ignore_cnt = 7,
            .flags.enable_internal_pullup = true, // backup only: the modules carry their own pull-ups
        };
        ESP_RETURN_ON_ERROR(i2c_new_master_bus(&bc, &s_bus), TAG, "bus");
    }
    *bus = s_bus;
    return ESP_OK;
}
