#pragma once
#include <cstdint>
#include <cstring>
#include <map>
#include <vector>

namespace esphome {
struct Preferences;
struct ESPPreferenceObject {
  Preferences *owner{nullptr};
  uint32_t key{0};
  template<typename T> bool save(const T *value);
  template<typename T> bool load(T *value);
};
struct Preferences {
  std::map<uint32_t, std::vector<uint8_t>> data;
  unsigned writes{0};
  template<typename T> ESPPreferenceObject make_preference(uint32_t key) { return {this, key}; }
};
template<typename T> bool ESPPreferenceObject::save(const T *value) {
  const auto *bytes = reinterpret_cast<const uint8_t *>(value);
  owner->data[key] = std::vector<uint8_t>(bytes, bytes + sizeof(T));
  ++owner->writes;
  return true;
}
template<typename T> bool ESPPreferenceObject::load(T *value) {
  auto it = owner->data.find(key);
  if (it == owner->data.end() || it->second.size() != sizeof(T))
    return false;
  std::memcpy(value, it->second.data(), sizeof(T));
  return true;
}
extern Preferences *global_preferences;
}  // namespace esphome
