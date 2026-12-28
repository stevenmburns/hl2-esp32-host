#include "audio_out.h"

#include "audio_fifo.h"
#include "driver/i2s_std.h"
#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sgtl5000.h"
#include "sdkconfig.h"

static const char *TAG = "audio_out";

#define BLOCK 240 // frames per write: 5 ms, one DMA buffer

static audio_fifo_t s_fifo;
static i2s_chan_handle_t s_tx;
static volatile bool s_playing;
static volatile uint32_t s_underruns, s_overruns, s_blocks;

static void audio_task(void *arg)
{
    (void)arg;
    static int16_t mono[BLOCK], stereo[2 * BLOCK];
    for (;;) {
        if (!s_playing && audio_fifo_fill(&s_fifo) >= AUDIO_OUT_TARGET_FILL) {
            s_playing = true;
        }
        uint32_t got = 0;
        if (s_playing) {
            got = audio_fifo_get(&s_fifo, mono, BLOCK);
            if (got < BLOCK) {
                s_underruns++;
                s_playing = false; // refill to the target before resuming
            }
        }
        for (uint32_t k = 0; k < BLOCK; k++) {
            int16_t v = k < got ? mono[k] : 0;
            stereo[2 * k] = v; // same signal on both channels
            stereo[2 * k + 1] = v;
        }
        size_t written;
        i2s_channel_write(s_tx, stereo, sizeof(stereo), &written, portMAX_DELAY); // paced by the I2S clock
        s_blocks++;
    }
}

esp_err_t audio_out_start(void)
{
    i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    cc.dma_desc_num = 4;
    cc.dma_frame_num = BLOCK;
    ESP_RETURN_ON_ERROR(i2s_new_channel(&cc, &s_tx, NULL), TAG, "channel");
    i2s_std_config_t sc = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(AUDIO_OUT_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
#ifdef CONFIG_HL2_AUDIO_SGTL5000
            .mclk = CONFIG_HL2_I2S_PIN_MCLK, // 256 x Fs = 12.288 MHz
#else
            .mclk = I2S_GPIO_UNUSED,
#endif
            .bclk = CONFIG_HL2_I2S_PIN_BCLK,
            .ws = CONFIG_HL2_I2S_PIN_WS,
            .dout = CONFIG_HL2_I2S_PIN_DOUT,
            .din = I2S_GPIO_UNUSED,
        },
    };
#ifdef CONFIG_HL2_AUDIO_SGTL5000
    sc.slot_cfg.slot_bit_width = I2S_SLOT_BIT_WIDTH_32BIT; // BCLK = 64 x Fs, as the codec is set up
#endif
    ESP_RETURN_ON_ERROR(i2s_channel_init_std_mode(s_tx, &sc), TAG, "std mode");
    ESP_RETURN_ON_ERROR(i2s_channel_enable(s_tx), TAG, "enable");
#ifdef CONFIG_HL2_AUDIO_SGTL5000
    // The codec is a clock slave: set it up once its clocks are running.
    ESP_RETURN_ON_ERROR(sgtl5000_init(), TAG, "codec");
#endif
    // Core 1 with the radio task, above it: it only wakes per DMA block.
    if (xTaskCreatePinnedToCore(audio_task, "audio", 4096, NULL, 12, NULL, 1) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
#ifdef CONFIG_HL2_AUDIO_SGTL5000
    ESP_LOGI(TAG, "I2S %d Hz: MCLK GPIO%d, BCLK GPIO%d, WS GPIO%d, DOUT GPIO%d", AUDIO_OUT_RATE,
             CONFIG_HL2_I2S_PIN_MCLK, CONFIG_HL2_I2S_PIN_BCLK, CONFIG_HL2_I2S_PIN_WS, CONFIG_HL2_I2S_PIN_DOUT);
#else
    ESP_LOGI(TAG, "I2S %d Hz: BCLK GPIO%d, WS GPIO%d, DOUT GPIO%d", AUDIO_OUT_RATE, CONFIG_HL2_I2S_PIN_BCLK,
             CONFIG_HL2_I2S_PIN_WS, CONFIG_HL2_I2S_PIN_DOUT);
#endif
    return ESP_OK;
}

int audio_out_write(const float *x, int n)
{
    int16_t tmp[256];
    int done = 0;
    while (done < n) {
        int len = n - done < 256 ? n - done : 256;
        for (int k = 0; k < len; k++) {
            float v = x[done + k] * 32767.0f;
            v = v > 32767.0f ? 32767.0f : v < -32767.0f ? -32767.0f : v;
            tmp[k] = (int16_t)(v + (v >= 0.0f ? 0.5f : -0.5f)); // round; lrintf is a library call
        }
        uint32_t put = audio_fifo_put(&s_fifo, tmp, (uint32_t)len);
        done += (int)put;
        if (put < (uint32_t)len) {
            s_overruns++;
            break;
        }
    }
    return done;
}

uint32_t audio_out_fill(void)
{
    return audio_fifo_fill(&s_fifo);
}

bool audio_out_playing(void)
{
    return s_playing;
}

audio_out_stats_t audio_out_stats(void)
{
    return (audio_out_stats_t){.underruns = s_underruns, .overruns = s_overruns, .blocks = s_blocks};
}
