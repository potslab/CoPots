// The CoPots voice port: a NimBLE GATT client (central) that carries the
// hg::copots::PttBridge over the CoPhone wire (wire-contract.md). The phone
// is the GATT server (peripheral); the cube scans for its …e01 advert, the
// phoneId is proven by the CHAL/RESP/OK exchange, never by a MAC.
//
// Voice is closed by default: nothing here runs until the `copots` setting
// is on, and pairing needs an explicit start (the phone's SAS code confirms
// the bind). Until the gate opens, the App sees no transport at all.
#pragma once

struct OpusEncoder;  // libopus (opus.h); only port_cophone.cpp includes it

#include "port.hpp"  // first: FreeRTOS ordering
#include "hg/copots.hpp"
#include "hg/hal.hpp"

#if CONFIG_BT_NIMBLE_ENABLED && (CONFIG_HG_BOARD_XIAOZHI_CUBE_154 || CONFIG_HG_BOARD_LCDWIKI_ES3C28P)

#include <atomic>
#include <functional>

namespace hgp {

// The uplink codec: whole 60 ms frames in, one Opus packet out. Constants
// mirror the reference cube (PotsCharm voice.h/voice.cpp: 16 kHz, 24 kbit/s,
// complexity 5, VOIP, 10% loss).
class CoPotsEncoder final : public hg::copots::Encoder {
 public:
  ~CoPotsEncoder() override;
  bool begin(uint32_t rate) override;
  int encode(const int16_t* pcm, size_t samples, uint8_t* out, size_t max_out) override;

 private:
  ::OpusEncoder* enc_ = nullptr;  // libopus (opus.h); :: — hgp has no own OpusEncoder
  uint32_t rate_ = 0;
};

// One raw notice from the NimBLE host task. The app thread turns these into
// state-machine steps and bridge calls — nothing BLE runs on the app task
// except gattc writes, which the host locks internally.
struct CopotsLinkEvent {
  enum Kind : uint8_t {
    kConnected,    // a: conn_handle
    kConnectFail,  // a: host status
    kDisconnected,
    kMtu,          // a: negotiated MTU
    kEncrypted,    // ENC_CHANGE status 0 AND sec_state.authenticated (no Just Works)
    kEncFailed,    // a: status; failed, unauthenticated or unbonded encryption
    kService,      // a: start_handle, b: end_handle
    kChar,         // uuid: the characteristic's UUID (air order); b: value handle
    kCharDone,     // a: final status (BLE_HS_EDONE expected)
    kCccdDone,     // a: CCCD write status (0 = subscribed)
    kWriteDone,    // a: data-write completion status (0 = delivered; != 0 drops);
                   // b: 1 = the tagged tail write's own completion (cb_arg)
    kScanMatch,    // addr/addr_type: a phone advertising the CoPhone service
    kScanDone,     // the scan window closed
  };
  Kind kind;
  uint16_t a = 0, b = 0;
  // The leg the event belongs to (conn_handle; 0xffff when the event has no
  // leg). Events of a leg that already dropped are a foreign link generation
  // and must not act on this one.
  uint16_t conn = 0xffff;
  uint8_t addr[6] = {0};
  uint8_t addr_type = 0;
  uint8_t uuid[16] = {0};
};

// CopotsRx payload: [which][conn LE16][bytes…] — 0 = TEXT, 1 = CTRL, 2 =
// AUDIO_DOWN. The conn of the leg that received it; on_rx drops foreign legs.
constexpr uint8_t kRxText = 0, kRxCtrl = 1, kRxAudio = 2;

class CoPhoneLink final : public hg::copots::Link {
 public:
  // Wires the bond storage and the bridge; loads the NVS bond and the `copots`
  // setting. On true, tick() runs the link (the host syncs asynchronously).
  bool begin(hg::Storage& storage, hg::copots::PttBridge& bridge);
  // The `copots` setting: voice is off by default (nothing scans until on).
  void apply_setting(bool on);
  // Opens the 120 s pairing window: the next …e01 advert is dialed and the
  // HELLO/REPLY/ACCEPT exchange runs; the SAS surfaces via on_pair_code.
  bool start_pairing();
  // Drops the link, clears the bond and the gate; re-pairing starts fresh.
  bool forget();
  // The pairing window is open (the App's pairing screen or copots.pair opened
  // it): true means start_pairing() must NOT be called again — a re-open would
  // reset sas_shown_ and the phone's ACCEPT would be refused.
  bool pairing_active() const { return pairing_; }
  // The device's side closed the pairing screen: the window closes with it.
  // A leg whose handshake is still in flight (SAS shown, not yet accepted)
  // is dropped; a confirmed bond and its link stay untouched.
  void cancel_pairing();
  // The app loop's 10 ms tick: state machine, timeouts, backoff.
  void tick(uint32_t now_ms);

  hg::copots::Encoder& encoder() { return encoder_; }

  // The handles the notify router (host task) matches notifications by; both
  // read zero until discovery finished on the app thread.
  uint16_t h_audio_down() const { return h_down_; }
  uint16_t h_text() const { return h_text_; }

