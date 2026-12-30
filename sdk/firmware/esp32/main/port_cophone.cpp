// The CoPots voice port (port_cophone.hpp): NimBLE GATT client on the CoPhone
// wire. The state machine runs on the app thread; the NimBLE host task only
// posts CopotsLinkEvent / CopotsRx, so every App callback stays on the app
// thread. Voice is closed by default: the `copots` setting gates everything.
#include "port_cophone.hpp"

#include <cinttypes>
#include <cstdio>
#include <cstring>

#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "host/ble_gap.h"
#include "host/ble_gatt.h"
#include "host/ble_hs.h"
#include "host/ble_hs_adv.h"
#include "host/ble_hs_mbuf.h"
#include "host/ble_store.h"
#include "host/ble_uuid.h"
#include "hg/x25519.hpp"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "opus.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#include "store/config/ble_store_config.h"

// The host-side bond store hook, defined in NimBLE's store config (port_ble.cpp
// declares it the same way).
extern "C" void ble_store_config_init(void);

#if CONFIG_BT_NIMBLE_ENABLED && (CONFIG_HG_BOARD_XIAOZHI_CUBE_154 || CONFIG_HG_BOARD_LCDWIKI_ES3C28P)

static const char* TAG = "hg.cophone";

namespace hgp {
namespace {

// The CoPhone service and its four characteristics (CoPhoneUuids.kt), as they
// travel on the air: UUID128 bytes are little-endian, so the canonical
// 8f4b8c1e-…-5e01 is reversed.
constexpr uint8_t kSvcUuid[16] = {0x01, 0x5e, 0x4d, 0x3c, 0x2b, 0x1a, 0xf0, 0xb6,
                                  0x5e, 0x4c, 0x2a, 0x9d, 0x1e, 0x8c, 0x4b, 0x8f};
constexpr uint8_t kUpUuid[16] = {0x02, 0x5e, 0x4d, 0x3c, 0x2b, 0x1a, 0xf0, 0xb6,
                                 0x5e, 0x4c, 0x2a, 0x9d, 0x1e, 0x8c, 0x4b, 0x8f};
constexpr uint8_t kDownUuid[16] = {0x03, 0x5e, 0x4d, 0x3c, 0x2b, 0x1a, 0xf0, 0xb6,
                                   0x5e, 0x4c, 0x2a, 0x9d, 0x1e, 0x8c, 0x4b, 0x8f};
constexpr uint8_t kTextUuid[16] = {0x04, 0x5e, 0x4d, 0x3c, 0x2b, 0x1a, 0xf0, 0xb6,
                                   0x5e, 0x4c, 0x2a, 0x9d, 0x1e, 0x8c, 0x4b, 0x8f};
constexpr uint8_t kCtrlUuid[16] = {0x05, 0x5e, 0x4d, 0x3c, 0x2b, 0x1a, 0xf0, 0xb6,
                                   0x5e, 0x4c, 0x2a, 0x9d, 0x1e, 0x8c, 0x4b, 0x8f};

constexpr uint32_t kBackoffBaseMs = 4000;   // the reference dial-backoff
constexpr uint32_t kBackoffCapMs = 60000;   // "ограниченный backoff" (plan D2)
constexpr uint32_t kConnectTimeoutMs = 7000;
constexpr uint32_t kGattTimeoutMs = 10000;  // MTU, discovery, subscribe steps
constexpr uint32_t kSecureTimeoutMs = 15000;
constexpr uint32_t kAuthTimeoutMs = 12000;  // one retry, then the link drops
constexpr uint32_t kPairWindowMs = 120000;  // the reference pairing timeout
// One bounded scan pass. A bonded phone is expected back at any moment, so the
// pass restarts at once (continuous scanning, but a cancel/restart every 30 s
// also clears a controller stuck after a host reset). Without a bond the
// backoff paces the retries instead.
constexpr uint32_t kScanWindowMs = 30000;

// The cube has one radio: the NimBLE callbacks talk to this one link.
CoPhoneLink* s_link = nullptr;
std::atomic<bool> s_host_up{false};
// The SC gate state lives in the host task only: every input (CONNECT,
// PASSKEY_ACTION) and its consumer (ENC_CHANGE) run in gap_event_cb.
hg::copots::ScGate s_sc_gate;

uint32_t now_ms() { return static_cast<uint32_t>(esp_timer_get_time() / 1000); }

// The HCI disconnect reason, spelled out: "link down: disconnected" alone never
// said WHY a leg died, and the reason is the whole diagnosis (0x08 supervision
// timeout = the phone stopped answering; 0x13 = the phone hung up; 0x3e = the
// dial never completed; 0x05/0x06 = the bond's keys were rejected).
const char* hci_reason_name(uint16_t reason) {
  switch (reason) {
    case 0x05: return "authentication failure";
    case 0x06: return "PIN or key missing (stale bond)";
    case 0x08: return "supervision timeout";
    case 0x13: return "remote user terminated";
    case 0x15: return "remote terminated, power off";
    case 0x16: return "local host terminated";
    case 0x1a: return "unsupported remote feature";
    case 0x22: return "LMP response timeout";
    case 0x28: return "instant passed";
    case 0x3b: return "unacceptable connection parameters";
    case 0x3d: return "MIC failure";
    case 0x3e: return "failed to establish";
    default: return "other";
  }
}

int post_link(const CopotsLinkEvent& e) {
  // NimBLE uses zero for success; returning the queue's true stops discovery.
  return events::post(EventType::CopotsLink, &e, sizeof(e)) ? 0 : BLE_HS_ENOMEM;
}

bool post_rx(uint16_t conn, uint8_t which, const uint8_t* data, size_t len) {
  uint8_t buf[512];
  if (len > sizeof(buf) - 3) return false;
  buf[0] = which;
  buf[1] = static_cast<uint8_t>(conn & 0xff);
  buf[2] = static_cast<uint8_t>(conn >> 8);
  memcpy(buf + 3, data, len);
  return events::post(EventType::CopotsRx, buf, len + 3);
}

void uuid_from(const uint8_t air[16], ble_uuid_any_t& out) {
  ble_uuid_init_from_buf(&out, air, 16);
}

bool uuid_matches(const ble_uuid_t& uuid, const uint8_t air[16]) {
  ble_uuid_any_t want;
  uuid_from(air, want);
  return ble_uuid_cmp(&uuid, &want.u) == 0;
}

// ---- hex helpers for the string NVS ----------------------------------------

void to_hex(const uint8_t* b, size_t n, char* out) {
  for (size_t i = 0; i < n; ++i) snprintf(out + 2 * i, 3, "%02x", b[i]);
  out[2 * n] = 0;
}

bool from_hex(const std::string& hex, uint8_t* out, size_t n) {
  if (hex.size() != 2 * n) return false;
  for (size_t i = 0; i < n; ++i) {
    unsigned v;
    if (sscanf(hex.c_str() + 2 * i, "%2x", &v) != 1) return false;
    out[i] = static_cast<uint8_t>(v);
  }
  return true;
}

// ---- NimBLE host-task callbacks (host task) --------------------------------

void host_task(void*) {
  nimble_port_run();  // returns when the host is stopped
  nimble_port_freertos_deinit();
}

void host_sync_cb() {
  ble_store_config_init();  // host-side bond store (SMP bonds)
  s_host_up = true;
}

void host_reset_cb(int reason) {
  ESP_LOGW(TAG, "NimBLE host reset: %d", reason);
  s_host_up = false;
}

int gap_event_cb(ble_gap_event* ev, void*) {
  CopotsLinkEvent e;
  switch (ev->type) {
    case BLE_GAP_EVENT_CONNECT:
      if (ev->connect.status == 0) s_sc_gate.begin_leg();  // a fresh leg: pairing evidence resets
      e.conn = ev->connect.conn_handle;
      if (ev->connect.status == 0) {
        e.kind = CopotsLinkEvent::kConnected;
        e.a = ev->connect.conn_handle;
      } else {
        e.kind = CopotsLinkEvent::kConnectFail;
        e.a = static_cast<uint16_t>(ev->connect.status);
      }
      return post_link(e);
    case BLE_GAP_EVENT_DISCONNECT:
      e.kind = CopotsLinkEvent::kDisconnected;
      e.conn = ev->disconnect.conn.conn_handle;
      e.a = ev->disconnect.reason;  // HCI reason: the diagnosis of every drop
      return post_link(e);
    case BLE_GAP_EVENT_CONN_UPDATE: {
      // NimBLE reports the outcome here (status 0 = the phone accepted); the
      // parameters themselves are read back from the connection.
      ble_gap_conn_desc d;
      if (ble_gap_conn_find(ev->conn_update.conn_handle, &d) == 0) {
        // Audio needs 15-30 ms: a phone-imposed 100 ms+ interval stutters and a
        // short supervision timeout drops the leg on any hiccup.
        ESP_LOGI(TAG, "conn params update %s (%d): itvl %u (%.2f ms), latency %u, supervision %u (%u ms)",
                 ev->conn_update.status == 0 ? "accepted" : "refused", ev->conn_update.status,
                 d.conn_itvl, d.conn_itvl * 1.25, d.conn_latency, d.supervision_timeout,
                 d.supervision_timeout * 10);
      }
      return 0;
    }
    case BLE_GAP_EVENT_DISC: {
      // Filter here, on the host task: only a phone advertising the CoPhone
      // service wakes the app thread. No MAC bookkeeping — the identity is
      // the phoneId the CHAL/RESP/OK exchange proves.
      ble_hs_adv_fields fields;
      if (ble_hs_adv_parse_fields(&fields, ev->disc.data, ev->disc.length_data) != 0) return 0;
      if (fields.uuids128 == nullptr) return 0;
      for (uint8_t i = 0; i < fields.num_uuids128; ++i) {
        if (!uuid_matches(fields.uuids128[i].u, kSvcUuid)) continue;
        e.kind = CopotsLinkEvent::kScanMatch;
        memcpy(e.addr, ev->disc.addr.val, 6);
        e.addr_type = ev->disc.addr.type;
        return post_link(e);
      }
      return 0;
    }
    case BLE_GAP_EVENT_DISC_COMPLETE:
      e.kind = CopotsLinkEvent::kScanDone;
      return post_link(e);
    case BLE_GAP_EVENT_ENC_CHANGE: {
      // capabilities.md решение 1: the gate's `encrypted` is authenticated
      // encryption only — and the SC gate (hg::copots::ScGate) holds the SC
      // side. The stack checks sc_only only in the slave PAIR_REQ branch
      // (ble_sm.c:2042/2048); the master branch (pair_rsp_rx:2117) checks just
      // the key size, and ENC_RESTORE (1326) restores a legacy bond without
      // any SC check. The gate decides from the pairing evidence this leg
      // produced (PASSKEY_ACTION) and the bond record's SC flag
      // (ble_store_value_sec.sc, ble_sm.c:688–690); a failed check reports
      // kEncFailed — the app thread drops the link, the voice stays closed.
      ble_gap_conn_desc d;
      if (ble_gap_conn_find(ev->enc_change.conn_handle, &d) != 0) return 0;
      ble_store_key_sec key{};
      key.peer_addr = d.peer_id_addr;
      ble_store_value_sec sec{};
      const bool sc_ok =
          s_sc_gate.allows(ble_store_read_peer_sec(&key, &sec) == 0 && sec.sc);
      e.conn = ev->enc_change.conn_handle;
      if (ev->enc_change.status == 0 && sc_ok && d.sec_state.encrypted && d.sec_state.authenticated) {
        e.kind = CopotsLinkEvent::kEncrypted;
      } else {
        e.kind = CopotsLinkEvent::kEncFailed;
        e.a = static_cast<uint16_t>(ev->enc_change.status);
        ESP_LOGW(TAG, "encryption %s (status %d, authenticated %d, encrypted %d, sc %d): voice stays closed",
                 ev->enc_change.status == 0 ? (sc_ok ? "unauthenticated" : "not secure connections")
                                            : "failed",
                 ev->enc_change.status, d.sec_state.authenticated, d.sec_state.encrypted,
                 static_cast<int>(sc_ok));
      }
      return post_link(e);
    }
    case BLE_GAP_EVENT_PASSKEY_ACTION: {
      // Numeric comparison of the LE Secure Connections pairing (DISPLAY_YESNO
      // ↔ the phone's DisplayYesNo). The cube accepts the stack event here;
      // the user confirms the app-level SAS shown on the pairing screen.
      // Either way the action is pairing evidence for the SC gate (ENC_CHANGE):
      // NUMCMP and SC OOB are SC-only methods; a legacy MITM pairing asks for
      // the passkey instead.
      if (ev->passkey.params.action == BLE_SM_IOACT_NUMCMP ||
          ev->passkey.params.action == BLE_SM_IOACT_OOB_SC) {
        s_sc_gate.see_numcmp();
      } else {
        s_sc_gate.see_legacy_io();
      }
      if (ev->passkey.params.action != BLE_SM_IOACT_NUMCMP) {
        ESP_LOGW(TAG, "passkey action %u not supported: pairing stalls, link drops",
                 ev->passkey.params.action);
        return 0;
      }
      ESP_LOGI(TAG, "numeric comparison: auto-accepted (the app-level SAS is the human check)");

      ble_sm_io io{};
      io.action = BLE_SM_IOACT_NUMCMP;
      io.numcmp_accept = 1;
      ble_sm_inject_io(ev->passkey.conn_handle, &io);
      return 0;
    }
    case BLE_GAP_EVENT_NOTIFY_RX: {
      uint8_t buf[512];
      uint16_t n = 0;
      if (ble_hs_mbuf_to_flat(ev->notify_rx.om, buf, sizeof(buf), &n) != 0) return 0;
      uint8_t which;
      if (s_link && ev->notify_rx.attr_handle == s_link->h_audio_down()) which = kRxAudio;
      else if (s_link && ev->notify_rx.attr_handle == s_link->h_text()) which = kRxText;
      else which = kRxCtrl;
      post_rx(ev->notify_rx.conn_handle, which, buf, n);
      return 0;
    }
    default:
      return 0;
  }
}

int mtu_cb(uint16_t conn, const ble_gatt_error* err, uint16_t mtu, void*) {
  CopotsLinkEvent e;
  e.kind = CopotsLinkEvent::kMtu;
  e.conn = conn;
  e.a = err && err->status != 0 ? 0 : mtu;
  return post_link(e);
}

int svc_disc_cb(uint16_t conn, const ble_gatt_error* err, const ble_gatt_svc* svc, void*) {
  CopotsLinkEvent e;
  e.conn = conn;
  if (err && err->status == 0 && svc) {
    e.kind = CopotsLinkEvent::kService;
    e.a = svc->start_handle;
    e.b = svc->end_handle;
    // A single service is expected. Stop here rather than interleaving
    // another service query with characteristic discovery on the ATT bearer.
    const int rc = post_link(e);
    return rc == 0 ? BLE_HS_EDONE : rc;
  } else {
    e.kind = CopotsLinkEvent::kCharDone;  // no service found: the deadline drops it
    e.a = err ? static_cast<uint16_t>(err->status) : static_cast<uint16_t>(BLE_HS_EDONE);
  }
  return post_link(e);
}

int chr_disc_cb(uint16_t conn, const ble_gatt_error* err, const ble_gatt_chr* chr, void*) {
  CopotsLinkEvent e;
  e.conn = conn;
  if (err && err->status == 0 && chr) {
    if (chr->uuid.u.type != BLE_UUID_TYPE_128) return 0;
    e.kind = CopotsLinkEvent::kChar;
    e.a = chr->def_handle;
    e.b = chr->val_handle;
    memcpy(e.uuid, chr->uuid.u128.value, 16);
  } else {
    e.kind = CopotsLinkEvent::kCharDone;
    e.a = err ? static_cast<uint16_t>(err->status) : static_cast<uint16_t>(BLE_HS_EDONE);
  }
  return post_link(e);
}

// CCCD writes only (the subscribe handshake); data writes report through
// write_cb so a completion can never be mistaken for a subscription step.
int cccd_cb(uint16_t conn, const ble_gatt_error* err, ble_gatt_attr*, void*) {
  CopotsLinkEvent e;
  e.kind = CopotsLinkEvent::kCccdDone;
  e.conn = conn;
  e.a = err ? static_cast<uint16_t>(err->status) : 0;
  return post_link(e);
}

// Data-write completion (TEXT/CTRL, with response): status != 0 means the
// phone never took the write — the app thread drops the link; 0 confirms a
// delivery (the queue-acceptance contract stays: the caller already decided).
// arg carries the write's identity: only the tail procedure is tagged, so a
// completion of any other outstanding write can never be mistaken for the
// tail's (NimBLE allows several write procedures in flight at once).
static uint8_t kTailWriteTag;  // identity is the address; the value is unused

int write_cb(uint16_t conn, const ble_gatt_error* err, ble_gatt_attr*, void* arg) {
  CopotsLinkEvent e;
  e.kind = CopotsLinkEvent::kWriteDone;
  e.conn = conn;
  e.a = err ? static_cast<uint16_t>(err->status) : 0;
  e.b = arg == &kTailWriteTag ? 1 : 0;  // b: 1 = the tail write's own completion
  return post_link(e);
}

}  // namespace

// The handles the notify router reads from the host task are the public
// inline ones in the header.

// ---------------------------------------------------------------------------
// CoPotsEncoder

CoPotsEncoder::~CoPotsEncoder() {
  if (enc_) opus_encoder_destroy(enc_);
}

bool CoPotsEncoder::begin(uint32_t rate) {
  if (enc_ && rate_ == rate) {
    opus_encoder_ctl(enc_, OPUS_RESET_STATE);
    return true;
  }
  if (enc_) opus_encoder_destroy(enc_);
  int err = 0;
  enc_ = opus_encoder_create(static_cast<opus_int32>(rate), 1, OPUS_APPLICATION_VOIP, &err);
  if (!enc_ || err != OPUS_OK) {
    enc_ = nullptr;
    return false;
  }
  rate_ = rate;
  // The reference cube's uplink (PotsCharm voice.cpp: 24 kbit/s, complexity 5,
  // voice signal, 10% loss budget).
  opus_encoder_ctl(enc_, OPUS_SET_BITRATE(24000));
  opus_encoder_ctl(enc_, OPUS_SET_COMPLEXITY(5));
  opus_encoder_ctl(enc_, OPUS_SET_SIGNAL(OPUS_SIGNAL_VOICE));
  opus_encoder_ctl(enc_, OPUS_SET_PACKET_LOSS_PERC(10));
  return true;
}

int CoPotsEncoder::encode(const int16_t* pcm, size_t samples, uint8_t* out, size_t max_out) {
  if (!enc_ || samples != hg::copots::kOpusFrameSamples) return 0;
  return opus_encode(enc_, pcm, static_cast<int>(samples), out, static_cast<opus_int32>(max_out));
}

// ---------------------------------------------------------------------------
// CoPhoneLink: lifecycle

bool CoPhoneLink::begin(hg::Storage& storage, hg::copots::PttBridge& bridge) {
  storage_ = &storage;
  bridge_ = &bridge;
  s_link = this;
  ensure_node_id();
  load_bond();
  const auto v = storage_->get("copots");
  enabled_ = v && *v == "on";  // voice off by default
  ESP_LOGI(TAG, "copots %s, %s", enabled_ ? "on" : "off (voice closed by default)",
           bonded_ ? "bonded" : "not bonded");
  if (enabled_) start_nimble();
  return true;
}

void CoPhoneLink::apply_setting(bool on) {
  if (on == enabled_) return;
  enabled_ = on;
  if (on) {
    if (!nimble_inited_) start_nimble();
    ESP_LOGI(TAG, "copots enabled");
  } else {
    end_pairing("copots off");
    drop_link("copots off");
    state_ = State::Off;
    ESP_LOGI(TAG, "copots disabled: voice closed");
  }
}

bool CoPhoneLink::start_pairing() {
  if (!enabled_ || !nimble_inited_) return false;
  pairing_ = true;
  pairing_until_ms_ = now_ms() + kPairWindowMs;
  sas_shown_ = false;
  auth_fails_ = 0;  // a fresh window starts the mismatch count over
  ESP_LOGI(TAG, "pairing window open (120 s)");
  return true;
}

// The App closed the session: the leg dies for real — ble_gap_terminate, not
// just the gate (the D5 blocker: on_closed alone left the BLE session up; the
// only on_closed handler was App state). drop_link reports the drop and
// returns to Idle; the dial policy re-arms from there.
void CoPhoneLink::teardown() { drop_link("app closed"); }

// The pairing window closed without a bond (expiry, link drop, forget, copots
// off): the App's pairing screen goes with it, its code cleared with the
// screen. A successful pair never reaches here — the App learns that result
// through the gate open instead, and the link stays up.
void CoPhoneLink::end_pairing(const char* why) {
  if (!pairing_) return;
  pairing_ = false;
  ESP_LOGI(TAG, "pairing window closed: %s", why);
  if (state_ == State::Scanning) {
    ble_gap_disc_cancel();
    state_ = State::Idle;
  }
  if (on_pair_end) on_pair_end();
}

// The device's side closed the pairing screen: the window closes with it. A
// leg whose handshake is still in flight serves nothing — it drops; a bond
// that already confirmed and its link stay untouched.
void CoPhoneLink::cancel_pairing() {
  if (!pairing_) return;
  pairing_ = false;
  sas_shown_ = false;
  ESP_LOGI(TAG, "pairing window closed from the device");
  if (state_ == State::Scanning) {
    ble_gap_disc_cancel();
    state_ = State::Idle;
  }
  if (state_ == State::Up && !bonded_ && !authed_) drop_link("pairing cancelled");
}

bool CoPhoneLink::forget() {
  clear_bond();
  bonded_ = false;
  end_pairing("forgotten");
  bridge_->forget();  // the gate closes and the App is told
  drop_link("forgotten");
  return true;
}

void CoPhoneLink::start_nimble() {
  if (nimble_inited_) return;
  const esp_err_t err = nimble_port_init();
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "nimble_port_init: %d", err);
    return;
  }
  ble_hs_cfg.sync_cb = host_sync_cb;
  ble_hs_cfg.reset_cb = host_reset_cb;
  // A full bond store forgets the oldest phone instead of refusing the new
  // pairing (same policy as the phone-link port).
  ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
  // SMP (capabilities.md решение 1): bonded, MITM-protected, LE Secure
  // Connections preferred. The gate's `encrypted` additionally demands
  // sec_state.authenticated on ENC_CHANGE, so a Just Works downgrade can
  // never open the gate — the link drops instead.
  // CONFIG_BT_NIMBLE_SM_LEGACY=n: legacy pairing is refused by the stack in
  // both roles (ble_sm.c verify_auth_requirements, PAIR_REQ 2042 and
  // PAIR_RSP 2123) — SC_ONLY=1 alone covers only the slave branch. What the
  // config can't cover, the runtime SC gate finishes: bond-restore
  // (ENC_RESTORE:1326 checks no SC) is decided by hg::copots::ScGate in
  // ENC_CHANGE, from the pairing evidence and the bond record's SC flag.
  // IO capability decides the SC association model (Core 5.4 Vol 3 H 2.3.5.1)
  // and it must match what Android reports: the phone is KeyboardDisplay, so
  // DISPLAY_YESNO made the stack pick Passkey Entry with the responder
  // (phone) displaying and this initiator typing — a cube has no keyboard,
  // pairing stalled and every connect re-prompted. KEYBOARD_DISPLAY ↔
  // KeyboardDisplay lands on Numeric Comparison instead, which the
  // PASSKEY_ACTION handler below accepts; the human check stays the
  // app-level SAS code (the reference mechanism, the cube prints it during
  // pairing) — the link is still authenticated SC, no downgrade.
  ble_hs_cfg.sm_io_cap = BLE_HS_IO_KEYBOARD_DISPLAY;
  ble_hs_cfg.sm_bonding = 1;
  ble_hs_cfg.sm_mitm = 1;
  ble_hs_cfg.sm_sc = 1;
  ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
  ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
  // GAP/GATT server, for one reason: the cube is the GAP central, so Android
  // never sees it advertising and has no name to show — its pairing prompt
  // reads Device Name (0x2A00) over the existing ATT bearer and, without a
  // server here, times out and shows "(null)". Only the standard GAP service
  // is exposed; the CoPhone characteristics stay client-side.
  ble_svc_gap_device_name_set("CoPots");
  ble_svc_gap_init();
  ble_svc_gatt_init();
  nimble_port_freertos_init(host_task);
  nimble_inited_ = true;
  state_ = State::Off;  // tick() promotes to Idle once the host syncs
}

