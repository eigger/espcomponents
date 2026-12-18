#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace esphome::pitch_detector::dsp {

// Keep the last phrase visible until the first confirmed note of the next one.
class NoteHistory {
 public:
  void set_max_gap(uint32_t ms) { this->max_gap_ms_ = ms; }
  void clear() { this->count_ = 0; }
  size_t size() const { return this->count_; }
  int operator[](size_t index) const { return this->notes_[index]; }

  void on_note_end(uint32_t end_ms) {
    this->end_ms_ = end_ms;
    this->ended_ = true;
  }
  void restart() { this->new_session_ = true; }  // The sample clock starts over.

  void append(int midi, uint32_t start_ms) {
    if (this->max_gap_ms_ && (this->new_session_ || (this->ended_ && start_ms - this->end_ms_ > this->max_gap_ms_)))
      this->clear();
    this->new_session_ = false;
    this->ended_ = false;
    if (this->count_ == CAPACITY) {
      std::memmove(this->notes_, this->notes_ + 1, (CAPACITY - 1) * sizeof(int));
      this->count_--;
    }
    this->notes_[this->count_++] = midi;
  }

 protected:
  static constexpr size_t CAPACITY = 16;
  int notes_[CAPACITY]{};
  size_t count_{0};
  uint32_t max_gap_ms_{0};  // Zero keeps the original rolling history.
  uint32_t end_ms_{0};
  bool ended_{false};
  bool new_session_{false};
};

}  // namespace esphome::pitch_detector::dsp
