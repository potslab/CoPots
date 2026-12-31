#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "check.hpp"
#include "hg/wake_word.hpp"

namespace {

struct MemStorage : hg::Storage {
  std::string v;
  std::optional<std::string> get(std::string_view key) override {
    if (key == "wake_word" && !v.empty()) return v;
    return std::nullopt;
  }
  bool set(std::string_view key, std::string_view value) override {
    if (key != "wake_word") return false;
    v = std::string(value);
    return true;
  }
  void erase(std::string_view key) override {
    if (key == "wake_word") v.clear();
  }
};

std::vector<int16_t> phrase(uint32_t rate, int amp) {
  std::vector<int16_t> out;
  auto add = [&](int ms, float hz, float gain) {
    const int n = static_cast<int>(rate) * ms / 1000;
    for (int i = 0; i < n; ++i) {
      // A voiced two-syllable phrase: fundamental plus a little second harmonic.
      const float t = static_cast<float>(out.size()) / static_cast<float>(rate);
      const float env = std::min(1.0f, std::min(i, n - i) / (rate / 100.0f));
      const float s = std::sin(6.2831853f * hz * t) + 0.35f * std::sin(6.2831853f * hz * 2.0f * t);
      out.push_back(static_cast<int16_t>(amp * gain * env * s / 1.35f));
    }
  };
  const int lead = static_cast<int>(rate) * 300 / 1000;
  out.assign(lead, 0);
  add(280, 180.0f, 1.0f);
  add(140, 0.0f, 0.0f);
  add(320, 300.0f, 0.9f);
  add(120, 0.0f, 0.0f);
  add(260, 180.0f, 0.8f);
  out.insert(out.end(), lead, 0);
  return out;
}

}  // namespace

TEST("wake word: record, persist and match the same phrase") {
  const uint32_t rate = 24000;
  MemStorage store;
  hg::WakeWord w(rate);
  CHECK(!w.has_template());
  CHECK(!w.load(&store));
  auto rec = phrase(rate, 5000);
  w.record_begin(1000);
  hg::WakeWord::RecordResult r = hg::WakeWord::RecordResult::Running;
  uint32_t t = 1000;
  for (size_t off = 0; off < rec.size() && r == hg::WakeWord::RecordResult::Running; off += 480) {
    const size_t n = std::min<size_t>(480, rec.size() - off);
    r = w.record_feed(rec.data() + off, n, t);
    t += static_cast<uint32_t>(n * 1000 / rate);
  }
  r = w.record_tick(t + hg::WakeWord::kRecordMs);
  CHECK(r == hg::WakeWord::RecordResult::Saved);
  CHECK(w.has_template());
  CHECK(w.template_ms() >= 300);
  CHECK(w.save(&store));
  CHECK(!store.v.empty());

  hg::WakeWord w2(rate);
  CHECK(w2.load(&store));
  CHECK(w2.has_template());
  CHECK_EQ(w2.template_ms(), w.template_ms());

  w2.reset_live();
  bool matched = false;
  t = 10000;
  auto live = phrase(rate, 4500);
  live.insert(live.end(), rate / 2, 0);
  for (size_t off = 0; off < live.size() && !matched; off += 480) {
    const size_t n = std::min<size_t>(480, live.size() - off);
    matched = w2.feed(live.data() + off, n, t);
    t += static_cast<uint32_t>(n * 1000 / rate);
  }
  CHECK(matched);
  CHECK(w2.last_score() < 34.0f);
}

TEST("wake word: silence and a very short sound do not save a template") {
  hg::WakeWord w(24000);
  w.record_begin(0);
  std::vector<int16_t> quiet(24000 * 3 / 2, 0);
  CHECK(w.record_feed(quiet.data(), quiet.size(), 100) == hg::WakeWord::RecordResult::Running);
  CHECK(w.record_tick(3000) == hg::WakeWord::RecordResult::TooShort);
  CHECK(!w.has_template());
}

TEST("wake word: serialized template rejects corruption") {
  hg::WakeWord w(24000);
  CHECK(!w.deserialize("zz"));
  CHECK(!w.deserialize("0101"));
  CHECK(!w.deserialize(std::string(2 + 9, '0') + "x"));
  CHECK(!w.has_template());
}
