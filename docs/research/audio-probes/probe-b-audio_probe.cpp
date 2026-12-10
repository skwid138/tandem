// AUDIO PROBE B (a research probe, never part of the firmware): a minimal
// ES8311 + ESP-IDF I2S std backend, built only to measure size. One voice; a
// task copies queued PCM into the I2S DMA ring. Built at 9efbdfd with
// firmware/cardputer/platformio.ini unchanged; the main.cpp edits are in
// probe-b-main.diff, and this file goes in firmware/cardputer/src/.
#include <M5Unified.h>
#include <driver/i2s_std.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

namespace {
constexpr std::uint8_t kEs8311 = 0x18;
i2s_chan_handle_t s_tx = nullptr;
QueueHandle_t s_queue = nullptr;
struct Clip { const std::int16_t* pcm; std::size_t samples; };

void audioTask(void*) {
  Clip clip;
  for (;;) {
    if (xQueueReceive(s_queue, &clip, portMAX_DELAY) == pdTRUE) {
      std::size_t written = 0;
      i2s_channel_write(s_tx, clip.pcm, clip.samples * sizeof(std::int16_t), &written, portMAX_DELAY);
    }
  }
}
}  // namespace

bool probeAudioBegin() {
  // The same eight writes as M5Unified 0.3.1's _speaker_enabled_cb_cardputer_adv
  // (MIT licence, M5Stack).
  static constexpr std::uint8_t regs[][2] = {{0x00, 0x80}, {0x01, 0xB5}, {0x02, 0x18}, {0x0D, 0x01},
                                             {0x12, 0x00}, {0x13, 0x10}, {0x32, 0xBF}, {0x37, 0x08}};
  bool ok = true;
  for (const auto& r : regs) ok = M5.In_I2C.writeRegister8(kEs8311, r[0], r[1], 100000) && ok;
  i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_1, I2S_ROLE_MASTER);
  chan.dma_desc_num = 4;
  chan.dma_frame_num = 256;
  chan.auto_clear = true;
  if (i2s_new_channel(&chan, &s_tx, nullptr) != ESP_OK) return false;
  i2s_std_config_t std = {
      .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(16000),
      .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO),
      .gpio_cfg = {.mclk = I2S_GPIO_UNUSED, .bclk = GPIO_NUM_41, .ws = GPIO_NUM_43, .dout = GPIO_NUM_42,
                   .din = I2S_GPIO_UNUSED, .invert_flags = {false, false, false}},
  };
  std.slot_cfg.slot_mask = I2S_STD_SLOT_BOTH;
  if (i2s_channel_init_std_mode(s_tx, &std) != ESP_OK || i2s_channel_enable(s_tx) != ESP_OK) return false;
  s_queue = xQueueCreate(2, sizeof(Clip));
  return ok && xTaskCreatePinnedToCore(audioTask, "cue", 2048, nullptr, 2, nullptr, 0) == pdPASS;
}

bool probeAudioPlay(const std::int16_t* pcm, std::size_t samples) {
  Clip clip{pcm, samples};
  return s_queue && xQueueSend(s_queue, &clip, 0) == pdTRUE;
}
