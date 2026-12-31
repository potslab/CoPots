// D2/D3 host tests (docs/superpowers/plans/2026-11-27-copots-ble-dialog.md):
// the gate matrix and the PTT order over a mock link and codec, driven the
// way the firmware drives them — the App's own transport calls.
#include <cstdio>
#include <cstring>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "check.hpp"
#include "hg/app.hpp"
#include "hg/copots.hpp"
#include "hg/protocol.hpp"
#include "hg/x25519.hpp"

using hg::json::Value;

namespace {

// The link on the far side: what the bridge wrote, in order, payload-level
// (the port adds the [len LE16] framing on the air).
struct MockLink final : hg::copots::Link {
  struct Write {
    const char* what;            // "CTRL" / "TEXT" / "AUDIO"
    uint8_t opcode = 0;          // CTRL
    std::vector<uint8_t> bytes;  // payload, or the whole Opus packet for AUDIO
    bool accepted = true;        // set the refuse flag before the call to turn it off
  };
  std::vector<Write> writes;
  bool refuse_audio = false;
  bool refuse_stop = false;  // the STOP write alone is refused (the tail went through)
  int teardowns = 0;         // the App-close teardown orders the port received

  bool write_ctrl(uint8_t opcode, const uint8_t* payload, size_t len) override {
    Write w;
    w.what = "CTRL";
    w.opcode = opcode;
    w.bytes.assign(payload, payload + len);
    w.accepted = !(refuse_audio || (refuse_stop && opcode == hg::copots::kListenStop));
    writes.push_back(std::move(w));
    return w.accepted;
  }
  bool write_text(std::string_view payload) override {
    Write w;
    w.what = "TEXT";
    w.bytes.assign(payload.begin(), payload.end());
    w.accepted = true;
    writes.push_back(std::move(w));
    return true;
  }
  bool write_audio(const uint8_t* packet, size_t len) override {
    Write w;
    w.what = "AUDIO";
    w.bytes.assign(packet, packet + len);
    w.accepted = !refuse_audio;
    writes.push_back(std::move(w));
    return w.accepted;
  }
  // The utterance's tail: same chunk on the wire, but with response — the
  // delivery comes back through bridge.on_tail_delivered().
  bool write_audio_tail(const uint8_t* packet, size_t len) override {
    Write w;
    w.what = "AUDIO";
    w.bytes.assign(packet, packet + len);
    w.accepted = !refuse_audio;
    writes.push_back(std::move(w));
    return w.accepted;
  }
  void clear() { writes.clear(); }
  void teardown() override { ++teardowns; }

  // The CTRL opcodes, in order.
  std::vector<uint8_t> ctrl_order() const {
    std::vector<uint8_t> out;
    for (const Write& w : writes)
      if (std::strcmp(w.what, "CTRL") == 0) out.push_back(w.opcode);
    return out;
  }
  size_t audio_count() const {
    size_t n = 0;
    for (const Write& w : writes)
      if (std::strcmp(w.what, "AUDIO") == 0) ++n;
    return n;
  }
};

// The codec: whole 960-sample frames in, a fake packet out (the content
// carries the frame index, so the test can tell one from two).
struct MockCodec final : hg::copots::Encoder {
  bool began = false;
  int packets = 0;
  bool begin(uint32_t rate) override { return began = rate == 16000; }
  int encode(const int16_t* pcm, size_t samples, uint8_t* out, size_t max_out) override {
    (void)pcm;
    if (samples != hg::copots::kOpusFrameSamples) return -1;
    if (max_out < 4) return 0;
    const int n = packets++;
    std::memcpy(out, &n, sizeof(n));
    return 4;
  }
};

// The App's HAL: the bridge is the App's transport, everything else a fake.
struct TestHal : hg::Display, hg::AudioIn, hg::AudioOut, hg::Storage, hg::System {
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
  int width = 240, height = 240;
  std::vector<uint16_t> fb = std::vector<uint16_t>(240u * 240u, 0);

  bool mic_on = false;
  bool start(uint32_t) override { return mic_on = true; }
  void stop() override { mic_on = false; }

  bool spk_open = false;
  bool begin(uint32_t) override { return spk_open = true; }
  void write(const int16_t*, size_t n) override { spk_samples += n; }
  size_t spk_samples = 0;
  void end() override { spk_open = false; }
  void abort() override { spk_open = false; }
  bool busy() const override { return spk_open; }
  void set_volume(uint8_t) override {}
  size_t buffer_bytes() const override { return 0; }
};

struct Rig {
  MockLink link;
  MockCodec codec;
  hg::copots::PttBridge bridge{link, codec};
  TestHal hal;
  hg::Hal h = hg::Hal();
  std::optional<hg::App> app;

  // What the bridge delivered to the App, in order, and how many binary audio
  // frames landed — the stock-Pots translation tests assert on these.
  std::vector<std::string> app_text;
  size_t app_audio_frames = 0;

  static hg::DeviceProfile profile(bool copots_mode = false, bool touch = false) {
    hg::DeviceProfile p;
    p.board = "copots-test";
    p.firmware = "1.2.3";
    p.default_server_url = "ble://phone";  // never dialed: the bridge ignores connect()
    p.copots = copots_mode;
    p.touch_screen = touch;
    return p;
  }

  explicit Rig(bool network = true, bool copots_mode = false, bool touch = false) {
    hal.kv["language"] = "en";  // the tests read the wire, not the (Russian) screen text
    h.system = &hal;
    h.transport = &bridge;  // the App talks through the bridge
    h.storage = &hal;
    h.display = &hal;
    h.mic = &hal;
    h.speaker = &hal;
    // The port's deliveries, wired like port_cophone would.
    bridge.on_open = [this] { app->on_transport_open(); };
    bridge.on_text = [this](std::string_view t) {
      app_text.push_back(std::string(t));
      app->on_transport_text(t);
    };
    bridge.on_binary = [this](const uint8_t* d, size_t n) {
      ++app_audio_frames;
      app->on_transport_binary(d, n);
    };
    bridge.on_closed = [this](std::string_view r) { app->on_transport_closed(r); };
    auto p = profile(copots_mode, touch);
    if (!network) {
      p.default_server_url.clear();
      p.ble_only = true;
    }
    app.emplace(h, p);
    app->begin();
    if (network) app->on_network(true, "wifi");
    advance(1000);
  }

  // What the bridge put on the air as TEXT, in order, payload-level (the way
  // the phone's onTextUp would see it). The capability advertisement is a
  // frame of its own (chat_v2), not a command: texts() hides it from the
  // command accounting, texts_all() keeps everything.
  std::vector<std::string> texts_all() const {
    std::vector<std::string> out;
    for (const MockLink::Write& w : link.writes)
      if (std::strcmp(w.what, "TEXT") == 0) out.emplace_back(w.bytes.begin(), w.bytes.end());
    return out;
  }
  std::vector<std::string> texts() const {
    std::vector<std::string> out;
    for (std::string& s : texts_all())
      if (s.find("\"type\":\"caps\"") == std::string::npos) out.push_back(std::move(s));
    return out;
  }

  // The gate open the way a paired, secured session left it.
  void secure() {
    hg::copots::Gate& g = bridge.gate();
    g.bonded = g.authed = g.epoch_current = g.phone_id_ok = true;
  }
  void link_up(bool encrypted = true) { bridge.on_link_open(encrypted); }

  // The phone's side of the App handshake, over TEXT passthrough.
  void phone_handshake() {
    bridge.on_link_text(R"({"type":"challenge","nonce":"bm9uY2U=","enrolled":false})");
    bridge.on_link_text(R"({"type":"welcome","session":"s1","heartbeat_s":20,"paired":true})");
  }

