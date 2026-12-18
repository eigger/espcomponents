#include "pitch_detector.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome {
namespace pitch_detector {

static const char *const TAG = "pitch_detector";

static constexpr uint32_t TASK_STACK_BYTES = 4096;
static constexpr UBaseType_t TASK_PRIORITY = 2;
static constexpr UBaseType_t RESULT_QUEUE_LENGTH = 8;
static constexpr uint32_t STATS_INTERVAL_MS = 10000;
static constexpr uint8_t NOTE_DEBOUNCE_FRAMES = 2;  // P2: raw per-frame note; P3 replaces this with the NoteTracker

void PitchDetector::setup() {
  if (this->mic_source_ == nullptr) {
    ESP_LOGE(TAG, "No microphone source");
    this->mark_failed();
    return;
  }

  uint32_t rate = this->mic_source_->get_audio_stream_info().get_sample_rate();
  if (rate == 0)
    rate = 16000;
  if (!this->configure_analysis_(rate)) {
    ESP_LOGE(TAG, "YIN initialisation failed (sample rate %u Hz, %.0f-%.0f Hz)", (unsigned) rate,
             this->min_frequency_, this->max_frequency_);
    this->mark_failed();
    return;
  }

  // About two frames of 16 bit samples. Internal RAM: the producer is the microphone task.
  this->ring_buffer_ = ring_buffer::RingBuffer::create(this->frame_size_ * 2 * sizeof(int16_t),
                                                       ring_buffer::RingBuffer::MemoryPreference::INTERNAL_FIRST);
  this->result_queue_ = xQueueCreate(RESULT_QUEUE_LENGTH, sizeof(FrameResult));
  if (this->ring_buffer_ == nullptr || this->result_queue_ == nullptr) {
    ESP_LOGE(TAG, "Out of memory (ring buffer / queue)");
    this->mark_failed();
    return;
  }

  // Runs in the microphone task: copy only, never block.
  this->mic_source_->add_data_callback([this](const std::vector<uint8_t> &data) {
    if (!this->active_.load(std::memory_order_relaxed))
      return;
    const size_t len = data.size() & ~static_cast<size_t>(1);
    if (len == 0)
      return;
    if (this->ring_buffer_->write_without_replacement(data.data(), len, 0, false) != len)
      this->dropped_samples_.fetch_add(len / sizeof(int16_t), std::memory_order_relaxed);
  });

  if (xTaskCreate(PitchDetector::task_entry_, "pitch_detector", TASK_STACK_BYTES, this, TASK_PRIORITY,
                  &this->task_handle_) != pdPASS) {
    ESP_LOGE(TAG, "Could not create the analysis task");
    this->mark_failed();
    return;
  }

  if (this->auto_start_)
    this->start();
}

void PitchDetector::dump_config() {
  ESP_LOGCONFIG(TAG, "Pitch Detector:");
  ESP_LOGCONFIG(TAG,
                "  Frequency range: %.0f-%.0f Hz\n"
                "  Min level: %.1f dBFS\n"
                "  Confidence threshold: %.2f\n"
                "  A4 reference: %.1f Hz\n"
                "  Note names: %s\n"
                "  Auto start: %s\n"
                "  Passive: %s\n"
                "  Publish interval: %ums",
                this->min_frequency_, this->max_frequency_, this->min_level_db_, this->confidence_threshold_,
                this->a4_reference_, this->naming_ == dsp::NoteNaming::SOLFEGE ? "solfege" : "english",
                YESNO(this->auto_start_), YESNO(this->mic_source_ != nullptr && this->mic_source_->is_passive()),
                (unsigned) this->publish_interval_ms_);
  if (this->sample_rate_ != 0) {
    ESP_LOGCONFIG(TAG, "  Sample rate: %u Hz, frame %u samples (max %.0f Hz)", (unsigned) this->sample_rate_,
                  (unsigned) this->frame_size_, this->yin_.effective_max_frequency());
  }
#ifdef USE_SENSOR
  LOG_SENSOR("  ", "Frequency", this->frequency_sensor_);
  LOG_SENSOR("  ", "Cents", this->cents_sensor_);
  LOG_SENSOR("  ", "Confidence", this->confidence_sensor_);
  LOG_SENSOR("  ", "Level", this->level_sensor_);
#endif
#ifdef USE_TEXT_SENSOR
  LOG_TEXT_SENSOR("  ", "Note", this->note_text_sensor_);
#endif
#ifdef USE_BINARY_SENSOR
  LOG_BINARY_SENSOR("  ", "Voiced", this->voiced_binary_sensor_);
#endif
}

void PitchDetector::start() {
  if (this->is_failed())
    return;
  const uint32_t rate = this->mic_source_->get_audio_stream_info().get_sample_rate();
  if (rate != 0)
    this->requested_rate_.store(rate);
  this->reset_request_.store(true);
  this->active_.store(true);
  this->mic_source_->start();
}

void PitchDetector::stop() {
  if (this->is_failed())
    return;
  this->active_.store(false);
  this->mic_source_->stop();
}

// ---------------------------------------------------------------------------------------------------------------------
// Analysis task
// ---------------------------------------------------------------------------------------------------------------------

void PitchDetector::task_entry_(void *arg) {
  static_cast<PitchDetector *>(arg)->task_main_();
  vTaskDelete(nullptr);
}

bool PitchDetector::configure_analysis_(uint32_t sample_rate) {
  dsp::YinConfig cfg;
  cfg.sample_rate = static_cast<float>(sample_rate);
  cfg.min_frequency = this->min_frequency_;
  cfg.max_frequency = this->max_frequency_;
  if (!this->yin_.init(cfg))
    return false;
  this->sample_rate_ = sample_rate;
  this->frame_size_ = this->yin_.frame_size();
  this->hop_size_ = this->frame_size_ / 2;
  this->frame_.assign(this->frame_size_, 0.0f);
  this->hop_.assign(this->hop_size_, 0);
  this->dc_blocker_.configure(static_cast<float>(sample_rate));
  this->reset_analysis_();
  return true;
}

void PitchDetector::reset_analysis_() {
  std::fill(this->frame_.begin(), this->frame_.end(), 0.0f);
  this->dc_blocker_.reset();
  this->hops_seen_ = 0;
  this->staged_bytes_ = 0;
}

void PitchDetector::task_main_() {
  while (true) {
    if (!this->active_.load()) {
      vTaskDelay(pdMS_TO_TICKS(50));
      continue;
    }
    if (this->reset_request_.exchange(false)) {
      const uint32_t rate = this->requested_rate_.exchange(0);
      if (rate != 0 && rate != this->sample_rate_ && !this->configure_analysis_(rate))
        ESP_LOGE(TAG, "YIN re-initialisation failed for %u Hz", (unsigned) rate);
      this->reset_analysis_();
      this->ring_buffer_->reset();
    }

    const size_t hop_bytes = this->hop_size_ * sizeof(int16_t);
    uint8_t *dst = reinterpret_cast<uint8_t *>(this->hop_.data()) + this->staged_bytes_;
    this->staged_bytes_ += this->ring_buffer_->read(dst, hop_bytes - this->staged_bytes_, pdMS_TO_TICKS(20));
    if (this->staged_bytes_ >= hop_bytes) {
      this->staged_bytes_ = 0;
      this->process_hop_();
    }
  }
}

void PitchDetector::process_hop_() {
  // Slide the overlapping frame by one hop (50 %); the DC blocker state runs continuously over the new samples.
  float *frame = this->frame_.data();
  std::memmove(frame, frame + this->hop_size_, this->hop_size_ * sizeof(float));
  this->dc_blocker_.process(this->hop_.data(), frame + this->hop_size_, this->hop_size_);
  if (this->hops_seen_ < 2 && ++this->hops_seen_ < 2)
    return;  // the first half of the frame is still empty

  const uint32_t t0 = micros();
  FrameResult result;
  result.level_db = dsp::rms_dbfs(frame, this->frame_size_);
  if (result.level_db >= this->min_level_db_) {
    const dsp::YinResult yin = this->yin_.process(frame);
    result.confidence = yin.confidence;
    if (yin.voiced && yin.confidence >= this->confidence_threshold_) {
      result.voiced = true;
      result.frequency = yin.frequency;
    }
  }
  const uint32_t elapsed = micros() - t0;

  this->frames_.fetch_add(1, std::memory_order_relaxed);
  uint32_t prev_max = this->max_process_us_.load(std::memory_order_relaxed);
  while (elapsed > prev_max && !this->max_process_us_.compare_exchange_weak(prev_max, elapsed)) {
  }
  if (xQueueSend(this->result_queue_, &result, 0) != pdTRUE)
    this->dropped_results_.fetch_add(1, std::memory_order_relaxed);
}

// ---------------------------------------------------------------------------------------------------------------------
// loop(): publishing (never blocks)
// ---------------------------------------------------------------------------------------------------------------------

void PitchDetector::loop() {
  const uint32_t now = millis();
  const bool active = this->active_.load();
  if (!this->initial_published_) {
    this->initial_published_ = true;
    this->publish_note_(-1);  // start from a known state ("" / off) instead of unknown
  }

  FrameResult result;
  while (xQueueReceive(this->result_queue_, &result, 0) == pdTRUE) {
    if (active)  // results queued before stop() are stale
      this->handle_result_(result);
  }

  if (this->was_active_ != active) {
    this->was_active_ = active;
    if (!active)
      this->publish_idle_state_();
  }
  if (!active)
    return;

  this->publish_continuous_(now);
  this->log_stats_(now);
}

void PitchDetector::handle_result_(const FrameResult &result) {
  this->latest_ = result;
  this->have_new_result_ = true;

  int midi = -1;
  if (result.voiced) {
    const dsp::NoteInfo note = dsp::nearest_note(result.frequency, this->a4_reference_);
    midi = note.midi;
    this->latest_cents_ = note.cents;
  }

  // Tiny debounce: a value must repeat in consecutive frames before it is published (P3: NoteTracker).
  if (midi == this->candidate_midi_) {
    if (this->candidate_count_ < 255)
      this->candidate_count_++;
  } else {
    this->candidate_midi_ = midi;
    this->candidate_count_ = 1;
  }
  if (this->candidate_count_ >= NOTE_DEBOUNCE_FRAMES && this->candidate_midi_ != this->note_midi_)
    this->publish_note_(this->candidate_midi_);
}

void PitchDetector::publish_note_(int midi) {
  this->note_midi_ = midi;
  char name[16] = "";
  if (midi >= 0)
    dsp::format_note_name(name, sizeof(name), midi, this->naming_);
  if (midi >= 0) {
    ESP_LOGD(TAG, "Note %s (%.1f Hz, %+.0f cent, confidence %.2f, level %.1f dBFS)", name, this->latest_.frequency,
             this->latest_cents_, this->latest_.confidence, this->latest_.level_db);
  } else {
    ESP_LOGD(TAG, "Note off");
  }
#ifdef USE_TEXT_SENSOR
  if (this->note_text_sensor_ != nullptr)
    this->note_text_sensor_->publish_state(name);
#endif
#ifdef USE_BINARY_SENSOR
  if (this->voiced_binary_sensor_ != nullptr)
    this->voiced_binary_sensor_->publish_state(midi >= 0);
#endif
}

void PitchDetector::publish_idle_state_() {
  // After stop(): clear what is shown so a frozen last note does not stay in Home Assistant.
  this->candidate_midi_ = -1;
  this->candidate_count_ = 0;
  this->have_new_result_ = false;
  if (this->note_midi_ != -1)
    this->publish_note_(-1);
#ifdef USE_SENSOR
  if (!this->freq_is_nan_) {
    this->freq_is_nan_ = true;
    if (this->frequency_sensor_ != nullptr)
      this->frequency_sensor_->publish_state(NAN);
    if (this->cents_sensor_ != nullptr)
      this->cents_sensor_->publish_state(NAN);
  }
#endif
}

void PitchDetector::publish_continuous_(uint32_t now) {
  if (!this->have_new_result_ || now - this->last_publish_ms_ < this->publish_interval_ms_)
    return;
  this->last_publish_ms_ = now;
  this->have_new_result_ = false;
#ifdef USE_SENSOR
  // Unvoiced: frequency and cents become unknown (NaN, published once); confidence and level keep reporting.
  if (this->latest_.voiced) {
    this->freq_is_nan_ = false;
    if (this->frequency_sensor_ != nullptr)
      this->frequency_sensor_->publish_state(this->latest_.frequency);
    if (this->cents_sensor_ != nullptr)
      this->cents_sensor_->publish_state(this->latest_cents_);
  } else if (!this->freq_is_nan_) {
    this->freq_is_nan_ = true;
    if (this->frequency_sensor_ != nullptr)
      this->frequency_sensor_->publish_state(NAN);
    if (this->cents_sensor_ != nullptr)
      this->cents_sensor_->publish_state(NAN);
  }
  if (this->confidence_sensor_ != nullptr)
    this->confidence_sensor_->publish_state(this->latest_.confidence);
  if (this->level_sensor_ != nullptr)
    this->level_sensor_->publish_state(this->latest_.level_db);
#endif
}

void PitchDetector::log_stats_(uint32_t now) {
  if (now - this->last_stats_ms_ < STATS_INTERVAL_MS)
    return;
  this->last_stats_ms_ = now;
  const uint32_t dropped_samples = this->dropped_samples_.load(std::memory_order_relaxed);
  const uint32_t dropped_results = this->dropped_results_.load(std::memory_order_relaxed);
  if (dropped_samples != this->last_dropped_samples_ || dropped_results != this->last_dropped_results_) {
    ESP_LOGW(TAG, "Dropped %u samples and %u results so far (analysis cannot keep up)", (unsigned) dropped_samples,
             (unsigned) dropped_results);
  }
  this->last_dropped_samples_ = dropped_samples;
  this->last_dropped_results_ = dropped_results;
  ESP_LOGV(TAG, "Stats: frames=%u dropped_samples=%u dropped_results=%u max_process=%uus stack_free=%u B",
           (unsigned) this->frames_.load(), (unsigned) dropped_samples, (unsigned) dropped_results,
           (unsigned) this->max_process_us_.exchange(0),
           (unsigned) uxTaskGetStackHighWaterMark(this->task_handle_));
}

}  // namespace pitch_detector
}  // namespace esphome
