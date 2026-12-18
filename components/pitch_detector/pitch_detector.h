#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>

#include "esphome/components/microphone/microphone_source.h"
#include "esphome/components/ring_buffer/ring_buffer.h"
#include "esphome/core/automation.h"
#include "esphome/core/component.h"

#ifdef USE_SENSOR
#include "esphome/components/sensor/sensor.h"
#endif
#ifdef USE_TEXT_SENSOR
#include "esphome/components/text_sensor/text_sensor.h"
#endif
#ifdef USE_BINARY_SENSOR
#include "esphome/components/binary_sensor/binary_sensor.h"
#endif

#include "dsp_melody_matcher.h"
#include "dsp_note.h"
#include "dsp_note_history.h"
#include "dsp_note_tracker.h"
#include "dsp_preprocess.h"
#include "dsp_yin.h"

namespace esphome {
namespace pitch_detector {

// One analysed frame, produced by the analysis task and consumed by loop(). Plain data only.
struct FrameResult {
  bool voiced{false};      // level gate and confidence threshold passed
  float frequency{0.0f};   // Hz, 0 when !voiced
  float confidence{0.0f};  // 0 when the level gate or YIN rejected the frame
  float level_db{-120.0f};
  uint32_t t_ms{0};   // end of the frame on the sample clock of the analysis (0 at the last start())
  uint32_t epoch{0};  // changes at every analysis (re)start so loop() can drop its tracking state
};

// Payload of `on_note` / `on_note_end` (variable `x`). duration_ms is 0 for on_note.
struct NoteEvent {
  int midi{0};
  std::string name;
  float frequency{0.0f};
  float cents{0.0f};
  uint32_t duration_ms{0};
};

class PitchDetector : public Component {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::LATE; }

  void set_microphone_source(microphone::MicrophoneSource *source) { this->mic_source_ = source; }
  void set_min_frequency(float hz) { this->min_frequency_ = hz; }
  void set_max_frequency(float hz) { this->max_frequency_ = hz; }
  void set_min_level(float db) { this->min_level_db_ = db; }
  void set_confidence_threshold(float threshold) { this->confidence_threshold_ = threshold; }
  void set_a4_reference(float hz) { this->a4_reference_ = hz; }
  void set_solfege(bool solfege) { this->naming_ = solfege ? dsp::NoteNaming::SOLFEGE : dsp::NoteNaming::ENGLISH; }
  void set_auto_start(bool auto_start) { this->auto_start_ = auto_start; }
  void set_publish_interval(uint32_t ms) { this->publish_interval_ms_ = ms; }
  void set_min_note_duration(uint32_t ms) { this->min_note_ms_ = ms; }
  void set_hysteresis(float cents) { this->hysteresis_cents_ = cents; }
  void set_release(uint32_t ms) { this->release_ms_ = ms; }

  void add_on_note_callback(std::function<void(const NoteEvent &)> &&cb) {
    this->on_note_callbacks_.push_back(std::move(cb));
  }
  void add_on_note_end_callback(std::function<void(const NoteEvent &)> &&cb) {
    this->on_note_end_callbacks_.push_back(std::move(cb));
  }
  void add_melody(Trigger<> *trigger, const std::vector<int> &notes, dsp::MatchMode mode, bool merge_repeats,
                  int tolerance, uint32_t max_gap_ms, uint32_t cooldown_ms);
  /// Clears the recent notes (`history`), the melody matcher history and its cooldowns.
  void reset_melody();
  void set_history_max_gap(uint32_t ms) { this->history_.set_max_gap(ms); }

#ifdef USE_SENSOR
  void set_frequency_sensor(sensor::Sensor *s) { this->frequency_sensor_ = s; }
  void set_cents_sensor(sensor::Sensor *s) { this->cents_sensor_ = s; }
  void set_confidence_sensor(sensor::Sensor *s) { this->confidence_sensor_ = s; }
  void set_level_sensor(sensor::Sensor *s) { this->level_sensor_ = s; }
#endif
#ifdef USE_TEXT_SENSOR
  void set_note_text_sensor(text_sensor::TextSensor *s) { this->note_text_sensor_ = s; }
  void set_history_text_sensor(text_sensor::TextSensor *s) { this->history_text_sensor_ = s; }
#endif
#ifdef USE_BINARY_SENSOR
  void set_voiced_binary_sensor(binary_sensor::BinarySensor *s) { this->voiced_binary_sensor_ = s; }
#endif