  void advance(uint32_t ms) {
    for (uint32_t t = 0; t < ms; t += 10) {
      hal.clock += 10;
      bridge.poll(hal.clock);  // the port's tick calls poll the same way
      app->tick();
    }
  }
  void press(bool down) { app->on_button(hg::Button::Talk, down); }
  // One 40 ms mic frame (640 samples @ 16 kHz), the app's mic task.
  void mic(int16_t v) {
    std::vector<int16_t> pcm(640, v);
    app->on_mic_samples(pcm.data(), pcm.size());
    hal.clock += 40;
    app->tick();
  }
};

// --- D3: the PTT order ---------------------------------------------------------

TEST("copots: a secure phone link brings the cube online without Wi-Fi or a server URL") {
  Rig r(false);
  r.secure();
  r.link_up();
  CHECK(r.app->screen() == hg::Screen::Ready);
  r.bridge.on_link_closed();
  CHECK(r.app->screen() == hg::Screen::Offline);
  r.secure();
  r.link_up();
  CHECK(r.app->screen() == hg::Screen::Ready);
}

TEST("copots: the App's own close tears the BLE leg down; a reconnect comes back without Wi-Fi") {
  Rig r(false);  // ble_only: no Wi-Fi anywhere in this story
  r.secure();
  r.link_up();
  CHECK(r.app->screen() == hg::Screen::Ready);
  CHECK_EQ(r.link.teardowns, 0);
  // The App closes its transport (the way `reconnect` does): the port must
  // terminate the GATT connection — a closed session leaves no live leg.
  r.app->console("reconnect");
  CHECK_EQ(r.link.teardowns, 1);
  CHECK(r.app->screen() == hg::Screen::Offline);
  // The port re-dials on its own policy and the session reopens: Ready again,
  // still without Wi-Fi. The close was App-driven — no on_link_closed() call.
  r.secure();
  r.link_up();
  CHECK(r.app->screen() == hg::Screen::Ready);
}

TEST("copots: the runtime SC gate admits only SC pairings and SC bonds") {
  hg::copots::ScGate g;
  // A fresh SC pairing: the SC-only method (numeric comparison) was seen.
  g.begin_leg();
  g.see_numcmp();
  CHECK(g.allows(false));  // the bond record is not written yet mid-pairing
  CHECK(g.allows(true));
  // A fresh legacy MITM pairing: passkey IO was seen — rejected even with a
  // stale SC bond record for the same peer.
  g.begin_leg();
  g.see_legacy_io();
  CHECK(!g.allows(true));
  CHECK(!g.allows(false));
  // Bond-restore: no IO at all — the record's SC flag decides.
  g.begin_leg();
  CHECK(!g.allows(false));  // a legacy bond (NVS survives a reflash) stays out
  CHECK(g.allows(true));    // an SC bond restores
  // A pairing that completed with no evidence at all (no IO, no record) stays
  // out; an unauthenticated one is rejected by the authenticated gate anyway.
  g.begin_leg();
  CHECK(!g.allows(false));
}

TEST("copots: PTT shows its stopwatch only while held") {
  Rig r;
  r.secure();
  r.link_up();
  CHECK(r.app->screen() == hg::Screen::Ready);
  CHECK_EQ(r.app->model().recording_seconds, -1);
  r.press(true);
  CHECK(r.hal.mic_on);
  CHECK_EQ(r.app->model().recording_seconds, 0);
  for (int i = 0; i < 30; ++i) r.mic(1000);
  CHECK_EQ(r.app->model().recording_seconds, 1);
  r.press(false);
  CHECK(!r.hal.mic_on);
  CHECK_EQ(r.app->model().recording_seconds, -1);
  r.advance(300);
  CHECK_EQ(r.app->model().recording_seconds, -1);
  CHECK(r.link.ctrl_order() == (std::vector<uint8_t>{hg::copots::kListenStart, hg::copots::kListenStop}));
}

TEST("copots: press, nine frames, release -> CTRL START, six opus, CTRL STOP") {
  Rig r;
  r.secure();
  r.link_up();
  r.phone_handshake();
  CHECK(r.app->screen() == hg::Screen::Ready);

  r.press(true);  // hold to talk; the App cancels holds under kMinUtteranceMs (350 ms)
  CHECK(r.hal.mic_on);
  for (int i = 0; i < 9; ++i) r.mic(1000);  // 9 x 40 ms = 360 ms = 5760 samples = 6 whole Opus frames
  r.press(false);
  r.advance(300);

  const std::vector<uint8_t> ctrl = r.link.ctrl_order();
  CHECK(ctrl.size() == 2);
  if (ctrl.size() == 2) {
    CHECK(ctrl[0] == hg::copots::kListenStart);
    CHECK(ctrl[1] == hg::copots::kListenStop);
  }
  CHECK_EQ(r.link.audio_count(), size_t(6));  // 5760 samples, no tail left over
}

TEST("copots: a tap too short for an utterance -> START then ABORT, no audio") {
  // The App cancels a hold under 350 ms itself (audio.cancel, "too short");
  // the bridge must carry that as ABORT so the phone discards the utterance.
  Rig r;
  r.secure();
  r.link_up();
  r.phone_handshake();
  r.press(true);
  r.press(false);
  r.advance(300);
  const std::vector<uint8_t> ctrl = r.link.ctrl_order();
  CHECK(ctrl.size() == 2);
  if (ctrl.size() == 2) {
    CHECK(ctrl[0] == hg::copots::kListenStart);
    CHECK(ctrl[1] == hg::copots::kAbort);
  }
  CHECK_EQ(r.link.audio_count(), size_t(0));
}

TEST("copots: release twice sends one START/STOP pair, not two") {
  Rig r;
  r.secure();
  r.link_up();
  r.phone_handshake();
  r.press(true);
  for (int i = 0; i < 9; ++i) r.mic(1000);
  r.press(false);
  r.advance(300);
  r.press(false);  // an idle second release changes nothing
  r.advance(300);
  const std::vector<uint8_t> ctrl = r.link.ctrl_order();
  CHECK(ctrl.size() == 2);
  if (ctrl.size() == 2) {
    CHECK(ctrl[0] == hg::copots::kListenStart);
    CHECK(ctrl[1] == hg::copots::kListenStop);
  }
}

TEST("copots: a refused tail write means ABORT, never STOP") {
  Rig r;
  r.secure();
  r.link_up();
  r.phone_handshake();
  r.press(true);
  for (int i = 0; i < 9; ++i) r.mic(1000);  // 360 ms hold: 6 whole frames, buffer empty
  r.link.refuse_audio = true;  // the queue filled: no slot for the utterance's tail
  r.mic(1000);                 // 640 samples buffered — the tail the link cannot take
  r.press(false);
  r.advance(300);
  // audio.end flushes the padded tail WITH RESPONSE; the queue refuses it:
  // ABORT, never STOP.
  const std::vector<uint8_t> ctrl = r.link.ctrl_order();
  CHECK(!ctrl.empty() && ctrl.back() != hg::copots::kListenStop);
  CHECK(!ctrl.empty() && ctrl.back() == hg::copots::kAbort);  // cancelled, not half-sent
  // ...and the next utterance opens clean after the queue recovers and the
  // App's re-handshake (a failed send drops it back to hello/auth).
  r.link.refuse_audio = false;
  r.link.clear();
  r.phone_handshake();
  r.press(true);
  for (int i = 0; i < 10; ++i) r.mic(1000);  // 6 whole frames + a 640 tail
  r.press(false);
  r.advance(300);
  r.bridge.on_tail_delivered(true);  // the with-response tail write: status 0
  const std::vector<uint8_t> next = r.link.ctrl_order();
  CHECK(next.size() == 2);
  if (next.size() == 2) {
    CHECK(next[0] == hg::copots::kListenStart);
    CHECK(next[1] == hg::copots::kListenStop);
  }
  CHECK_EQ(r.link.audio_count(), size_t(7));  // six whole frames + the padded tail
}

TEST("copots: a STOP refused after the tail means ABORT, never a half-sent STOP") {
  // The tail flushed fine, but the STOP write itself is refused (the queue
  // filled between the last chunk and the STOP): the phone got the audio and
  // would wait for a stop forever — the bridge must cancel with ABORT instead.
  Rig r;
  r.secure();
  r.link_up();
  r.phone_handshake();
  r.press(true);
  for (int i = 0; i < 9; ++i) r.mic(1000);  // 6 whole frames, buffer empty at release
  r.link.refuse_stop = true;
  r.press(false);
  r.advance(300);
  const std::vector<uint8_t> ctrl = r.link.ctrl_order();
  CHECK(ctrl.size() == 3);
  if (ctrl.size() == 3) {
    CHECK(ctrl[0] == hg::copots::kListenStart);
    CHECK(ctrl[1] == hg::copots::kListenStop);   // the refused attempt, recorded by the mock
    CHECK(ctrl[2] == hg::copots::kAbort);        // ...and the cancellation after it
  }
  CHECK_EQ(r.link.audio_count(), size_t(6));
}

TEST("copots: the link dropping mid-utterance cancels it") {
  Rig r;
  r.secure();
  r.link_up();
  r.phone_handshake();
  r.press(true);
  r.mic(1000);
  r.bridge.on_link_closed();
  r.press(false);
  r.advance(300);
  // After the drop nothing goes on the wire for the dead utterance.
  const std::vector<uint8_t> ctrl = r.link.ctrl_order();
  CHECK(ctrl.size() == 1);
  if (ctrl.size() == 1) CHECK(ctrl[0] == hg::copots::kListenStart);
}

TEST("copots: a generation change on the last chunk keeps STOP off the wire") {
  // Every uplink chunk was accepted, then the link generation changed (the
  // port dropped the leg) before the App released the button: the STOP of the
  // dead generation never reaches the wire, and the App is told the transport
  // closed. Inbound traffic of the dead generation drops too.
  Rig r;
  r.secure();
  r.link_up();
  r.phone_handshake();
  r.press(true);
  for (int i = 0; i < 9; ++i) r.mic(1000);  // the whole utterance, last chunk in
  r.bridge.on_link_closed();                // the generation changed here
  r.press(false);
  r.advance(300);
  const std::vector<uint8_t> ctrl = r.link.ctrl_order();
  CHECK(ctrl.size() == 1);
  if (ctrl.size() == 1) CHECK(ctrl[0] == hg::copots::kListenStart);
  CHECK(r.app->screen() != hg::Screen::Ready);  // the App saw the close
  const uint8_t packet[8] = {0};
  r.bridge.on_link_audio(packet, sizeof(packet));  // a straggler of the dead leg
  r.bridge.on_link_text(R"({"type":"reply","text":"old leg?"})");
  r.advance(300);
  CHECK_EQ(r.hal.spk_samples, size_t(0));
}

TEST("copots: STOP waits for the phone's confirmation of the tail") {
  // The utterance's last chunk is flushed WITH RESPONSE at audio.end; the
  // STOP goes only after the phone's delivery callback confirms it — an
  // acknowledged STOP must never overtake an unacknowledged chunk (D3).
  Rig r;
  r.secure();
  r.link_up();
  r.phone_handshake();
  r.press(true);
  for (int i = 0; i < 10; ++i) r.mic(1000);  // 400 ms: 6 whole frames + a 640 tail
  r.press(false);
  r.advance(300);
  std::vector<uint8_t> ctrl = r.link.ctrl_order();
  CHECK(ctrl.size() == 1);
  if (ctrl.size() == 1) CHECK(ctrl[0] == hg::copots::kListenStart);  // no STOP yet
  r.bridge.on_tail_delivered(true);  // the write-response callback, status 0
  ctrl = r.link.ctrl_order();
  CHECK(ctrl.size() == 2);
  if (ctrl.size() == 2) CHECK(ctrl[1] == hg::copots::kListenStop);
  CHECK_EQ(r.link.audio_count(), size_t(7));  // 6 whole + the padded tail
}

TEST("copots: a tail the phone refused means ABORT, never STOP") {
  // The tail write was queued with response, but the completion reports a
  // refusal: the phone never took the last chunk — cancel the utterance
  // instead of letting it stand as a whole with a STOP.
  Rig r;
  r.secure();
  r.link_up();
  r.phone_handshake();
  r.press(true);
  for (int i = 0; i < 10; ++i) r.mic(1000);  // 400 ms: 6 whole frames + a 640 tail
  r.press(false);
  r.advance(300);
  CHECK(r.link.ctrl_order().size() == 1);  // the tail is in flight, no STOP yet
  r.bridge.on_tail_delivered(false);       // the write-response callback: refused
  const std::vector<uint8_t> ctrl = r.link.ctrl_order();
  CHECK(ctrl.size() == 2);
  if (ctrl.size() == 2) CHECK(ctrl[1] == hg::copots::kAbort);
  // A second confirmation for the cancelled tail must do nothing.
  r.bridge.on_tail_delivered(true);
  CHECK(r.link.ctrl_order().size() == 2);
}

TEST("copots: a late tail confirmation of a dead generation keeps STOP off the wire") {
  // The tail write was queued, then the leg dropped (the port bumped its
  // generation) before the callback ran: the stale confirmation must not put
  // the STOP of a dead utterance on the wire.
  Rig r;
  r.secure();
  r.link_up();
  r.phone_handshake();
  r.press(true);
  for (int i = 0; i < 10; ++i) r.mic(1000);  // 400 ms: 6 whole frames + a 640 tail
  r.press(false);
  r.advance(300);
  CHECK(r.link.ctrl_order().size() == 1);  // the tail is in flight
  r.bridge.on_link_closed();               // the generation changed here
  r.bridge.on_tail_delivered(true);        // the stale callback of the dead leg
  CHECK(r.link.ctrl_order().size() == 1);  // still no STOP
  CHECK(r.app->screen() != hg::Screen::Ready);  // the App saw the close
}

// --- D2: the gate ------------------------------------------------------------

TEST("copots gate: an unencrypted trusted link delivers no audio, no app access") {
  Rig r;
  r.secure();
  r.link_up(false);  // the stack reports the link without encryption
  CHECK(r.app->screen() != hg::Screen::Ready);  // the App never saw a transport
  r.press(true);
  r.mic(1000);
  r.mic(1000);
  r.mic(1000);
  r.press(false);
  r.advance(300);
  CHECK_EQ(r.link.audio_count(), size_t(0));
  CHECK(r.link.ctrl_order().empty());
}

TEST("copots gate: an unauthed link delivers nothing, inbound audio drops") {
  Rig r;
  r.bridge.gate().bonded = r.bridge.gate().encrypted = true;
  r.bridge.gate().authed = false;  // CHAL/RESP/OK not done this session
  r.link_up();
  CHECK(r.app->screen() != hg::Screen::Ready);
  r.press(true);
  r.mic(1000);
  r.press(false);
  r.advance(300);
  CHECK_EQ(r.link.audio_count(), size_t(0));
  // The phone's side is silent too: inbound AUDIO on a gate-closed link drops.
  const uint8_t packet[8] = {0};
  r.bridge.on_link_audio(packet, sizeof(packet));
  r.advance(300);
  CHECK_EQ(r.hal.spk_samples, size_t(0));
  // ...and inbound TEXT never reaches the App either.
  r.bridge.on_link_text(R"({"type":"reply","text":"hello?"})");
  r.advance(300);
  CHECK(r.app->screen() != hg::Screen::Responding);
}

TEST("copots gate: a stale epoch or a stranger's phoneId closes it") {
  Rig r;
  r.bridge.gate().bonded = r.bridge.gate().encrypted = r.bridge.gate().authed = true;
  r.bridge.gate().epoch_current = false;
  r.link_up();
  r.press(true);
  r.mic(1000);
  r.press(false);
  r.advance(300);
  CHECK_EQ(r.link.audio_count(), size_t(0));
  r.bridge.gate().epoch_current = true;
  r.bridge.gate().phone_id_ok = false;
  r.press(true);
  r.mic(1000);
  r.press(false);
  r.advance(300);
  CHECK_EQ(r.link.audio_count(), size_t(0));
}

TEST("copots gate: forget closes a working link") {
  Rig r;
  r.secure();
  r.link_up();
  r.phone_handshake();
  r.press(true);
  for (int i = 0; i < 9; ++i) r.mic(1000);
  r.press(false);
  r.advance(300);
  CHECK(r.link.audio_count() > 0);
  r.bridge.forget();
  r.advance(300);
  CHECK(r.app->screen() != hg::Screen::Ready);
  const uint8_t packet[8] = {0};
  r.bridge.on_link_audio(packet, sizeof(packet));
  r.bridge.on_link_text(R"({"type":"reply","text":"still there?"})");
  r.advance(300);
  CHECK_EQ(r.hal.spk_samples, size_t(0));
}

// --- the phone's replies (downlink, TEXT passthrough + AUDIO) -----------------

TEST("copots: the phone's reply text lands in the bubble") {
  Rig r;
  r.secure();
  r.link_up();
  r.phone_handshake();
  r.bridge.on_link_text(R"({"type":"reply","text":"Привет"})");
  r.advance(100);
  CHECK(r.app->screen() == hg::Screen::Responding);
}

TEST("copots: audio.start, packets and audio.end play through the app") {
  Rig r;
  r.secure();
  r.link_up();
  r.phone_handshake();
  r.bridge.on_link_text(R"({"type":"audio.start","stream":7,"rate":16000})");
  r.advance(100);
  CHECK(r.hal.spk_open);
  const uint8_t packet[8] = {1, 2, 3, 4, 5, 6, 7, 8};  // the App's PCM path: 4 samples
  r.bridge.on_link_audio(packet, sizeof(packet));
  r.advance(100);
  CHECK_EQ(r.hal.spk_samples, size_t(4));
  r.bridge.on_link_text(R"({"type":"audio.end","stream":7})");
  r.advance(100);
  CHECK(!r.hal.spk_open);
}

// --- stock Pots (apps/pots 38711d01): the wire as the phone actually speaks it --

TEST("copots: the bridge brings the App online without a Hermes handshake") {
  // The stock Pots sends no challenge and no welcome (CoPhoneGatt.kt /
  // CompanionController.kt: the only CTRL the phone emits are pairing/auth
  // answers and PONG). The bridge injects the welcome itself once the gate is
  // open, so the App reaches Online paired — can_talk — with nothing to wait for.
  Rig r;
  r.secure();
  r.link_up();
  CHECK(r.app->screen() == hg::Screen::Ready);
  bool welcome = false;
  for (const std::string& t : r.app_text) welcome = welcome || t.find("\"welcome\"") != std::string::npos;
  CHECK(welcome);
  // The App's hello was swallowed: nothing rode TEXT (hello would also blow
  // the phone's 512-byte TEXT assembly buffer — CoPhoneGatt.kt feed resyncs).
  for (const MockLink::Write& w : r.link.writes) CHECK(std::strcmp(w.what, "TEXT") != 0);
  // The keepalive: over a minute of phone silence (3× the default 20 s
  // heartbeat — the drop window) the session stays online on the bridge pings.
  r.advance(65000);
  CHECK(r.app->screen() == hg::Screen::Ready);
  bool pinged = false;
  for (const std::string& t : r.app_text) pinged = pinged || t.find("\"ping\"") != std::string::npos;
  CHECK(pinged);
  // The App's pong answers never left for the phone either.
  for (const MockLink::Write& w : r.link.writes) CHECK(std::strcmp(w.what, "TEXT") != 0);
}

TEST("copots: stock Pots tts.state drives a whole App turn (turn.start, reply, audio, turn.end)") {
  // The phone's exact messages (CoPhoneDialog.kt sendTts*):
  // {"type":"tts","state":"start"} … {"type":"tts","state":"sentence_start",
  // "text":" …"} per sentence … {"type":"tts","state":"stop"}.
  // The App leaves "Sending..." only on turn.start and draws the answer only
  // from reply/reply.delta: both must be synthesized here, or the cube stays
  // on the sending screen while the phone already shows the answer.
  Rig r;
  r.secure();
  r.link_up();
  r.app_text.clear();
  r.bridge.on_link_text(R"({"type":"tts","state":"start"})");
  CHECK_EQ(r.app_text.size(), size_t(2));
  CHECK(r.app_text[0].find("\"turn.start\"") != std::string::npos);
  CHECK(r.app_text[0].find("\"turn\":\"1\"") != std::string::npos);
  CHECK(r.app_text[1].find("\"audio.start\"") != std::string::npos);
  CHECK(r.app_text[1].find("\"format\":\"opus\"") != std::string::npos);
  const uint8_t packet[8] = {1, 2, 3, 4, 5, 6, 7, 8};
  r.bridge.on_link_audio(packet, sizeof(packet));
  CHECK_EQ(r.app_audio_frames, size_t(1));  // the stream is open: the packet lands
  r.bridge.on_link_text(R"({"type":"tts","state":"sentence_start","text":" Привет"})");
  CHECK_EQ(r.app_text.size(), size_t(3));
  CHECK(r.app_text.back().find("\"reply.delta\"") != std::string::npos);
  CHECK(r.app_text.back().find("Привет") != std::string::npos);
  // A second sentence extends the same accumulated reply.
  r.bridge.on_link_text(R"({"type":"tts","state":"sentence_start","text":", друг"})");
  CHECK_EQ(r.app_text.size(), size_t(4));
  CHECK(r.app_text.back().find("Привет, друг") != std::string::npos);
  r.bridge.on_link_audio(packet, sizeof(packet));
  CHECK_EQ(r.app_audio_frames, size_t(2));
  r.bridge.on_link_text(R"({"type":"tts","state":"stop"})");
  CHECK_EQ(r.app_text.size(), size_t(7));  // audio.end, reply (final), turn.end
  CHECK(r.app_text[4].find("\"audio.end\"") != std::string::npos);
  CHECK(r.app_text[5].find("\"reply\"") != std::string::npos);
  CHECK(r.app_text[5].find("Привет, друг") != std::string::npos);
  CHECK(r.app_text[6].find("\"turn.end\"") != std::string::npos);
  CHECK(r.app_text[6].find("\"turn\":\"1\"") != std::string::npos);
  r.bridge.on_link_audio(packet, sizeof(packet));
  CHECK_EQ(r.app_audio_frames, size_t(2));  // the stream closed: no packet after stop
  // The next turn is numbered on: the App matches turn.end against its own id.
  r.bridge.on_link_text(R"({"type":"tts","state":"start"})");
  CHECK(r.app_text.back().find("\"audio.start\"") != std::string::npos);
  CHECK(r.app_text.back().find("\"rate\":16000") != std::string::npos);
  CHECK(r.app_text[r.app_text.size() - 2].find("\"turn\":\"2\"") != std::string::npos);
}

TEST("copots: the reply stream opens at the speaker's rate, not a fixed 16 kHz") {
  // A codec board (ES8311) runs at 24 kHz only; CodecSpeaker::begin refuses a
  // 16 kHz stream, so a phone TTS reply would never play there. The bridge asks
  // the App for the rate the speaker really runs at; the App's Opus decoder
  // resamples the phone's 16 kHz packets to it.
  Rig r;
  r.secure();
  r.link_up();
  r.app_text.clear();
  r.bridge.set_out_rate(24000);
  r.bridge.on_link_text(R"({"type":"tts","state":"start"})");
  CHECK_EQ(r.app_text.size(), size_t(2));
  CHECK(r.app_text[1].find("\"audio.start\"") != std::string::npos);
  CHECK(r.app_text[1].find("\"rate\":24000") != std::string::npos);
  CHECK(r.app_text[1].find("\"format\":\"opus\"") != std::string::npos);
}

TEST("copots: stock Pots stt chunks append into one transcript") {
  // The phone's utterance arrives chunked: {"type":"stt","append":false,
  // "text":"Привет, "} then {"type":"stt","append":true,"text":"друг"} — each
  // chunk ≤60 UTF-8 bytes (CoPhoneDialog.kt bubbleParts), no final flag.
  Rig r;
  r.secure();
  r.link_up();
  r.app_text.clear();
  r.bridge.on_link_text(R"({"type":"stt","append":false,"text":"Привет, "})");
  CHECK_EQ(r.app_text.size(), size_t(1));
  CHECK(r.app_text.back().find("Привет, ") != std::string::npos);
  r.bridge.on_link_text(R"({"type":"stt","append":true,"text":"друг"})");
  CHECK_EQ(r.app_text.size(), size_t(2));
  CHECK(r.app_text.back().find("Привет, друг") != std::string::npos);
  // A fresh utterance restarts: append=false clears the accumulator.
  r.bridge.on_link_text(R"({"type":"stt","append":false,"text":"Ещё раз"})");
  CHECK(r.app_text.back().find("Ещё раз") != std::string::npos);
  CHECK(r.app_text.back().find("Привет") == std::string::npos);
}

TEST("copots: neither an oversized nor an empty inbound packet reaches the App") {
  // The AUDIO slot is 200 bytes (contract proposal §5); the phone sends one
  // self-contained packet per notify (CoPhoneGatt.kt) — anything longer is
  // not our Opus and never crosses the bridge.
  Rig r;
  r.secure();
  r.link_up();
  r.bridge.on_link_text(R"({"type":"tts","state":"start"})");
  const uint8_t packet[200] = {0};
  r.bridge.on_link_audio(packet, sizeof(packet));
  CHECK_EQ(r.app_audio_frames, size_t(1));  // the boundary: exactly 200 lands
  uint8_t big[201] = {0};
  r.bridge.on_link_audio(big, sizeof(big));
  CHECK_EQ(r.app_audio_frames, size_t(1));
  r.bridge.on_link_audio(packet, 0);
  CHECK_EQ(r.app_audio_frames, size_t(1));
}

// --- framing and key schedule --------------------------------------------------

TEST("copots: framing puts [len LE16] in front of every TEXT/CTRL payload") {
  std::vector<uint8_t> out;
  hg::copots::frame_text(out, "hi");
  CHECK_EQ(out.size(), size_t(4));
  if (out.size() == 4) {
    CHECK_EQ(out[0], 2);
    CHECK_EQ(out[1], 0);
    CHECK(out[2] == 'h' && out[3] == 'i');
  }
  out.clear();
  hg::copots::frame_ctrl(out, hg::copots::kPing);
  CHECK_EQ(out.size(), size_t(3));
  if (out.size() == 3) {
    CHECK_EQ(out[0], 1);
    CHECK_EQ(out[1], 0);
    CHECK_EQ(out[2], uint8_t(hg::copots::kPing));
  }
}

TEST("copots: hkdf matches RFC 5869 A.1 (the CoPhone schedule is this primitive)") {
  uint8_t ikm[22];
  std::memset(ikm, 0x0b, sizeof(ikm));  // RFC A.1: 22 bytes of 0x0b
  const uint8_t salt[13] = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
                            0x08, 0x09, 0x0a, 0x0b, 0x0c};
  const uint8_t info[10] = {0xf0, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9};
  uint8_t okm[42];
  hg::copots::hkdf_sha256(ikm, sizeof(ikm), salt, sizeof(salt), info, sizeof(info), okm, sizeof(okm));
  const uint8_t expect[42] = {
      0x3c, 0xb2, 0x5f, 0x25, 0xfa, 0xac, 0xd5, 0x7a, 0x90, 0x43, 0x4f, 0x64, 0xd0, 0x36,
      0x2f, 0x2a, 0x2d, 0x2d, 0x0a, 0x90, 0xcf, 0x1a, 0x5a, 0x4c, 0x5d, 0xb0, 0x2d, 0x56,
      0xec, 0xc4, 0xc5, 0xbf, 0x34, 0x00, 0x72, 0x08, 0xd5, 0xb8, 0x87, 0x18, 0x58, 0x65};
  CHECK(std::memcmp(okm, expect, sizeof(expect)) == 0);
}

