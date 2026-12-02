// I2S microphone (INMP441-style) and I2S amplifier (MAX98357A-style) on two
// separate I2S controllers, ESP-IDF 5.x standard-mode driver.
#include "port.hpp"  // first: pulls in FreeRTOS.h ahead of task.h/queue.h

#include <algorithm>
#include <cstring>

#include "driver/i2s_std.h"
#include "driver/i2s_pdm.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/task.h"
#include "speaker_queue.hpp"

namespace hgp {
namespace {

const char* TAG = "hg.audio";
constexpr size_t kMicChunk = 320;           // 20 ms at 16 kHz
constexpr size_t kSpeakerBuffer = 48 * 1024;  // ~1.5 s at 16 kHz; the server paces 0.5 s ahead
constexpr size_t kSpeakerChunk = 512;       // samples per I2S write
constexpr uint32_t kPrimeMs = 180;    // hold playback until the queue holds this much, so
                                      // the first frames never race the channel open (a start click)
constexpr uint32_t kPrimeWaitMaxMs = 400;  // ... but never hold the queue back longer than this:
                                      // a reply shorter than the prime window would otherwise
                                      // never start playing at all
constexpr uint32_t kDrainSettleMs = 100;  // the DMA still plays what write() queued when the
                                      // queue ran dry; give it time to finish before the
                                      // channel (and the amp clock) goes away
// A click is a step in the signal, and enabling or disabling the I2S channel steps it hard:
// the DAC jumps from 0 to whatever the first sample is and back. Ramp the first and last few
// milliseconds so the waveform starts and ends at silence (what xiaozhi-esp32's codecs do with
// their own fade and PA sequencing).
constexpr uint32_t kFadeMs = 5;

i2s_std_config_t std_config(uint32_t rate, i2s_data_bit_width_t bits, int bclk, int ws, int dout, int din) {
  i2s_std_config_t cfg = {};
  cfg.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(rate);
  cfg.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(bits, I2S_SLOT_MODE_MONO);
  cfg.gpio_cfg.mclk = I2S_GPIO_UNUSED;
  cfg.gpio_cfg.bclk = static_cast<gpio_num_t>(bclk);
  cfg.gpio_cfg.ws = static_cast<gpio_num_t>(ws);
  cfg.gpio_cfg.dout = dout < 0 ? I2S_GPIO_UNUSED : static_cast<gpio_num_t>(dout);
  cfg.gpio_cfg.din = din < 0 ? I2S_GPIO_UNUSED : static_cast<gpio_num_t>(din);
  return cfg;
}

}  // namespace

uint32_t speaker_now_ms() { return static_cast<uint32_t>(esp_timer_get_time() / 1000); }

void log_underruns(const char* tag, const hg::SpeakerUnderruns::Totals& t) {
  ESP_LOGI(tag, "playback ended: %u underruns, %u ms in total, longest %u ms", static_cast<unsigned>(t.count),
           static_cast<unsigned>(t.total_ms), static_cast<unsigned>(t.longest_ms));
}

// --------------------------------------------------------------------------
// Microphone

bool I2sMic::begin(const I2sMicConfig& cfg) {
  // The PDM2PCM converter only exists on I2S0 (ESP32-S3); plain I2S stays on I2S1,
  // which leaves I2S0 free for the speaker on boards that have one.
  i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(cfg.pdm ? I2S_NUM_0 : I2S_NUM_1, I2S_ROLE_MASTER);
  if (i2s_new_channel(&chan, nullptr, &rx_) != ESP_OK) return false;
  if (cfg.pdm) {
    // PDM mic (e.g. Waveshare Knob-Touch-LCD-1.8): sck = PDM clock, sd = data.
    i2s_pdm_rx_config_t pdm_cfg = {
        .clk_cfg = I2S_PDM_RX_CLK_DEFAULT_CONFIG(rate_),
        .slot_cfg = I2S_PDM_RX_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO),
        .gpio_cfg = {.clk = static_cast<gpio_num_t>(cfg.sck),
                     .din = static_cast<gpio_num_t>(cfg.sd),
                     .invert_flags = {.clk_inv = false}},
    };
    if (i2s_channel_init_pdm_rx_mode(rx_, &pdm_cfg) != ESP_OK) return false;
    pdm_ = true;
  } else {
    // 24-bit samples in a 32-bit slot. INMP441 uses the left slot.
    // right selects the other slot (MSM261 with L/R tied high).
    i2s_std_config_t std_cfg = std_config(rate_, I2S_DATA_BIT_WIDTH_32BIT, cfg.sck, cfg.ws, -1, cfg.sd);
    std_cfg.slot_cfg.slot_mask = cfg.right ? I2S_STD_SLOT_RIGHT : I2S_STD_SLOT_LEFT;
    if (i2s_channel_init_std_mode(rx_, &std_cfg) != ESP_OK) return false;
  }
  xTaskCreate(&I2sMic::task, "hg-mic", 4096, this, 6, nullptr);
  ESP_LOGI(TAG, "microphone ready (%s)", pdm_ ? "pdm" : "i2s");
  return true;
}