  /// Starts the microphone source and the analysis (no-op effect on the microphone when `passive`).
  void start();
  /// Stops the microphone source; the analysis task stays alive and idles.
  void stop();
  bool is_running() const { return this->active_.load(); }

 protected:
  static void task_entry_(void *arg);
  void task_main_();
  // Task context only.
  void reset_analysis_();
  bool configure_analysis_(uint32_t sample_rate);
  void process_hop_();

  // loop() context only.
  void handle_result_(const FrameResult &result);
  void handle_note_on_(const dsp::TrackerEvent &event);
  void handle_note_off_(const dsp::TrackerEvent &event, bool replaced);
  void reset_tracking_();
  void end_active_note_();  // on_note_end / note-off for a note still sounding, then no note is active
  void publish_continuous_(uint32_t now);
  void publish_note_(int midi);  // midi < 0 = no note
  void publish_history_();
  NoteEvent make_event_(int midi, float frequency, float cents, uint32_t duration_ms) const;
  void publish_idle_state_();
  void log_stats_(uint32_t now);

  // Configuration.
  microphone::MicrophoneSource *mic_source_{nullptr};
  float min_frequency_{70.0f};
  float max_frequency_{3000.0f};
  float min_level_db_{-50.0f};
  float confidence_threshold_{0.85f};
  float a4_reference_{440.0f};
  dsp::NoteNaming naming_{dsp::NoteNaming::ENGLISH};
  bool auto_start_{true};
  uint32_t publish_interval_ms_{500};
  uint32_t min_note_ms_{100};
  float hysteresis_cents_{50.0f};
  uint32_t release_ms_{80};
  std::vector<std::function<void(const NoteEvent &)>> on_note_callbacks_;
  std::vector<std::function<void(const NoteEvent &)>> on_note_end_callbacks_;
  std::vector<Trigger<> *> melody_triggers_;  // index = pattern index in matcher_

#ifdef USE_SENSOR
  sensor::Sensor *frequency_sensor_{nullptr};
  sensor::Sensor *cents_sensor_{nullptr};
  sensor::Sensor *confidence_sensor_{nullptr};
  sensor::Sensor *level_sensor_{nullptr};
#endif
#ifdef USE_TEXT_SENSOR
  text_sensor::TextSensor *note_text_sensor_{nullptr};
  text_sensor::TextSensor *history_text_sensor_{nullptr};
#endif
#ifdef USE_BINARY_SENSOR
  binary_sensor::BinarySensor *voiced_binary_sensor_{nullptr};
#endif

  // Shared between mic callback, loop() and the task.
  std::unique_ptr<ring_buffer::RingBuffer> ring_buffer_;
  QueueHandle_t result_queue_{nullptr};
  TaskHandle_t task_handle_{nullptr};
  std::atomic<bool> active_{false};
  std::atomic<bool> reset_request_{false};
  std::atomic<uint32_t> requested_rate_{0};
  std::atomic<uint32_t> dropped_samples_{0};  // mic data that did not fit into the ring buffer
  std::atomic<uint32_t> dropped_results_{0};  // results that did not fit into the queue
  std::atomic<uint32_t> frames_{0};
  std::atomic<uint32_t> max_process_us_{0};

  // Task-owned analysis state.
  dsp::Yin yin_;
  dsp::DcBlocker dc_blocker_;
  uint32_t sample_rate_{0};
  size_t frame_size_{0};
  size_t hop_size_{0};
  size_t hops_seen_{0};
  size_t staged_bytes_{0};
  uint64_t clock_samples_{0};  // samples consumed since the last reset (analysis time base)
  uint32_t epoch_{0};
  std::vector<float> frame_;
  std::vector<int16_t> hop_;

  // loop()-owned publishing state.
  FrameResult latest_;
  float latest_cents_{0.0f};
  bool was_active_{false};
  bool initial_published_{false};
  bool have_new_result_{false};
  uint32_t last_publish_ms_{0};
  uint32_t last_stats_ms_{0};
  bool freq_is_nan_{false};
  int note_midi_{-1};  // published note (NoteTracker output), -1 = none
  uint32_t loop_epoch_{0};
  dsp::NoteTracker tracker_;
  dsp::MelodyMatcher matcher_;
  std::vector<size_t> matched_;
  dsp::NoteHistory history_;
  bool history_published_{false};
  float last_note_frequency_{0.0f};
  float last_note_cents_{0.0f};
  uint32_t last_dropped_samples_{0};
  uint32_t last_dropped_results_{0};
};

}  // namespace pitch_detector
}  // namespace esphome