void CoPhoneLink::load_bond() {
  const auto pk = storage_->get("copots_pk");
  const auto pid = storage_->get("copots_pid");
  bonded_ = pk && pid && from_hex(*pk, pair_key_, sizeof(pair_key_)) &&
            from_hex(*pid, phone_id_, sizeof(phone_id_));
  if (!bonded_) memset(pair_key_, 0, sizeof(pair_key_));
}

void CoPhoneLink::save_bond() {
  char hex[65];
  to_hex(pair_key_, sizeof(pair_key_), hex);
  storage_->set("copots_pk", hex);
  to_hex(phone_id_, sizeof(phone_id_), hex);
  storage_->set("copots_pid", hex);
  bonded_ = true;
}

void CoPhoneLink::clear_bond() {
  storage_->erase("copots_pk");
  storage_->erase("copots_pid");
  memset(pair_key_, 0, sizeof(pair_key_));
  memset(pend_key_, 0, sizeof(pend_key_));
  have_pend_ = false;
  bonded_ = false;
}

void CoPhoneLink::ensure_node_id() {
  const auto v = storage_->get("copots_node");
  if (v && from_hex(*v, node_id_, sizeof(node_id_))) return;
  esp_fill_random(node_id_, sizeof(node_id_));
  char hex[17];
  to_hex(node_id_, sizeof(node_id_), hex);
  storage_->set("copots_node", hex);  // stable across boots and re-pairings
}