// ---------------------------------------------------------------------------
// D2 round 2: the port-level pieces — vendored X25519, the auth/pairing byte
// work and the ordered MTU-3 framing. Vectors computed independently
// (python hmac/hashlib, RFC 7748 §6.1, CoPhoneCrypto.kt semantics).

TEST("copots: x25519 matches RFC 7748 6.1 (vendored TweetNaCl ladder)") {
  auto hex = [](const char* h, uint8_t out[32]) {
    for (int i = 0; i < 32; i++) {
      unsigned v;
      std::sscanf(h + 2 * i, "%2x", &v);
      out[i] = static_cast<uint8_t>(v);
    }
  };
  uint8_t a[32], b[32], A[32], B[32], S[32], pub[32], shared[32];
  hex("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a", a);
  hex("5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb", b);
  hex("8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a", A);
  hex("de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f", B);
  hex("4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742", S);
  X25519::publicKey(pub, a);
  CHECK(std::memcmp(pub, A, 32) == 0);
  X25519::publicKey(pub, b);
  CHECK(std::memcmp(pub, B, 32) == 0);
  CHECK(X25519::sharedKey(shared, a, B));
  CHECK(std::memcmp(shared, S, 32) == 0);
  CHECK(X25519::sharedKey(shared, b, A));
  CHECK(std::memcmp(shared, S, 32) == 0);
  // A low-order peer key never yields a key: false, zeroed.
  const uint8_t zero[32] = {};
  CHECK(!X25519::sharedKey(shared, a, zero));
  CHECK(std::memcmp(shared, zero, 32) == 0);
}

