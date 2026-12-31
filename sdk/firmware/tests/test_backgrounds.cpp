// The background scenes: the eleven PotsWatch-CYD values, their stable NVS
// numbering, and a full repaint of the hero band on every frame (the banded
// LCDWIKI panel used to show one unpainted row behind Potsy).
#include <algorithm>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "Arduino.h"
#include "check.hpp"
#include "hg/canvas.hpp"
#include "potsy_glue.hpp"
#include "settings.h"

namespace {

struct MapStore : hg::Storage {
  std::map<std::string, std::string> kv;
  std::optional<std::string> get(std::string_view k) override {
    auto it = kv.find(std::string(k));
    if (it == kv.end()) return std::nullopt;
    return it->second;
  }
  bool set(std::string_view k, std::string_view v) override {
    kv[std::string(k)] = std::string(v);
    return true;
  }
  void erase(std::string_view k) override { kv.erase(std::string(k)); }
};

}  // namespace

TEST("Backgrounds: coPots' original five values keep their saved numbers") {
  CHECK(static_cast<uint8_t>(Settings::Background::DIGITAL) == 0);
  CHECK(static_cast<uint8_t>(Settings::Background::STARFIELD) == 1);
  CHECK(static_cast<uint8_t>(Settings::Background::TOASTERS) == 2);
  CHECK(static_cast<uint8_t>(Settings::Background::FIREFLIES) == 3);
  CHECK(static_cast<uint8_t>(Settings::Background::BLACK) == 4);
  // The PotsWatch-CYD scenes were appended, never shuffled in.
  CHECK(static_cast<uint8_t>(Settings::Background::AQUARIUM) == 5);
  CHECK(static_cast<uint8_t>(Settings::Background::TERMINAL) == 6);
  CHECK(static_cast<uint8_t>(Settings::Background::FIRE) == 7);
  CHECK(static_cast<uint8_t>(Settings::Background::SNOWFALL) == 8);
  CHECK(static_cast<uint8_t>(Settings::Background::SPECTRUM) == 9);
  CHECK(static_cast<uint8_t>(Settings::Background::SYNTHWAVE) == 10);
  CHECK(Settings::BACKGROUND_COUNT == 11);
}

TEST("Backgrounds: cycling walks all eleven values and wraps, each with a label") {
  MapStore store;
  potsy_glue::set_storage(&store);
  potsy_glue::select_background(0);
  CHECK(Settings::background() == Settings::Background::DIGITAL);
  for (uint8_t i = 0; i < Settings::BACKGROUND_COUNT; ++i) {
    CHECK(static_cast<uint8_t>(Settings::background()) == i);
    const char* label = potsy_glue::background_label();
    CHECK(label != nullptr && label[0] != '\0');
    potsy_glue::cycle_background();
  }
  CHECK(Settings::background() == Settings::Background::DIGITAL);  // wrapped
  // A value out of range falls back to DIGITAL rather than reading past the table.
  potsy_glue::select_background(200);
  CHECK(Settings::background() == Settings::Background::DIGITAL);
}

TEST("Backgrounds: every scene repaints the whole hero band on every frame") {
  MapStore store;
  potsy_glue::set_storage(&store);
  const int w = 240, h = 320, y0 = 24, y1 = 300;
  std::vector<uint16_t> fb(static_cast<size_t>(w) * h);
  const uint16_t kSentinel = 0x1234;
  for (uint8_t bg = 0; bg < Settings::BACKGROUND_COUNT; ++bg) {
    potsy_glue::select_background(bg);
    for (uint32_t now = 33; now <= 2000; now += 50) {
      std::fill(fb.begin(), fb.end(), kSentinel);
      hg::Canvas c(fb.data(), w, h, false);
      CHECK(potsy_glue::paint_background(c, 0, y0, w, y1 - y0, now));
      // No row of the band may be left exactly as it was: a single stale row
      // is the horizontal stripe that stayed behind Potsy on the banded panel.
      for (int y = y0; y < y1; ++y) {
        bool painted = false;
        for (int x = 0; x < w && !painted; ++x) painted = fb[static_cast<size_t>(y) * w + x] != kSentinel;
        if (!painted) {
          std::printf("background %u left row %d unpainted at now=%u\n", bg, y, now);
          CHECK(painted);
          break;
        }
      }
    }
  }
}

TEST("Backgrounds: a banded framebuffer renders the same frame as one pass") {
  MapStore store;
  potsy_glue::set_storage(&store);
  for (uint32_t seed = 0xA17E5u; seed < 0xA17E5u + 8; ++seed) {
  potsy_random_seed(seed);
  const int w = 240, h = 320, split = 160;
  const uint16_t kSentinel = 0x1234;
  for (uint8_t bg = 0; bg < Settings::BACKGROUND_COUNT; ++bg) {
    potsy_glue::select_background(bg);
    // Warm the stateful scenes so the compare is not an empty first frame.
    for (uint32_t t = 33; t < 3000; t += 33) {
      std::vector<uint16_t> warm(static_cast<size_t>(w) * h);
      hg::Canvas cw(warm.data(), w, h, false);
      potsy_glue::paint_background(cw, 0, 0, w, h, t);
    }
    std::vector<uint16_t> top(static_cast<size_t>(w) * split, kSentinel);
    std::vector<uint16_t> bot(static_cast<size_t>(w) * (h - split), kSentinel);
    hg::Canvas ctop(top.data(), w, h, false, w, 0, split);
    hg::Canvas cbot(bot.data(), w, h, false, w, split, h - split);
    ctop.set_clip_rows(0, split);   // the real banded panel sets the visible rows
    cbot.set_clip_rows(split, h);
    potsy_glue::paint_background(ctop, 0, 0, w, h, 3040);  // advances the frame
    potsy_glue::paint_background(cbot, 0, 0, w, h, 3040);  // same frame, other window
    std::vector<uint16_t> full(static_cast<size_t>(w) * h, kSentinel);
    hg::Canvas cf(full.data(), w, h, false);
    potsy_glue::paint_background(cf, 0, 0, w, h, 3040);    // same `now`: no second advance
    bool same = true;
    for (int y = 0; y < h && same; ++y) {
      const uint16_t* a = y < split ? &top[static_cast<size_t>(y) * w] : &bot[static_cast<size_t>(y - split) * w];
      for (int x = 0; x < w; ++x) {
        if (a[x] != full[static_cast<size_t>(y) * w + x]) { same = false; break; }
      }
    }
    if (!same) {
      std::printf("seed=%u\n", seed);
      int cnt = 0, x0 = 999, x1 = -1, y0 = 999, y1 = -1;
      for (int y = 0; y < h; ++y) {
        const uint16_t* a = y < split ? &top[static_cast<size_t>(y) * w] : &bot[static_cast<size_t>(y - split) * w];
        for (int x = 0; x < w; ++x)
          if (a[x] != full[static_cast<size_t>(y) * w + x]) {
            if (++cnt < 6) std::printf("  diff y=%d x=%d banded=%04x full=%04x\n", y, x, a[x], full[static_cast<size_t>(y) * w + x]);
            if (x < x0) x0 = x; if (x > x1) x1 = x; if (y < y0) y0 = y; if (y > y1) y1 = y;
          }
      }
      std::printf("background %u: banded frame differs (%d px, bbox x %d..%d y %d..%d)\n", bg, cnt, x0, x1, y0, y1);
    }
    CHECK(same);
  }
  }
}
