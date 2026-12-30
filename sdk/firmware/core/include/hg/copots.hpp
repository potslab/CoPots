// CoPots: the portable bridge between the App's Hermes wire and the CoPhone
// BLE wire (docs/copots/wire-contract.md, docs/copots/capabilities.md).
//
// The gate decides what a link may do; the bridge translates the two wires.
// Nothing here touches BLE or libopus: the port (port_cophone.cpp) owns the
// radio and the codec, a host test (test_copots_ptt.cpp) drives both fakes.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "hg/crypto.hpp"
#include "hg/hal.hpp"
#include "hg/json.hpp"

namespace hg::copots {

using hg::json::Value;

// ---------------------------------------------------------------------------
// Wire constants (CoPhone v2, as shipped; the extension points are the
// contract proposal docs/copots/copots-contract-proposal.md).

// CTRL opcodes. 0x13..0x19 are the pairing/auth exchange (PotsCharm
// cophone_ble.cpp:30-36); the bridge never sends them, the port does.
enum Ctrl : uint8_t {
  kListenStart = 0x01,
  kListenStop = 0x02,
  kAbort = 0x03,
  kPing = 0x04,
  kPong = 0x05,
  kState = 0x06,
  kPairHello = 0x13,
  kPairReply = 0x14,
  kPairAccept = 0x15,
  kPairReject = 0x16,
  kAuthChal = 0x17,
  kAuthResp = 0x18,
  kAuthOk = 0x19,
  // The phone's clock, pushed once the gate opens and every 15 minutes after:
  // <u32 epoch LE><i16 minutesEast LE>. The cube has no RTC and no network
  // time, so this is the only source it has. The reply is kTimeAck + a status
  // byte (0 = the clock took it).
  kTime = 0x1A,
  kTimeAck = 0x1B,
};

// TEXT/CTRL framing: [len LE16][payload]. AUDIO rides raw, one whole Opus
// packet per write/notify (wire-contract.md §3).
void frame_text(std::vector<uint8_t>& out, std::string_view payload);
void frame_ctrl(std::vector<uint8_t>& out, uint8_t opcode);

// RFC 5869 HKDF-SHA256, extract-then-expand, built on the core HMAC. The
// CoPhone key schedule (pairKey/SAS/respKey/okKey) is three calls of this.
void hkdf_sha256(const uint8_t* ikm, size_t ikm_len, const uint8_t* salt, size_t salt_len,
                 const uint8_t* info, size_t info_len, uint8_t* out, size_t out_len);

// ---------------------------------------------------------------------------
// Session auth (CHAL/RESP/OK) and pairing v2 (HELLO/REPLY/ACCEPT): the
// portable, host-tested half of the CoPhoneCrypto.kt schedule (wire-contract
// §5–§6). The port supplies randomness and drives the CTRL exchange; these
// helpers do the deterministic byte work.
//
// respKey = HKDF(pairKey, info "cophone-resp", 16);
// okKey   = HKDF(pairKey, info "cophone-ok", 16);
// RESP    = HMAC(respKey, chal16 || phoneNonce16)[:16];
// OK      = HMAC(okKey, phoneNonce16 || phoneId6)[:16].

struct AuthKeys {
  uint8_t resp[16];
  uint8_t ok[16];
};

void auth_keys(const uint8_t pair_key[32], AuthKeys& keys);
// resp = hmac16 || phoneNonce16 (the phone's CTRL RESP payload); chal = what we sent.
bool auth_check_resp(const AuthKeys& keys, const uint8_t chal[16], const uint8_t resp[32]);
void auth_ok_code(const AuthKeys& keys, const uint8_t phone_nonce[16], const uint8_t phone_id[6],
                  uint8_t out[16]);

// pairKey = HKDF(shared, salt = node8 || phoneId6, info "bromesh-cophone-v2", 32).
void pair_key_from_shared(const uint8_t shared[32], const uint8_t node[8], const uint8_t phone_id[6],
                          uint8_t pair_key_out[32]);
// The full HELLO→REPLY derivation: shared = X25519(eph_priv, phone_eph_pub).
// False on a low-order peer key (the ladder's all-zeros guard); a caller must
// not bond from it.
bool pair_derive(const uint8_t eph_priv[32], const uint8_t phone_eph_pub[32], const uint8_t node[8],
                 const uint8_t phone_id[6], uint8_t pair_key_out[32]);
// SAS = HKDF(pairKey, info "cophone-sas", 4) big-endian mod 1e6.
uint32_t pair_sas(const uint8_t pair_key[32]);  // 0..999999
// accept = phoneId6 || code6 (ASCII digits) || hmac4, the phone's CTRL ACCEPT
// payload; HMAC(pairKey, "cophone-confirm" || node8 || phoneId6 || code6)[:4].
bool pair_check_accept(const uint8_t pair_key[32], const uint8_t node[8], const uint8_t phone_id[6],
                       const uint8_t accept[16]);

// ---------------------------------------------------------------------------
// Ordered TEXT/CTRL framing at the port level: [len LE16][payload] sliced
// into MTU-3 chunks on the way out and reassembled on the way in (wire-contract
// §3). AUDIO never touches this — one whole Opus packet per write/notify.

class Framer {
 public:
  static constexpr size_t kTextCap = 512;  // the cube's TEXT assembly buffer
  static constexpr size_t kCtrlCap = 128;  // and its CTRL one

