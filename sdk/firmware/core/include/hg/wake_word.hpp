// On-device wake word: a small user-recorded phrase template matched against
// live microphone frames (log-spaced band energies + DTW). No cloud, no model
// files: the phrase is recorded through Settings and stored in NVS as hex.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "hg/hal.hpp"

namespace hg {

class WakeWord {
 public:
  enum class RecordResult : uint8_t { Running, Saved, TooShort, TooLong };
  static constexpr int kFrameMs = 30;
  static constexpr int kHopMs = 15;
  static constexpr int kRecordMs = 2200;
  static constexpr int kMaxFrames = 120;

  explicit WakeWord(uint32_t sample_rate = 24000);

  void set_rate(uint32_t sample_rate);
  uint32_t rate() const { return rate_; }
  bool has_template() const { return !tpl_.empty(); }
  uint32_t template_ms() const {
    return static_cast<uint32_t>(tpl_.size()) * kHopMs;
  }

  // Settings recording: collect frames for kRecordMs, trim silence and keep the
  // active word as the template. Call record_begin() when the mic is opened.
  void record_begin(uint32_t now_ms);
  bool recording() const { return recording_; }
  int record_progress(uint32_t now_ms) const;
  RecordResult record_feed(const int16_t* samples, size_t count, uint32_t now_ms);
  RecordResult record_tick(uint32_t now_ms);
  void cancel_record();

  // Live monitoring while idle. Returns true once when the phrase matches.
  bool feed(const int16_t* samples, size_t count, uint32_t now_ms);
  void reset_live();

  // Persistence under Storage key "wake_word" (hex: version, count, 9 B/frame).
  bool load(Storage* store);
  bool save(Storage* store) const;
  std::string serialize() const;
  bool deserialize(std::string_view hex);
  void forget();

  float last_score() const { return last_score_; }

 private:
  struct Frame {
    uint8_t e = 0;               // overall energy 0..100
    uint8_t band[8] = {};        // gain-normalised band energies 0..100
  };
  void push_samples(const int16_t* samples, size_t count);
  bool next_frame(Frame& out);
  Frame frame_of(const int16_t* p) const;
  void feed_frame(const Frame& f, uint32_t now_ms, bool& matched);
  float dtw_score(const std::vector<Frame>& a, const std::vector<Frame>& b) const;
  void reset_segment();
  RecordResult finish_record();

  uint32_t rate_ = 24000;
  size_t frame_n_ = 720, hop_n_ = 360;
  std::vector<int16_t> buf_;
  std::vector<Frame> tpl_;

  bool recording_ = false;
  uint32_t rec_start_ = 0;
  std::vector<Frame> rec_;

  // Live segmenter + short pre-roll so a soft first syllable is not lost.
  bool in_seg_ = false;
  uint32_t silence_frames_ = 0;
  uint32_t cooldown_until_ = 0;
  float noise_ = 18.0f;
  std::vector<Frame> pre_;
  std::vector<Frame> det_;
  float last_score_ = 1e9f;
};

}  // namespace hg
