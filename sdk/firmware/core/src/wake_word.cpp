#include "hg/wake_word.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace hg {

namespace {
constexpr float kPi2 = 6.28318530718f;
constexpr float kMatchThreshold = 34.0f;

int hexval(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}
}  // namespace

WakeWord::WakeWord(uint32_t sample_rate) { set_rate(sample_rate); }

void WakeWord::set_rate(uint32_t sample_rate) {
  rate_ = sample_rate ? sample_rate : 24000;
  frame_n_ = std::max<size_t>(1, static_cast<size_t>(rate_) * kFrameMs / 1000);
  hop_n_ = std::max<size_t>(1, static_cast<size_t>(rate_) * kHopMs / 1000);
  buf_.clear();
  reset_segment();
}

void WakeWord::reset_segment() {
  in_seg_ = false;
  silence_frames_ = 0;
  pre_.clear();
  det_.clear();
}

void WakeWord::reset_live() {
  buf_.clear();
  reset_segment();
  cooldown_until_ = 0;
  last_score_ = 1e9f;
}

WakeWord::Frame WakeWord::frame_of(const int16_t* p) const {
  Frame f;
  float energy = 0.0f;
  for (size_t i = 0; i < frame_n_; ++i) {
    const float s = static_cast<float>(p[i]);
    energy += s * s;
  }
  const float rms = std::sqrt(energy / static_cast<float>(frame_n_));
  const float edb = 20.0f * std::log10f(rms / 32768.0f + 1e-9f);
  f.e = static_cast<uint8_t>(std::clamp(static_cast<int>((edb + 60.0f) * 100.0f / 60.0f), 0, 100));

  int raw[8];
  float sum = 0.0f;
  for (int b = 0; b < 8; ++b) {
    const float frac = static_cast<float>(b) / 7.0f;
    const float freq = 180.0f * std::pow(20.0f, frac);  // 180 Hz .. 3.6 kHz
    const float coeff = 2.0f * std::cos(kPi2 * freq / static_cast<float>(rate_));
    float s1 = 0.0f, s2 = 0.0f;
    for (size_t i = 0; i < frame_n_; ++i) {
      const float s0 = static_cast<float>(p[i]) + coeff * s1 - s2;
      s2 = s1;
      s1 = s0;
    }
    const float mag = std::max(0.0f, s1 * s1 + s2 * s2 - coeff * s1 * s2);
    const float db = 20.0f * std::log10f(std::sqrt(mag) / static_cast<float>(frame_n_) + 1e-9f);
    const int q = std::clamp(static_cast<int>((db + 10.0f) * 100.0f / 75.0f), 0, 100);
    raw[b] = q;
    sum += static_cast<float>(q);
  }
  const float mean = sum / 8.0f;
  for (int b = 0; b < 8; ++b)
    f.band[b] = static_cast<uint8_t>(std::clamp(static_cast<int>(50.0f + (static_cast<float>(raw[b]) - mean)), 0, 100));
  return f;
}

void WakeWord::push_samples(const int16_t* samples, size_t count) {
  if (!samples || !count) return;
  buf_.insert(buf_.end(), samples, samples + count);
  // Keep the buffer bounded if nobody is draining it.
  const size_t cap = frame_n_ * 4;
  if (buf_.size() > cap) buf_.erase(buf_.begin(), buf_.end() - cap);
}

bool WakeWord::next_frame(Frame& out) {
  if (buf_.size() < frame_n_) return false;
  out = frame_of(buf_.data());
  buf_.erase(buf_.begin(), buf_.begin() + static_cast<std::ptrdiff_t>(hop_n_));
  return true;
}

