#pragma once
// ESPHome-independent YIN pitch detector (de Cheveigne & Kawahara, 2002).
#include <cstddef>
#include <vector>

namespace esphome {
namespace pitch_detector {
namespace dsp {

struct YinConfig {
  float sample_rate{16000.0f};
  float min_frequency{70.0f};
  float max_frequency{3000.0f};
  float threshold{0.15f};  // absolute threshold on the normalized difference d'(tau)
};

struct YinResult {
  bool voiced{false};
  float frequency{0.0f};   // Hz, 0 when unvoiced
  float confidence{0.0f};  // 1 - d'(tau*), 0 when unvoiced
};

// Above this sample rate the frame is twice as long (64 ms either way).
static constexpr float YIN_MAX_FREQUENCY_8K = 1500.0f;  // design 4.4

class Yin {
 public:
  // Allocates all buffers; call once. Returns false on an invalid configuration.
  bool init(const YinConfig &config);

  // Samples per frame (1024 @16 kHz, 512 @8 kHz). process() reads exactly this many samples.
  size_t frame_size() const { return frame_size_; }
  float effective_max_frequency() const { return max_frequency_; }

  // No allocation; frame must hold frame_size() samples (DC already removed).
  YinResult process(const float *frame);

 protected:
  float sample_rate_{16000.0f};
  float min_frequency_{70.0f};
  float max_frequency_{3000.0f};
  float threshold_{0.15f};
  size_t frame_size_{0};
  size_t window_{0};
  size_t tau_min_{1};
  size_t tau_max_{0};
  std::vector<float> d_;    // d'(tau), index 0..tau_max_
  std::vector<float> raw_;  // d(tau)
};

}  // namespace dsp
}  // namespace pitch_detector
}  // namespace esphome