TEST("copots: session auth keys and RESP/OK match the CoPhoneCrypto schedule") {
  // pairKey = the RFC 5869 A.1 OKM's first 32 bytes (vector above).
  uint8_t pair_key[32] = {
      0x3c, 0xb2, 0x5f, 0x25, 0xfa, 0xac, 0xd5, 0x7a, 0x90, 0x43, 0x4f, 0x64, 0xd0, 0x36, 0x2f, 0x2a,
      0x2d, 0x2d, 0x0a, 0x90, 0xcf, 0x1a, 0x5a, 0x4c, 0x5d, 0xb0, 0x2d, 0x56, 0xec, 0xc4, 0xc5, 0xbf};
  hg::copots::AuthKeys keys;
  hg::copots::auth_keys(pair_key, keys);
  const uint8_t resp_expect[16] = {0x0e, 0x39, 0x1a, 0x3f, 0xf6, 0xfb, 0x04, 0x2f,
                                   0x1f, 0x09, 0x1d, 0xd2, 0xa6, 0x9a, 0x5a, 0x48};
  const uint8_t ok_expect[16] = {0x36, 0xe4, 0xe6, 0x08, 0xbf, 0xe9, 0x54, 0x57,
                                 0x46, 0x91, 0xa9, 0x67, 0xcc, 0xd1, 0xe2, 0x27};
  CHECK(std::memcmp(keys.resp, resp_expect, 16) == 0);
  CHECK(std::memcmp(keys.ok, ok_expect, 16) == 0);

  const uint8_t chal[16] = {0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17,
                            0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f};
  const uint8_t nonce[16] = {0xa0, 0xa1, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7,
                             0xa8, 0xa9, 0xaa, 0xab, 0xac, 0xad, 0xae, 0xaf};
  const uint8_t phone_id[6] = {1, 2, 3, 4, 5, 6};
  uint8_t resp[32];
  std::memcpy(resp + 16, nonce, 16);
  const uint8_t resp_hmac[16] = {0xdf, 0x23, 0x1e, 0x5f, 0x75, 0x12, 0xc4, 0xfb,
                                 0x85, 0xd6, 0xda, 0x8c, 0xf9, 0x0d, 0x81, 0x67};
  std::memcpy(resp, resp_hmac, 16);
  CHECK(hg::copots::auth_check_resp(keys, chal, resp));
  // A wrong HMAC (one bit flipped) rejects, and so does a challenge swap.
  resp[0] ^= 1;
  CHECK(!hg::copots::auth_check_resp(keys, chal, resp));
  std::memcpy(resp, resp_hmac, 16);
  uint8_t wrong_chal[16];
  std::memcpy(wrong_chal, chal, 16);
  wrong_chal[0] ^= 1;
  CHECK(!hg::copots::auth_check_resp(keys, wrong_chal, resp));

  uint8_t ok[16];
  hg::copots::auth_ok_code(keys, nonce, phone_id, ok);
  const uint8_t ok_hmac[16] = {0x62, 0x21, 0xc8, 0x96, 0xd1, 0xc2, 0xc2, 0x56,
                               0x8f, 0x3b, 0xa8, 0x5b, 0x39, 0x2d, 0x54, 0x6a};
  CHECK(std::memcmp(ok, ok_hmac, 16) == 0);
}