float WakeWord::dtw_score(const std::vector<Frame>& a, const std::vector<Frame>& b) const {
  const size_t n = a.size(), m = b.size();
  if (!n || !m) return 1e9f;
  auto cost = [](const Frame& x, const Frame& y) {
    float sum = 0.0f;
    for (int k = 0; k < 8; ++k) sum += std::fabs(static_cast<float>(x.band[k]) - static_cast<float>(y.band[k]));
    return sum / 8.0f + 0.5f * std::fabs(static_cast<float>(x.e) - static_cast<float>(y.e));
  };
  std::vector<float> prev(m + 1, 1e9f), cur(m + 1, 1e9f);
  prev[0] = 0.0f;
  for (size_t j = 1; j <= m; ++j) prev[j] = prev[j - 1] + cost(a[0], b[j - 1]);
  for (size_t i = 1; i < n; ++i) {
    cur[0] = prev[0] + cost(a[i], b[0]);
    for (size_t j = 1; j <= m; ++j) {
      const float best = std::min(prev[j], std::min(prev[j - 1], cur[j - 1]));
      cur[j] = best + cost(a[i], b[j - 1]);
    }
    std::swap(prev, cur);
  }
  return prev[m] / static_cast<float>(n + m);
}

void WakeWord::feed_frame(const Frame& f, uint32_t now_ms, bool& matched) {
  if (tpl_.empty()) return;
  if (now_ms < cooldown_until_) return;
  const float thr = std::max(26.0f, noise_ + 16.0f);
  if (!in_seg_) {
    if (f.e < thr + 8.0f) noise_ = noise_ * 0.997f + static_cast<float>(f.e) * 0.003f;
    if (static_cast<float>(f.e) >= thr) {
      in_seg_ = true;
      det_.clear();
      det_.push_back(f);
      pre_.clear();
      silence_frames_ = 0;
    } else {
      pre_.push_back(f);
      if (pre_.size() > 8) pre_.erase(pre_.begin());
    }
    return;
  }
  det_.push_back(f);
  const float quiet = std::max(22.0f, noise_ + 8.0f);
  if (static_cast<float>(f.e) < quiet) ++silence_frames_;
  else silence_frames_ = 0;
  if (silence_frames_ >= 12 || det_.size() >= 150) {
    size_t end = det_.size();
    while (end > 0 && static_cast<float>(det_[end - 1].e) < quiet) --end;
    if (end > 0) det_.resize(end);
    const size_t n = det_.size(), t = tpl_.size();
    if (n >= 12 && n * 2 >= t && n <= t * 2 + 10) {
      last_score_ = dtw_score(tpl_, det_);
      if (last_score_ <= kMatchThreshold) {
        matched = true;
        cooldown_until_ = now_ms + 1800;
      }
    }
    reset_segment();
  }
}

bool WakeWord::feed(const int16_t* samples, size_t count, uint32_t now_ms) {
  if (recording_ || tpl_.empty()) return false;
  push_samples(samples, count);
  bool matched = false;
  Frame f;
  while (next_frame(f)) {
    feed_frame(f, now_ms, matched);
    if (matched) break;
  }
  if (matched) reset_segment();
  return matched;
}

void WakeWord::record_begin(uint32_t now_ms) {
  recording_ = true;
  rec_start_ = now_ms;
  rec_.clear();
  buf_.clear();
  reset_segment();
}

int WakeWord::record_progress(uint32_t now_ms) const {
  if (!recording_) return 0;
  const uint32_t el = now_ms >= rec_start_ ? now_ms - rec_start_ : 0;
  return static_cast<int>(std::min<uint32_t>(100, el * 100u / kRecordMs));
}

WakeWord::RecordResult WakeWord::finish_record() {
  recording_ = false;
  buf_.clear();
  if (rec_.empty()) return RecordResult::TooShort;
  uint8_t maxe = 0;
  for (const Frame& f : rec_) maxe = std::max(maxe, f.e);
  const uint8_t thresh = std::max<uint8_t>(18, static_cast<uint8_t>(maxe * 45 / 100));
  size_t first = rec_.size(), last = 0;
  for (size_t i = 0; i < rec_.size(); ++i)
    if (rec_[i].e >= thresh) {
      if (first == rec_.size()) first = i;
      last = i;
    }
  if (first == rec_.size() || last + 1 <= first) return RecordResult::TooShort;
  std::vector<Frame> active(rec_.begin() + static_cast<std::ptrdiff_t>(first),
                           rec_.begin() + static_cast<std::ptrdiff_t>(last + 1));
  if (active.size() < 12) return RecordResult::TooShort;
  if (active.size() > static_cast<size_t>(kMaxFrames)) {
    std::vector<Frame> down;
    down.reserve(kMaxFrames);
    for (int i = 0; i < kMaxFrames; ++i) {
      const size_t idx = static_cast<size_t>(i) * active.size() / kMaxFrames;
      down.push_back(active[std::min(idx, active.size() - 1)]);
    }
    active.swap(down);
  }
  tpl_ = std::move(active);
  rec_.clear();
  return RecordResult::Saved;
}

