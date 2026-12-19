#pragma once

#include <cstdint>

namespace esphome::a2dp_speaker {

// Owned by the Bluetooth callback. Limit the wait even for pipelines that never call finish().
class PlaybackRecovery {
 public:
  void reset() { this->active_ = false; }
  bool active() const { return this->active_; }
  void begin() {
    this->active_ = true;
    this->received_ = false;
  }
  bool wait(uint32_t now, uint32_t available, uint32_t target, bool draining) {
    if (!this->active_)
      return false;
    if (!draining && available < target) {
      if (available == 0)
        return true;
      if (!this->received_) {
        this->received_ = true;
        this->first_data_ms_ = now;
      }
      if (now - this->first_data_ms_ < 500)
        return true;
    }
    this->reset();
    return false;
  }

 protected:
  uint32_t first_data_ms_{0};
  bool active_{false};
  bool received_{false};
};

}  // namespace esphome::a2dp_speaker