// ---------------------------------------------------------------------------
// The state machine (app thread)

const char* CoPhoneLink::state_name(State s) {
  switch (s) {
    case State::Off: return "off";
    case State::Idle: return "idle";
    case State::Scanning: return "scanning";
    case State::Connecting: return "connecting";
    case State::Up: return "up";
    case State::Ready: return "ready";
  }
  return "?";
}

void CoPhoneLink::tick(uint32_t now) {
  if (!nimble_inited_) return;
  if (state_ == State::Off) {
    if (enabled_ && s_host_up) state_ = State::Idle;
    return;
  }
  if (!enabled_) return;

  // The App's keepalive runs here: without it the stock phone's silence
  // (nothing between dialogs) drops the session after 3×heartbeat.
  if (app_open_) bridge_->poll(now);

  if (pairing_ && now > pairing_until_ms_) {
    end_pairing(bonded_ ? "expired" : "expired (no bond)");
  }

  switch (state_) {
    case State::Idle:
      if (s_host_up && (bonded_ || pairing_) && static_cast<int32_t>(now - next_dial_ms_) >= 0) {
        start_scan();
      }
      break;
    case State::Scanning:
      break;  // no deadline: the radio scans until a match or the window closes
    case State::Connecting:
      if (deadline_ms_ && now > deadline_ms_) {
        ble_gap_conn_cancel();
        drop_link("connect timeout");
      }
      break;
    case State::Up:
      if (deadline_ms_ && now > deadline_ms_) drop_link("step timeout");
      break;
    case State::Ready:
      break;  // the notify stream and the App's own calls run the session
    default:
      break;
  }
  publish_status();  // no-op unless bonded/connected changed
}

