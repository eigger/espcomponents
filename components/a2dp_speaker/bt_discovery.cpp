#include "bt_discovery.h"

#ifdef USE_ESP32

#include <algorithm>
#include <cstring>
#include <utility>
#include <esp_timer.h>

namespace esphome::a2dp_speaker {
namespace {
constexpr size_t MAX_NAME_BYTES = ESP_BT_GAP_MAX_BDNAME_LEN;
// Allow inquiry to finish and the stack to resolve remote names before timing out.
constexpr uint64_t NAME_RESOLUTION_GRACE_MS = 5000;
constexpr uint64_t DRAIN_TIMEOUT_MS = 5000;

uint64_t now_ms() {
  return static_cast<uint64_t>(esp_timer_get_time() / 1000);
}

bool is_audio_cod(const esp_bt_gap_dev_prop_t &prop) {
  if (prop.type != ESP_BT_GAP_DEV_PROP_COD || prop.val == nullptr || prop.len < static_cast<int>(sizeof(uint32_t)))
    return false;
  uint32_t cod;
  std::memcpy(&cod, prop.val, sizeof(cod));
  // Rendering service or Audio/Video major device class.
  return (cod & (1U << 18)) != 0 || ((cod >> 8) & 0x1F) == 4;
}

// Copy only complete, valid UTF-8 sequences. Invalid bytes are discarded.
std::string clean_name(const uint8_t *data, size_t len) {
  std::string out;
  len = std::min(len, MAX_NAME_BYTES);
  for (size_t i = 0; i < len && data[i] != 0;) {
    uint8_t c = data[i];
    size_t n =
        c < 0x80 ? 1 : (c >= 0xC2 && c <= 0xDF ? 2 : (c >= 0xE0 && c <= 0xEF ? 3 : (c >= 0xF0 && c <= 0xF4 ? 4 : 0)));
    if (n == 0 || i + n > len) {
      ++i;
      continue;
    }
    bool valid = true;
    for (size_t j = 1; j < n; ++j) valid &= (data[i + j] & 0xC0) == 0x80;
    if (n == 3)
      valid &= !(c == 0xE0 && data[i + 1] < 0xA0) && !(c == 0xED && data[i + 1] >= 0xA0);
    if (n == 4)
      valid &= !(c == 0xF0 && data[i + 1] < 0x90) && !(c == 0xF4 && data[i + 1] >= 0x90);
    if (!valid) {
      ++i;
      continue;
    }
    if (n != 1 || c >= 0x20)
      out.append(reinterpret_cast<const char *>(data + i), n);
    i += n;
  }
  return out;
}
}  // namespace

BtDiscovery::~BtDiscovery() {
  if (this->mutex_ != nullptr)
    vSemaphoreDelete(this->mutex_);
}

bool BtDiscovery::setup(uint8_t max_devices) {
  if (max_devices == 0 || this->mutex_ != nullptr)
    return false;
  this->mutex_ = xSemaphoreCreateMutex();
  if (this->mutex_ == nullptr)
    return false;
  this->max_devices_ = max_devices;
  return true;
}

bool BtDiscovery::start(uint32_t duration_ms, std::vector<uint64_t> excluded) {
  if (this->mutex_ == nullptr || duration_ms == 0)
    return false;
  xSemaphoreTake(this->mutex_, portMAX_DELAY);
  if (this->draining_ && now_ms() >= this->drain_deadline_ms_)
    this->draining_ = false;
  if (this->active_ || this->draining_ || this->finished_) {
    xSemaphoreGive(this->mutex_);
    return false;
  }
  this->candidates_.clear();
  this->results_.clear();
  this->excluded_ = std::move(excluded);
  this->active_ = true;
  this->started_ = false;
  this->stop_seen_ = false;
  uint8_t units = static_cast<uint8_t>(std::min<uint64_t>(48, (static_cast<uint64_t>(duration_ms) + 1279) / 1280));
  this->deadline_ms_ = now_ms() + std::max<uint64_t>(duration_ms, units * 1280ULL) + NAME_RESOLUTION_GRACE_MS;
  xSemaphoreGive(this->mutex_);
  if (esp_bt_gap_start_discovery(ESP_BT_INQ_MODE_GENERAL_INQUIRY, units, 0) != ESP_OK) {
    xSemaphoreTake(this->mutex_, portMAX_DELAY);
    this->active_ = false;
    xSemaphoreGive(this->mutex_);
    return false;
  }
  return true;
}

void BtDiscovery::cancel() {
  this->cancel_(true);
}

void BtDiscovery::cancel_(bool discard_results) {
  if (this->mutex_ == nullptr)
    return;
  xSemaphoreTake(this->mutex_, portMAX_DELAY);
  bool cancel = this->active_;
  if (cancel) {
    if (discard_results)
      this->candidates_.clear();
    this->active_ = false;
    this->finished_ = true;
    this->draining_ = true;
    this->after_cancel_ = true;
    this->drain_deadline_ms_ = now_ms() + DRAIN_TIMEOUT_MS;
  }
  xSemaphoreGive(this->mutex_);
  if (cancel && esp_bt_gap_cancel_discovery() != ESP_OK) {
    xSemaphoreTake(this->mutex_, portMAX_DELAY);
    this->draining_ = false;
    xSemaphoreGive(this->mutex_);
  }
}

bool BtDiscovery::active() const {
  if (this->mutex_ == nullptr)
    return false;
  xSemaphoreTake(this->mutex_, portMAX_DELAY);
  bool active = this->active_;
  xSemaphoreGive(this->mutex_);
  return active;
}

void BtDiscovery::gap_event(esp_bt_gap_cb_event_t event, esp_bt_gap_cb_param_t *param) {
  if (this->mutex_ == nullptr || param == nullptr)
    return;
  xSemaphoreTake(this->mutex_, portMAX_DELAY);
  if (event == ESP_BT_GAP_DISC_STATE_CHANGED_EVT && param->disc_st_chg.state == ESP_BT_GAP_DISCOVERY_STARTED) {
    if (this->active_)
      this->started_ = true;
  } else if (event == ESP_BT_GAP_DISC_STATE_CHANGED_EVT && param->disc_st_chg.state == ESP_BT_GAP_DISCOVERY_STOPPED) {
    this->draining_ = false;
    // IDF may emit two STOPPED events on cancellation, neither tagged with an
    // inquiry ID. Keep the entire name-resolution window on the next scan.
    if (this->active_ && this->started_) {
      this->stop_seen_ = true;
      if (!this->after_cancel_) {
        this->active_ = false;
        this->finished_ = true;
      }
    }
  } else if (event == ESP_BT_GAP_DISC_RES_EVT && this->active_ && param->disc_res.prop != nullptr) {
    uint64_t mac = 0;
    for (uint8_t byte : param->disc_res.bda) mac = (mac << 8) | byte;
    if (std::find(this->excluded_.begin(), this->excluded_.end(), mac) != this->excluded_.end()) {
      xSemaphoreGive(this->mutex_);
      return;
    }
    auto it = std::find_if(this->candidates_.begin(), this->candidates_.end(),
                           [mac](const Candidate &c) { return c.mac == mac; });
    // Do not let unrelated inquiry results consume every slot when a known
    // audio device appears later in the scan.
    if (it == this->candidates_.end() && this->candidates_.size() >= this->max_devices_) {
      bool incoming_audio = false;
      for (int i = 0; i < param->disc_res.num_prop; ++i) {
        incoming_audio |= is_audio_cod(param->disc_res.prop[i]);
      }
      if (incoming_audio) {
        auto victim = std::find_if(this->candidates_.begin(), this->candidates_.end(),
                                   [](const Candidate &c) { return !c.audio; });
        if (victim != this->candidates_.end())
          this->candidates_.erase(victim);
      }
      it = this->candidates_.end();
    }
    if (it == this->candidates_.end() && this->candidates_.size() < this->max_devices_) {
      this->candidates_.push_back({mac, "", 0, false});
      it = this->candidates_.end() - 1;
    }
    if (it != this->candidates_.end()) {
      auto set_name = [&it](const uint8_t *data, size_t len, uint8_t quality) {
        if (quality < it->name_quality)
          return;
        auto name = clean_name(data, len);
        if (!name.empty() && (quality > it->name_quality || name.size() > it->name.size())) {
          it->name = std::move(name);
          it->name_quality = quality;
        }
      };
      for (int i = 0; i < param->disc_res.num_prop; ++i) {
        const auto &prop = param->disc_res.prop[i];
        if (prop.val == nullptr || prop.len <= 0)
          continue;
        const auto *bytes = static_cast<const uint8_t *>(prop.val);
        if (prop.type == ESP_BT_GAP_DEV_PROP_COD && prop.len >= static_cast<int>(sizeof(uint32_t))) {
          it->audio |= is_audio_cod(prop);
        } else if (prop.type == ESP_BT_GAP_DEV_PROP_BDNAME) {
          set_name(bytes, prop.len, 2);
        } else if (prop.type == ESP_BT_GAP_DEV_PROP_EIR) {
          size_t len = std::min<size_t>(prop.len, ESP_BT_GAP_EIR_DATA_LEN);
          for (size_t pos = 0; pos < len;) {
            size_t field_len = bytes[pos];
            if (field_len == 0 || field_len > len - pos - 1)
              break;
            uint8_t type = bytes[pos + 1];
            if (type == ESP_BT_EIR_TYPE_CMPL_LOCAL_NAME || type == ESP_BT_EIR_TYPE_SHORT_LOCAL_NAME)
              set_name(bytes + pos + 2, field_len - 1, type == ESP_BT_EIR_TYPE_CMPL_LOCAL_NAME ? 2 : 1);
            pos += field_len + 1;
          }
        }
      }
    }
  }
  xSemaphoreGive(this->mutex_);
}

bool BtDiscovery::poll() {
  if (this->mutex_ == nullptr)
    return false;
  xSemaphoreTake(this->mutex_, portMAX_DELAY);
  if (this->active_ && now_ms() >= this->deadline_ms_) {
    if (this->stop_seen_) {
      this->after_cancel_ = false;
      this->active_ = false;
      this->finished_ = true;
    } else {
      xSemaphoreGive(this->mutex_);
      this->cancel_(false);
      xSemaphoreTake(this->mutex_, portMAX_DELAY);
    }
  }
  if (this->draining_ && now_ms() >= this->drain_deadline_ms_)
    this->draining_ = false;
  if (!this->finished_) {
    xSemaphoreGive(this->mutex_);
    return false;
  }
  this->results_.clear();
  for (const auto &candidate : this->candidates_)
    if (candidate.audio)
      this->results_.push_back({candidate.mac, candidate.name.empty() ? "Unnamed" : candidate.name});
  this->finished_ = false;
  xSemaphoreGive(this->mutex_);
  return true;
}

}  // namespace esphome::a2dp_speaker
#endif
