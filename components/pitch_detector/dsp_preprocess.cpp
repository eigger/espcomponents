#include "dsp_preprocess.h"

#include <cmath>

namespace esphome {
namespace pitch_detector {
namespace dsp {

static constexpr float PI_F = 3.14159265358979f;

void DcBlocker::configure(float sample_rate, float cutoff_hz) {
  r_ = 1.0f - 2.0f * PI_F * cutoff_hz / sample_rate;
  if (r_ < 0.0f)
    r_ = 0.0f;
  this->reset();
}

void DcBlocker::process(const int16_t *in, float *out, size_t n) {
  float x1 = x1_, y1 = y1_;
  for (size_t i = 0; i < n; i++) {
    float x = static_cast<float>(in[i]) * (1.0f / 32768.0f);
    float y = x - x1 + r_ * y1;
    x1 = x;
    y1 = y;
    out[i] = y;
  }
  x1_ = x1;
  y1_ = y1;
}

void DcBlocker::process(const float *in, float *out, size_t n) {
  float x1 = x1_, y1 = y1_;
  for (size_t i = 0; i < n; i++) {
    float x = in[i];
    float y = x - x1 + r_ * y1;
    x1 = x;
    y1 = y;
    out[i] = y;
  }
  x1_ = x1;
  y1_ = y1;
}

float rms_dbfs(const float *x, size_t n) {
  if (n == 0)
    return -120.0f;
  float sum = 0.0f;
  for (size_t i = 0; i < n; i++)
    sum += x[i] * x[i];
  float ms = sum / static_cast<float>(n);
  if (ms < 1e-12f)
    return -120.0f;
  return 10.0f * log10f(ms);
}

}  // namespace dsp
}  // namespace pitch_detector
}  // namespace esphome
