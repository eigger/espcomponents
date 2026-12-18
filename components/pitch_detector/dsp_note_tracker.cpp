#include "dsp_note_tracker.h"

#include <algorithm>
#include <cmath>

#include "dsp_note.h"

namespace esphome {
namespace pitch_detector {
namespace dsp {

void NoteTracker::configure(const NoteTrackerConfig &config) {
  this->cfg_ = config;
  this->reset();
}

void NoteTracker::reset() {
  this->clear_pitch_state_();
  this->active_ = false;
  this->have_voiced_ = false;
}

void NoteTracker::clear_pitch_state_() {
  this->window_count_ = 0;
  this->window_head_ = 0;
  this->have_candidate_ = false;
}

float NoteTracker::push_median_(float midi) {
  this->window_[this->window_head_] = midi;
  this->window_head_ = (this->window_head_ + 1) % MEDIAN_WINDOW;
  if (this->window_count_ < MEDIAN_WINDOW)
    this->window_count_++;
  float sorted[MEDIAN_WINDOW];
  std::copy(this->window_, this->window_ + this->window_count_, sorted);
  for (size_t i = 1; i < this->window_count_; i++) {  // insertion sort, at most 5 values
    const float v = sorted[i];
    size_t j = i;
    for (; j > 0 && sorted[j - 1] > v; j--)
      sorted[j] = sorted[j - 1];
    sorted[j] = v;
  }
  return sorted[this->window_count_ / 2];
}

void NoteTracker::begin_note_(int midi, float filtered, uint32_t t_ms, float level_db, TrackerEvent *out, size_t &n) {
  this->active_ = true;
  this->cur_midi_ = midi;
  this->note_start_ms_ = this->have_candidate_ ? this->cand_since_ms_ : t_ms;
  this->note_end_ms_ = t_ms;
  this->have_candidate_ = false;
  this->peak_db_ = level_db;
  this->dipped_ = false;
  TrackerEvent &e = out[n++];
  e.type = TrackerEvent::NOTE_ON;
  e.midi = midi;
  e.frequency = midi_to_frequency(filtered, this->cfg_.a4_reference);
  e.cents = (filtered - static_cast<float>(midi)) * 100.0f;
  e.duration_ms = 0;
  e.t_ms = t_ms;
  e.start_ms = this->note_start_ms_;
}

void NoteTracker::end_note_(uint32_t t_ms, TrackerEvent *out, size_t &n) {
  TrackerEvent &e = out[n++];
  e.type = TrackerEvent::NOTE_OFF;
  e.midi = this->cur_midi_;
  e.frequency = 0.0f;
  e.cents = 0.0f;
  e.duration_ms = this->note_end_ms_ - this->note_start_ms_;
  e.t_ms = t_ms;
  e.end_ms = this->note_end_ms_;
  this->active_ = false;
}

size_t NoteTracker::flush(uint32_t t_ms, TrackerEvent *out) {
  size_t n = 0;
  if (this->active_)
    this->end_note_(t_ms, out, n);
  this->reset();
  return n;
}

size_t NoteTracker::update(const TrackerFrame &f, TrackerEvent *out) {
  size_t n = 0;

  // Release: no voiced frame for `release_ms` (also covers frames lost while the queue was full).
  if (this->have_voiced_ && f.t_ms - this->last_voiced_ms_ >= this->cfg_.release_ms) {
    if (this->active_)
      this->end_note_(f.t_ms, out, n);
    this->clear_pitch_state_();
    this->have_voiced_ = false;
  }
  if (!f.voiced)
    return n;

  const float filtered = this->push_median_(f.midi);
  const int rounded = static_cast<int>(std::lround(filtered));
  this->have_voiced_ = true;
  this->last_voiced_ms_ = f.t_ms;

  if (this->active_) {
    const float dev_cents = std::fabs(filtered - static_cast<float>(this->cur_midi_)) * 100.0f;
    if (dev_cents <= this->cfg_.hysteresis_cents || rounded == this->cur_midi_) {
      // Same note. A level dip followed by a rise of the same size is a repeated note.
      this->have_candidate_ = false;
      this->note_end_ms_ = f.t_ms;
      this->peak_db_ = std::max(this->peak_db_, f.level_db);
      if (!this->dipped_) {
        if (f.level_db <= this->peak_db_ - this->cfg_.retrigger_db) {
          this->dipped_ = true;
          this->dip_db_ = f.level_db;
        }
      } else {
        this->dip_db_ = std::min(this->dip_db_, f.level_db);
        if (f.level_db >= this->dip_db_ + this->cfg_.retrigger_db) {
          this->end_note_(f.t_ms, out, n);
          this->have_candidate_ = true;
          this->cand_midi_ = this->cur_midi_;
          this->cand_since_ms_ = f.t_ms;
          this->begin_note_(this->cur_midi_, filtered, f.t_ms, f.level_db, out, n);
        }
      }
      return n;
    }
  }

  // Candidate for a new note (also while another note is active and the pitch moved away from it).
  if (!this->have_candidate_ || this->cand_midi_ != rounded) {
    this->have_candidate_ = true;
    this->cand_midi_ = rounded;
    this->cand_since_ms_ = f.t_ms;
  }
  if (f.t_ms - this->cand_since_ms_ >= this->cfg_.min_note_ms) {
    if (this->active_)
      this->end_note_(f.t_ms, out, n);
    this->begin_note_(rounded, filtered, f.t_ms, f.level_db, out, n);
  }
  return n;
}

}  // namespace dsp
}  // namespace pitch_detector
}  // namespace esphome
