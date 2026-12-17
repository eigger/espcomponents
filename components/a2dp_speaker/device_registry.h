#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "esphome/core/preferences.h"

namespace esphome::a2dp_speaker {

// Owns configured, successfully connected, and temporary inquiry results.
// Call from the component's main loop, not directly from Bluetooth callbacks.
class DeviceRegistry {
 public:
  void add_manual(uint64_t mac, const char *name);
  void setup(uint32_t pref_key, uint8_t max_devices, bool restore_device);
  uint64_t initial_address() const;
  bool discover(uint64_t mac, const char *name);
  void clear_scan(uint64_t keep = 0);
  void connected(uint64_t mac);
  bool forget(uint64_t mac);
  bool is_manual(uint64_t mac) const;
  bool is_saved(uint64_t mac) const;
  bool full() const;
  std::string label(uint64_t mac) const;
  std::vector<std::string> options() const;
  std::vector<uint64_t> known_addresses() const;
  uint64_t lookup(const std::string &label) const;

 protected:
  static constexpr size_t MAX_DEVICES = 20;
  static constexpr size_t NAME_SIZE = 64;
  struct Entry {
    uint64_t mac;
    std::string name;
  };
  struct StoredEntry {
    uint64_t mac;
    char name[NAME_SIZE];
  };
  struct StoredRegistry {
    uint32_t version;
    uint32_t count;
    uint64_t last;
    StoredEntry entries[MAX_DEVICES];
  };

  static bool valid_mac_(uint64_t mac);
  static std::string clean_name_(const char *name);
  static std::string make_label_(const Entry &entry);
  std::string entry_label_(const Entry &entry) const;
  const Entry *find_(uint64_t mac) const;
  void save_();

  std::vector<Entry> manual_;
  std::vector<Entry> saved_;
  std::vector<Entry> scan_;
  ESPPreferenceObject preference_;
  uint64_t last_{0};
  uint8_t max_devices_{20};
  bool restore_device_{false};
  bool ready_{false};
};

}  // namespace esphome::a2dp_speaker
