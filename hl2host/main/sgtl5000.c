#include "sgtl5000.h"

#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "i2c_bus.h"
#include "sdkconfig.h"

static const char *TAG = "sgtl5000";

#define I2C_HZ 400000
#define XFER_MS 20

// Register addresses and fields from the NXP SGTL5000 datasheet.
#define CHIP_ID 0x0000
#define CHIP_DIG_POWER 0x0002
#define CHIP_CLK_CTRL 0x0004
#define CHIP_I2S_CTRL 0x0006
#define CHIP_SSS_CTRL 0x000A
#define CHIP_ADCDAC_CTRL 0x000E
#define CHIP_DAC_VOL 0x0010
#define CHIP_ANA_ADC_CTRL 0x0020
#define CHIP_ANA_HP_CTRL 0x0022
#define CHIP_ANA_CTRL 0x0024
#define CHIP_LINREG_CTRL 0x0026
#define CHIP_REF_CTRL 0x0028
#define CHIP_MIC_CTRL 0x002A
#define CHIP_LINE_OUT_CTRL 0x002C
#define CHIP_LINE_OUT_VOL 0x002E
#define CHIP_ANA_POWER 0x0030
#define CHIP_SHORT_CTRL 0x003C

// CHIP_ANA_CTRL bits
#define ANA_MUTE_LO (1u << 8)
#define ANA_EN_ZCD_HP (1u << 5)
#define ANA_MUTE_HP (1u << 4)
#define ANA_SELECT_ADC_LINEIN (1u << 2) // clear = microphone
#define ANA_EN_ZCD_ADC (1u << 1)
#define ANA_MUTE_ADC (1u << 0)

static i2c_master_dev_handle_t s_dev;
static uint16_t s_ana_ctrl;

static esp_err_t wr(uint16_t reg, uint16_t val)
{
    const uint8_t b[4] = {reg >> 8, reg & 0xFF, val >> 8, val & 0xFF}; // all big-endian
    return i2c_master_transmit(s_dev, b, sizeof(b), XFER_MS);
}

static esp_err_t rd(uint16_t reg, uint16_t *val)
{
    const uint8_t r[2] = {reg >> 8, reg & 0xFF};
    uint8_t v[2];
    ESP_RETURN_ON_ERROR(i2c_master_transmit_receive(s_dev, r, 2, v, 2, XFER_MS), TAG, "read 0x%04x", reg);
    *val = (uint16_t)(v[0] << 8 | v[1]);
    return ESP_OK;
}

esp_err_t sgtl5000_init(void)
{
    i2c_master_bus_handle_t bus;
    ESP_RETURN_ON_ERROR(i2c_bus_get(&bus), TAG, "bus");
    if (i2c_master_probe(bus, CONFIG_HL2_SGTL5000_ADDR, XFER_MS) != ESP_OK) {
        ESP_LOGE(TAG, "codec not answering at 0x%02x", CONFIG_HL2_SGTL5000_ADDR);
        return ESP_ERR_NOT_FOUND;
    }
    const i2c_device_config_t dc = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = CONFIG_HL2_SGTL5000_ADDR,
        .scl_speed_hz = I2C_HZ,
    };
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(bus, &dc, &s_dev), TAG, "add");
    uint16_t id;
    ESP_RETURN_ON_ERROR(rd(CHIP_ID, &id), TAG, "id");
    if (id >> 8 != 0xA0) {
        ESP_LOGE(TAG, "unexpected chip id 0x%04x at 0x%02x", id, CONFIG_HL2_SGTL5000_ADDR);
        return ESP_ERR_NOT_FOUND;
    }

    // Power-up for the Teensy board's supplies (VDDA and VDDIO at 3.3 V,
    // VDDD from its own 1.8 V regulator). These values are the ones PJRC's
    // MIT-licensed Teensy Audio Library uses on this board, except the
    // sample rate (48 kHz here) and the final output settings.
    static const uint16_t seq[][2] = {
        {CHIP_ANA_POWER, 0x4060},     // stereo DAC and ADC, reference on; VDDD external
        {CHIP_LINREG_CTRL, 0x006C},   // charge pump from VDDIO: VDDA and VDDIO above 3.1 V
        {CHIP_REF_CTRL, 0x01F2},      // VAG 1.575 V, normal ramp, +12.5 % bias current
        {CHIP_LINE_OUT_CTRL, 0x0F22}, // line out VAG 1.65 V, 0.54 mA bias
        {CHIP_SHORT_CTRL, 0x4446},    // headphone short trip at 125 mA
        {CHIP_ANA_CTRL, 0x0137},      // everything muted, zero-cross detectors on
        {CHIP_ANA_POWER, 0x40FF},     // line out, headphone (capless), ADC, DAC, VAG up
        {CHIP_DIG_POWER, 0x0073},     // I2S in and out, DAP, DAC, ADC
    };
    for (size_t i = 0; i < sizeof(seq) / sizeof(seq[0]); i++) {
        ESP_RETURN_ON_ERROR(wr(seq[i][0], seq[i][1]), TAG, "write 0x%04x", seq[i][0]);
    }
    vTaskDelay(pdMS_TO_TICKS(400)); // VAG ramp
    static const uint16_t seq2[][2] = {
        {CHIP_LINE_OUT_VOL, 0x1D1D}, // about 1.3 V peak to peak
        {CHIP_CLK_CTRL, 0x0008},     // 48 kHz, MCLK = 256 x Fs
        {CHIP_I2S_CTRL, 0x0030},     // slave, BCLK = 64 x Fs, 16-bit I2S format
        {CHIP_SSS_CTRL, 0x0010},     // I2S in -> DAC, ADC -> I2S out
        {CHIP_ADCDAC_CTRL, 0x0000},  // DAC unmuted
        {CHIP_DAC_VOL, 0x3C3C},      // DAC 0 dB
        {CHIP_ANA_HP_CTRL, 0x1818},  // headphone 0 dB (0.5 dB steps, 0x00 = +12 dB)
        {CHIP_MIC_CTRL, 0x0171},     // mic bias 2 k from 3.0 V, preamp +20 dB
        {CHIP_ANA_ADC_CTRL, 0x0000}, // ADC 0 dB
    };
    for (size_t i = 0; i < sizeof(seq2) / sizeof(seq2[0]); i++) {
        ESP_RETURN_ON_ERROR(wr(seq2[i][0], seq2[i][1]), TAG, "write 0x%04x", seq2[i][0]);
    }
    // Headphone from the DAC, ADC from the microphone, all outputs on.
    s_ana_ctrl = ANA_EN_ZCD_HP | ANA_EN_ZCD_ADC;
    ESP_RETURN_ON_ERROR(wr(CHIP_ANA_CTRL, s_ana_ctrl), TAG, "unmute");
    ESP_LOGI(TAG, "SGTL5000 rev %u at 0x%02x: 48 kHz, headphone 0 dB", id & 0xFF, CONFIG_HL2_SGTL5000_ADDR);
    return ESP_OK;
}

esp_err_t sgtl5000_hp_mute(bool mute)
{
    if (!s_dev) {
        return ESP_ERR_INVALID_STATE;
    }
    s_ana_ctrl = mute ? (uint16_t)(s_ana_ctrl | ANA_MUTE_HP) : (uint16_t)(s_ana_ctrl & ~ANA_MUTE_HP);
    return wr(CHIP_ANA_CTRL, s_ana_ctrl);
}