TEST("copots: pairing derive, SAS and ACCEPT check match CoPhoneCrypto.kt") {
  const uint8_t shared[32] = {0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2a,
                              0x2b, 0x2c, 0x2d, 0x2e, 0x2f, 0x30, 0x31, 0x32, 0x33, 0x34, 0x35,
                              0x36, 0x37, 0x38, 0x39, 0x3a, 0x3b, 0x3c, 0x3d, 0x3e, 0x3f};
  const uint8_t node[8] = {0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff, 0x00, 0x11};
  const uint8_t phone_id[6] = {1, 2, 3, 4, 5, 6};
  uint8_t pair_key[32];
  hg::copots::pair_key_from_shared(shared, node, phone_id, pair_key);
  // The full HELLO→REPLY path over the RFC 7748 keypair lands on the same key.
  const uint8_t alice_priv[32] = {0x77, 0x07, 0x6d, 0x0a, 0x73, 0x18, 0xa5, 0x7d, 0x3c, 0x16, 0xc1,
                                  0x72, 0x51, 0xb2, 0x66, 0x45, 0xdf, 0x4c, 0x2f, 0x87, 0xeb, 0xc0,
                                  0x99, 0x2a, 0xb1, 0x77, 0xfb, 0xa5, 0x1d, 0xb9, 0x2c, 0x2a};
  const uint8_t bob_pub[32] = {0xde, 0x9e, 0xdb, 0x7d, 0x7b, 0x7d, 0xc1, 0xb4, 0xd3, 0x5b, 0x61,
                               0xc2, 0xec, 0xe4, 0x35, 0x37, 0x3f, 0x83, 0x43, 0xc8, 0x5b, 0x78,
                               0x67, 0x4d, 0xad, 0xfc, 0x7e, 0x14, 0x6f, 0x88, 0x2b, 0x4f};
  uint8_t pair_key_rfc[32];
  CHECK(hg::copots::pair_derive(alice_priv, bob_pub, node, phone_id, pair_key_rfc));
  // The RFC shared secret 4a5d…742 through the same schedule lands on the same key.
  const uint8_t rfc_shared[32] = {0x4a, 0x5d, 0x9d, 0x5b, 0xa4, 0xce, 0x2d, 0xe1, 0x72, 0x8e, 0x3b,
                                  0xf4, 0x80, 0x35, 0x0f, 0x25, 0xe0, 0x7e, 0x21, 0xc9, 0x47, 0xd1,
                                  0x9e, 0x33, 0x76, 0xf0, 0x9b, 0x3c, 0x1e, 0x16, 0x17, 0x42};
  uint8_t pair_key_from_rfc[32];
  hg::copots::pair_key_from_shared(rfc_shared, node, phone_id, pair_key_from_rfc);
  CHECK(std::memcmp(pair_key_rfc, pair_key_from_rfc, 32) == 0);
  const uint8_t pk_expect[32] = {0x39, 0xac, 0x9d, 0xa6, 0x1c, 0x6a, 0x45, 0xbf, 0x03, 0x9e, 0x47,
                                 0x88, 0xd2, 0x2b, 0x27, 0x71, 0x64, 0xa0, 0xba, 0xaf, 0x27, 0x9f,
                                 0x17, 0x5b, 0xcd, 0x37, 0xd7, 0xd4, 0xe1, 0xed, 0xda, 0xbf};
  CHECK(std::memcmp(pair_key, pk_expect, 32) == 0);
  CHECK_EQ(hg::copots::pair_sas(pair_key), uint32_t(67902));

  // The phone's ACCEPT: phoneId || "067902" || confirm hmac.
  const uint8_t accept[16] = {1, 2, 3, 4, 5, 6, '0', '6', '7', '9', '0', '2', 0x78, 0xd5, 0x67, 0xb0};
  CHECK(hg::copots::pair_check_accept(pair_key, node, phone_id, accept));
  uint8_t wrong[16];
  std::memcpy(wrong, accept, 16);
  wrong[6] = '1';  // a typed-wrong code: the digits must match the SAS
  CHECK(!hg::copots::pair_check_accept(pair_key, node, phone_id, wrong));
  std::memcpy(wrong, accept, 16);
  wrong[12] ^= 1;  // a forged hmac with a right-looking code
  CHECK(!hg::copots::pair_check_accept(pair_key, node, phone_id, wrong));
  uint8_t other_phone[16];
  std::memcpy(other_phone, accept, 16);
  other_phone[0] = 9;  // another phone's bind
  CHECK(!hg::copots::pair_check_accept(pair_key, node, phone_id, other_phone));
}

// ---------------------------------------------------------------------------

TEST("copots: write_capacity is the whole-packet ATT budget checked before the write") {
  // MTU 23 carries 20 bytes of payload per ATT write; the 527 ceiling of the
  // chunk buffer and 0 when the MTU carries nothing.
  CHECK_EQ(hg::copots::Framer::write_capacity(23), size_t(20));
  CHECK_EQ(hg::copots::Framer::write_capacity(24), size_t(21));
  CHECK_EQ(hg::copots::Framer::write_capacity(517), size_t(247));
  CHECK_EQ(hg::copots::Framer::write_capacity(1000), size_t(247));
  CHECK_EQ(hg::copots::Framer::write_capacity(3), size_t(0));
  CHECK_EQ(hg::copots::Framer::write_capacity(0), size_t(0));

  // The framer's one-chunk boundary agrees with the capacity: with the 2-byte
  // [len LE16] header inside the same chunk, an 18-byte payload fills exactly
  // one write at MTU 23, one byte over spills into a second.
  const std::string packet(18, 'A');
  size_t writes = 0;
  hg::copots::Framer::send_chunks(reinterpret_cast<const uint8_t*>(packet.data()), packet.size(),
                                  23, [&](const uint8_t*, size_t) { ++writes; return true; });
  CHECK_EQ(writes, size_t(1));
  writes = 0;
  const std::string over(19, 'A');
  hg::copots::Framer::send_chunks(reinterpret_cast<const uint8_t*>(over.data()), over.size(), 23,
                                  [&](const uint8_t*, size_t) { ++writes; return true; });
  CHECK_EQ(writes, size_t(2));
}

TEST("copots: framer slices [len LE16] payload into MTU-3 chunks in order") {
  std::vector<std::vector<uint8_t>> chunks;
  const std::string payload = "0123456789abcdefghij0123456789abcdefghij01234";  // 45 bytes
  const bool ok = hg::copots::Framer::send_chunks(
      reinterpret_cast<const uint8_t*>(payload.data()), payload.size(), 23,
      [&](const uint8_t* p, size_t n) {
        chunks.emplace_back(p, p + n);
        return true;
      });
  CHECK(ok);
  // total = 2 + 45 = 47 -> 20 + 20 + 7
  CHECK_EQ(chunks.size(), size_t(3));
  if (chunks.size() == 3) {
    CHECK_EQ(chunks[0].size(), size_t(20));
    CHECK_EQ(chunks[1].size(), size_t(20));
    CHECK_EQ(chunks[2].size(), size_t(7));
    std::vector<uint8_t> air;
    for (const auto& c : chunks) air.insert(air.end(), c.begin(), c.end());
    CHECK_EQ(air.size(), size_t(47));
    CHECK_EQ(air[0], uint8_t(45));
    CHECK_EQ(air[1], uint8_t(0));
    CHECK(std::memcmp(air.data() + 2, payload.data(), payload.size()) == 0);
  }

  // A refused chunk stops the frame: no half-delivered writes after it.
  size_t writes = 0;
  const bool stopped = hg::copots::Framer::send_chunks(
      reinterpret_cast<const uint8_t*>(payload.data()), payload.size(), 23,
      [&](const uint8_t*, size_t) { return ++writes < 2; });
  CHECK(!stopped);
  CHECK_EQ(writes, size_t(2));

  // Small payload, one write: "hi" is exactly frame_text("hi").
  size_t small_writes = 0;
  std::vector<uint8_t> got;
  hg::copots::Framer::send_chunks(reinterpret_cast<const uint8_t*>("hi"), 2, 23,
                                  [&](const uint8_t* p, size_t n) {
                                    ++small_writes;
                                    got.assign(p, p + n);
                                    return true;
                                  });
  CHECK_EQ(small_writes, size_t(1));
  CHECK_EQ(got.size(), size_t(4));
}

TEST("copots: framer reassembles ordered chunks, resyncs on oversize") {
  hg::copots::Framer fr(hg::copots::Framer::kTextCap);
  std::vector<uint8_t> frame;

  // A header split across two notifications, payload in a third.
  const uint8_t part1[] = {0x03, 0x00};
  const uint8_t part2[] = {'a', 'b'};
  const uint8_t part3[] = {'c'};
  CHECK(!fr.feed(part1, sizeof(part1), frame));
  CHECK(!fr.feed(part2, sizeof(part2), frame));
  CHECK(fr.feed(part3, sizeof(part3), frame));
  CHECK_EQ(frame.size(), size_t(3));
  if (frame.size() == 3) CHECK(std::memcmp(frame.data(), "abc", 3) == 0);

  // Two frames inside one notification.
  const uint8_t two[] = {0x01, 0x00, 'x', 0x02, 0x00, 'y', 'z'};
  CHECK(fr.feed(two, sizeof(two), frame));
  CHECK_EQ(frame.size(), size_t(1));
  if (frame.size() == 1) CHECK_EQ(frame[0], uint8_t('x'));
  CHECK(fr.feed(nullptr, 0, frame));  // the remainder completes on a second call
  CHECK_EQ(frame.size(), size_t(2));
  if (frame.size() == 2) CHECK(std::memcmp(frame.data(), "yz", 2) == 0);

  // A chunk longer than the cap resyncs: the frame drops, the rest of this
  // notification drops with it, and the framer is fresh afterwards.
  const uint8_t oversize[] = {0xff, 0x03, 0x11, 0x22};
  CHECK(!fr.feed(oversize, sizeof(oversize), frame));
  const uint8_t fresh[] = {0x01, 0x00, 'q'};
  CHECK(fr.feed(fresh, sizeof(fresh), frame));
  CHECK_EQ(frame.size(), size_t(1));
  if (frame.size() == 1) CHECK_EQ(frame[0], uint8_t('q'));

  // The TEXT cap: exactly 512 arrives, 513 resyncs.
  std::vector<uint8_t> big(2 + hg::copots::Framer::kTextCap, 'A');
  big[0] = uint8_t(hg::copots::Framer::kTextCap & 0xff);
  big[1] = uint8_t(hg::copots::Framer::kTextCap >> 8);
  CHECK(fr.feed(big.data(), big.size(), frame));
  CHECK_EQ(frame.size(), hg::copots::Framer::kTextCap);
  hg::copots::Framer fr_small(hg::copots::Framer::kTextCap);
  std::vector<uint8_t> too_big = big;
  too_big[0] = uint8_t((hg::copots::Framer::kTextCap + 1) & 0xff);
  too_big[1] = uint8_t((hg::copots::Framer::kTextCap + 1) >> 8);
  CHECK(!fr_small.feed(too_big.data(), too_big.size(), frame));
}