bool I2sMic::start(uint32_t sample_rate) {
  if (!rx_) return false;
  if (sample_rate != rate_) {
    i2s_std_clk_config_t clk = I2S_STD_CLK_DEFAULT_CONFIG(sample_rate);
    if (i2s_channel_reconfig_std_clock(rx_, &clk) != ESP_OK) return false;
    rate_ = sample_rate;
  }
  if (i2s_channel_enable(rx_) != ESP_OK) return false;
  capturing_ = true;
  return true;
}

void I2sMic::stop() {
  if (!capturing_) return;
  capturing_ = false;
  i2s_channel_disable(rx_);
}

void I2sMic::task(void* arg) {
  auto* self = static_cast<I2sMic*>(arg);
  int16_t pcm[kMicChunk];
  for (;;) {
    if (!self->capturing_) {
      vTaskDelay(pdMS_TO_TICKS(10));
      continue;
    }
    size_t got = 0;
    if (self->pdm_) {
      // PDM decimation yields 16-bit samples straight out of the driver.
      // The onboard MEMS runs quiet: ~x4 digital gain puts speech in a
      // comfortable range for the server-side VAD/STT.
      i2s_channel_read(self->rx_, pcm, sizeof(pcm), &got, pdMS_TO_TICKS(100));
      if (got == 0) continue;
      size_t n = got / sizeof(int16_t);
      for (size_t i = 0; i < n; ++i) {
        pcm[i] = static_cast<int16_t>(std::max<int32_t>(-32768, std::min<int32_t>(32767, pcm[i] * 4)));
      }
      if (self->capturing_) events::post(EventType::Mic, pcm, n * sizeof(int16_t));
      continue;
    }
    int32_t raw[kMicChunk];
    // A read that spans DMA buffers can return ESP_ERR_TIMEOUT with part of the data in `got`
    // (seen on ESP-IDF 6.0.1): keep what arrived instead of dropping the whole read.
    i2s_channel_read(self->rx_, raw, sizeof(raw), &got, pdMS_TO_TICKS(100));
    if (got == 0) continue;
    size_t n = got / sizeof(int32_t);
    for (size_t i = 0; i < n; ++i) {
      // 24-bit sample left-aligned in 32 bits; keep the top 16 with a little gain.
      int32_t s = raw[i] >> 13;
      pcm[i] = static_cast<int16_t>(std::max<int32_t>(-32768, std::min<int32_t>(32767, s)));
    }
    if (self->capturing_) events::post(EventType::Mic, pcm, n * sizeof(int16_t));
  }
}

// --------------------------------------------------------------------------
// Speaker

