// The pairing SAS lives on the App's phone-pairing screen, never in serial.
// Behavioral regression: setup -> six-digit code with a leading zero ->
// close/expiry/reset, and the code never leaks through the status/log surface.
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "check.hpp"
#include "hg/app.hpp"

namespace {

// The App's HAL: everything fake, no bridge — the pairing screen is core-side.
struct FakeHal : hg::Display, hg::AudioIn, hg::AudioOut, hg::Transport, hg::Storage, hg::System {
  uint32_t clock = 1000;
  uint32_t now_ms() override { return clock; }
  void random_bytes(uint8_t* out, size_t len) override {
    for (size_t i = 0; i < len; ++i) out[i] = static_cast<uint8_t>(i);
  }
  void log(hg::LogLevel, std::string_view) override {}
  void set_dozing(bool) override {}

  std::map<std::string, std::string> kv;
  std::optional<std::string> get(std::string_view key) override {
    const auto it = kv.find(std::string(key));
    return it == kv.end() ? std::nullopt : std::optional<std::string>(it->second);
  }
  bool set(std::string_view key, std::string_view value) override {
    if (key.empty() || key.size() > 15) return false;
    kv[std::string(key)] = std::string(value);
    return true;
  }
  void erase(std::string_view key) override { kv.erase(std::string(key)); }

  hg::DisplayInfo info() const override { return hg::DisplayInfo(); }
  uint16_t* framebuffer() override { return fb.data(); }
  int framebuffer_rows() const override { return 0; }
  void set_frame_origin(int) override {}
  void flush(uint16_t, uint16_t) override {}
  void set_backlight(uint8_t) override {}
  std::vector<uint16_t> fb = std::vector<uint16_t>(240u * 240u, 0);

  bool start(uint32_t) override { return true; }
  void stop() override {}

  bool begin(uint32_t) override { return true; }
  void write(const int16_t*, size_t) override {}
  void end() override {}
  void abort() override {}
  bool busy() const override { return false; }
  void set_volume(uint8_t) override {}
  size_t buffer_bytes() const override { return 0; }

  void connect(const std::string&, const std::string&) override {}
  bool send_text(std::string_view) override { return true; }
  bool send_binary(const uint8_t*, size_t) override { return true; }
  void close() override {}
};

struct Rig {
  FakeHal hal;
  hg::Hal h = hg::Hal();
  std::optional<hg::App> app;
  int pair_opens = 0, pair_closes = 0;
  bool allow_pair = true;

  Rig() {
    hal.kv["language"] = "en";  // the tests read the (English) screen text
    h.system = &hal;
    h.transport = &hal;
    h.storage = &hal;
    h.display = &hal;
    h.mic = &hal;
    h.speaker = &hal;
    hg::DeviceProfile p;
    p.board = "copots-test";
    p.firmware = "1.2.3";
    p.default_server_url = "ble://phone";
    app.emplace(h, p);
    // The port's hooks, wired like main.cpp does for the CoPhone link.
    app->on_phone_pair = [this] { ++pair_opens; return allow_pair; };
    app->on_phone_pair_close = [this] { ++pair_closes; };
    app->begin();
  }
  void advance(uint32_t ms) {
    for (uint32_t t = 0; t < ms; t += 10) {
      hal.clock += 10;
      app->tick();
    }
  }
};

TEST("phone pairing: the SAS shows on the screen with its leading zero, outside status and log") {
  Rig r;
  CHECK(r.app->start_phone_pairing());
  CHECK(r.app->phone_pairing_open());
  CHECK_EQ(r.pair_opens, 1);
  // Waiting state: the intro, no code anywhere.
  CHECK_EQ(r.app->model().headline, std::string("Pair a phone"));
  CHECK(r.app->console("phone").find("code") == std::string::npos);
  // The port reports the SAS: raw 12345 renders with its leading zero.
  r.app->on_phone_passkey(12345);
  CHECK_EQ(r.app->model().headline, std::string("Code 012345"));
  // The status/log surface — the `phone` console reply (phone_value) — carries no code.
  CHECK(r.app->console("phone").find("012345") == std::string::npos);
}

TEST("phone pairing: closing the screen clears the code; a late SAS shows nothing") {
  Rig r;
  CHECK(r.app->start_phone_pairing());
  r.app->on_phone_passkey(12345);
  CHECK_EQ(r.app->model().headline, std::string("Code 012345"));
  r.app->close_phone_pairing();
  CHECK_EQ(r.pair_closes, 1);
  CHECK(!r.app->phone_pairing_open());
  CHECK(r.app->model().headline.find("012345") == std::string::npos);
  // A late passkey (port race) must not resurrect the code or the screen.
  r.app->on_phone_passkey(654321);
  CHECK(!r.app->phone_pairing_open());
  CHECK(r.app->model().headline.find("654321") == std::string::npos);
  CHECK(r.app->console("phone").find("654321") == std::string::npos);
}

TEST("phone pairing: the 120 s window expiring closes the screen and clears the code") {
  Rig r;
  CHECK(r.app->start_phone_pairing());
  r.app->on_phone_passkey(12345);
  r.advance(hg::App::kPhonePairMs + 1000);
  CHECK(!r.app->phone_pairing_open());
  CHECK_EQ(r.pair_closes, 1);
  CHECK(r.app->model().headline.find("012345") == std::string::npos);
}

TEST("phone pairing: the port refusing the window keeps the screen closed") {
  Rig r;
  r.allow_pair = false;  // e.g. copots off: Bluetooth can't start
  CHECK(!r.app->start_phone_pairing());
  CHECK(!r.app->phone_pairing_open());
  CHECK_EQ(r.pair_closes, 0);
  r.app->on_phone_passkey(12345);  // nothing was open: nothing shows
  CHECK(r.app->model().headline.find("012345") == std::string::npos);
}

TEST("phone pairing: the paired result closes the screen without a re-entry") {
  Rig r;
  CHECK(r.app->start_phone_pairing());
  r.app->on_phone_passkey(12345);
  r.app->on_phone_paired(true);  // what the gate open reports on a fresh pair
  CHECK(!r.app->phone_pairing_open());
  CHECK_EQ(r.pair_closes, 1);
  CHECK_EQ(r.pair_opens, 1);  // one entry, no re-open
}

}  // namespace
