#include "audio.h"

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "driver/i2c_master.h"
#include "driver/i2s_std.h"
#include "esp_check.h"
#include "esp_codec_dev.h"
#include "esp_codec_dev_defaults.h"
#include "esp_log.h"
#include "board.h"

static const char *TAG = "audio";

// Half a second: internal RAM is short with no PSRAM.
#define PLAY_BUF_BYTES   (AUDIO_RATE / 2 * sizeof(int16_t))
#define PLAY_START_BYTES (3 * 4 * AUDIO_FRAME * sizeof(int16_t))

// One ES8311 for both the speaker (through an NS4150B amplifier that is always
// on) and the analog MEMS microphone, with no MCLK line: the codec clocks
// itself from BCLK. At 8 kHz it needs BCLK of at least 512 kHz, so samples go
// in 32-bit slots (8 kHz x 2 x 32), with the 16-bit audio in the top half.
static esp_codec_dev_handle_t s_codec;
static StreamBufferHandle_t s_play;
static audio_mic_cb_t s_mic_cb;
static volatile bool s_playing;
static volatile bool s_loopback;

static esp_err_t codec_open(void)
{
    i2s_chan_handle_t tx, rx;
    i2s_chan_config_t channel_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    channel_cfg.auto_clear = true;
    ESP_RETURN_ON_ERROR(i2s_new_channel(&channel_cfg, &tx, &rx), TAG, "I2S channel");
    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(AUDIO_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_MONO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = BOARD_I2S_BCLK,
            .ws = BOARD_I2S_WS,
            .dout = BOARD_I2S_DOUT,
            .din = BOARD_I2S_DIN,
        },
    };
    ESP_RETURN_ON_ERROR(i2s_channel_init_std_mode(tx, &std_cfg), TAG, "I2S tx");
    ESP_RETURN_ON_ERROR(i2s_channel_init_std_mode(rx, &std_cfg), TAG, "I2S rx");
    audio_codec_i2s_cfg_t data_cfg = {.port = I2S_NUM_0, .rx_handle = rx, .tx_handle = tx};
    const audio_codec_data_if_t *data_if = audio_codec_new_i2s_data(&data_cfg);

    audio_codec_i2c_cfg_t i2c_cfg = {
        .port = I2C_NUM_0,
        .addr = BOARD_ES8311_ADDR << 1,  // esp_codec_dev takes the 8-bit address
        .bus_handle = board_codec_i2c_bus(),
    };
    const audio_codec_ctrl_if_t *ctrl_if = audio_codec_new_i2c_ctrl(&i2c_cfg);
    const audio_codec_gpio_if_t *gpio_if = audio_codec_new_gpio();
    ESP_RETURN_ON_FALSE(data_if && ctrl_if && gpio_if, ESP_FAIL, TAG, "ES8311 interfaces");

    es8311_codec_cfg_t codec_cfg = {
        .ctrl_if = ctrl_if,
        .gpio_if = gpio_if,
        .codec_mode = ESP_CODEC_DEV_WORK_MODE_BOTH,
        .pa_pin = -1,
        .use_mclk = false,
        .digital_mic = false,
    };
    const audio_codec_if_t *codec_if = es8311_codec_new(&codec_cfg);
    ESP_RETURN_ON_FALSE(codec_if, ESP_FAIL, TAG, "ES8311 codec");
    esp_codec_dev_cfg_t device_cfg = {
        .dev_type = ESP_CODEC_DEV_TYPE_IN_OUT,
        .codec_if = codec_if,
        .data_if = data_if,
    };
    s_codec = esp_codec_dev_new(&device_cfg);
    ESP_RETURN_ON_FALSE(s_codec, ESP_FAIL, TAG, "ES8311 device");
    esp_codec_dev_sample_info_t fs = {
        .bits_per_sample = 32,
        .channel = 1,
        .sample_rate = AUDIO_RATE,
    };
    ESP_RETURN_ON_FALSE(esp_codec_dev_open(s_codec, &fs) == ESP_CODEC_DEV_OK, ESP_FAIL, TAG, "ES8311 open");
    return ESP_OK;
}

static void play_task(void *arg)
{
    int16_t mono[AUDIO_FRAME];
    int32_t out[AUDIO_FRAME];
    for (;;) {
        size_t got = 0;
        if (!s_playing && xStreamBufferBytesAvailable(s_play) >= PLAY_START_BYTES) s_playing = true;
        if (s_playing) {
            got = xStreamBufferReceive(s_play, mono, sizeof(mono), 0);
            if (got < sizeof(mono)) s_playing = false;
        }
        memset((uint8_t *)mono + got, 0, sizeof(mono) - got);
        for (size_t i = 0; i < AUDIO_FRAME; i++) out[i] = (int32_t)mono[i] << 16;
        // Blocks for ~20 ms; the I2S clock paces this loop.
        esp_codec_dev_write(s_codec, out, sizeof(out));
    }
}

static void mic_task(void *arg)
{
    int32_t in[AUDIO_FRAME];
    int16_t mono[AUDIO_FRAME];
    for (;;) {
        if (esp_codec_dev_read(s_codec, in, sizeof(in)) != ESP_CODEC_DEV_OK) {
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        for (size_t i = 0; i < AUDIO_FRAME; i++) mono[i] = in[i] >> 16;
        if (s_loopback) {
            xStreamBufferSend(s_play, mono, sizeof(mono), 0);
        } else if (s_mic_cb) {
            s_mic_cb(mono, AUDIO_FRAME);
        }
    }
}

esp_err_t audio_init(audio_mic_cb_t mic_cb)
{
    s_mic_cb = mic_cb;
    s_play = xStreamBufferCreate(PLAY_BUF_BYTES, 1);
    ESP_RETURN_ON_FALSE(s_play, ESP_ERR_NO_MEM, TAG, "play buffer");
    ESP_RETURN_ON_ERROR(codec_open(), TAG, "codec");

    xTaskCreate(play_task, "audio_play", 4096, NULL, 20, NULL);
    xTaskCreate(mic_task, "audio_mic", 4096, NULL, 19, NULL);
    ESP_LOGI(TAG, "Cardputer-Adv audio running at %d Hz mono", AUDIO_RATE);
    return ESP_OK;
}

void audio_play_push(const int16_t *pcm, size_t samples)
{
    xStreamBufferSend(s_play, pcm, samples * sizeof(int16_t), 0);
}

void audio_play_flush(void)
{
    xStreamBufferReset(s_play);
}

bool audio_is_playing(void)
{
    return s_playing;
}

void audio_set_volume(int percent)
{
    if (s_codec) esp_codec_dev_set_out_vol(s_codec, percent);
}

void audio_set_mic_gain(int db)
{
    if (s_codec) esp_codec_dev_set_in_gain(s_codec, db);
}

void audio_set_loopback(bool on)
{
    s_loopback = on;
    if (!on) audio_play_flush();
}

bool audio_loopback(void)
{
    return s_loopback;
}