  // The largest payload ONE ATT write may carry at this MTU (MTU-3, capped
  // like the framer's own chunk buffer; 0 when the MTU carries nothing). A
  // whole packet above it is rejected BEFORE the write — the stack does not
  // check write lengths against the MTU (ble_att_clt_tx_write_cmd sends the
  // PDU as-is), so a truncated packet can never be queued, let alone
  // acknowledged. The port checks every whole Opus packet with it.
  static constexpr size_t write_capacity(size_t mtu) {
    size_t chunk = mtu > 3 ? mtu - 3 : 0;
    return chunk > 247 ? 247 : chunk;
  }

  explicit Framer(size_t cap);

  // TX: frames the payload, slices it into chunks of at most mtu-3 bytes and
  // hands each to `write` (with response, wire-contract §3). False when a
  // chunk write refused (the rest stops — a half-delivered frame is not a frame).
  static bool send_chunks(const uint8_t* payload, size_t len, size_t mtu,
                          const std::function<bool(const uint8_t*, size_t)>& write);

  // RX: feeds one notification; when a whole payload has arrived, copies it to
  // `frame` and returns true (feed again for a second frame in the same chunk).
  // A payload longer than cap resyncs: the buffer drops, the rest of this
  // notification with it (the reference behaviour, cophone_ble.cpp feedFramed).
  bool feed(const uint8_t* data, size_t len, std::vector<uint8_t>& frame);

  // A new link: anything half-assembled from the old one drops.
  void reset() { acc_.clear(); }

 private:
  size_t cap_;
  std::vector<uint8_t> acc_;  // the byte stream waiting for its frames
};

// ---------------------------------------------------------------------------
// The gate: what the current link may do. Every byte of dialog traffic the
// bridge puts on the wire or hands to the App passes it (capabilities.md:
// CoPots never starts PTT without confirmation and protection, and never
// falls back to legacy). All fields together are required; there are no
// heuristics (no MAC, no CCCD, no timing).
struct Gate {
  bool bonded = false;         // a stored pairKey for this phone
  bool encrypted = false;      // the ENC_CHANGE confirmed AUTHENTICATED encryption
                               // (sec_state.authenticated; SMP sm_sc=1, sm_mitm=1 —
                               // a Just Works pairing drops the link instead)
  bool authed = false;         // the CHAL/RESP/OK exchange passed this session
  bool epoch_current = false;  // the exchange ran under the CURRENT bond; the v2
                               // wire carries no epoch field, so this is the
                               // transitive proof (explicit field: proposal §9.5)
  bool phone_id_ok = false;    // the phoneId bound in the pairKey salt is proven by
                               // RESP (transitive; a pairing ACCEPT checks it
                               // explicitly; explicit reconnect announce: §9.6)

