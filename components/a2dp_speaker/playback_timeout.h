#pragma once

#include <atomic>
#include <cstdint>

namespace esphome::a2dp_speaker {

// Only the PCM producer and the loop's timeout transition participate. Neither
// waits for the other. A busy producer retries its unconsumed data on the next play().
class PlaybackTimeout {
 public:
  class Guard {
   public:
    explicit Guard(PlaybackTimeout &owner) : owner_(owner), acquired_(!owner.busy_.test_and_set()) {}
    ~Guard() {
      if (this->acquired_)
        this->owner_.busy_.clear();
    }
    Guard(const Guard &) = delete;
    Guard &operator=(const Guard &) = delete;
    explicit operator bool() const { return this->acquired_; }

   private:
    PlaybackTimeout &owner_;
    bool acquired_;
  };

  void mark_write(uint32_t now) { this->last_write_ms_.store(now); }

  template<typename Clock> bool expired(uint32_t timeout_ms, Clock clock) const {
    const uint32_t last = this->last_write_ms_.load();
    const uint32_t now = clock();
    // Reject a stale snapshot if the producer advanced while we sampled the clock.
    return now - last >= timeout_ms && this->last_write_ms_.load() == last;
  }

  // Recheck timestamp and buffer under the same guard as the transition to STOPPED.
  template<typename Clock, typename CanStop, typename Stop>
  bool try_stop(uint32_t timeout_ms, Clock clock, CanStop can_stop, Stop stop) {
    Guard guard(*this);
    if (!guard || !this->expired(timeout_ms, clock) || !can_stop())
      return false;
    stop();
    return true;
  }

 protected:
  std::atomic_flag busy_ = ATOMIC_FLAG_INIT;
  std::atomic<uint32_t> last_write_ms_{0};
};

}  // namespace esphome::a2dp_speaker