WakeWord::RecordResult WakeWord::record_feed(const int16_t* samples, size_t count, uint32_t now_ms) {
  if (!recording_) return RecordResult::Running;
  push_samples(samples, count);
  Frame f;
  while (rec_.size() < 150 && next_frame(f)) rec_.push_back(f);
  if (now_ms >= rec_start_ + kRecordMs || rec_.size() >= 150) return finish_record();
  return RecordResult::Running;
}

void WakeWord::cancel_record() {
  recording_ = false;
  rec_.clear();
  buf_.clear();
}

WakeWord::RecordResult WakeWord::record_tick(uint32_t now_ms) {
  if (!recording_) return RecordResult::Running;
  if (now_ms >= rec_start_ + kRecordMs) return finish_record();
  return RecordResult::Running;
}

std::string WakeWord::serialize() const {
  if (tpl_.empty()) return {};
  std::string raw;
  raw.reserve(2 + tpl_.size() * 9);
  raw.push_back(static_cast<char>(1));  // format version
  raw.push_back(static_cast<char>(tpl_.size()));
  for (const Frame& f : tpl_) {
    raw.push_back(static_cast<char>(f.e));
    for (int b = 0; b < 8; ++b) raw.push_back(static_cast<char>(f.band[b]));
  }
  static const char kHex[] = "0123456789abcdef";
  std::string out;
  out.resize(raw.size() * 2);
  for (size_t i = 0; i < raw.size(); ++i) {
    const uint8_t v = static_cast<uint8_t>(raw[i]);
    out[i * 2] = kHex[v >> 4];
    out[i * 2 + 1] = kHex[v & 15];
  }
  return out;
}

bool WakeWord::deserialize(std::string_view hex) {
  if (hex.size() < 4 || hex.size() % 2) return false;
  std::string raw;
  raw.reserve(hex.size() / 2);
  for (size_t i = 0; i < hex.size(); i += 2) {
    const int hi = hexval(hex[i]), lo = hexval(hex[i + 1]);
    if (hi < 0 || lo < 0) return false;
    raw.push_back(static_cast<char>((hi << 4) | lo));
  }
  if (raw.size() < 3 || static_cast<uint8_t>(raw[0]) != 1) return false;
  const size_t count = static_cast<uint8_t>(raw[1]);
  if (count == 0 || count > static_cast<size_t>(kMaxFrames)) return false;
  if (raw.size() != 2 + count * 9) return false;
  std::vector<Frame> tpl;
  tpl.reserve(count);
  size_t pos = 2;
  for (size_t i = 0; i < count; ++i) {
    Frame f;
    f.e = static_cast<uint8_t>(raw[pos++]);
    for (int b = 0; b < 8; ++b) f.band[b] = static_cast<uint8_t>(raw[pos++]);
    tpl.push_back(f);
  }
  tpl_ = std::move(tpl);
  recording_ = false;
  buf_.clear();
  reset_segment();
  return true;
}

bool WakeWord::load(Storage* store) {
  if (!store) return false;
  const auto v = store->get("wake_word");
  if (!v) return false;
  return deserialize(*v);
}

bool WakeWord::save(Storage* store) const {
  if (!store || tpl_.empty()) return false;
  return store->set("wake_word", serialize());
}

void WakeWord::forget() {
  tpl_.clear();
  recording_ = false;
  rec_.clear();
  buf_.clear();
  reset_live();
}

}  // namespace hg
