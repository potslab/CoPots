// Wall time for the gadget, with no network in the path. The RTC (a PCF85063 or
// an RX8130CE) seeds the system clock at boot; it holds UTC and the conversion
// uses days-from-civil, never mktime, which would apply the local timezone.
// After that the phone is the only live source: it pushes its own clock over
// the CoPhone link (CTRL kTime), which lands here through set_from_phone().
// The `timezone` setting is a POSIX TZ string applied through TZ + tzset();
// set_from_phone() derives it from the phone's own offset, so the header clock
// reads exactly what the phone reads.
#include "port.hpp"  // first: pulls in FreeRTOS.h ahead of task.h/queue.h

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include "esp_log.h"

namespace hgp {
namespace {

const char* TAG = "hg.time";

// Anything before 2025-01-01 is a clock that was never set: a bare ESP32 boots
// to 1970 and an RTC can come up blank.
constexpr uint32_t kEpochFloor = 1735689600u;

// POSIX TZ wants the offset that turns local time into UTC, so a zone east of
// Greenwich carries a minus sign: +180 -> "POTS-3", -300 -> "POTS5", +330 ->
// "POTS-5:30". A name of letters is required; the offset is what matters.
void tz_from_offset(int16_t minutes_east, char* out, size_t n) {
  const int m = minutes_east < 0 ? -minutes_east : minutes_east;
  const int h = m / 60, mm = m % 60;
  const char* sign = minutes_east < 0 ? "" : "-";
  if (mm) std::snprintf(out, n, "POTS%s%d:%02d", sign, h, mm);
  else std::snprintf(out, n, "POTS%s%d", sign, h);
}

}  // namespace

void TimePort::begin(const RtcConfig& cfg, i2c_master_bus_handle_t bus, hg::Storage& storage) {
  storage_ = &storage;
  bool seeded = false;
  if (bus && cfg.enabled) {
    if (i2c_master_probe(bus, cfg.addr, 50) == ESP_OK) {
      i2c_device_config_t dev = {};
      dev.dev_addr_length = I2C_ADDR_BIT_LEN_7;
      dev.device_address = cfg.addr;
      dev.scl_speed_hz = 400000;
      if (i2c_master_bus_add_device(bus, &dev, &dev_) == ESP_OK) {
        const auto read = [this](uint8_t reg, uint8_t* data, size_t size) {
          return i2c_master_transmit_receive(dev_, &reg, 1, data, size, 50) == ESP_OK;
        };
        const auto write = [this](uint8_t reg, const uint8_t* data, size_t size) {
          uint8_t buf[8];  // register address + the 7-byte time table
          if (size > sizeof(buf) - 1) return false;
          buf[0] = reg;
          for (size_t i = 0; i < size; ++i) buf[i + 1] = data[i];
          return i2c_master_transmit(dev_, buf, size + 1, 50) == ESP_OK;
        };
        if (cfg.chip == RtcChip::Rx8130) rx8130_ = std::make_unique<hg::Rx8130>(read, write);
        else chip_ = std::make_unique<hg::Pcf85063>(read, write);
        hg::WallTime utc{};
        if (read_rtc(utc)) {
          const int64_t secs = hg::days_from_civil(utc.year, utc.month, utc.day) * 86400 +
                               utc.hour * 3600 + utc.minute * 60 + utc.second;
          const struct timeval tv{static_cast<time_t>(secs), 0};
          settimeofday(&tv, nullptr);
          seeded = true;
          ESP_LOGI(TAG, "clock seeded from the RTC (UTC %04u-%02u-%02u %02u:%02u:%02u)", utc.year, utc.month,
                   utc.day, utc.hour, utc.minute, utc.second);
        } else {
          ESP_LOGW(TAG, "the RTC answers but its time is invalid (backup power lost?); using the last phone time");
        }
      }
    } else {
      ESP_LOGW(TAG, "no RTC at 0x%02x; using the last phone time", cfg.addr);
    }
  }
  // No RTC (the cube has none) or a blank one: the last epoch the phone sent is
  // better than 1970, even if the cube has been off since.
  if (!seeded) {
    auto stored = storage.get("clock_utc");
    if (stored) {
      const uint32_t epoch = static_cast<uint32_t>(std::strtoul(stored->c_str(), nullptr, 10));
      if (epoch >= kEpochFloor) {
        const struct timeval tv{static_cast<time_t>(epoch), 0};
        settimeofday(&tv, nullptr);
        ESP_LOGI(TAG, "clock restored from the last phone sync (UTC %lu, may be stale)",
                 static_cast<unsigned long>(epoch));
      }
    }
  }
  apply_timezone(storage);
}

void TimePort::apply_timezone(hg::Storage& storage) {
  auto stored = storage.get("timezone");
  // Europe/Moscow (UTC+3, no DST since 2014). A stored `timezone` setting wins;
  // the default used to be UTC0, which put the header clock three hours behind.
  const std::string tz = stored && !stored->empty() ? *stored : "MSK-3";
  setenv("TZ", tz.c_str(), 1);
  tzset();
  ESP_LOGI(TAG, "timezone %s", tz.c_str());
}

bool TimePort::set_from_phone(uint32_t epoch, int16_t minutes_east) {
  if (epoch < kEpochFloor) {
    ESP_LOGW(TAG, "phone sent epoch %lu; too early to be real, ignored", static_cast<unsigned long>(epoch));
    return false;
  }
  if (minutes_east < -14 * 60 || minutes_east > 14 * 60) {
    ESP_LOGW(TAG, "phone sent offset %d min; out of range, ignored", static_cast<int>(minutes_east));
    return false;
  }
  const struct timeval tv{static_cast<time_t>(epoch), 0};
  settimeofday(&tv, nullptr);
  // The phone's offset becomes the zone: the cube has to read what the phone
  // reads, whatever the settings screen says.
  char tz[16];
  tz_from_offset(minutes_east, tz, sizeof tz);
  setenv("TZ", tz, 1);
  tzset();
  if (storage_) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "%lu", static_cast<unsigned long>(epoch));
    storage_->set("clock_utc", buf);
    storage_->set("timezone", tz);
  }
  ESP_LOGI(TAG, "clock set from the phone (UTC %lu, offset %d min)", static_cast<unsigned long>(epoch),
           static_cast<int>(minutes_east));
  events::post(EventType::TimeSynced);
  return true;
}

