// The CoPots bridge implementation (hg/copots.hpp).
#include "hg/copots.hpp"

#include <cstring>

#include "hg/json.hpp"
#include "hg/protocol.hpp"
#include "hg/x25519.hpp"

namespace hg::copots {

namespace {
// The keepalive period: a third of the App's default 20 s heartbeat — the
// session stays clear of the 3×-heartbeat drop between the phone's bursts.
constexpr uint32_t kKeepaliveMs = 10000;
// The appended-chunks cap for the phone's live transcript: the stock Pots
// caps each chunk at 60 UTF-8 bytes (the App's JSON reader budget), and a
// spoken utterance stays far below this.
constexpr size_t kSttCap = 1024;
}  // namespace

// ---------------------------------------------------------------------------
// Wire primitives

void frame_text(std::vector<uint8_t>& out, std::string_view payload) {
  out.clear();
  const uint16_t len = static_cast<uint16_t>(payload.size());
  out.push_back(static_cast<uint8_t>(len & 0xff));
  out.push_back(static_cast<uint8_t>(len >> 8));
  out.insert(out.end(), payload.begin(), payload.end());
}

void frame_ctrl(std::vector<uint8_t>& out, uint8_t opcode) {
  out.clear();
  out.push_back(1);
  out.push_back(0);
  out.push_back(opcode);
}

// RFC 5869 HKDF-SHA256, extract-then-expand, over the core's HMAC-SHA256.
void hkdf_sha256(const uint8_t* ikm, size_t ikm_len, const uint8_t* salt, size_t salt_len,
                 const uint8_t* info, size_t info_len, uint8_t* out, size_t out_len) {
  // Extract. RFC 5869 §2.2: a missing salt is a hash-length run of zeros.
  uint8_t zeros[32] = {0};
  const bool have_salt = salt != nullptr && salt_len != 0;
  const crypto::Digest prk = crypto::hmac_sha256(have_salt ? salt : zeros, have_salt ? salt_len : sizeof(zeros),
                                                 ikm, ikm_len);
  // Expand: T(1) = HMAC(prk, info || 0x01), T(n) = HMAC(prk, T(n-1) || info || n).
  uint8_t t[32];
  size_t t_len = 0, done = 0;
  for (uint8_t counter = 1; done < out_len; ++counter) {
    std::vector<uint8_t> msg;
    msg.reserve(t_len + info_len + 1);
    msg.insert(msg.end(), t, t + t_len);
    msg.insert(msg.end(), info, info + info_len);
    msg.push_back(counter);
    const crypto::Digest d = crypto::hmac_sha256(prk.data(), prk.size(), msg.data(), msg.size());
    std::memcpy(t, d.data(), sizeof(t));
    t_len = sizeof(t);
    const size_t take = out_len - done < t_len ? out_len - done : t_len;
    std::memcpy(out + done, t, take);
    done += take;
  }
}

// ---------------------------------------------------------------------------
// Session auth and pairing v2: the deterministic byte work of
// CoPhoneCrypto.kt (wire-contract §5–§6), built on hkdf_sha256 and the core HMAC.

namespace {

// HKDF with no salt, small outputs, as the phone calls it (strlen is part of
// the wire: "cophone-sas" is 11 bytes, not 12).
void hkdf_pair(const uint8_t ikm[32], const char* info, uint8_t* out, size_t out_len) {
  hkdf_sha256(ikm, 32, nullptr, 0, reinterpret_cast<const uint8_t*>(info), std::strlen(info), out,
              out_len);
}

}  // namespace

void auth_keys(const uint8_t pair_key[32], AuthKeys& keys) {
  hkdf_pair(pair_key, "cophone-resp", keys.resp, sizeof(keys.resp));
  hkdf_pair(pair_key, "cophone-ok", keys.ok, sizeof(keys.ok));
}

bool auth_check_resp(const AuthKeys& keys, const uint8_t chal[16], const uint8_t resp[32]) {
  // RESP = HMAC(respKey, chal16 || phoneNonce16)[:16].
  uint8_t msg[32];
  std::memcpy(msg, chal, 16);
  std::memcpy(msg + 16, resp + 16, 16);
  const crypto::Digest full = crypto::hmac_sha256(keys.resp, sizeof(keys.resp), msg, sizeof(msg));
  return std::memcmp(full.data(), resp, 16) == 0;
}

void auth_ok_code(const AuthKeys& keys, const uint8_t phone_nonce[16], const uint8_t phone_id[6],
                  uint8_t out[16]) {
  // OK = HMAC(okKey, phoneNonce16 || phoneId6)[:16].
  uint8_t msg[22];
  std::memcpy(msg, phone_nonce, 16);
  std::memcpy(msg + 16, phone_id, 6);
  const crypto::Digest full = crypto::hmac_sha256(keys.ok, sizeof(keys.ok), msg, sizeof(msg));
  std::memcpy(out, full.data(), 16);
}

void pair_key_from_shared(const uint8_t shared[32], const uint8_t node[8], const uint8_t phone_id[6],
                          uint8_t pair_key_out[32]) {
  // Salt = nodeId8 || phoneId6: both stable, no BLE address anywhere.
  uint8_t salt[14];
  std::memcpy(salt, node, 8);
  std::memcpy(salt + 8, phone_id, 6);
  hkdf_sha256(shared, 32, salt, sizeof(salt), reinterpret_cast<const uint8_t*>("bromesh-cophone-v2"),
              18, pair_key_out, 32);
}

bool pair_derive(const uint8_t eph_priv[32], const uint8_t phone_eph_pub[32], const uint8_t node[8],
                 const uint8_t phone_id[6], uint8_t pair_key_out[32]) {
  uint8_t shared[32];
  if (!X25519::sharedKey(shared, eph_priv, phone_eph_pub)) return false;
  pair_key_from_shared(shared, node, phone_id, pair_key_out);
  return true;
}

uint32_t pair_sas(const uint8_t pair_key[32]) {
  uint8_t h[4];
  hkdf_pair(pair_key, "cophone-sas", h, sizeof(h));
  const uint32_t v = (uint32_t(h[0]) << 24) | (uint32_t(h[1]) << 16) | (uint32_t(h[2]) << 8) | h[3];
  return v % 1000000u;
}

bool pair_check_accept(const uint8_t pair_key[32], const uint8_t node[8], const uint8_t phone_id[6],
                       const uint8_t accept[16]) {
  // accept = phoneId6 || code6 (ASCII digits) || hmac4.
  if (std::memcmp(accept, phone_id, 6) != 0) return false;  // another phone's bind
  for (int i = 0; i < 6; ++i) {
    if (accept[6 + i] < '0' || accept[6 + i] > '9') return false;
  }
  const char* conf = "cophone-confirm";
  uint8_t msg[15 + 8 + 6 + 6];
  size_t n = 0;
  std::memcpy(msg + n, conf, 15);
  n += 15;
  std::memcpy(msg + n, node, 8);
  n += 8;
  std::memcpy(msg + n, phone_id, 6);
  n += 6;
  std::memcpy(msg + n, accept + 6, 6);
  n += 6;
  const crypto::Digest full = crypto::hmac_sha256(pair_key, 32, msg, n);
  return std::memcmp(full.data(), accept + 12, 4) == 0;
}

// ---------------------------------------------------------------------------
// Framer: [len LE16][payload] sliced by MTU-3 and reassembled in order
// (wire-contract §3; the reference chunking is cophone_ble.cpp framedWrite).

Framer::Framer(size_t cap) : cap_(cap) {}

bool Framer::send_chunks(const uint8_t* payload, size_t len, size_t mtu,
                         const std::function<bool(const uint8_t*, size_t)>& write) {
  // The header travels with the first chunk; chunks cap at MTU-3 (20 when the
  // peer's MTU is unknown), every one written WITH response (wire §3).
  size_t chunk = mtu > 3 ? mtu - 3 : 20;
  if (chunk > 247) chunk = 247;  // the chunk buffer fits any real ATT write
  const uint8_t head[2] = {static_cast<uint8_t>(len & 0xff), static_cast<uint8_t>((len >> 8) & 0xff)};
  const size_t total = 2 + len;
  size_t off = 0;
  while (off < total) {
    uint8_t piece[247];  // MTU 527 - 3; every real MTU fits
    size_t take = 0;
    while (take < chunk && off + take < total) {
      const size_t src = off + take;
      piece[take] = src < 2 ? head[src] : payload[src - 2];
      ++take;
    }
    if (!write(piece, take)) return false;  // a half-delivered frame is not a frame
    off += take;
  }
  return true;
}

bool Framer::feed(const uint8_t* data, size_t len, std::vector<uint8_t>& frame) {
  if (data && len) acc_.insert(acc_.end(), data, data + len);
  for (;;) {
    if (acc_.size() < 2) return false;  // the length prefix is still straddling
    const uint16_t want = static_cast<uint16_t>(acc_[0] | (acc_[1] << 8));
    if (want > cap_) {
      // Corrupt or too long: resync — everything buffered drops, including the
      // rest of the notification (the reference behaviour, feedFramed).
      acc_.clear();
      return false;
    }
    if (acc_.size() < 2 + want) return false;  // more notifications to come
    frame.assign(acc_.begin() + 2, acc_.begin() + 2 + want);
    acc_.erase(acc_.begin(), acc_.begin() + 2 + want);
    return true;  // a later feed(nullptr, 0) drains a same-chunk second frame
  }
}

// ---------------------------------------------------------------------------
// The bridge

void PttBridge::connect(const std::string& url, const std::string& subprotocol) {
  (void)url;
  (void)subprotocol;  // the port dials; on_link_open() tells the App the link is up
}

void PttBridge::close() {
  // The App wants the link gone: the port terminates the GATT connection
  // (teardown → drop_link → on_link_closed before this "closed" reaches the
  // App) — a closed session leaves no live BLE leg behind. The port re-dials
  // on its own policy from Idle.
  link_.teardown();
  if (on_closed) on_closed("closed");
}

void PttBridge::close_utterance_state() {
  listening_ = false;
  pcm_.clear();
  // tail_pending_ deliberately survives an audio.end close: the with-response
  // tail is still in flight and STOP waits for its confirmation. Paths that
  // kill the utterance outright (link drop, forget, cancel, a refused tail)
  // clear it — a dead tail never produces a STOP.
}

bool PttBridge::send_ctrl(uint8_t opcode) {
  buf_.clear();
  buf_.push_back(opcode);
  return link_.write_ctrl(opcode, buf_.data(), 1);
}

// App → phone: JSON to CTRL. The gate holds everything: on an insecure link
// the App's dialog bytes simply never reach the wire.
bool PttBridge::send_text(std::string_view text) {
  if (!secure()) return false;  // the gate holds the App side too
  Value v;
  if (!hg::json::parse(text, v)) return false;
  const std::string_view type = v["type"].as_string();
  // The App's Hermes handshake has no stock-Pots counterpart: hello (kilobytes
  // of caps) would blow the phone's 512-byte TEXT assembly buffer outright
  // (CoPhoneGatt.kt feed resyncs on want > cap), auth and pong answer messages
  // the phone never sends. The bridge holds the App's server role: swallow
  // them instead of putting dead bytes (or a resync) on the air.
  if (type == "hello" || type == "auth" || type == "pong") return true;
  if (type == "audio.start") {
    if (!listening_) {
      if (!encoder_.begin(16000)) return false;
      pcm_.clear();
      queue_ok_ = true;
      if (!send_ctrl(kListenStart)) return false;
      listening_ = true;
    }
    return true;  // an audio.start sent again on a reconnected stream changes nothing
  }
  if (type == "audio.end") {
    // The App stopped the mic. The padded tail is the utterance's last chunk:
    // it goes WITH RESPONSE and STOP goes only after the phone's delivery
    // callback confirms it (an acknowledged STOP must never overtake an
    // unacknowledged chunk). A refusal at the queue or in the callback cancels
    // with ABORT. When the buffer is empty the last chunk was a whole frame:
    // ATT handles PDUs of a bearer in order, so the STOP — itself a
    // with-response write whose refusal drops the leg — cannot overtake it.
    if (!listening_) return false;
    const bool refused = !queue_ok_;  // an earlier chunk write was refused
    const bool flushed = refused ? false : flush_tail();
    close_utterance_state();
    if (refused || !flushed) {
      tail_pending_ = false;  // nothing in flight: nothing to confirm
      send_ctrl(kAbort);  // an utterance the link could not take whole is cancelled
      return false;
    }
    if (tail_pending_) return true;  // STOP waits for the tail's confirmation
    // The tail is on the wire: a refused STOP must not stand as a half-sent
    // stop — the phone would wait forever. Cancel it (ABORT) and report the
    // utterance as not delivered.
    if (!send_ctrl(kListenStop)) {
      send_ctrl(kAbort);
      return false;
    }
    return true;
  }
  if (type == "audio.cancel") {
    tail_pending_ = false;  // a cancelled utterance never confirms a tail
    close_utterance_state();
    return send_ctrl(kAbort);
  }
  // Every other JSON of the App's wire (hello, challenge handling, prompts)
  // rides TEXT verbatim: the phone speaks the App's wire in CoPots mode
  // (contract proposal §6).
  return link_.write_text(text);
}

// App → phone: binary PCM16 40 ms frames to whole Opus 60 ms packets.
bool PttBridge::send_binary(const uint8_t* data, size_t len) {
  if (!secure() || !listening_) return false;
  // The App's wire: [channel u8][stream u8][seq u16 LE][payload]. The Audio
  // channel carries this utterance's PCM; everything else is not dialog.
  if (len < proto::kBinaryHeader) return false;
  if (data[0] != static_cast<uint8_t>(proto::Channel::Audio)) return false;

  const size_t samples = (len - proto::kBinaryHeader) / 2;
  size_t consumed = 0;
  while (consumed < samples) {
    const size_t take = std::min(kOpusFrameSamples - pcm_.size(), samples - consumed);
    pcm_.insert(pcm_.end(), reinterpret_cast<const int16_t*>(data + proto::kBinaryHeader) + consumed,
                reinterpret_cast<const int16_t*>(data + proto::kBinaryHeader) + consumed + take);
    consumed += take;
    if (pcm_.size() == kOpusFrameSamples && !flush_frame(false)) return false;
  }
  return true;
}

bool PttBridge::flush_frame(bool pad) {
  if (pcm_.empty()) return queue_ok_;
  if (pad) pcm_.resize(kOpusFrameSamples, 0);  // the final partial frame ends in silence
  if (pcm_.size() != kOpusFrameSamples) return queue_ok_;
  std::vector<uint8_t> packet(200);  // the proposed AUDIO_UP slot (contract proposal §5)
  const int n = encoder_.encode(pcm_.data(), pcm_.size(), packet.data(), packet.size());
  pcm_.clear();
  if (n <= 0) return queue_ok_;
  if (!link_.write_audio(packet.data(), static_cast<size_t>(n))) queue_ok_ = false;
  return queue_ok_;
}

bool PttBridge::flush_tail() {
  if (pcm_.empty()) return queue_ok_;
  pcm_.resize(kOpusFrameSamples, 0);  // the tail ends in silence
  std::vector<uint8_t> packet(200);
  const int n = encoder_.encode(pcm_.data(), pcm_.size(), packet.data(), packet.size());
  pcm_.clear();
  if (n <= 0) return true;  // the codec said nothing: nothing to confirm
  if (!link_.write_audio_tail(packet.data(), static_cast<size_t>(n))) return false;
  tail_pending_ = true;  // the with-response write is queued: STOP waits
  return true;
}

void PttBridge::on_tail_delivered(bool ok) {
  if (!tail_pending_) return;  // stale completion: the utterance is already closed
  if (!ok) {
    tail_pending_ = false;
    close_utterance_state();
    send_ctrl(kAbort);  // the phone refused the tail: cancel, never a half-sent STOP
    return;
  }
  tail_pending_ = false;
  // The phone has the last chunk; a refused STOP (queue) still means a phone
  // waiting forever — cancel instead of leaving a half-sent stop.
  if (!send_ctrl(kListenStop)) send_ctrl(kAbort);
}

void PttBridge::on_link_open(bool encrypted) {
  gate_.encrypted = encrypted;
  stt_acc_.clear();
  if (!secure()) return;
  // The stock Pots speaks no Hermes handshake (no challenge, no welcome), but
  // the App leaves Phase::Handshake only through its welcome (app.cpp) and
  // talks only once it is Online and paired (can_talk). The gate proved the
  // phone; the bridge stands in the server role: the App's hello is swallowed
  // (send_text) and this synthetic welcome opens the session without waiting
  // on any reply. poll() keeps it out of the heartbeat drop afterwards.
  if (on_open) {
    on_open();
    app_open_ = true;
  }
  if (on_text) on_text(R"({"type":"welcome","paired":true})");
  rx_seen_ = true;  // stamp the keepalive clock on the first poll
}

void PttBridge::poll(uint32_t now_ms) {
  if (!secure() || !app_open_ || !on_text) return;
  if (rx_seen_) {
    last_rx_ms_ = now_ms;
    rx_seen_ = false;
  }
  if (now_ms - last_rx_ms_ < kKeepaliveMs) return;
  last_rx_ms_ = now_ms;
  // The App answers with a pong; send_text swallows it — the phone's CTRL
  // PING/PONG stays the phone's own mechanism, nothing rides TEXT.
  on_text(R"({"type":"ping"})");
}

void PttBridge::on_link_closed() {
  tail_pending_ = false;  // the leg died: a dead tail never produces a STOP
  close_utterance_state();
  in_stream_ = -1;
  app_open_ = false;
  rx_seen_ = false;
  stt_acc_.clear();
  if (on_closed) on_closed("disconnected");
}

void PttBridge::forget() {
  tail_pending_ = false;  // the leg died: a dead tail never produces a STOP
  close_utterance_state();
  in_stream_ = -1;
  app_open_ = false;
  rx_seen_ = false;
  stt_acc_.clear();
  gate_ = Gate{};  // every leg of the gate goes down
  if (on_closed) on_closed("forgotten");
}

// phone → App: TEXT JSON translated into the App's own wire.
void PttBridge::on_link_text(std::string_view payload) {
  if (!secure()) return;  // the gate holds inbound TEXT too
  rx_seen_ = true;
  Value v;
  if (!hg::json::parse(payload, v) || !on_text) return;
  const std::string_view type = v["type"].as_string();
  if (type == "stt") {
    // Stock Pots live transcript: {"type":"stt","append":bool,"text":…} — the
    // utterance arrives in ≤60-byte UTF-8 chunks, append=true on every chunk
    // after the first (CoPhoneDialog.kt sendStt/bubbleParts; no final flag).
    // The App's transcript replaces its line wholesale (h_transcript), so the
    // bridge appends the chunks and mirrors the accumulated text.
    if (!v["append"].as_bool()) stt_acc_.clear();
    const std::string_view part = v["text"].as_string();
    if (stt_acc_.size() + part.size() <= kSttCap) stt_acc_.append(part);
    Value t = Value::object();
    t.set("type", "transcript");
    t.set("text", stt_acc_);
    on_text(t.dump());
    return;
  }
  if (type == "tts") {
    // Stock Pots TTS: {"type":"tts","state":"start"|"sentence_start"|"stop"}
    // (CoPhoneDialog.kt sendTts*) — the proposal's "phase" key was a guess;
    // the wire carries "state" (verified against apps/pots 38711d01).
    const std::string_view state = v["state"].as_string();
    if (state == "start") {
      // A turn opens here. The App leaves its Thinking state ("Sending...")
      // only on turn.start, and it matches turn.end against that id; stock
      // Pots has no turn id, so the bridge numbers the turns itself.
      turn_id_ = std::to_string(++turn_seq_);
      reply_acc_.clear();
      Value t = Value::object();
      t.set("type", "turn.start");
      t.set("turn", turn_id_);
      on_text(t.dump());
      // The reply stream opens: the App's audio.start with a stream id of ours.
      in_stream_ = next_in_stream_;
      if (++next_in_stream_ > 250) next_in_stream_ = 1;
      in_seq_ = 0;
      Value s = Value::object();
      s.set("type", "audio.start");
      s.set("stream", static_cast<int64_t>(in_stream_));
      s.set("rate", static_cast<int64_t>(out_rate_));
      s.set("format", "opus");
      on_text(s.dump());
      return;
    }
    if (state == "sentence_start") {
      // The reply TEXT itself: stock Pots streams it as ≤60-byte chunks in
      // sentence_start. The App draws reply.delta (whole text each time), so
      // the bridge accumulates. Without this the answer never reached the
      // cube's screen: it sat on "Sending..." while the phone showed it.
      reply_acc_.append(v["text"].as_string());
      Value r = Value::object();
      r.set("type", "reply.delta");
      r.set("text", reply_acc_);
      on_text(r.dump());
      return;
    }
    if (state == "stop") {
      if (in_stream_ >= 0) {
        Value e = Value::object();
        e.set("type", "audio.end");
        e.set("stream", static_cast<int64_t>(in_stream_));
        on_text(e.dump());
        in_stream_ = -1;
      }
      if (!reply_acc_.empty()) {
        Value f = Value::object();
        f.set("type", "reply");
        f.set("text", reply_acc_);
        on_text(f.dump());
      }
      if (!turn_id_.empty()) {
        Value d = Value::object();
        d.set("type", "turn.end");
        d.set("turn", turn_id_);
        d.set("outcome", "ok");
        on_text(d.dump());
        turn_id_.clear();
      }
      return;
    }
    return;
  }
  // audio.start/audio.end from the phone's own CoPots mode rides the App's
  // wire verbatim; the bridge tracks the stream id for the binary framing.
  if (type == "audio.start") {
    in_stream_ = static_cast<int>(v["stream"].as_int(0));
    in_seq_ = 0;
  } else if (type == "audio.end" || type == "audio.abort") {
    in_stream_ = -1;
  }
  on_text(payload);
}

void PttBridge::deliver_inbound_audio(const uint8_t* packet, size_t len) {
  if (len == 0 || len > 200) return;  // the AUDIO slot (contract proposal §5); bigger is not our Opus
  if (in_stream_ < 0 || !on_binary) return;
  buf_.resize(proto::kBinaryHeader + len);
  proto::write_binary_header(buf_.data(), proto::Channel::Audio, static_cast<uint8_t>(in_stream_), in_seq_++);
  std::memcpy(buf_.data() + proto::kBinaryHeader, packet, len);
  on_binary(buf_.data(), buf_.size());
}

void PttBridge::on_link_audio(const uint8_t* packet, size_t len) {
  if (!secure()) return;  // no audio before the gate opens (plan D2, review focus 1)
  rx_seen_ = true;
  deliver_inbound_audio(packet, len);
}

}  // namespace hg::copots