// The App's phone status: bonded + a live link. Without this the settings
// screen had no source at all in the CoPots build (port_ble.cpp, the only
// other publisher of PhoneSample::Status, is cut), so the cube always claimed
// "нет привязанного телефона" no matter what the bond store held.
void CoPhoneLink::publish_status() {
  const uint8_t paired = bonded_ ? 1 : 0;
  const bool connected = app_open_;
  if (paired == pub_paired_ && connected == pub_connected_) return;
  pub_paired_ = paired;
  pub_connected_ = connected;
  PhoneSample s{PhoneSample::Kind::Status, 0, paired, connected};
  events::post(EventType::Phone, &s, sizeof(s));
  ESP_LOGI(TAG, "phone status: paired %u, connected %d", paired, static_cast<int>(connected));
}

void CoPhoneLink::start_scan() {
  ble_gap_disc_params p{};
  p.itvl = 96;             // 60 ms
  p.window = 48;           // 30 ms: duty cycle like the reference scan
  p.passive = 1;
  // One report per advertiser per pass: the controller otherwise hands every
  // single advert to the host task, which is pure overhead while bonded.
  p.filter_duplicates = 1;
  const int rc = ble_gap_disc(BLE_OWN_ADDR_PUBLIC, static_cast<int32_t>(kScanWindowMs), &p,
                              gap_event_cb, nullptr);
  if (rc == 0) {
    state_ = State::Scanning;
    ESP_LOGD(TAG, "scan started (%" PRIu32 " ms)", kScanWindowMs);
  } else {
    next_dial_ms_ = now_ms() + backoff_;
  }
}