  bool link_secure() const { return bonded && encrypted && authed && epoch_current && phone_id_ok; }
};

// ---------------------------------------------------------------------------
// The codec the port supplies: whole 60 ms frames in, one Opus packet out.
// The bridge always calls encode() with exactly kOpusFrameSamples samples —
// it pads the final partial frame with silence itself (capabilities.md §2).
constexpr size_t kOpusFrameSamples = 960;  // 60 ms at 16 kHz

class Encoder {
 public:
  virtual ~Encoder() = default;
  // Returns false when the codec refused to start at this rate.
  virtual bool begin(uint32_t rate) = 0;
  // One whole frame in; returns the packet length (0 = the codec said nothing).
  virtual int encode(const int16_t* pcm, size_t samples, uint8_t* out, size_t max_out) = 0;
};

// ---------------------------------------------------------------------------
// The wire the bridge drives. The port implements it on the BLE side; the
// tests record every write. Writes report queue acceptance, not delivery.
class Link {
 public:
  virtual ~Link() = default;
  virtual bool write_ctrl(uint8_t opcode, const uint8_t* payload, size_t len) = 0;
  virtual bool write_text(std::string_view payload) = 0;
  virtual bool write_audio(const uint8_t* packet, size_t len) = 0;  // one Opus packet
  // The utterance's tail (the final flush at audio.end) goes WITH RESPONSE:
  // the phone must acknowledge the last chunk before the bridge puts STOP on
  // the wire — an acknowledged STOP must never overtake an unacknowledged
  // chunk. Queue acceptance again; the delivery itself comes back through
  // PttBridge::on_tail_delivered().
  virtual bool write_audio_tail(const uint8_t* packet, size_t len) = 0;
  // The App closed the transport: the port must kill the leg for real
  // (ble_gap_terminate) — a closed session leaves no live GATT connection
  // behind. App thread, synchronous; the port answers with on_link_closed()
  // when a session was open.
  virtual void teardown() = 0;
};

// ---------------------------------------------------------------------------
// The runtime SC gate: authenticated LE Secure Connections at every encryption
// change — fresh pairing and bond-restore, both roles. The stack alone
// doesn't do it: CONFIG_BT_NIMBLE_SM_SC_ONLY is checked only in the slave
// PAIR_REQ branch (ble_sm.c:2042/2048); the master branch (pair_rsp_rx:2117)
// checks just the key size, and ENC_RESTORE (ble_sm.c:1326) restores a legacy
// bond without any SC check. The evidence the port supplies per leg: NUMCMP
// is the SC-only pairing method for our IO caps (DisplayYesNo — a legacy MITM
// pairing asks for the passkey instead), and a bond record carries the SC
// flag it was paired with (ble_store_value_sec.sc, ble_sm.c:688–690). An
// unauthenticated pairing that leaves no evidence is rejected by the gate's
// authenticated check anyway.
class ScGate {
 public:
  void begin_leg() { numcmp_ = false; legacy_io_ = false; }  // a new connection
  void see_numcmp() { numcmp_ = true; }         // the SC-only method was seen
  void see_legacy_io() { legacy_io_ = true; }   // passkey display/input: legacy pairing
  // True when the encryption change may open the gate: a fresh SC pairing or
  // an SC bond-restore.
  bool allows(bool bond_record_sc) const { return !legacy_io_ && (numcmp_ || bond_record_sc); }

 private:
  bool numcmp_ = false;
  bool legacy_io_ = false;
};

// ---------------------------------------------------------------------------
// The bridge: hg::Transport for the App, a translator for the link.
//
// App → phone: JSON audio.start/audio.end/audio.cancel become CTRL
// LISTEN_START/LISTEN_STOP/ABORT; the binary PCM16 40 ms frames become
// whole Opus 60 ms packets (mic frames tile 3:2, the tail is padded).
// phone → App: TEXT JSON is translated (stt→transcript, tts:start/stop→
// audio.start/audio.end, plain reply text→reply) and re-delivered as the
// App's own wire; AUDIO packets are re-framed as binary audio frames.
//
// All of it behind the gate: an insecure link sees no dialog bytes in
// either direction, and the App sees no transport until the port calls
// on_link_open().
class PttBridge final : public Transport {
 public:
  PttBridge(Link& link, Encoder& encoder) : link_(link), encoder_(encoder) {}

  // --- App side (hg::Transport) -------------------------------------------
  // The port dials on its own schedule; connect() is a no-op, the App's
  // transport opens when the port calls on_link_open().
  void connect(const std::string& url, const std::string& subprotocol) override;
  bool send_text(std::string_view text) override;
  bool send_binary(const uint8_t* data, size_t len) override;
  void close() override;