bool I2sSpeaker::begin(const I2sSpeakerConfig& cfg) {
  i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
  chan.auto_clear = true;  // silence on underrun instead of repeating the last buffer
  // Explicit DMA like xiaozhi-esp32's raw-I2S codec: the default ring is short enough that a
  // scheduler hiccup leaves the amp reading a half-filled buffer, and that is audible as crackle.
  chan.dma_desc_num = 6;
  chan.dma_frame_num = 240;
  if (i2s_new_channel(&chan, &tx_, nullptr) != ESP_OK) return false;
  // 32-bit slots, not 16: the amp clocks whole 32-bit frames, and handing it 16-bit slots makes
  // it sample the shift register on the wrong edge — broadband noise under speech, the crackle.
  // The samples stay 16-bit in the queue and are widened on the way out (see task()).
  i2s_std_config_t std_cfg = std_config(rate_, I2S_DATA_BIT_WIDTH_32BIT,
                                        cfg.bclk, cfg.ws, cfg.dout, -1);
  std_cfg.slot_cfg.slot_bit_width = I2S_SLOT_BIT_WIDTH_AUTO;
  std_cfg.slot_cfg.ws_width = I2S_DATA_BIT_WIDTH_32BIT;
  if (i2s_channel_init_std_mode(tx_, &std_cfg) != ESP_OK) return false;
  uint8_t* storage = static_cast<uint8_t*>(heap_caps_malloc(kSpeakerBuffer + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  static StaticStreamBuffer_t control;
  if (storage) buffer_ = xStreamBufferCreateStatic(kSpeakerBuffer, 1, storage, &control);
  else buffer_ = xStreamBufferCreate(16 * 1024, 1);
  if (!buffer_) return false;
  capacity_ = storage ? kSpeakerBuffer : 16 * 1024;
  xTaskCreate(&I2sSpeaker::task, "hg-spk", 4096, this, 7, nullptr);
  ESP_LOGI(TAG, "speaker ready");
  return true;
}

bool I2sSpeaker::begin(uint32_t sample_rate) {
  if (!tx_) return false;
  // A stream still open, draining, queued or being reset is aborted first. The speaker task
  // empties the queue for that abort() on its next pass, and audio written before then would
  // go with the old: wait for that reset, at most 6 ticks, so write() stays non-blocking. The
  // P4 speaker waits in begin() too, and as there, an idle speaker starts at once.
  if (busy() || flush_) abort();
  for (int i = 0; flush_ && i < 6; ++i) vTaskDelay(1);
  rate_ = sample_rate;  // applied by the writer task before it next enables the channel
  open_ = true;
  draining_ = false;
  return true;
}

void I2sSpeaker::write(const int16_t* samples, size_t count) {
  if (!open_) return;
  size_t bytes = count * sizeof(int16_t);
  // The app task is the only writer, so the room can only grow before the send.
  size_t fit = hg::whole_sample_bytes(bytes, xStreamBufferSpacesAvailable(buffer_));
  size_t sent = xStreamBufferSend(buffer_, samples, fit, 0);
  if (sent < bytes) ESP_LOGW(TAG, "playback buffer full, dropped %u bytes", static_cast<unsigned>(bytes - sent));
}

void I2sSpeaker::end() {
  open_ = false;
  draining_ = true;
}

void I2sSpeaker::abort() {
  open_ = false;
  draining_ = false;
  flush_ = true;
}

bool I2sSpeaker::busy() const {
  return open_ || draining_ || (buffer_ && xStreamBufferBytesAvailable(buffer_) > 0);
}

void I2sSpeaker::task(void* arg) {
  // Owns every channel state change (enable, disable, clock) so the app task never races it.
  auto* self = static_cast<I2sSpeaker*>(arg);
  int16_t chunk[kSpeakerChunk];
  // The channel runs 32-bit slots, so every write goes out widened (see the widening below).
  static int32_t wide[kSpeakerChunk];
  bool enabled = false;
  bool primed = false;  // the prime gate applies to the first enable of a playback sequence only;
                        // a mid-stream underrun must not hold small chunks back
  bool fading_in_done_ = false;  // the ramp ran on this sequence's first written samples
  uint32_t open_at_ms = 0;       // when this playback sequence started waiting for the prime
  uint32_t applied_rate = self->rate_.load();
  hg::SpeakerUnderruns gaps;
  for (;;) {
    if (self->flush_) {
      gaps.finish();  // an aborted stream isn't reported
      xStreamBufferReset(self->buffer_);
      if (enabled) {
        i2s_channel_disable(self->tx_);
        enabled = false;
      }
      primed = false;
      fading_in_done_ = false;  // the next sequence ramps in from silence again
      self->flush_ = false;  // only after the reset: a write() waiting for it is not wiped
    }
    // The prime gate runs BEFORE the receive: a chunk pulled out of the queue cannot be
    // put back in order, so priming waits by leaving the data queued untouched.
    // The wait MUST yield: this task runs at a higher priority than the app task
    // that feeds the buffer, so a bare `continue` here starved the producer and
    // deadlocked the cube on the first BLE reply (IDLE0 watchdog, event queue
    // full). A reply shorter than the prime window also never fills it, so the
    // gate opens anyway once the wait budget is spent.
    if (!primed && self->open_ && !self->draining_) {
      const size_t prime = static_cast<size_t>(self->rate_.load()) / 1000u * 2u * kPrimeMs;
      if (xStreamBufferBytesAvailable(self->buffer_) < prime) {
        if (!open_at_ms) open_at_ms = speaker_now_ms();
        if (speaker_now_ms() - open_at_ms < kPrimeWaitMaxMs) {
          vTaskDelay(1);  // let the producer run; 1 tick, not a spin
          continue;
        }
        // The phone's reply is shorter than the prime window (or it stalled):
        // play what arrived instead of holding the whole answer back.
      }
      open_at_ms = 0;
      primed = true;
    }
    size_t got = xStreamBufferReceive(self->buffer_, chunk, sizeof(chunk), pdMS_TO_TICKS(20));
    if (self->flush_) continue;  // received while an abort() waits for its reset: old audio
    if (got == 0) {
      if (enabled && self->open_) gaps.ran_dry(speaker_now_ms());
      if (self->draining_ && !self->open_) {
        self->draining_ = false;  // everything queued has been written out
        if (enabled) {
          log_underruns(TAG, gaps.finish());
          vTaskDelay(pdMS_TO_TICKS(kDrainSettleMs));  // the DMA is still playing what write()
                                                      // queued; a cut here is an end-of-reply click
          // Fill the DMA ring with silence before disabling the channel: disabling mid-waveform
          // is the same step the start click is, heard at the end of every reply.
          const uint32_t tail_rate = self->rate_.load();
          // In 32-bit words: ~40 ms of samples is tail_rate/1000*40 words, 4 bytes each.
          size_t tail = std::max<size_t>(sizeof(wide), static_cast<size_t>(tail_rate) / 1000u * 4u * 40u);
          memset(wide, 0, sizeof(wide));
          size_t left = tail;
          while (left > 0) {
            size_t part = std::min(left, sizeof(wide));
            size_t done = 0;
            if (i2s_channel_write(self->tx_, wide, part, &done, pdMS_TO_TICKS(100)) != ESP_OK) break;
            if (done == 0) break;
            left -= done;
          }
          i2s_channel_disable(self->tx_);
          enabled = false;
          primed = false;  // the next sequence primes from silence again
          fading_in_done_ = false;
        }
      }
      continue;
    }
    gaps.resumed(speaker_now_ms());
    if (!enabled) {
      uint32_t want = self->rate_.load();
      if (want != applied_rate) {
        i2s_std_clk_config_t clk = I2S_STD_CLK_DEFAULT_CONFIG(want);
        if (i2s_channel_reconfig_std_clock(self->tx_, &clk) == ESP_OK) applied_rate = want;
      }
      i2s_channel_enable(self->tx_);
      enabled = true;
      primed = true;
    }
    size_t n = got / sizeof(int16_t);
    // Volume the way xiaozhi-esp32's raw-I2S codec applies it: a squared, 16.16 fixed-point
    // factor multiplied in 64 bits. `sample * vol / 100` steps the signal into quantisation
    // staircases at anything below 100%, which is audible as grit under speech.
    const int vol = self->volume_.load();
    const int32_t factor = static_cast<int32_t>(
        static_cast<double>(vol) / 100.0 * (static_cast<double>(vol) / 100.0) * 65536.0);
    // Ramp a stream's first and last samples into and out of silence: switching the I2S channel
    // on at a non-zero sample (and off at one) is the click heard at every reply's start and end.
    const uint32_t rate = self->rate_.load();
    const size_t fade = std::max<size_t>(1, static_cast<size_t>(rate) * kFadeMs / 1000);
    if (!fading_in_done_) {
      for (size_t i = 0; i < n && i < fade; ++i)
        chunk[i] = static_cast<int16_t>(static_cast<int32_t>(chunk[i]) * static_cast<int32_t>(i) /
                                        static_cast<int32_t>(fade));
      fading_in_done_ = true;
    }
    if (!self->open_ && self->draining_) {  // the last queued chunk: fade its tail away
      for (size_t i = 0; i < n && i < fade; ++i) {
        const size_t at = n - 1 - i;
        chunk[at] = static_cast<int16_t>(static_cast<int32_t>(chunk[at]) * static_cast<int32_t>(i) /
                                         static_cast<int32_t>(fade));
      }
    }
    // Widen and scale in one step, the way xiaozhi-esp32 does: a 16-bit sample times a 16.16
    // factor lands directly on the 32-bit slot's full scale, so no separate shift is needed.
    // Clamped in 64 bits so a loud passage cannot wrap around into a burst of noise.
    for (size_t i = 0; i < n; ++i) {
      const int64_t scaled = static_cast<int64_t>(chunk[i]) * factor;
      wide[i] = scaled > INT32_MAX ? INT32_MAX : (scaled < INT32_MIN ? INT32_MIN : static_cast<int32_t>(scaled));
    }
    size_t written = 0;
    // Blocking write, exactly as xiaozhi-esp32's raw-I2S codec does it (portMAX_DELAY): a
    // timeout here returns a short count and the rest of the chunk is silently dropped, which
    // is itself a gap in the waveform. This task has nothing else to do with its time.
    i2s_channel_write(self->tx_, wide, n * sizeof(int32_t), &written, portMAX_DELAY);
  }
}

}  // namespace hgp