  // The SAS code of the pairing in progress, for the D3 pairing screen.
  std::function<void(const char* code)> on_pair_code;
  // The pairing window ended without a bond (expiry, link drop, forget,
  // copots off): the App's pairing screen goes with it, its code cleared.
  // Never fires for a successful pair — that result reaches the App through
  // the gate open, which the port's on_open turns into on_phone_paired.
  std::function<void()> on_pair_end;
  // The phone pushed its clock (kTime). Set by main.cpp to the time port; the
  // port answers kTimeAck itself, so a phone that never hears back just retries.
  std::function<bool(uint32_t epoch, int16_t minutes_east)> on_time;

  // --- app-thread deliveries (main.cpp dispatch) ---------------------------
  void on_link_event(const CopotsLinkEvent& e);
  // [which][bytes…]: TEXT/CTRL feed the framers; AUDIO goes to the bridge.
  void on_rx(const uint8_t* data, size_t len);

  // --- hg::copots::Link (app thread; App → phone, behind the gate) ---------
  bool write_ctrl(uint8_t opcode, const uint8_t* payload, size_t len) override;
  bool write_text(std::string_view payload) override;
  bool write_audio(const uint8_t* packet, size_t len) override;
  bool write_audio_tail(const uint8_t* packet, size_t len) override;
  void teardown() override;

 private:
  // State machine. Everything runs on the app thread; the host task only
  // posts CopotsLinkEvent / CopotsRx.
  enum class State : uint8_t {
    Off,          // the `copots` setting is off (default): nothing runs
    Idle,         // enabled, host up, waiting for the backoff to expire
    Scanning,     // looking for the …e01 advert
    Connecting,   // dial in flight
    Up,           // connected; MTU, discovery, subscribe, security, auth or pair
    Ready,        // gate open: the App's transport is open
  };
  static const char* state_name(State s);

  void start_scan();
  void dial(const CopotsLinkEvent& e);
  void drop_link(const char* why);
  // Posts PhoneSample::Kind::Status when bonded/connected changed, so the
  // settings screen shows the truth ("телефон не на связи" vs "нет привязанного
  // телефона"). Cheap: it only fires on a transition.
  void publish_status();
  void start_nimble();
  void load_bond();
  void save_bond();
  void clear_bond();
  void ensure_node_id();
  void begin_session();     // connected + subscribed + encrypted: auth or HELLO
  void end_pairing(const char* why);  // the window closed without a bond
  void send_chal();
  void send_hello();
  void on_ctrl_frame(const uint8_t* payload, size_t len);
  bool write_framed(uint16_t handle, const uint8_t* payload, size_t len);
  bool gatt_write_flat(uint16_t handle, const uint8_t* data, uint16_t len);
  bool linked() const { return conn_ != 0xffff && handles_found_ == 4 && subscribed_ == 3; }

  hg::Storage* storage_ = nullptr;
  hg::copots::PttBridge* bridge_ = nullptr;
  CoPotsEncoder encoder_;

  State state_ = State::Off;
  bool enabled_ = false;      // the stored `copots` setting
  bool host_up_ = false;      // the NimBLE host synced
  bool nimble_inited_ = false;
  bool app_open_ = false;     // the App was told the link opened

  // The bond (NVS; the phoneId/pairKey pair; no BLE address anywhere).
  uint8_t pair_key_[32] = {0};
  uint8_t phone_id_[6] = {0};
  uint8_t node_id_[8] = {0};
  bool bonded_ = false;
  // Last published phone status (see publish_status): 0xff = never published.
  uint8_t pub_paired_ = 0xff;
  bool pub_connected_ = false;

  // Session state.
  uint16_t conn_ = 0xffff;
  uint32_t generation_ = 0;  // bumped on every drop: events of a dead leg are stale
  uint16_t mtu_ = 23;
  uint16_t h_up_ = 0, h_down_ = 0, h_text_ = 0, h_ctrl_ = 0;
  uint8_t handles_found_ = 0, subscribed_ = 0, subscribed_done_ = 0;
  bool encrypted_ = false;
  bool authed_ = false;
  bool tail_write_ = false;      // the tagged tail write is in flight (its completion routes only by the tag)
  uint8_t chal_[16] = {0};       // the challenge in flight
  uint8_t auth_tries_ = 0;       // CHAL retries on this link
  uint8_t auth_fails_ = 0;       // consecutive HMAC mismatches (2 → bond gone)
  uint8_t eph_priv_[32] = {0};   // pairing: wiped after the first REPLY
  // The pairing attempt in flight: derived on REPLY, committed to the bond only
  // by ACCEPT. An abandoned or refused handshake must not overwrite a live bond,
  // and a phone that re-installs the app (new phoneId) re-binds through here.
  uint8_t pend_key_[32] = {0};
  uint8_t pend_pid_[6] = {0};
  bool have_pend_ = false;
  bool sas_shown_ = false;
  hg::copots::Framer text_fr_ {hg::copots::Framer::kTextCap};
  hg::copots::Framer ctrl_fr_ {hg::copots::Framer::kCtrlCap};

  // Timers (ms).
  uint32_t backoff_ = 4000;      // doubles on every failure, capped
  uint32_t next_dial_ms_ = 0;    // Idle: when the scan may start again
  uint32_t deadline_ms_ = 0;     // the in-flight step's timeout
  uint32_t pairing_until_ms_ = 0;
  bool pairing_ = false;
};

}  // namespace hgp

#endif  // CONFIG_BT_NIMBLE_ENABLED && (CONFIG_HG_BOARD_XIAOZHI_CUBE_154 || CONFIG_HG_BOARD_LCDWIKI_ES3C28P)
