#pragma once

#include <atomic>
#include <cstdint>

namespace esphome::a2dp_speaker {

// Producers run on the decoder and Bluetooth tasks. Only the main loop samples counters.
struct PcmRates {
  std::atomic<uint32_t> written{0};
  std::atomic<uint32_t> consumed{0};
  std::atomic<uint32_t> requested{0};

  static uint32_t sample(std::atomic<uint32_t> &counter, uint32_t elapsed_ms) {
    if (elapsed_ms == 0)
      return 0;
    const uint64_t bytes = counter.exchange(0, std::memory_order_relaxed);
    return static_cast<uint32_t>((bytes * 1000 + elapsed_ms / 2) / elapsed_ms);
  }
};

}  // namespace esphome::a2dp_speaker