void CoPhoneLink::dial(const CopotsLinkEvent& e) {
  ble_addr_t addr{};
  memcpy(addr.val, e.addr, 6);
  addr.type = e.addr_type;
  ble_gap_conn_params p{};
  p.scan_itvl = 96;
  p.scan_window = 48;
  // Audio link: a 15-30 ms connection interval, 4 s supervision (the reference
  // updateConnParams(12, 24, 0, 400)).
  p.itvl_min = 12;
  p.itvl_max = 24;
  p.latency = 0;
  p.supervision_timeout = 400;
  const int rc = ble_gap_connect(BLE_OWN_ADDR_PUBLIC, &addr, 0, &p, gap_event_cb, nullptr);
  if (rc == 0) {
    state_ = State::Connecting;
    deadline_ms_ = now_ms() + kConnectTimeoutMs;
  } else {
    ESP_LOGD(TAG, "connect start: %d", rc);
    next_dial_ms_ = now_ms() + backoff_;
  }
}

void CoPhoneLink::drop_link(const char* why) {
  ESP_LOGI(TAG, "link down (generation %u): %s", static_cast<unsigned>(++generation_), why);
  tail_write_ = false;  // the write of the dead leg never confirms: no routing
  if (conn_ != 0xffff) {
    ble_gap_terminate(conn_, 0x13);  // remote user terminated (HCI 0x13)
    conn_ = 0xffff;
  }
  if (state_ == State::Scanning) ble_gap_disc_cancel();
  if (app_open_) {
    bridge_->on_link_closed();
    app_open_ = false;
  }
  bridge_->gate() = hg::copots::Gate{};  // every leg down; voice cannot leak
  conn_ = 0xffff;
  h_up_ = h_down_ = h_text_ = h_ctrl_ = 0;
  handles_found_ = subscribed_ = subscribed_done_ = 0;
  encrypted_ = authed_ = sas_shown_ = false;
  auth_tries_ = 0;  // per leg; auth_fails_ deliberately survives: two legs in a
                    // row with a mismatched RESP mean a stale bond, not a glitch
  memset(eph_priv_, 0, sizeof(eph_priv_));
  memset(pend_key_, 0, sizeof(pend_key_));  // the attempt dies with its leg
  have_pend_ = false;
  text_fr_.reset();
  ctrl_fr_.reset();
  deadline_ms_ = 0;
  // The pairing window deliberately SURVIVES a dropped leg: it is the user's
  // time-bounded request to bind, and a phone that disconnects mid-handshake
  // (or a leg the cube itself dropped for a stale bond) must not force the
  // user to walk to the menu again. The next leg sends a fresh HELLO and a
  // fresh code; only expiry, cancel, forget and `copots off` close the window.
  // sas_shown_ is cleared above, so a code typed for the dead leg cannot bind.
  if (state_ != State::Off && state_ != State::Idle) {
    state_ = State::Idle;
    next_dial_ms_ = now_ms() + backoff_;
    backoff_ = backoff_ < kBackoffCapMs / 2 ? backoff_ * 2 : kBackoffCapMs;
  }
}