  // --- Link side (the port calls these from the app thread) ----------------
  // The link opened (BLE connected). `encrypted` is what the stack reports.
  void on_link_open(bool encrypted);
  // The link dropped: the App is told, the utterance state resets.
  void on_link_closed();
  // One whole framed TEXT payload (framing already assembled by the port).
  void on_link_text(std::string_view payload);
  // One whole Opus packet from the phone.
  void on_link_audio(const uint8_t* packet, size_t len);
  // The port calls this from the app thread when the with-response tail write
  // completes (ok = the phone took the last chunk, callback status 0). STOP
  // waits for this. A refusal, a link drop or a foreign generation closes the
  // utterance with ABORT instead of a half-sent STOP.
  void on_tail_delivered(bool ok);

  // --- Gate inputs ---------------------------------------------------------
  Gate& gate() { return gate_; }
  // Forgetting the phone: the gate closes, the keys are gone (the port
  // clears its own NVS bond after calling this).
  void forget();
  // The rate the App opens the reply stream at: the board's speaker rate.
  // Opus packets carry their own source rate (the phone encodes 16 kHz); the
  // App's decoder resamples them, but a codec board's speaker takes 24 kHz
  // only (CodecSpeaker::begin refuses anything else), so the bridge asks the
  // App for the rate the speaker really runs at.
  void set_out_rate(uint32_t rate) { out_rate_ = rate ? rate : 16000; }
  // Keepalive, called from the port's tick. The App drops a session after
  // 3×heartbeat of silence (app.cpp) and the stock Pots pings nobody, so the
  // bridge stands in the server role: a TEXT ping the App answers with a pong
  // the bridge swallows (send_text). No-op while the session is closed.
  void poll(uint32_t now_ms);

  // --- Deliveries to the App (the port wires these once) -------------------
  std::function<void()> on_open;                              // App::on_transport_open
  std::function<void(std::string_view)> on_text;              // App::on_transport_text
  std::function<void(const uint8_t*, size_t)> on_binary;      // App::on_transport_binary
  std::function<void(std::string_view)> on_closed;            // App::on_transport_closed

 private:
  bool secure() const { return gate_.link_secure(); }
  bool send_ctrl(uint8_t opcode);
  void close_utterance_state();
  // Encodes what the frame buffer holds and writes it; false when a write
  // was refused (the tail must then never claim a successful STOP).
  bool flush_frame(bool pad);
  // The audio.end flush: the same, but the write (if any) goes WITH RESPONSE
  // and sets tail_pending_ — STOP waits for its delivery callback.
  bool flush_tail();
  // Builds the App-side binary audio frame for one Opus packet.
  void deliver_inbound_audio(const uint8_t* packet, size_t len);

  Link& link_;
  Encoder& encoder_;
  Gate gate_;

  // The utterance the mic is feeding (uplink).
  bool listening_ = false;
  std::vector<int16_t> pcm_;  // samples pending a 960-sample frame
  bool queue_ok_ = true;      // every uplink write of this utterance was accepted
  bool tail_pending_ = false; // a with-response tail write is in flight: STOP waits

  // The reply the phone is playing (downlink), as the App's stream id.
  int in_stream_ = -1;
  uint16_t in_seq_ = 0;
  uint8_t next_in_stream_ = 1;

  std::vector<uint8_t> buf_;  // scratch for framed writes

  // The stock-Pots session (the bridge holds the App's server role).
  bool app_open_ = false;      // on_open ran with the gate open
  bool rx_seen_ = false;       // phone traffic since the last keepalive stamp
  uint32_t last_rx_ms_ = 0;    // the poll clock of that stamp
  std::string stt_acc_;        // the appended chunks of the phone's live transcript
  // The turn the phone's TTS is speaking: stock Pots sends no turn id, so the
  // bridge numbers turns itself and the App matches turn.end against it.
  uint32_t turn_seq_ = 0;
  uint32_t out_rate_ = 16000;  // the speaker rate the App opens the reply stream at
  std::string turn_id_;
  std::string reply_acc_;      // the reply chunks accumulated from sentence_start
};

}  // namespace hg::copots