// --- D4: the phone's MCP confirmation on the cube ------------------------------
//
// The Pots agent asks its owner to allow an mcp_* action through McpGate, and
// CoPhoneDialog relays that request over the same TEXT channel as the App's
// own question frame (the phone speaks the App's wire in CoPots mode,
// docs/copots/copots-contract-proposal.md §6). The cube's stock question screen
// — TALK for yes, CANCEL for no — is therefore the confirmation UI, and the
// answer rides back to the phone verbatim, where the relay applies it to the
// request id the gate still holds. These tests prove that whole path over the
// bridge; the bridge itself needs no new message type for it.

namespace {
// The last TEXT payload the bridge wrote to the phone, parsed.
std::optional<Value> last_text_value(const MockLink& link) {
  for (auto it = link.writes.rbegin(); it != link.writes.rend(); ++it) {
    if (std::strcmp(it->what, "TEXT") != 0) continue;
    Value v;
    const std::string raw(it->bytes.begin(), it->bytes.end());
    if (!hg::json::parse(raw, v)) return std::nullopt;
    return v;
  }
  return std::nullopt;
}
}  // namespace

TEST("copots: an MCP confirmation is the stock question screen, and TALK answers yes") {
  Rig r;
  r.secure();
  r.link_up();
  r.advance(200);
  r.bridge.on_link_text(
      R"({"type":"prompt","id":"c1","title":"Добавить сервер","text":"MCP-сервер «notes» — https://x","ttl_s":120})");
  CHECK(r.app->screen() == hg::Screen::Prompt);
  CHECK_EQ(r.app->model().headline, std::string("Добавить сервер"));
  CHECK_EQ(r.app->model().detail, std::string("MCP-сервер «notes» — https://x"));
  CHECK(!r.app->model().yes.empty());  // the two buttons the question is answered with
  CHECK(!r.app->model().no.empty());
  r.advance(700);  // past the press-arm guard
  r.press(true);
  const auto reply = last_text_value(r.link);
  CHECK(reply.has_value());
  if (reply) {
    CHECK_EQ((*reply)["type"].as_string(), std::string("prompt.reply"));
    CHECK_EQ((*reply)["id"].as_string(), std::string("c1"));
    CHECK_EQ((*reply)["answer"].as_string(), std::string("yes"));
  }
  CHECK(!r.hal.mic_on);               // answering is not recording
  CHECK(r.link.ctrl_order().empty());  // and no LISTEN_START goes to the phone
  r.press(false);
  CHECK(r.app->screen() != hg::Screen::Prompt);
}

TEST("copots: CANCEL answers no to the confirmation") {
  Rig r;
  r.secure();
  r.link_up();
  r.bridge.on_link_text(R"({"type":"prompt","id":"c2","title":"Удалить сервер","text":"Удалить «notes»?"})");
  CHECK(r.app->screen() == hg::Screen::Prompt);
  r.advance(700);
  r.app->on_button(hg::Button::Cancel, true);
  r.advance(120);
  r.app->on_button(hg::Button::Cancel, false);
  const auto reply = last_text_value(r.link);
  CHECK(reply.has_value());
  if (reply) {
    CHECK_EQ((*reply)["type"].as_string(), std::string("prompt.reply"));
    CHECK_EQ((*reply)["id"].as_string(), std::string("c2"));
    CHECK_EQ((*reply)["answer"].as_string(), std::string("no"));
  }
  CHECK(r.app->screen() != hg::Screen::Prompt);
}

TEST("copots: a confirmation is withdrawn by id and expires on its ttl") {
  Rig r;
  r.secure();
  r.link_up();
  r.bridge.on_link_text(R"({"type":"prompt","id":"c3","title":"MCP-сервер","text":"Включить «notes»?"})");
  CHECK(r.app->screen() == hg::Screen::Prompt);
  // A close for another id must not take the live question away.
  r.bridge.on_link_text(R"({"type":"prompt.close","id":"other"})");
  CHECK(r.app->screen() == hg::Screen::Prompt);
  r.bridge.on_link_text(R"({"type":"prompt.close","id":"c3"})");
  CHECK(r.app->screen() != hg::Screen::Prompt);

  r.bridge.on_link_text(R"({"type":"prompt","id":"c4","title":"MCP-сервер","text":"Включить «notes»?","ttl_s":5})");
  CHECK(r.app->screen() == hg::Screen::Prompt);
  r.advance(5100);
  CHECK(r.app->screen() != hg::Screen::Prompt);
  // Expiry is silent on purpose: the phone's gate times out on its own.
  const auto after = last_text_value(r.link);
  CHECK(!after.has_value() || (*after)["type"].as_string() != "prompt.reply");
}

TEST("copots: an insecure link never shows a confirmation") {
  Rig r;
  r.link_up();  // no gate: not bonded/authed
  r.bridge.on_link_text(R"({"type":"prompt","id":"c5","title":"Добавить сервер","text":"MCP-сервер «notes»"})");
  CHECK(r.app->screen() != hg::Screen::Prompt);
}

TEST("copots: a dropped link takes the confirmation down with it") {
  Rig r;
  r.secure();
  r.link_up();
  r.bridge.on_link_text(R"({"type":"prompt","id":"c6","title":"Добавить сервер","text":"MCP-сервер «notes»"})");
  CHECK(r.app->screen() == hg::Screen::Prompt);
  r.bridge.on_link_closed();
  CHECK(r.app->screen() != hg::Screen::Prompt);
  // Pressing the button of a question that is gone sends nothing.
  r.advance(700);
  r.press(true);
  CHECK(!last_text_value(r.link).has_value());
  r.press(false);
}

// --- A1: ambient capture on the cube -------------------------------------------
//
// The owner turns the session on from Pots; the cube records with the same codec
// input PTT uses, keeps segments in a bounded RAM ring and shows a dot in the
// header while it listens. Off at every boot, and a dialog always wins the
// microphone: not one background frame is kept while PTT or the reply runs.

TEST("ambient: cold boot is off, and the owner's frame opens the session") {
  Rig r;
  r.secure();
  r.link_up();
  r.advance(200);
  CHECK_EQ(static_cast<int>(r.app->model().ambient), 0);
  CHECK(!r.hal.mic_on);  // nothing records before the owner says so
  r.bridge.on_link_text(R"({"type":"ambient","on":true})");
  CHECK_EQ(static_cast<int>(r.app->model().ambient), 1);
  CHECK(r.hal.mic_on);  // the session opened the microphone itself
}

TEST("ambient: a quiet room records nothing, one phrase becomes one segment") {
  Rig r;
  r.secure();
  r.link_up();
  r.bridge.on_link_text(R"({"type":"ambient","on":true})");
  r.advance(200);
  for (int i = 0; i < 40; ++i) r.mic(0);  // silence: no segment, no id spent
  CHECK_EQ(r.app->ambient_pending(), static_cast<size_t>(0));
  for (int i = 0; i < 10; ++i) r.mic(3000);  // 400 ms of speech
  for (int i = 0; i < 25; ++i) r.mic(0);     // 1 s of silence closes it
  CHECK_EQ(r.app->ambient_pending(), static_cast<size_t>(1));
}

TEST("ambient: PTT pauses the recorder and keeps no background frame") {
  Rig r;
  r.secure();
  r.link_up();
  r.bridge.on_link_text(R"({"type":"ambient","on":true})");
  r.advance(200);
  r.press(true);
  r.advance(20);                                          // the next tick pauses the recorder
  CHECK_EQ(static_cast<int>(r.app->model().ambient), 2);  // paused: the dialog owns the mic
  for (int i = 0; i < 20; ++i) r.mic(3000);               // the utterance, not an ambient segment
  r.press(false);
  r.advance(300);
  CHECK_EQ(r.app->ambient_pending(), static_cast<size_t>(0));
}

TEST("ambient: turning it off drops the ring and closes the microphone") {
  Rig r;
  r.secure();
  r.link_up();
  r.bridge.on_link_text(R"({"type":"ambient","on":true})");
  r.advance(200);
  for (int i = 0; i < 10; ++i) r.mic(3000);
  for (int i = 0; i < 25; ++i) r.mic(0);
  CHECK_EQ(r.app->ambient_pending(), static_cast<size_t>(1));
  r.bridge.on_link_text(R"({"type":"ambient","on":false})");
  CHECK_EQ(r.app->ambient_pending(), static_cast<size_t>(0));  // no hidden archive
  CHECK(!r.hal.mic_on);
  CHECK_EQ(static_cast<int>(r.app->model().ambient), 0);
}

TEST("ambient: an insecure link cannot turn the session on") {
  Rig r;
  r.link_up(false);  // not bonded/authed: the gate holds inbound TEXT too
  r.bridge.on_link_text(R"({"type":"ambient","on":true})");
  CHECK_EQ(static_cast<int>(r.app->model().ambient), 0);
  CHECK(!r.hal.mic_on);
}

// --- the cube's session controls (docs/copots/dialog-controls.md) -------------
//
// The wire facts the tests rely on (CoPhoneDialog.kt onTextUp/sendSessions/
// switchSession/sendHistory, verified at apps/pots HEAD): the ids of a sessions
// reply are short indices of THAT snapshot; a "session" pick answers with a
// "history" TEXT or nothing at all; "session_new" sends no reply of its own.

TEST("copots: a short CANCEL on Ready asks Pots for the sessions list") {
  Rig r(false, true);
  r.secure();
  r.link_up();
  CHECK(r.app->screen() == hg::Screen::Ready);
  r.app->on_button(hg::Button::Cancel, true);
  r.app->on_button(hg::Button::Cancel, false);
  const std::vector<std::string> t = r.texts();
  CHECK_EQ(t.size(), size_t(1));
  if (t.size() == 1) CHECK(t[0].find(R"("type":"sessions")") != std::string::npos);
  CHECK(r.app->screen() == hg::Screen::Dashboard);
}

TEST("copots: the sessions reply fills the list; the cursor sends the snapshot's token") {
  Rig r(false, true);
  r.secure();
  r.link_up();
  r.app->on_button(hg::Button::Cancel, true);
  r.app->on_button(hg::Button::Cancel, false);
  // Exactly what CoPhoneDialog.kt sendSessions builds: ids are the short
  // indices of this snapshot, active marks the current chat among them.
  r.bridge.on_link_text(
      R"({"type":"sessions","active":"1","items":[{"id":"0","title":"Первый","n":3},{"id":"1","title":"Второй","n":5}]})");
  CHECK(r.app->screen() == hg::Screen::Dashboard);
  CHECK_EQ(r.app->model().dash.size(), size_t(2));
  CHECK(r.app->model().dash[1].tone == hg::DashRow::Tone::Good);  // the active chat is marked
  CHECK(r.app->model().dash[0].tone != hg::DashRow::Tone::Good);
  // Walk the cursor (the first step enters at a row) and pick by TALK.
  r.link.clear();
  r.app->on_button(hg::Button::Cancel, true);
  r.app->on_button(hg::Button::Cancel, false);
  r.app->on_button(hg::Button::Talk, true);
  r.app->on_button(hg::Button::Talk, false);
  const std::vector<std::string> t = r.texts();
  CHECK_EQ(t.size(), size_t(1));
  if (t.size() == 1) {
    CHECK(t[0].find(R"("type":"session")") != std::string::npos);
    CHECK(t[0].find(R"("id":"0")") != std::string::npos);  // the token of THIS snapshot
  }
  // Not confirmed yet: PTT stays down, no half-switched turn can start.
  r.press(true);
  CHECK(!r.hal.mic_on);
  r.press(false);
}

TEST("copots: the history reply confirms the pick; PTT resumes and active refreshes") {
  Rig r(false, true);
  r.secure();
  r.link_up();
  r.app->on_button(hg::Button::Cancel, true);
  r.app->on_button(hg::Button::Cancel, false);
  // An empty active: the current chat is not among the saved ones.
  r.bridge.on_link_text(
      R"({"type":"sessions","active":"","items":[{"id":"0","title":"Первый","n":3},{"id":"1","title":"Второй","n":5}]})");
  r.app->on_button(hg::Button::Cancel, true);
  r.app->on_button(hg::Button::Cancel, false);
  r.app->on_button(hg::Button::Talk, true);
  r.app->on_button(hg::Button::Talk, false);
  r.advance(600);  // clear the double-press arming before the next TALK press
  r.link.clear();
  // The phone's answer is a history TEXT (CoPhoneDialog.kt switchSession ->
  // loadConversation -> sendHistory): that is the confirmation, nothing else.
  r.bridge.on_link_text(R"({"type":"history","items":[{"r":0,"t":"вопрос"},{"r":1,"t":"ответ"}]})");
  // Confirmed: a whole PTT utterance goes out, and the list refreshes its
  // active marking from Pots (never from the cube's own assumption).
  r.press(true);
  CHECK(r.hal.mic_on);
  for (int i = 0; i < 9; ++i) r.mic(1000);
  r.press(false);
  r.advance(300);
  bool refreshed = false;
  for (const std::string& s : r.texts())
    if (s.find(R"("type":"sessions")") != std::string::npos) refreshed = true;
  CHECK(refreshed);
  for (const std::string& s : r.texts())
    CHECK(s.find(R"("session",)") == std::string::npos && s.find(R"("session"}")") == std::string::npos);
}

TEST("copots: a long VOL+ from Ready sends one session_new and records nothing") {
  Rig r(false, true);
  r.secure();
  r.link_up();
  CHECK(r.app->screen() == hg::Screen::Ready);
  r.app->on_button(hg::Button::Cancel, true);
  r.advance(2000);  // kNewSessionHoldMs
  r.app->on_button(hg::Button::Cancel, false);
  const std::vector<std::string> t = r.texts();
  CHECK_EQ(t.size(), size_t(1));
  if (t.size() == 1) CHECK(t[0].find(R"("type":"session_new")") != std::string::npos);
  // A reset is not a turn: the phone opens its capture window, the cube does
  // not record and does not address the agent (dialog-controls.md).
  CHECK(r.app->screen() == hg::Screen::Ready);
  CHECK(!r.hal.mic_on);
  CHECK_EQ(r.link.audio_count(), size_t(0));
  // The short press kept its stock behaviour: the list, not a reset.
  r.link.clear();
  r.app->on_button(hg::Button::Cancel, true);
  r.app->on_button(hg::Button::Cancel, false);
  const std::vector<std::string> t2 = r.texts();
  CHECK_EQ(t2.size(), size_t(1));
  if (t2.size() == 1) CHECK(t2[0].find(R"("type":"sessions")") != std::string::npos);
}

TEST("copots: two PTT turns and a reconnect never send session_new") {
  Rig r(false, true);
  r.secure();
  r.link_up();
  for (int turn = 0; turn < 2; ++turn) {
    r.press(true);
    for (int i = 0; i < 9; ++i) r.mic(1000);
    r.press(false);
    r.advance(300);
  }
  r.bridge.on_link_closed();  // a boot-like fresh leg afterwards
  r.secure();
  r.link_up();
  for (const std::string& s : r.texts()) CHECK(s.find(R"("session_new")") == std::string::npos);
}

TEST("copots: a running turn is not interrupted by the list or a pick") {
  Rig r(false, true);
  r.secure();
  r.link_up();
  r.press(true);
  for (int i = 0; i < 9; ++i) r.mic(1000);
  r.press(false);
  r.advance(300);  // the utterance is out; the phone is answering
  CHECK(r.app->screen() == hg::Screen::Thinking);
  r.link.clear();
  r.app->on_button(hg::Button::Cancel, true);
  r.app->on_button(hg::Button::Cancel, false);
  CHECK(r.texts().empty());  // no sessions request mid-turn, the screen keeps the turn
  CHECK(r.app->screen() == hg::Screen::Thinking);
}

TEST("copots: a disconnect drops the snapshot; nothing selects from a stale list") {
  Rig r(false, true);
  r.secure();
  r.link_up();
  r.app->on_button(hg::Button::Cancel, true);
  r.app->on_button(hg::Button::Cancel, false);
  r.bridge.on_link_text(
      R"({"type":"sessions","active":"0","items":[{"id":"0","title":"Первый","n":3},{"id":"1","title":"Второй","n":5}]})");
  r.bridge.on_link_closed();
  r.secure();
  r.link_up();  // the cube is back; the phone's list is not
  r.link.clear();  // the pre-loss traffic is off the record
  r.app->on_button(hg::Button::Cancel, true);
  r.app->on_button(hg::Button::Cancel, false);
  CHECK(r.app->model().dash.empty());  // the stale snapshot died with the link
  r.app->on_button(hg::Button::Talk, true);
  r.app->on_button(hg::Button::Talk, false);  // no rows: a plain PTT, never a stale pick
  CHECK(!r.hal.mic_on);
  for (const std::string& s : r.texts())
    CHECK(s.find(R"("session")") == std::string::npos);
  // A fresh snapshot answers the reopen's request; picking waits for exactly
  // that: until it arrives the old rows are for viewing only.
  r.advance(600);  // clear the double-press arming
  r.app->on_button(hg::Button::Cancel, true);
  r.app->on_button(hg::Button::Cancel, false);  // reopen: the request goes out again
  r.bridge.on_link_text(
      R"({"type":"sessions","active":"","items":[{"id":"0","title":"Один","n":1},{"id":"1","title":"Два","n":2},{"id":"2","title":"Три","n":3}]})");
  CHECK_EQ(r.app->model().dash.size(), size_t(3));
  r.link.clear();  // the reopen's own request is not part of the pick story
  r.app->on_button(hg::Button::Cancel, true);
  r.app->on_button(hg::Button::Cancel, false);
  r.app->on_button(hg::Button::Talk, true);
  r.app->on_button(hg::Button::Talk, false);
  const std::vector<std::string> t = r.texts();
  CHECK_EQ(t.size(), size_t(1));
  if (t.size() == 1) CHECK(t[0].find(R"("id":"0")") != std::string::npos);
}

TEST("copots: while a pick is pending a new sessions reply does not reshuffle the list") {
  Rig r(false, true);
  r.secure();
  r.link_up();
  r.app->on_button(hg::Button::Cancel, true);
  r.app->on_button(hg::Button::Cancel, false);
  r.bridge.on_link_text(
      R"({"type":"sessions","active":"","items":[{"id":"0","title":"Первый","n":3},{"id":"1","title":"Второй","n":5}]})");
  r.app->on_button(hg::Button::Cancel, true);
  r.app->on_button(hg::Button::Cancel, false);
  r.app->on_button(hg::Button::Talk, true);
  r.app->on_button(hg::Button::Talk, false);  // pending now
  r.link.clear();  // the pick is on record; what matters is what follows
  // An unsolicited-looking reply would renumber the snapshot under the pick.
  r.bridge.on_link_text(R"({"type":"sessions","active":"0","items":[{"id":"0","title":"Другой","n":9}]})");
  CHECK_EQ(r.app->model().dash.size(), size_t(2));  // untouched until the history answers
  // And the pick is never repeated automatically: past the confirmation
  // deadline the screen says so, and nothing rides the wire again.
  r.advance(11000);
  CHECK(r.texts().empty());
}

TEST("copots: a reopened list shows the old rows for viewing only until the fresh snapshot") {
  Rig r(false, true);
  r.secure();
  r.link_up();
  r.app->on_button(hg::Button::Cancel, true);
  r.app->on_button(hg::Button::Cancel, false);
  r.bridge.on_link_text(
      R"({"type":"sessions","active":"0","items":[{"id":"0","title":"Первый","n":3},{"id":"1","title":"Второй","n":5}]})");
  CHECK_EQ(r.app->model().dash.size(), size_t(2));
  // Close the list (the hold closes it) and open it again at once: the old rows
  // stay on the screen, but the phone may have renumbered its tokens while the
  // new request flies — nothing may be picked from them.
  r.app->on_button(hg::Button::Cancel, true);
  r.advance(800);  // past kDashboardCloseHoldMs: the hold closes the list
  r.app->on_button(hg::Button::Cancel, false);
  CHECK(r.app->screen() == hg::Screen::Ready);
  r.app->on_button(hg::Button::Cancel, true);
  r.app->on_button(hg::Button::Cancel, false);  // reopen: the request goes out again
  CHECK(r.app->screen() == hg::Screen::Dashboard);
  CHECK_EQ(r.app->model().dash.size(), size_t(2));  // the old rows, for viewing only
  r.link.clear();
  r.app->on_button(hg::Button::Cancel, true);
  r.app->on_button(hg::Button::Cancel, false);  // walk the cursor
  r.app->on_button(hg::Button::Talk, true);
  r.app->on_button(hg::Button::Talk, false);  // a pick from the stale snapshot: refused
  CHECK(r.texts().empty());
  r.advance(600);  // the refused press does not arm a double press
  // The fresh answer makes the rows pickable again, with the fresh tokens.
  r.bridge.on_link_text(
      R"({"type":"sessions","active":"","items":[{"id":"4","title":"Новый","n":7},{"id":"2","title":"Старый","n":5}]})");
  CHECK_EQ(r.app->model().dash.size(), size_t(2));
  r.app->on_button(hg::Button::Cancel, true);
  r.app->on_button(hg::Button::Cancel, false);
  r.app->on_button(hg::Button::Talk, true);
  r.app->on_button(hg::Button::Talk, false);
  const std::vector<std::string> t = r.texts();
  CHECK_EQ(t.size(), size_t(1));
  // The cursor stayed on the second row: the pick carries the FRESH snapshot's
  // token for it — any of the old tokens ("0"/"1") would be a stale pick.
  if (t.size() == 1) CHECK(t[0].find(R"("id":"2")") != std::string::npos);
}

TEST("copots: a long VOL+ while a pick is pending ends the wait; PTT works without history") {
  Rig r(false, true);
  r.secure();
  r.link_up();
  r.app->on_button(hg::Button::Cancel, true);
  r.app->on_button(hg::Button::Cancel, false);
  r.bridge.on_link_text(
      R"({"type":"sessions","active":"","items":[{"id":"0","title":"Первый","n":3},{"id":"1","title":"Второй","n":5}]})");
  r.app->on_button(hg::Button::Cancel, true);
  r.app->on_button(hg::Button::Cancel, false);
  r.app->on_button(hg::Button::Talk, true);
  r.app->on_button(hg::Button::Talk, false);  // pending now; PTT would be blocked
  r.advance(600);
  r.link.clear();  // the pick is on record; what matters is what follows
  r.press(true);
  CHECK(!r.hal.mic_on);  // still blocked: the pick is not confirmed
  r.press(false);
  r.advance(600);  // the blocked press does not arm a double press
  // The hold asks for a new chat: the pending switch stops mattering, and the
  // blocked turn ends without any history reply.
  r.app->on_button(hg::Button::Cancel, true);
  r.advance(2000);
  r.app->on_button(hg::Button::Cancel, false);
  const std::vector<std::string> t = r.texts();
  CHECK_EQ(t.size(), size_t(1));
  if (t.size() == 1) CHECK(t[0].find(R"("type":"session_new")") != std::string::npos);
  r.advance(600);
  r.press(true);
  CHECK(r.hal.mic_on);  // the wait is over: a whole utterance goes to the fresh chat
  for (int i = 0; i < 9; ++i) r.mic(1000);
  r.press(false);
  r.advance(300);
  bool switched = false;
  for (const std::string& s : r.texts())
    if (s.find(R"("type":"session")") == 0) switched = true;
  CHECK(!switched);  // no pick of our own rode again
}

TEST("copots: a hold that stops a turn never starts a new chat on the same hold") {
  Rig r(false, true);
  r.secure();
  r.link_up();
  r.press(true);
  for (int i = 0; i < 9; ++i) r.mic(1000);
  r.press(false);
  r.advance(300);  // the utterance is out; the phone is answering
  CHECK(r.app->screen() == hg::Screen::Thinking);
  r.link.clear();
  // One gesture, press to release: the hold stops the turn ({"type":"cancel"}
  // rides TEXT; the stock phone ignores it) and nothing else may follow while
  // the button stays down past the new-chat threshold.
  r.app->on_button(hg::Button::Cancel, true);
  r.advance(2500);  // kStopTurnHoldMs fires mid-hold; holding past kNewSessionHoldMs
  CHECK(r.app->model().hint.find("New session in") == std::string::npos);  // no slide: no countdown, no chat
  r.app->on_button(hg::Button::Cancel, false);
  const std::vector<std::string> t = r.texts();
  CHECK_EQ(t.size(), size_t(1));
  if (t.size() == 1) {
    CHECK(t[0].find(R"("type":"cancel")") != std::string::npos);
    CHECK(t[0].find(R"("session_new")") == std::string::npos);
  }
  CHECK(!r.hal.mic_on);
  // A separate hold from the home screen still creates exactly one chat.
  r.advance(600);
  r.link.clear();
  r.app->on_button(hg::Button::Cancel, true);
  r.advance(2000);
  r.app->on_button(hg::Button::Cancel, false);
  const std::vector<std::string> t2 = r.texts();
  CHECK_EQ(t2.size(), size_t(1));
  if (t2.size() == 1) CHECK(t2[0].find(R"("type":"session_new")") != std::string::npos);
}

TEST("copots: a history reply after the list was closed still confirms the pick") {
  Rig r(false, true);
  r.secure();
  r.link_up();
  r.app->on_button(hg::Button::Cancel, true);
  r.app->on_button(hg::Button::Cancel, false);
  r.bridge.on_link_text(
      R"({"type":"sessions","active":"","items":[{"id":"0","title":"Первый","n":3},{"id":"1","title":"Второй","n":5}]})");
  r.app->on_button(hg::Button::Cancel, true);
  r.app->on_button(hg::Button::Cancel, false);
  r.app->on_button(hg::Button::Talk, true);
  r.app->on_button(hg::Button::Talk, false);  // pending now
  r.advance(600);
  // The user closes the list before the phone answers; the pick stays pending.
  r.app->on_button(hg::Button::Cancel, true);
  r.advance(800);
  r.app->on_button(hg::Button::Cancel, false);
  CHECK(r.app->screen() == hg::Screen::Ready);
  r.press(true);
  CHECK(!r.hal.mic_on);  // still waiting for the phone
  r.press(false);
  r.advance(600);  // the blocked press does not arm a double press
  r.bridge.on_link_text(R"({"type":"history","items":[{"r":0,"t":"вопрос"}]})");  // it answers
  r.press(true);
  CHECK(r.hal.mic_on);  // confirmed: the history is the switch's proof
  for (int i = 0; i < 9; ++i) r.mic(1000);
  r.press(false);
}

}  // namespace

TEST("copots touch: caps advertises chat_v2") {
  Rig r(false, true, true);
  r.secure();
  r.link_up();
  bool caps = false;
  for (const std::string& s : r.texts_all())
    if (s.find(R"("type":"caps")") != std::string::npos && s.find(R"("chat_v2":1)") != std::string::npos) caps = true;
  CHECK(caps);
  const size_t before = r.texts_all().size();
  r.app->on_transport_text(R"({"type":"caps"})");
  CHECK_EQ(r.texts_all().size(), before + 1);
}

TEST("copots touch: chat_v2 snapshot builds bubbles, tools, table and chart") {
  Rig r(false, true, true);
  r.secure();
  r.link_up();
  auto feed = [&](const char* s) { r.app->on_transport_text(s); };
  feed(R"({"type":"chat.begin","v":2})");
  feed(R"({"type":"chat.msg","id":"m1","role":"user","text":"Hi "})");
  feed(R"({"type":"chat.msg","id":"m1","role":"user","text":"there"})");
  feed(R"({"type":"chat.tools","tools":["web_search","get_local_time"]})");
  feed(R"({"type":"chat.msg","id":"m2","role":"assistant","text":"# Table\n| A | B |\n| --- | --- |\n| 1 | 2 |\n"})");
  feed(R"({"type":"chat.rich","msg":"m2","kind":"chart","chart":"bar","title":"V","labels":["a","b"],"values":[1,2]})");
  feed(R"({"type":"chat.end","v":2,"complete":true})");
  r.advance(50);
  const hg::UiModel& m = r.app->model();
  CHECK(m.conversation);
  CHECK(m.screen == hg::Screen::Ready);
  CHECK_EQ(m.chat.size(), size_t(3));
  if (m.chat.size() == 3) {
    CHECK(m.chat[0].role == hg::ChatRole::User);
    CHECK_EQ(m.chat[0].text, std::string("Hi there"));
    CHECK(m.chat[1].role == hg::ChatRole::Tools);
    CHECK_EQ(m.chat[1].tools.size(), size_t(2));
    CHECK_EQ(m.chat[1].tools[0], uint8_t(2));
    CHECK(m.chat[2].role == hg::ChatRole::Assistant);
    CHECK_EQ(m.chat[2].rich.size(), size_t(1));
    CHECK(m.chat[2].rich[0].kind == hg::rich::Block::Kind::Chart);
  }
}

TEST("copots touch: legacy history fills the transcript instead of a card") {
  Rig r(false, true, true);
  r.secure();
  r.link_up();
  r.app->on_transport_text(
      R"({"type":"history","items":[{"r":0,"t":"hello"},{"r":1,"t":"**hi** there"}]})");
  r.advance(50);
  const hg::UiModel& m = r.app->model();
  CHECK(m.screen == hg::Screen::Ready);
  CHECK_EQ(m.chat.size(), size_t(2));
  if (m.chat.size() == 2) {
    CHECK(m.chat[0].role == hg::ChatRole::User);
    CHECK_EQ(m.chat[0].text, std::string("hello"));
    CHECK(m.chat[1].role == hg::ChatRole::Assistant);
  }
}

TEST("copots touch: live stt, tools, reply and timer feed the transcript") {
  Rig r(false, true, true);
  r.secure();
  r.link_up();
  auto feed = [&](const char* s) { r.app->on_transport_text(s); };
  feed(R"({"type":"transcript","text":"hello"})");
  feed(R"({"type":"turn.start","turn":"t1"})");
  feed(R"({"type":"tool","name":"web_search"})");
  r.advance(50);
  const hg::UiModel& m = r.app->model();
  CHECK_EQ(m.chat.size(), size_t(2));
  if (m.chat.size() == 2) {
    CHECK(m.chat[0].role == hg::ChatRole::User);
    CHECK_EQ(m.chat[0].text, std::string("hello"));
    CHECK(m.chat[1].role == hg::ChatRole::Tools);
  }
  CHECK(m.turn_active);
  feed(R"({"type":"reply.delta","text":"Working"})");
  feed(R"({"type":"reply","text":"Working **now**"})");
  r.advance(50);
  const hg::UiModel& m2 = r.app->model();
  CHECK(!m2.turn_active);
  CHECK_EQ(m2.chat.size(), size_t(3));
  if (m2.chat.size() == 3) {
    CHECK(m2.chat[2].role == hg::ChatRole::Assistant);
    CHECK_EQ(m2.chat[2].text, std::string("Working **now**"));
  }
}