void TimePort::on_synced() {
  synced_ = true;
  if (!rtc_ready()) return;
  const time_t now = time(nullptr);
  struct tm utc{};
  if (!gmtime_r(&now, &utc)) return;
  hg::WallTime w;
  w.year = static_cast<uint16_t>(utc.tm_year + 1900);
  w.month = static_cast<uint8_t>(utc.tm_mon + 1);
  w.day = static_cast<uint8_t>(utc.tm_mday);
  w.weekday = static_cast<uint8_t>(utc.tm_wday);
  w.hour = static_cast<uint8_t>(utc.tm_hour);
  w.minute = static_cast<uint8_t>(utc.tm_min);
  w.second = static_cast<uint8_t>(utc.tm_sec);
  if (write_rtc(w)) ESP_LOGI(TAG, "RTC set from the phone's time");
  else ESP_LOGW(TAG, "writing the RTC failed");
}

hg::json::Value TimePort::diag() const {
  hg::json::Value t = hg::json::Value::object();
  hg::WallTime w{};
  const bool valid = local_wall_time(w);
  t.set("valid", valid).set("synced", synced_);
  if (valid) {
    const time_t now = time(nullptr);
    struct tm utc{};
    if (gmtime_r(&now, &utc)) {
      char buf[24];
      std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &utc);
      t.set("utc", buf);
    }
  }
  return t;
}

}  // namespace hgp
