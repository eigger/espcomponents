#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace esphome::a2dp_speaker {

// The reader owns the gain across callbacks. Both channels use the same ramp.
class PlaybackEnvelope {
 public:
  static constexpr uint32_t FADE_FRAMES = 256;  // 5.8 ms at 44.1 kHz

  void reset() { this->gain_ = FADE_FRAMES; }
  void silence() { this->gain_ = 0; }

  // Fade the last buffered frames before starvation, even when the last read fills
  // an entire callback. Ramp back up if new data arrives during the fade.
  void apply(int16_t *samples, size_t frames, size_t remaining) {
    if (remaining >= FADE_FRAMES && this->gain_ == FADE_FRAMES)
      return;
    for (size_t i = 0; i < frames; ++i) {
      const size_t left = remaining + frames - i - 1;
      const auto gain = std::min<size_t>(left, this->gain_);
      for (size_t ch = 0; ch < 2; ++ch) {
        auto &sample = samples[2 * i + ch];
        sample = static_cast<int16_t>((static_cast<int32_t>(sample) * static_cast<int32_t>(gain)) /
                                      static_cast<int32_t>(FADE_FRAMES));
      }
      this->gain_ = std::min<uint32_t>(FADE_FRAMES, gain + 1);
    }
  }

 protected:
  uint32_t gain_{FADE_FRAMES};
};

inline bool startup_ready(size_t available, size_t target, bool finishing) {
  return available >= target || (finishing && available > 0);
}

}  // namespace esphome::a2dp_speaker
