#include "pitch_detector.h"

#include "esphome/core/log.h"

namespace esphome {
namespace pitch_detector {

static const char *const TAG = "pitch_detector";

void PitchDetector::setup() {
  dsp::YinConfig cfg;
  if (!this->yin_.init(cfg)) {
    ESP_LOGE(TAG, "YIN initialisation failed");
    this->mark_failed();
  }
}

void PitchDetector::dump_config() {
  ESP_LOGCONFIG(TAG, "Pitch Detector (P1 skeleton, DSP core only)");
  ESP_LOGCONFIG(TAG, "  Frame size: %u samples", (unsigned) this->yin_.frame_size());
}

}  // namespace pitch_detector
}  // namespace esphome
