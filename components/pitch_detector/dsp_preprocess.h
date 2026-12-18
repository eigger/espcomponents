#pragma once
// ESPHome-independent preprocessing helpers: int16 -> float, DC blocking, frame level.
#include <cstddef>
#include <cstdint>

namespace esphome {
namespace pitch_detector {
namespace dsp {

// 1st-order DC-blocking high-pass: y[n] = x[n] - x[n-1] + R * y[n-1], R = 1 - 2*pi*fc/fs.
// Converts int16 PCM to float (full scale = +-1.0) while filtering. State persists across calls.
class DcBlocker {
 public:
  void configure(float sample_rate, float cutoff_hz = 40.0f);
  void reset() {
    x1_ = 0.0f;
    y1_ = 0.0f;
  }
  void process(const int16_t *in, float *out, size_t n);
  // Same filter for float input (already normalized to +-1.0).
  void process(const float *in, float *out, size_t n);

 protected:
  float r_{0.99f};
  float x1_{0.0f};
  float y1_{0.0f};
};

// Frame RMS in dBFS (a full-scale sine reads -3.01 dBFS). Returns -120 for silence.
float rms_dbfs(const float *x, size_t n);

}  // namespace dsp
}  // namespace pitch_detector
}  // namespace esphome
