#include "dsp_melody_matcher.h"

#include <algorithm>
#include <cstdlib>

namespace esphome {
namespace pitch_detector {
namespace dsp {

static int pitch_class(int midi) { return ((midi % 12) + 12) % 12; }

static int note_key(MatchMode mode, int midi) { return mode == MatchMode::PITCH_CLASS ? pitch_class(midi) : midi; }

size_t MelodyMatcher::add_pattern(MelodyPattern pattern) {
  if (pattern.merge_repeats) {
    std::vector<int> merged;
    for (int n : pattern.notes) {
      if (merged.empty() || note_key(pattern.mode, merged.back()) != note_key(pattern.mode, n))
        merged.push_back(n);
    }
    pattern.notes.swap(merged);
  }
  this->max_gap_ms_ = std::max(this->max_gap_ms_, pattern.max_gap_ms);
  this->patterns_.push_back(std::move(pattern));
  this->states_.emplace_back();
  return this->patterns_.size() - 1;
}

void MelodyMatcher::reset() {
  this->count_ = 0;
  this->head_ = 0;
  for (State &s : this->states_)
    s = State();
}

const MelodyMatcher::Entry &MelodyMatcher::entry_(size_t back) const {
  return this->history_[(this->head_ + HISTORY_SIZE - 1 - back) % HISTORY_SIZE];
}

uint32_t MelodyMatcher::silence_(const Entry &older, uint32_t next_start_ms) {
  if (!older.ended || older.end_ms >= next_start_ms)
    return 0;
  return next_start_ms - older.end_ms;
}

void MelodyMatcher::on_note_end(uint32_t end_ms) {
  if (this->count_ == 0)
    return;
  Entry &e = this->history_[(this->head_ + HISTORY_SIZE - 1) % HISTORY_SIZE];
  e.ended = true;
  e.end_ms = end_ms;
}

// Walks back from the newest note, collecting the last N notes (consecutive repeats merged when asked for) and
// requiring every gap between consecutive history entries on the way to be <= max_gap.
bool MelodyMatcher::matches_(const MelodyPattern &p) const {
  const size_t n = p.notes.size();
  if (n == 0)
    return false;
  int seq[HISTORY_SIZE];  // seq[0] = newest
  size_t got = 0;
  for (size_t back = 0; back < this->count_ && got < n; back++) {
    const Entry &e = this->entry_(back);
    if (back > 0 && silence_(e, this->entry_(back - 1).t_ms) > p.max_gap_ms)
      return false;
    if (p.merge_repeats && got > 0 && note_key(p.mode, seq[got - 1]) == note_key(p.mode, e.midi))
      continue;
    seq[got++] = e.midi;
  }
  if (got < n)
    return false;
  // seq[n - 1 - i] is the note that lines up with pattern note i.
  for (size_t i = 0; i < n; i++) {
    const int in = seq[n - 1 - i];
    switch (p.mode) {
      case MatchMode::ABSOLUTE:
        if (std::abs(in - p.notes[i]) > p.tolerance)
          return false;
        break;
      case MatchMode::PITCH_CLASS: {
        const int d = std::abs(pitch_class(in) - pitch_class(p.notes[i]));
        if (std::min(d, 12 - d) > p.tolerance)
          return false;
        break;
      }
      case MatchMode::RELATIVE:
        if (i > 0) {
          const int in_iv = in - seq[n - i];
          const int pat_iv = p.notes[i] - p.notes[i - 1];
          if (std::abs(in_iv - pat_iv) > p.tolerance)
            return false;
        }
        break;
    }
  }
  return true;
}

void MelodyMatcher::on_note(int midi, uint32_t t_ms, std::vector<size_t> &matched) {
  matched.clear();
  // A gap that no pattern tolerates starts a fresh history.
  if (this->count_ > 0 && silence_(this->entry_(0), t_ms) > this->max_gap_ms_)
    this->count_ = 0;
  const bool have_prev = this->count_ > 0;
  const int prev_midi = have_prev ? this->entry_(0).midi : 0;

  this->history_[this->head_] = {midi, t_ms, false, 0};
  this->head_ = (this->head_ + 1) % HISTORY_SIZE;
  if (this->count_ < HISTORY_SIZE)
    this->count_++;

  for (size_t i = 0; i < this->patterns_.size(); i++) {
    const MelodyPattern &p = this->patterns_[i];
    State &s = this->states_[i];
    // A repeat of the previous note adds nothing to a merged sequence.
    if (p.merge_repeats && have_prev && note_key(p.mode, prev_midi) == note_key(p.mode, midi))
      continue;
    if (s.fired && t_ms - s.last_fire_ms < p.cooldown_ms)
      continue;
    if (this->matches_(p)) {
      s.fired = true;
      s.last_fire_ms = t_ms;
      matched.push_back(i);
    }
  }
}

}  // namespace dsp
}  // namespace pitch_detector
}  // namespace esphome
