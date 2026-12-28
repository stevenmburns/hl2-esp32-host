// The one I2C bus, shared by the I/O expanders and the audio codec.
#pragma once

#include "driver/i2c_master.h"
#include "esp_err.h"

// Creates the bus on first use (SDA and SCL from menuconfig). Safe to call
// from start-up code only: the first call is not locked.
esp_err_t i2c_bus_get(i2c_master_bus_handle_t *bus);
