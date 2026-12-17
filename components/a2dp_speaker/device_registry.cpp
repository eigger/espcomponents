#include "device_registry.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace esphome::a2dp_speaker {
namespace {
constexpr uint32_t REGISTRY_VERSION = 0x41324401;
}

bool DeviceRegistry::valid_mac_(uint64_t mac) {
  return mac != 0 && mac <= 0xFFFFFFFFFFFFULL;
}

std::string DeviceRegistry::clean_name_(const char *name) {
  if (name == nullptr)
    return {};
  size_t length = 0;
  while (length < NAME_SIZE - 1 && name[length] != '\0') ++length;
  if (length == NAME_SIZE - 1)
    while (length > 0 && (static_cast<unsigned char>(name[length]) & 0xC0) == 0x80) --length;
  std::string result(name, length);
  for (char &c : result)
    if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f)
      c = ' ';
  while (!result.empty() && result.back() == ' ') result.pop_back();
  return result;
}

void DeviceRegistry::add_manual(uint64_t mac, const char *name) {
  if (!valid_mac_(mac))
    return;
  for (auto &entry : this->manual_) {
    if (entry.mac == mac) {
      entry.name = name == nullptr ? "" : name;
      return;
    }
  }
  this->manual_.push_back({mac, name == nullptr ? "" : name});
}

void DeviceRegistry::setup(uint32_t pref_key, uint8_t max_devices, bool restore_device) {
  this->max_devices_ = std::min<uint8_t>(max_devices, MAX_DEVICES);
  this->restore_device_ = restore_device;
  this->saved_.clear();
  this->scan_.clear();
  this->last_ = 0;
  this->ready_ = false;
  if (global_preferences == nullptr)
    return;
  this->preference_ = global_preferences->make_preference<StoredRegistry>(pref_key);
  this->ready_ = true;
  StoredRegistry stored{};
  if (!this->preference_.load(&stored) || stored.version != REGISTRY_VERSION || stored.count > MAX_DEVICES)
    return;
  for (size_t i = 0; this->max_devices_ != 0 && i < stored.count; ++i) {
    const auto &entry = stored.entries[i];
    if (!valid_mac_(entry.mac) || this->find_(entry.mac) != nullptr)
      continue;
    char name[NAME_SIZE];
    memcpy(name, entry.name, NAME_SIZE);
    name[NAME_SIZE - 1] = '\0';
    this->saved_.push_back({entry.mac, clean_name_(name)});
  }
  if (valid_mac_(stored.last) && this->find_(stored.last) != nullptr)
    this->last_ = stored.last;
}

uint64_t DeviceRegistry::initial_address() const {
  if (this->restore_device_ && this->last_ != 0 && this->find_(this->last_) != nullptr)
    return this->last_;
  return this->manual_.empty() ? 0 : this->manual_.front().mac;
}

const DeviceRegistry::Entry *DeviceRegistry::find_(uint64_t mac) const {
  for (const auto &entry : this->manual_)
    if (entry.mac == mac)
      return &entry;
  for (const auto &entry : this->saved_)
    if (entry.mac == mac)
      return &entry;
  for (const auto &entry : this->scan_)
    if (entry.mac == mac)
      return &entry;
  return nullptr;
}

bool DeviceRegistry::is_manual(uint64_t mac) const {
  for (const auto &entry : this->manual_)
    if (entry.mac == mac)
      return true;
  return false;
}

bool DeviceRegistry::is_saved(uint64_t mac) const {
  for (const auto &entry : this->saved_)
    if (entry.mac == mac)
      return true;
  return false;
}

bool DeviceRegistry::full() const {
  return this->saved_.size() >= this->max_devices_;
}

bool DeviceRegistry::discover(uint64_t mac, const char *name) {
  if (!valid_mac_(mac) || this->find_(mac) != nullptr || this->scan_.size() >= this->max_devices_)
    return false;
  this->scan_.push_back({mac, clean_name_(name)});
  return true;
}

void DeviceRegistry::clear_scan(uint64_t keep) {
  if (this->is_saved(keep))
    keep = 0;  // The saved entry already preserves the selection.
  this->scan_.erase(
      std::remove_if(this->scan_.begin(), this->scan_.end(), [keep](const Entry &entry) { return entry.mac != keep; }),
      this->scan_.end());
}