void CoPhoneLink::on_link_event(const CopotsLinkEvent& e) {
  const uint32_t now = now_ms();
  // A foreign link generation: events of a leg that already dropped must not
  // act on the current one (kConnected re-arms conn_; legs are one at a time).
  if (conn_ != 0xffff && e.conn != 0xffff && e.conn != conn_) {
    ESP_LOGD(TAG, "stale event of leg %u dropped (generation %u)", e.conn,
             static_cast<unsigned>(generation_));
    return;
  }
  switch (e.kind) {
    case CopotsLinkEvent::kScanMatch:
      if (state_ == State::Scanning) {
        ble_gap_disc_cancel();
        dial(e);
      }
      break;
    case CopotsLinkEvent::kScanDone:
      if (state_ == State::Scanning) {
        state_ = State::Idle;
        // A bonded phone (or an open pairing window) is expected back at any
        // moment: restart at once, so scanning stays continuous and the pass
        // boundary only clears the controller. Without either, the backoff
        // paces the retries.
        if (bonded_ || pairing_) {
          next_dial_ms_ = now;
        } else {
          next_dial_ms_ = now + backoff_;
          backoff_ = backoff_ < kBackoffCapMs / 2 ? backoff_ * 2 : kBackoffCapMs;
        }
        ESP_LOGD(TAG, "scan pass closed (bonded %d, pairing %d): next dial in %" PRIu32 " ms",
                 static_cast<int>(bonded_), static_cast<int>(pairing_),
                 next_dial_ms_ > now ? next_dial_ms_ - now : 0);
      }
      break;
    case CopotsLinkEvent::kConnected:
      conn_ = e.a;
      state_ = State::Up;
      deadline_ms_ = now + kGattTimeoutMs;
      if (ble_gattc_exchange_mtu(conn_, mtu_cb, nullptr) != 0) drop_link("mtu start failed");
      break;
    case CopotsLinkEvent::kConnectFail: {
      char why[48];
      snprintf(why, sizeof(why), "connect failed (status %d)", e.a);
      drop_link(why);
      break;
    }
    case CopotsLinkEvent::kDisconnected: {
      char why[64];
      snprintf(why, sizeof(why), "disconnected: 0x%02x %s", e.a, hci_reason_name(e.a));
      drop_link(why);
      break;
    }
    case CopotsLinkEvent::kMtu:
      mtu_ = e.a >= 23 ? e.a : 23;
      ESP_LOGD(TAG, "mtu %u", mtu_);
      {
        ble_uuid_any_t u;
        uuid_from(kSvcUuid, u);
        if (ble_gattc_disc_svc_by_uuid(conn_, &u.u, svc_disc_cb, nullptr) != 0) drop_link("disc failed");
      }
      break;
    case CopotsLinkEvent::kService:
      if (ble_gattc_disc_all_chrs(conn_, e.a, e.b, chr_disc_cb, nullptr) != 0) drop_link("chr disc failed");
      break;
    case CopotsLinkEvent::kChar: {
      uint16_t* handle = nullptr;
      if (memcmp(e.uuid, kUpUuid, sizeof(e.uuid)) == 0) handle = &h_up_;
      else if (memcmp(e.uuid, kDownUuid, sizeof(e.uuid)) == 0) handle = &h_down_;
      else if (memcmp(e.uuid, kTextUuid, sizeof(e.uuid)) == 0) handle = &h_text_;
      else if (memcmp(e.uuid, kCtrlUuid, sizeof(e.uuid)) == 0) handle = &h_ctrl_;
      if (handle && *handle == 0 && e.b != 0) {
        *handle = e.b;
        ++handles_found_;
      }
      break;
    }
    case CopotsLinkEvent::kCharDone:
      if (e.a != BLE_HS_EDONE || handles_found_ != 4) {
        drop_link("no chars");
        break;
      }
      // Subscribe to AUDIO_DOWN, TEXT and CTRL (the phone's server notifies
      // through these CCCDs; AUDIO_UP is written, never subscribed).
      subscribed_done_ = 3;
      for (const uint16_t h : {h_down_, h_text_, h_ctrl_}) {
        const uint8_t cccd[2] = {0x01, 0x00};  // notifications
        if (ble_gattc_write_flat(conn_, static_cast<uint16_t>(h + 1), cccd, sizeof(cccd), cccd_cb,
                                 nullptr) != 0) {
          drop_link("cccd refused");
          return;
        }
      }
      deadline_ms_ = now + kGattTimeoutMs;
      break;
    case CopotsLinkEvent::kCccdDone:
      if (e.a != 0) {
        drop_link("cccd failed");
        break;
      }
      if (++subscribed_ == subscribed_done_) {
        if (encrypted_) {  // a persisted bond restored the link: nothing left to negotiate
          begin_session();
          break;
        }
        deadline_ms_ = now + kSecureTimeoutMs;
        if (ble_gap_security_initiate(conn_) != 0) drop_link("security failed");
      }
      break;
    case CopotsLinkEvent::kEncrypted:
      // A persisted bond restores encryption on connect, i.e. BEFORE the
      // service discovery ran. The session may start only once both halves
      // are in place: the link authenticated and the four handles subscribed
      // (h_ctrl_ is 0 until then — a CHAL written to handle 0 fails).
      encrypted_ = true;
      if (subscribed_done_ != 0 && subscribed_ == subscribed_done_) begin_session();
      break;
    case CopotsLinkEvent::kEncFailed: {
      // A stale peer bond (the phone forgot us, or its keys no longer match)
      // must not loop forever: drop the SMP record so the next leg pairs from
      // scratch. The app-level CHAL still proves which phone this is.
      ble_gap_conn_desc d;
      if (conn_ != 0xffff && ble_gap_conn_find(conn_, &d) == 0) {
        ble_store_util_delete_peer(&d.peer_id_addr);
      }
      drop_link("encryption failed");
      break;
    }
    case CopotsLinkEvent::kWriteDone:
      // The completion of a with-response write, identified by its cb_arg
      // tag (see write_cb): a TEXT/CTRL chunk queued before the tail can
      // complete after tail_write_ is armed, and its completion must not
      // confirm the tail — only the tagged tail procedure's own response is
      // the delivery proof the bridge needs before STOP.
      if (e.b != 0) {
        if (!tail_write_) break;  // stale tail completion (settled or dead leg): never routes
        tail_write_ = false;
        const bool ok = e.a == 0;
        if (!ok) drop_link("tail write failed");
        bridge_->on_tail_delivered(ok);
        break;
      }
      // A TEXT/CTRL chunk completion: a real refusal means the phone never
      // took the bytes — the leg is done (its own response follows, tagged,
      // and is ignored once tail_write_ is cleared by the drop).
      if (e.a != 0) drop_link("write failed");
      break;
  }
}

void CoPhoneLink::begin_session() {
  // An open pairing window means the user asked to bind (or re-bind) from the
  // device menu: pairing wins over a stored bond. Sending CHAL to a phone that
  // is sitting on its pairing screen only yields a mismatched RESP and a drop,
  // and the code never appears — the bond is replaced once ACCEPT lands.
  if (pairing_) {
    send_hello();
    deadline_ms_ = now_ms() + kAuthTimeoutMs;
  } else if (bonded_) {
    send_chal();
    deadline_ms_ = now_ms() + kAuthTimeoutMs;
  } else {
    drop_link("no bond, no pairing");
  }
}

void CoPhoneLink::send_chal() {
  ++auth_tries_;
  esp_fill_random(chal_, sizeof(chal_));
  uint8_t buf[17];
  buf[0] = hg::copots::kAuthChal;
  memcpy(buf + 1, chal_, sizeof(chal_));
  if (!write_framed(h_ctrl_, buf, sizeof(buf))) {
    drop_link("chal write failed");
    return;
  }
  ESP_LOGD(TAG, "auth challenge sent (try %u)", auth_tries_);
}

void CoPhoneLink::send_hello() {
  // HELLO = ephemPub32 || nodeId8 (wire-contract §5). The scalar is wiped as
  // soon as the REPLY lands: a duplicated reply must not re-derive.
  esp_fill_random(eph_priv_, sizeof(eph_priv_));
  uint8_t pub[32];
  X25519::publicKey(pub, eph_priv_);
  uint8_t buf[41];
  buf[0] = hg::copots::kPairHello;
  memcpy(buf + 1, pub, 32);
  memcpy(buf + 33, node_id_, 8);
  if (!write_framed(h_ctrl_, buf, sizeof(buf))) {
    drop_link("hello write failed");
    return;
  }
  ESP_LOGI(TAG, "pairing hello sent");
}

