#pragma once

#include "esphome/core/component.h"

#include "dsp_yin.h"

namespace esphome {
namespace pitch_detector {

// P1 skeleton: instantiates the DSP core so it is compiled into the firmware. P2 adds the microphone, task and sensors.
class PitchDetector : public Component {
 public:
  void setup() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::LATE; }

 protected:
  dsp::Yin yin_;
};

}  // namespace pitch_detector
}  // namespace esphome