void DeviceRegistry::connected(uint64_t mac) {
  const Entry *entry = this->find_(mac);
  if (!valid_mac_(mac) || entry == nullptr)
    return;
  bool changed = false;
  if (!this->is_manual(mac)) {
    bool saved = false;
    for (const auto &item : this->saved_) saved |= item.mac == mac;
    if (!saved && this->saved_.size() < this->max_devices_) {
      this->saved_.push_back(*entry);
      changed = true;
      saved = true;
    }
    // A full list cannot restore an unsaved scan result on reboot.
    if (!saved) {
      return;
    }
  }
  if (this->restore_device_ && this->last_ != mac) {
    this->last_ = mac;
    changed = true;
  }
  if (changed)
    this->save_();
}

bool DeviceRegistry::forget(uint64_t mac) {
  if (this->is_manual(mac))
    return false;
  const auto old_size = this->saved_.size();
  this->saved_.erase(
      std::remove_if(this->saved_.begin(), this->saved_.end(), [mac](const Entry &entry) { return entry.mac == mac; }),
      this->saved_.end());
  const bool removed = this->saved_.size() != old_size;
  this->scan_.erase(
      std::remove_if(this->scan_.begin(), this->scan_.end(), [mac](const Entry &entry) { return entry.mac == mac; }),
      this->scan_.end());
  if (removed) {
    if (this->last_ == mac)
      this->last_ = 0;
    this->save_();
  }
  return removed;
}

void DeviceRegistry::save_() {
  if (!this->ready_)
    return;
  StoredRegistry stored{};
  stored.version = REGISTRY_VERSION;
  stored.count = this->saved_.size();
  stored.last = this->last_;
  for (size_t i = 0; i < this->saved_.size(); ++i) {
    stored.entries[i].mac = this->saved_[i].mac;
    memcpy(stored.entries[i].name, this->saved_[i].name.data(), this->saved_[i].name.size());
  }
  this->preference_.save(&stored);
}

std::string DeviceRegistry::make_label_(const Entry &entry) {
  char address[18];
  snprintf(address, sizeof(address), "%02X:%02X:%02X:%02X:%02X:%02X", static_cast<unsigned>((entry.mac >> 40) & 0xff),
           static_cast<unsigned>((entry.mac >> 32) & 0xff), static_cast<unsigned>((entry.mac >> 24) & 0xff),
           static_cast<unsigned>((entry.mac >> 16) & 0xff), static_cast<unsigned>((entry.mac >> 8) & 0xff),
           static_cast<unsigned>(entry.mac & 0xff));
  return entry.name.empty() ? std::string(address) : entry.name + " (" + address + ")";
}

std::string DeviceRegistry::entry_label_(const Entry &entry) const {
  if (this->is_manual(entry.mac))
    return entry.name.empty() ? make_label_(entry) : entry.name;
  std::string result = make_label_(entry);
  bool collision;
  do {
    collision = false;
    for (const auto &manual : this->manual_) {
      const auto manual_label = manual.name.empty() ? make_label_(manual) : manual.name;
      if (result == manual_label) {
        result += "*";
        collision = true;
        break;
      }
    }
  } while (collision);
  return result;
}

std::string DeviceRegistry::label(uint64_t mac) const {
  const Entry *entry = this->find_(mac);
  return entry == nullptr ? std::string() : this->entry_label_(*entry);
}

std::vector<std::string> DeviceRegistry::options() const {
  std::vector<std::string> result;
  for (const auto &entry : this->manual_) result.push_back(this->entry_label_(entry));
  for (const auto &entry : this->saved_)
    if (!this->is_manual(entry.mac))
      result.push_back(this->entry_label_(entry));
  for (const auto &entry : this->scan_) {
    bool duplicate = false;
    for (const auto &item : this->saved_) duplicate |= item.mac == entry.mac;
    if (!duplicate && !this->is_manual(entry.mac))
      result.push_back(this->entry_label_(entry));
  }
  return result;
}

std::vector<uint64_t> DeviceRegistry::known_addresses() const {
  std::vector<uint64_t> result;
  result.reserve(this->manual_.size() + this->saved_.size());
  for (const auto &entry : this->manual_) result.push_back(entry.mac);
  for (const auto &entry : this->saved_)
    if (!this->is_manual(entry.mac))
      result.push_back(entry.mac);
  return result;
}

uint64_t DeviceRegistry::lookup(const std::string &label) const {
  for (const auto &entry : this->manual_)
    if (this->entry_label_(entry) == label)
      return entry.mac;
  for (const auto &entry : this->saved_)
    if (!this->is_manual(entry.mac) && this->entry_label_(entry) == label)
      return entry.mac;
  for (const auto &entry : this->scan_)
    if (this->find_(entry.mac) == &entry && this->entry_label_(entry) == label)
      return entry.mac;
  return 0;
}

}  // namespace esphome::a2dp_speaker