// ---------------------------------------------------------------------------
// Inbound frames (app thread)

void CoPhoneLink::on_rx(const uint8_t* data, size_t len) {
  if (len < 3 || conn_ == 0xffff) return;
  const uint8_t which = data[0];
  const uint16_t conn = static_cast<uint16_t>(data[1] | (data[2] << 8));
  if (conn != conn_) return;  // traffic of a dead leg (foreign generation) never crosses
  data += 3;
  len -= 3;
  if (which == kRxAudio) {
    bridge_->on_link_audio(data, len);  // one whole Opus packet, no framing
    return;
  }
  if (which == kRxText) {
    std::vector<uint8_t> frame;
    if (text_fr_.feed(data, len, frame)) bridge_->on_link_text(
        std::string_view(reinterpret_cast<const char*>(frame.data()), frame.size()));
    return;
  }
  std::vector<uint8_t> frame;
  if (ctrl_fr_.feed(data, len, frame)) on_ctrl_frame(frame.data(), frame.size());
}

void CoPhoneLink::on_ctrl_frame(const uint8_t* p, size_t len) {
  if (len < 1) return;
  const uint8_t op = p[0];
  const size_t n = len - 1;
  const uint32_t now = now_ms();
  ESP_LOGD(TAG, "ctrl rx op=0x%02x len=%u", op, static_cast<unsigned>(n));

  if (op == hg::copots::kPing) {
    const uint8_t pong[1] = {hg::copots::kPong};
    write_framed(h_ctrl_, pong, sizeof(pong));
    return;
  }
  if (op == hg::copots::kTime) {
    // <u32 epoch LE><i16 minutesEast LE>. The status byte says whether the
    // clock took it, so a refusal is visible instead of silent.
    bool took = false;
    if (n >= 6 && on_time) {
      const uint32_t epoch = static_cast<uint32_t>(p[1]) | (static_cast<uint32_t>(p[2]) << 8) |
                             (static_cast<uint32_t>(p[3]) << 16) | (static_cast<uint32_t>(p[4]) << 24);
      const auto raw = static_cast<uint16_t>(p[5] | (p[6] << 8));
      took = on_time(epoch, static_cast<int16_t>(raw));
    }
    const uint8_t ack[2] = {hg::copots::kTimeAck, static_cast<uint8_t>(took ? 0 : 1)};
    write_framed(h_ctrl_, ack, sizeof(ack));
    return;
  }
  if (op == hg::copots::kAuthResp && auth_tries_ > 0 && n >= 32) {
    // RESP = hmac16 || phoneNonce16 (wire-contract §6): the proof binds our
    // challenge and the phone's fresh nonce. Two mismatches drop the bond.
    hg::copots::AuthKeys keys;
    hg::copots::auth_keys(pair_key_, keys);
    if (!hg::copots::auth_check_resp(keys, chal_, p + 1)) {
      ++auth_fails_;
      if (bonded_ && auth_fails_ >= 2) {
        // The phone no longer holds our pairKey (it was re-bound elsewhere, or
        // its settings were cleared). Keeping the dead bond loops forever, so
        // drop it and open the pairing window: the next leg sends HELLO, the
        // screen shows a code and the phone binds fresh.
        ESP_LOGW(TAG, "auth mismatch twice: bond dropped, pairing window opened");
        clear_bond();
        drop_link("auth mismatch, re-pair");  // closes the window on the way out
        start_pairing();                      // ... so it is opened after the drop
        return;
      }
      drop_link("auth mismatch");
      return;
    }
    auth_fails_ = 0;
    uint8_t ok[16];
    hg::copots::auth_ok_code(keys, p + 17, phone_id_, ok);
    uint8_t buf[17];
    buf[0] = hg::copots::kAuthOk;
    memcpy(buf + 1, ok, sizeof(ok));
    if (!write_framed(h_ctrl_, buf, sizeof(buf))) {
      drop_link("ok write failed");
      return;
    }
    // The gate opens on what this exchange actually proved — never unconditionally:
    // - `encrypted_` is only true after an authenticated ENC_CHANGE (kEncrypted);
    // - passing RESP proves the peer holds the key schedule of the CURRENT
    //   bonded pairKey, whose salt binds (node, phoneId) — that is the stable-ID
    //   and generation proof the v2 wire can carry. The wire announces neither
    //   an explicit epoch nor the phoneId here; those stay open contract
    //   questions (proposal §9.5/§9.6) and the fields below mean exactly this
    //   transitive proof, nothing more.
    hg::copots::Gate& gate = bridge_->gate();
    gate.bonded = bonded_;
    gate.authed = true;
    gate.epoch_current = bonded_;  // the current bond IS the pairing generation in v2
    gate.phone_id_ok = bonded_;    // proven transitively by RESP over the bonded pairKey
    authed_ = true;
    bridge_->on_link_open(encrypted_);
    if (bridge_->gate().link_secure()) {
      app_open_ = true;
      state_ = State::Ready;
      deadline_ms_ = 0;
      backoff_ = kBackoffBaseMs;  // a completed session resets the backoff
      // The phone may have imposed its own parameters on the dial. Audio needs
      // 15-30 ms and a 4 s supervision window; a longer interval stutters and a
      // short timeout drops the leg on any hiccup, so ask once here.
      {
        ble_gap_conn_desc d;
        if (ble_gap_conn_find(conn_, &d) == 0 &&
            (d.conn_itvl < 12 || d.conn_itvl > 24 || d.supervision_timeout < 400)) {
          ble_gap_upd_params p{};
          p.itvl_min = 12;
          p.itvl_max = 24;
          p.latency = 0;
          p.supervision_timeout = 400;
          const int rc = ble_gap_update_params(conn_, &p);
          ESP_LOGI(TAG, "link params were itvl %u supervision %u: update %s (%d)", d.conn_itvl,
                   d.supervision_timeout, rc == 0 ? "requested" : "refused", rc);
        }
      }
      ESP_LOGI(TAG, "gate open: phoneId %02x%02x%02x%02x%02x%02x", phone_id_[0], phone_id_[1],
               phone_id_[2], phone_id_[3], phone_id_[4], phone_id_[5]);
      publish_status();
    } else {
      drop_link("gate stayed closed");
    }
    return;
  }
  if (op == hg::copots::kPairReply && pairing_ && !sas_shown_ && n >= 38) {
    // REPLY = ephemPub32 || phoneId6. One-shot: the scalar is consumed here.
    //
    // A different phoneId in an OPEN window is a re-bind, not an intruder. The
    // window only ever opens from the device menu (or after the bond was
    // already dropped for a failed auth), so its presence IS the user's consent
    // — that is exactly what begin_session() promises: "pairing wins over a
    // stored bond". Refusing here made a phone that reinstalled the app (new
    // phoneId, same owner) unable to bind ever again: every leg ended on
    // "stranger's phoneId" and the only way out was `forget-key` over USB.
    // The old bond is not touched until ACCEPT proves the new code, and an
    // abandoned handshake leaves it in place.
    if (bonded_ && memcmp(p + 33, phone_id_, sizeof(phone_id_)) != 0) {
      ESP_LOGW(TAG, "pairing phoneId %02x%02x%02x%02x%02x%02x replaces the bonded one on ACCEPT",
               p[33], p[34], p[35], p[36], p[37], p[38]);
    }
    memcpy(pend_pid_, p + 33, sizeof(pend_pid_));
    if (!hg::copots::pair_derive(eph_priv_, p + 1, node_id_, pend_pid_, pend_key_)) {
      memset(eph_priv_, 0, sizeof(eph_priv_));
      have_pend_ = false;
      drop_link("bad ephemeral key");
      return;
    }
    memset(eph_priv_, 0, sizeof(eph_priv_));
    have_pend_ = true;
    const uint32_t sas = hg::copots::pair_sas(pend_key_);
    char code[7];
    snprintf(code, sizeof(code), "%06" PRIu32, sas);
    sas_shown_ = true;
    deadline_ms_ = now + kPairWindowMs;
    if (on_pair_code) on_pair_code(code);  // the D3 pairing screen shows it
    return;
  }
  if (op == hg::copots::kPairAccept && pairing_ && sas_shown_ && n == 16) {
    // ACCEPT = phoneId6 || code6 || hmac4 (wire-contract §5). The hmac proves
    // the code was typed from OUR SAS by the pairKey holder.
    if (!have_pend_ || !hg::copots::pair_check_accept(pend_key_, node_id_, pend_pid_, p + 1)) {
      ESP_LOGW(TAG, "pairing confirm rejected (wrong code or hmac)");
      return;  // stay in the window: the user may type again
    }
    // The pending attempt becomes the bond only now — a window that ends
    // without ACCEPT leaves whatever was bonded before exactly as it was.
    memcpy(pair_key_, pend_key_, sizeof(pair_key_));
    memcpy(phone_id_, pend_pid_, sizeof(phone_id_));
    memset(pend_key_, 0, sizeof(pend_key_));
    have_pend_ = false;
    save_bond();
    pairing_ = false;
    const uint8_t ack[7] = {hg::copots::kPairAccept, phone_id_[0], phone_id_[1], phone_id_[2],
                            phone_id_[3], phone_id_[4], phone_id_[5]};
    write_framed(h_ctrl_, ack, sizeof(ack));  // the phone marks itself connected
    ESP_LOGI(TAG, "paired: bond saved, authenticating");
    send_chal();
    deadline_ms_ = now + kAuthTimeoutMs;
    return;
  }
  // Dialog opcodes the phone may send have no cube-side route here; the
  // bridge speaks TEXT and AUDIO only.
}

