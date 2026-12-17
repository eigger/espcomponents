#include "a2dp_speaker.h"

#ifdef USE_ESP32
#include <algorithm>
#include <cstdio>

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome::a2dp_speaker {

#ifdef USE_A2DP_SPEAKER_SELECT
static const char *const TAG = "a2dp_speaker.devices";

void DeviceSelect::refresh(std::vector<std::string> options, const std::string &selected) {
  if (this->labels_ != options) {
    this->labels_ = std::move(options);
    FixedVector<const char *> pointers;
    pointers.init(this->labels_.size());
    for (const auto &label : this->labels_) pointers.push_back(label.c_str());
    this->traits.set_options(pointers);
  }
  this->publish_state(selected);
}

void DeviceSelect::control(const std::string &value) {
  this->parent_->select_device(value);
}

void A2DPSpeaker::refresh_devices_() {
  auto options = this->devices_.options();
  options.emplace_back("(none)");
  // The native API sends options at entity listing time. These two commands also work
  // in clients that still have the list from before a scan.
  if (this->scan_duration_) {
    options.emplace_back("(selected)");
    options.emplace_back("(next)");
    options.emplace_back("(choose)");
  }
  std::string state = "(none)";
  if (this->selected_)
    state = this->devices_.is_manual(this->selected_) ? this->devices_.label(this->selected_) : "(selected)";
  this->device_select_->refresh(std::move(options), state);
}

void A2DPSpeaker::preview_(uint64_t mac) {
  this->preview_mac_ = mac;
#ifdef USE_A2DP_SPEAKER_TEXT_SENSOR
  if (this->scan_preview_ != nullptr)
    this->scan_preview_->publish_state(mac ? this->devices_.label(mac) : "(none)");
#endif
}

void A2DPSpeaker::select_device(const std::string &label) {
  if (this->is_failed() || this->unbond_mac_)
    return;
  if (label == "(selected)") {
    this->preview_(this->selected_);
    return;
  }
  if (label == "(next)") {
    const auto options = this->devices_.options();
    if (!options.empty()) {
      auto it = std::find(options.begin(), options.end(), this->devices_.label(this->preview_mac_));
      if (it == options.end() || ++it == options.end())
        it = options.begin();
      this->preview_(this->devices_.lookup(*it));
    }
    return;
  }
  const uint64_t mac = label == "(choose)" ? this->preview_mac_ : this->devices_.lookup(label);
  if (!mac && label != "(none)")
    return;
  if (mac == this->selected_ && (mac == 0 || this->is_connected() || this->select_connect_))
    return;
  if (mac && !this->devices_.is_manual(mac) && !this->devices_.is_saved(mac) && this->devices_.full()) {
    ESP_LOGW(TAG, "Saved device list full. Forget a saved speaker first");
    return;
  }
  this->request_device_(mac);
}

void A2DPSpeaker::request_device_(uint64_t mac) {
  const bool switching = this->selected_ != mac;
  portENTER_CRITICAL(&this->address_lock_);
  this->selected_ = mac;
  portEXIT_CRITICAL(&this->address_lock_);
  if (switching) {
    this->disconnect();
    if (this->selected_ != mac)
      return;  // An audio callback issued a newer selection.
  }
  this->select_connect_ = mac != 0;
  if (mac) {
    this->user_disconnected_ = false;
    this->immediate_connect_ = true;
    this->next_connect_at_ = millis();
    this->connect_failed_reported_ = false;
    this->preview_(mac);
  }
  this->status_dirty_ = true;
  this->refresh_devices_();
}

bool A2DPSpeaker::pairing_allowed_(const esp_bd_addr_t address) const {
  uint64_t mac = 0;
  for (size_t i = 0; i < sizeof(esp_bd_addr_t); i++) mac = (mac << 8) | address[i];
  portENTER_CRITICAL(&this->address_lock_);
  const bool allowed = mac != 0 && mac == this->selected_;
  portEXIT_CRITICAL(&this->address_lock_);
  return allowed;
}

void A2DPSpeaker::scan() {
  if (this->is_failed() || this->unbond_mac_ || !this->scan_duration_ || this->scan_pending_ || this->scanning_)
    return;
  if (this->state_ != speaker::STATE_STOPPED || this->link_state_ == LinkState::CONNECTING ||
      this->link_state_ == LinkState::DISCONNECTING || this->select_connect_) {
    ESP_LOGW(TAG, "Stop playback and wait for the link to settle before scanning");
    return;
  }
  this->scan_pending_ = true;
  this->status_dirty_ = true;
}

void A2DPSpeaker::forget() {
  if (this->is_failed() || !this->selected_ || this->devices_.is_manual(this->selected_)) {
    ESP_LOGW(TAG, "Only a speaker added by discovery can be forgotten");
    return;
  }
  this->unbond_mac_ = this->selected_;
  this->request_device_(0);
}

void A2DPSpeaker::finish_forget_(bool success) {
  const uint64_t mac = this->unbond_mac_;
  this->unbond_mac_ = 0;
  this->unbond_sent_ = false;
  this->status_dirty_ = true;
  if (success) {
    this->devices_.forget(mac);
    this->preview_(0);
    this->refresh_devices_();
  } else {
    ESP_LOGW(TAG, "Unable to remove bond. Device retained for retry");
    this->preview_(mac);
  }
}

void A2DPSpeaker::update_forget_() {
  if (this->unbond_sent_) {
    if (millis() - this->unbond_since_ >= 5000)
      this->finish_forget_(false);
    return;
  }
  // A speaker can have no link key (or Bluedroid may already have evicted it).
  int count = esp_bt_gap_get_bond_device_num();
  if (count < 0) {
    this->finish_forget_(false);
    return;
  }
  std::unique_ptr<esp_bd_addr_t[]> bonds(new esp_bd_addr_t[count]);
  if (count && esp_bt_gap_get_bond_device_list(&count, bonds.get()) != ESP_OK) {
    this->finish_forget_(false);
    return;
  }
  for (int i = 0; i < count; ++i) {
    uint64_t mac = 0;
    for (uint8_t byte : bonds[i]) mac = (mac << 8) | byte;
    if (mac == this->unbond_mac_) {
      this->unbond_since_ = millis();
      this->unbond_sent_ = esp_bt_gap_remove_bond_device(bonds[i]) == ESP_OK;
      if (!this->unbond_sent_)
        this->finish_forget_(false);
      return;
    }
  }
  this->finish_forget_(true);
}

void A2DPSpeaker::update_devices_() {
  if (this->link_state_ == LinkState::IDLE) {
    if (this->unbond_mac_)
      this->update_forget_();
    if (this->peer_mac_ != this->selected_) {
      this->old_close_pending_ = false;
      this->set_address(this->selected_);
      this->peer_mac_ = this->selected_;
      this->status_dirty_ = true;
    }
  }
  if (this->state_ != speaker::STATE_STOPPED || this->select_connect_ || this->unbond_mac_) {
    if (this->scan_pending_ || this->scanning_)
      this->status_dirty_ = true;
    this->scan_pending_ = false;
    if (this->scanning_) {
      this->discovery_.cancel();
      this->discovery_.poll();
      this->scanning_ = false;
    }
  }
  if (this->scan_pending_ && (this->link_state_ == LinkState::IDLE || this->link_state_ == LinkState::CONNECTED)) {
    this->scan_pending_ = false;
    auto known = this->devices_.known_addresses();
    this->scanning_ = this->discovery_.start(this->scan_duration_, std::move(known));
    if (!this->scanning_)
      ESP_LOGW(TAG, "Unable to start Bluetooth discovery");
    this->status_dirty_ = true;
  }
  if (this->scanning_ && this->discovery_.poll()) {
    this->scanning_ = false;
    this->status_dirty_ = true;
    // A previous unsuccessful, unsaved target must not consume the only discovery slot.
    if (this->selected_ && !this->devices_.is_saved(this->selected_) && !this->devices_.is_manual(this->selected_) &&
        this->link_state_ == LinkState::IDLE)
      this->request_device_(0);
    this->devices_.clear_scan(this->selected_);
    uint64_t first = 0;
    for (const auto &item : this->discovery_.results()) {
      this->devices_.discover(item.mac, item.name.c_str());
      if (!first && !this->devices_.label(item.mac).empty())
        first = item.mac;
    }
    this->refresh_devices_();
    this->preview_(first);
  }
}
#endif

#ifdef USE_A2DP_SPEAKER_TEXT_SENSOR
void A2DPSpeaker::publish_status_() {
  this->status_dirty_ = false;
  const char *status = link_state_to_string(this->link_state_);
#ifdef USE_A2DP_SPEAKER_SELECT
  if (this->unbond_mac_)
    status = "forgetting";
  else if (this->scanning_ || this->scan_pending_)
    status = "scanning";
  else if (!this->selected_ && this->link_state_ == LinkState::IDLE)
    status = "no_device";
#endif
  if (this->connection_status_ && (!this->connection_status_->has_state() || this->connection_status_->state != status))
    this->connection_status_->publish_state(status);
  if (this->connected_device_) {
    std::string name;
    if (this->is_connected()) {
#ifdef USE_A2DP_SPEAKER_SELECT
      name = this->devices_.label(this->peer_mac_);
#else
      char mac[18];
      const auto &a = this->peer_address_;
      snprintf(mac, sizeof(mac), "%02X:%02X:%02X:%02X:%02X:%02X", a[0], a[1], a[2], a[3], a[4], a[5]);
      name = mac;
#endif
    }
    if (!this->connected_device_->has_state() || this->connected_device_->state != name)
      this->connected_device_->publish_state(name);
  }
}
#endif

}  // namespace esphome::a2dp_speaker
#endif
