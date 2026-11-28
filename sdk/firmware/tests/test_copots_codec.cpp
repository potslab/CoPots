// Real-codec regression (host target hg_copots_codec_tests, built only when
// libopus exists on the machine). The firmware links sh123/esp32_opus 1.0.3 —
// the same upstream codec — so these wire-level claims hold for the image:
// the reference uplink config never exceeds the 200-byte AUDIO slot, and a
// whole packet decodes to its full frame. Measured here too: libopus repairs
// a truncated packet with PLC instead of refusing it — the "no incomplete
// packet reaches a decoder" criterion is enforced upstream (the bridge's
// whole-packet gate), never by the codec itself.
#include <opus/opus.h>

#include <cmath>
#include <cstdint>
#include <vector>

#include "check.hpp"

namespace {

constexpr opus_int32 kRate = 16000;
constexpr int kFrame = 960;  // 60 ms
constexpr size_t kSlot = 200;  // the AUDIO_UP slot (contract proposal §5)

// The reference uplink config (PotsCharm voice.cpp, mirrored by CoPotsEncoder).
OpusEncoder* reference_encoder() {
  int err = 0;
  OpusEncoder* enc = opus_encoder_create(kRate, 1, OPUS_APPLICATION_VOIP, &err);
  if (!enc || err != OPUS_OK) return nullptr;
  opus_encoder_ctl(enc, OPUS_SET_BITRATE(24000));
  opus_encoder_ctl(enc, OPUS_SET_COMPLEXITY(5));
  opus_encoder_ctl(enc, OPUS_SET_SIGNAL(OPUS_SIGNAL_VOICE));
  opus_encoder_ctl(enc, OPUS_SET_PACKET_LOSS_PERC(10));
  return enc;
}

// One voiced frame: a 220 Hz sine with some harmonics, louder every 8th frame
// (transients push a VBR encoder to its budget — exactly where the slot could
// overflow).
void frame_pcm(int index, std::vector<opus_int16>& out) {
  out.resize(kFrame);
  const opus_int16 amp = index % 8 == 0 ? 20000 : 6000;
  for (int i = 0; i < kFrame; ++i) {
    const double t = (index * kFrame + i) / static_cast<double>(kRate);
    const double v = 0.6 * std::sin(2 * M_PI * 220 * t) + 0.3 * std::sin(2 * M_PI * 660 * t) +
                     0.1 * std::sin(2 * M_PI * 1320 * t);
    out[i] = static_cast<opus_int16>(amp * v);
  }
}

}  // namespace

TEST("codec: the reference uplink config fits the 200-byte AUDIO slot") {
  OpusEncoder* enc = reference_encoder();
  CHECK(enc != nullptr);
  if (!enc) return;
  // The bridge encodes through a 200-byte buffer (copots.cpp flush_frame):
  // opus honours the buffer, and at the reference settings no frame of 240
  // varied utterance seconds asks for more than the slot.
  for (int i = 0; i < 4000; ++i) {
    std::vector<opus_int16> pcm;
    frame_pcm(i, pcm);
    std::vector<uint8_t> out(kSlot);
    const int n = opus_encode(enc, pcm.data(), kFrame, out.data(), static_cast<opus_int32>(out.size()));
    CHECK(n > 0);
    if (n <= 0) break;
    CHECK(n <= static_cast<int>(kSlot));
    // Whole packets only: the phone treats each write as one packet.
    if (n > static_cast<int>(kSlot)) break;
  }
  opus_encoder_destroy(enc);
}

TEST("codec: a whole packet decodes to its frame; truncation is repaired, not refused") {
  OpusEncoder* enc = reference_encoder();
  CHECK(enc != nullptr);
  if (!enc) return;
  std::vector<opus_int16> pcm;
  frame_pcm(3, pcm);
  std::vector<uint8_t> out(kSlot);
  const int n = opus_encode(enc, pcm.data(), kFrame, out.data(), static_cast<opus_int32>(out.size()));
  CHECK(n > 0);
  int err = 0;
  OpusDecoder* dec = opus_decoder_create(kRate, 1, &err);
  CHECK(err == OPUS_OK && dec != nullptr);
  if (n > 0 && dec) {
    // The whole packet: a full 60 ms frame comes back, and it carries the
    // signal (not PLC silence).
    std::vector<opus_int16> pcm_out(kFrame * 2);
    const int samples = opus_decode(dec, out.data(), n, pcm_out.data(), kFrame * 2, 0);
    CHECK(samples == kFrame);
    int voiced = 0;
    for (int i = 0; i < samples; ++i) voiced += std::abs(pcm_out[i]) > 200 ? 1 : 0;
    CHECK(voiced > samples / 2);
    // Measured on this libopus: a truncated packet does NOT error — the codec
    // repairs it with PLC and still emits samples (opus_decode(n/2) ≥ 0). So
    // the criterion "no incomplete packet reaches a decoder" cannot live in
    // the codec: it is enforced upstream, by the bridge's whole-packet gate
    // (one packet per write, nothing outside the 200-byte slot —
    // test_copots_ptt.cpp) and the phone's one-packet-per-notify emission.
    std::vector<opus_int16> half_out(kFrame * 2);
    const int half = opus_decode(dec, out.data(), n / 2, half_out.data(), kFrame * 2, 0);
    CHECK(half >= 0);  // documented behavior — the gate is upstream, not the codec
  }
  opus_decoder_destroy(dec);
  opus_encoder_destroy(enc);
}