// ---------------------------------------------------------------------------
// Outbound writes (App thread, behind the bridge's gate)

bool CoPhoneLink::gatt_write_flat(uint16_t handle, const uint8_t* data, uint16_t len) {
  // TEXT/CTRL always with response (wire §3): a write without it vanished on
  // characteristics that lack WRITE_NO_RESPONSE. The return is queue acceptance —
  // the procedure started — never a delivery claim; the completion posts
  // kWriteDone untagged (a refusal drops the link), never into the CCCD
  // accounting and never into the tail branch.
  return ble_gattc_write_flat(conn_, handle, data, len, write_cb, nullptr) == 0;
}

bool CoPhoneLink::write_framed(uint16_t handle, const uint8_t* payload, size_t len) {
  if (!linked()) return false;
  return hg::copots::Framer::send_chunks(payload, len, mtu_,
                                         [this, handle](const uint8_t* c, size_t n) {
                                           return gatt_write_flat(handle, c, static_cast<uint16_t>(n));
                                         });
}

bool CoPhoneLink::write_ctrl(uint8_t opcode, const uint8_t* payload, size_t len) {
  uint8_t buf[129];
  if (len > sizeof(buf) - 1) return false;
  buf[0] = opcode;
  memcpy(buf + 1, payload, len);
  return write_framed(h_ctrl_, buf, len + 1);
}

bool CoPhoneLink::write_text(std::string_view payload) {
  if (payload.size() > hg::copots::Framer::kTextCap) return false;
  return write_framed(h_text_, reinterpret_cast<const uint8_t*>(payload.data()), payload.size());
}

bool CoPhoneLink::write_audio(const uint8_t* packet, size_t len) {
  if (!linked()) return false;
  // The AUDIO slot (contract proposal §5) and the ATT capacity in one check:
  // a whole packet that would not fit a single write is rejected BEFORE the
  // write (the stack sends an oversized write command without refusing it),
  // so a truncated packet can never be queued, let alone acknowledged — and
  // audio.end then cancels the utterance with ABORT instead of a STOP over a
  // lost tail.
  if (len > 200 || len > hg::copots::Framer::write_capacity(mtu_)) return false;
  // AUDIO_UP mid-utterance: write command first, one retry with response
  // (wire-contract §3). Only the utterance's tail is confirmed (below).
  int rc = ble_gattc_write_no_rsp_flat(conn_, h_up_, packet, static_cast<uint16_t>(len));
  if (rc != 0) rc = ble_gattc_write_flat(conn_, h_up_, packet, static_cast<uint16_t>(len), nullptr, nullptr);
  return rc == 0;
}

bool CoPhoneLink::write_audio_tail(const uint8_t* packet, size_t len) {
  // The same whole-packet budget as write_audio, checked before the flag is
  // armed: a rejected tail never sticks tail_write_ and never produces a
  // STOP — the bridge cancels the utterance with ABORT.
  if (!linked() || len > 200 || len > hg::copots::Framer::write_capacity(mtu_)) return false;
  // The utterance's tail goes WITH RESPONSE only: the phone must acknowledge
  // the last chunk before the bridge sends STOP. The procedure is tagged
  // (&kTailWriteTag, routed by write_cb): only its own completion arrives as
  // a tagged kWriteDone and routes to on_tail_delivered().
  tail_write_ = true;
  const int rc =
      ble_gattc_write_flat(conn_, h_up_, packet, static_cast<uint16_t>(len), write_cb, &kTailWriteTag);
  if (rc != 0) {
    // Start failed (e.g. ENOMEM): no tagged completion will ever come — a
    // stuck flag would swallow a foreign completion and tear a healthy leg.
    tail_write_ = false;
    return false;
  }
  return true;
}

}  // namespace hgp

#endif  // CONFIG_BT_NIMBLE_ENABLED && (CONFIG_HG_BOARD_XIAOZHI_CUBE_154 || CONFIG_HG_BOARD_LCDWIKI_ES3C28P)
