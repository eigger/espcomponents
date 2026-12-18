#pragma once
// ESPHome-independent melody matching (design 6): suffix match of the recent confirmed notes against patterns.
#include <cstddef>
#include <cstdint>
#include <vector>

namespace esphome {
namespace pitch_detector {
namespace dsp {

enum class MatchMode : uint8_t {
  RELATIVE,     // compare the intervals between notes (key and octave independent)
  PITCH_CLASS,  // compare note names, octave ignored
  ABSOLUTE,     // compare MIDI numbers
};

struct MelodyPattern {
  std::vector<int> notes;  // MIDI numbers (PITCH_CLASS ignores the octave, RELATIVE only uses the intervals)
  MatchMode mode{MatchMode::RELATIVE};
  bool merge_repeats{true};
  int tolerance{0};  // semitones: interval tolerance for RELATIVE, note tolerance otherwise
  uint32_t max_gap_ms{2000};
  uint32_t cooldown_ms{3000};
};

class MelodyMatcher {
 public:
  static constexpr size_t HISTORY_SIZE = 32;

  /// Returns the pattern index. With merge_repeats the stored pattern has consecutive repeats collapsed.
  size_t add_pattern(MelodyPattern pattern);
  size_t pattern_count() const { return this->patterns_.size(); }
  /// Clears the note history and the cooldowns.
  void reset();

  /// Call for every confirmed note-on. Fills `matched` with the indices of the patterns that fired.
  void on_note(int midi, uint32_t t_ms, std::vector<size_t> &matched);
  /// Call when the newest note stopped sounding (silence follows) at `end_ms`. `max_gap` is the silence between
  /// the end of a note and the start of the next one; a note replaced directly by the next one has no silence.
  void on_note_end(uint32_t end_ms);

 protected:
  struct Entry {
    int midi;
    uint32_t t_ms;
    bool ended;
    uint32_t end_ms;
  };
  struct State {
    bool fired{false};
    uint32_t last_fire_ms{0};
  };
  bool matches_(const MelodyPattern &p) const;
  const Entry &entry_(size_t back) const;  // 0 = newest
  static uint32_t silence_(const Entry &older, uint32_t next_start_ms);

  std::vector<MelodyPattern> patterns_;
  std::vector<State> states_;
  Entry history_[HISTORY_SIZE]{};
  size_t count_{0};
  size_t head_{0};  // next write position
  uint32_t max_gap_ms_{0};
};

}  // namespace dsp
}  // namespace pitch_detector
}  // namespace esphome
