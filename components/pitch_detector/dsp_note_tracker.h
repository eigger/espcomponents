#pragma once
// ESPHome-independent note tracking (design 5): turns per-frame pitch estimates into note-on / note-off events.
#include <cstddef>
#include <cstdint>

namespace esphome {
namespace pitch_detector {
namespace dsp {

struct NoteTrackerConfig {
  float a4_reference{440.0f};
  uint32_t min_note_ms{100};     // a note must be stable this long before note-on
  float hysteresis_cents{50.0f}; // distance from the current note centre that still counts as the same note
  uint32_t release_ms{80};       // unvoiced / silent this long ends the note
  float retrigger_db{6.0f};      // level drop (and rise again) that splits a repeated note
};

struct TrackerFrame {
  bool voiced{false};
  float midi{0.0f};  // fractional MIDI number, only used when voiced
  float level_db{-120.0f};
  uint32_t t_ms{0};  // frame time, any monotonic clock (wrap safe)
};

struct TrackerEvent {
  enum Type : uint8_t { NOTE_ON, NOTE_OFF };
  Type type{NOTE_ON};
  int midi{0};
  float frequency{0.0f};  // NOTE_ON: Hz of the filtered pitch
  float cents{0.0f};      // NOTE_ON: deviation of the filtered pitch from `midi`
  uint32_t duration_ms{0};  // NOTE_OFF: first stable frame to last voiced frame
  uint32_t t_ms{0};
  uint32_t start_ms{0};  // NOTE_ON: first stable frame, before confirmation delay
  uint32_t end_ms{0};  // NOTE_OFF: time of the last frame that belonged to the note
};

class NoteTracker {
 public:
  static constexpr size_t MEDIAN_WINDOW = 5;
  static constexpr size_t MAX_EVENTS_PER_FRAME = 2;  // note-off of the old note + note-on of the new one

  void configure(const NoteTrackerConfig &config);
  void reset();
  bool note_active() const { return this->active_; }
  int current_midi() const { return this->active_ ? this->cur_midi_ : -1; }

  /// Feeds one frame; writes up to MAX_EVENTS_PER_FRAME events to `out` and returns their number.
  size_t update(const TrackerFrame &frame, TrackerEvent *out);
  /// Ends a sounding note at `t_ms` (stop, restart) and resets the tracker. Returns 0 or 1 events.
  size_t flush(uint32_t t_ms, TrackerEvent *out);

 protected:
  float push_median_(float midi);
  void clear_pitch_state_();
  void begin_note_(int midi, float filtered, uint32_t t_ms, float level_db, TrackerEvent *out, size_t &n);
  void end_note_(uint32_t t_ms, TrackerEvent *out, size_t &n);

  NoteTrackerConfig cfg_;
  float window_[MEDIAN_WINDOW]{};
  size_t window_count_{0};
  size_t window_head_{0};

  bool active_{false};
  int cur_midi_{0};
  uint32_t note_start_ms_{0};
  uint32_t note_end_ms_{0};  // last frame that belonged to the current note
  bool have_voiced_{false};
  uint32_t last_voiced_ms_{0};

  bool have_candidate_{false};
  int cand_midi_{0};
  uint32_t cand_since_ms_{0};

  float peak_db_{-120.0f};
  bool dipped_{false};
  float dip_db_{0.0f};
};

}  // namespace dsp
}  // namespace pitch_detector
}  // namespace esphome
