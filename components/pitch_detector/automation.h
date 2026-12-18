#pragma once

#include "esphome/core/automation.h"
#include "pitch_detector.h"

namespace esphome {
namespace pitch_detector {

template<typename... Ts> class StartAction : public Action<Ts...> {
 public:
  explicit StartAction(PitchDetector *parent) : parent_(parent) {}
  void play(const Ts &...x) override { this->parent_->start(); }

 protected:
  PitchDetector *parent_;
};

template<typename... Ts> class StopAction : public Action<Ts...> {
 public:
  explicit StopAction(PitchDetector *parent) : parent_(parent) {}
  void play(const Ts &...x) override { this->parent_->stop(); }

 protected:
  PitchDetector *parent_;
};

template<typename... Ts> class IsRunningCondition : public Condition<Ts...> {
 public:
  explicit IsRunningCondition(PitchDetector *parent) : parent_(parent) {}
  bool check(const Ts &...x) override { return this->parent_->is_running(); }

 protected:
  PitchDetector *parent_;
};

template<typename... Ts> class ResetMelodyAction : public Action<Ts...> {
 public:
  explicit ResetMelodyAction(PitchDetector *parent) : parent_(parent) {}
  void play(const Ts &...x) override { this->parent_->reset_melody(); }

 protected:
  PitchDetector *parent_;
};

class NoteTrigger : public Trigger<NoteEvent> {
 public:
  explicit NoteTrigger(PitchDetector *parent) {
    parent->add_on_note_callback([this](const NoteEvent &event) { this->trigger(event); });
  }
};

class NoteEndTrigger : public Trigger<NoteEvent> {
 public:
  explicit NoteEndTrigger(PitchDetector *parent) {
    parent->add_on_note_end_callback([this](const NoteEvent &event) { this->trigger(event); });
  }
};

}  // namespace pitch_detector
}  // namespace esphome
