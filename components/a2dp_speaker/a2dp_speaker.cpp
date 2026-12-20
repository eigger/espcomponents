#include "a2dp_speaker.h"

#ifdef USE_ESP32

#include <algorithm>
#include <cmath>
#include <cstring>

#include <esp_attr.h>
#include <esp_bt.h>
#include <esp_idf_version.h>
#include <esp_system.h>
#include <esp_bt_main.h>
#include <esp_heap_caps.h>
#include <esp_timer.h>
#include <freertos/task.h>

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome::a2dp_speaker {

static const char *const TAG = "a2dp_speaker";

// A2DP SBC as configured by Bluedroid: 44.1 kHz, 16-bit, stereo.
static constexpr uint32_t SAMPLE_RATE = 44100;
static constexpr uint32_t BYTES_PER_FRAME = 4;
static constexpr uint32_t BYTES_PER_SECOND = SAMPLE_RATE * BYTES_PER_FRAME;

static constexpr size_t EVENT_QUEUE_LENGTH = 16;
static constexpr uint32_t STREAM_START_TIMEOUT_MS = 5000;
static constexpr uint32_t STREAM_SUSPEND_TIMEOUT_MS = 3000;
static constexpr uint32_t DISCONNECT_TIMEOUT_MS = 5000;
static constexpr uint32_t STREAM_START_RETRY_MS = 1000;
static constexpr uint8_t MAX_START_FAILURES = 3;
// With stream_start_delay: how long to wait for the speaker's AVRCP connect before counting the delay anyway.
static constexpr uint32_t AVRCP_WAIT_MS = 3000;
static constexpr float SOFTWARE_VOLUME_MIN_DB = -50.0f;
static constexpr int32_t UNITY_Q15 = 32768;

A2DPSpeaker *A2DPSpeaker::instance = nullptr;

// Each maximum has one producer. The main loop can only reset it to zero.
static void record_gap(std::atomic<uint32_t> &maximum, uint32_t previous, uint32_t now) {
  if (previous != 0 && now - previous > maximum.load())
    maximum.store(now - previous);
}

// Single producer per maximum. Do not log or allocate on the Bluetooth or decoder task.
static void record_duration(std::atomic<uint32_t> &maximum, uint32_t start_us) {
  const uint32_t duration = uint32_t(esp_timer_get_time()) - start_us;
  if (duration > maximum.load(std::memory_order_relaxed))
    maximum.store(duration, std::memory_order_relaxed);
}

// One speaker per device. Store only a tagged integer in RTC memory, never a pointer.
// This is the loop's last location, not necessarily the task running when the watchdog fired.
enum class LoopPhase : uint32_t { OUTSIDE, EVENTS, PLAYBACK, DEVICES, LINK, STATUS, STATS, CHECK, START, SUSPEND };
static constexpr const char *PHASE_NAMES[] = {"outside", "events", "playback", "devices", "link",
                                              "status", "stats", "check", "start", "suspend"};
static constexpr uint32_t PHASE_TAG = 0xA2D10000;
static RTC_NOINIT_ATTR volatile uint32_t retained_phase;

static void mark_phase(LoopPhase phase) { retained_phase = PHASE_TAG + static_cast<uint32_t>(phase); }

// Called only on the main loop. A delayed phase can include preemption by other tasks.
static void next_phase(LoopPhase phase) {
  static uint32_t since = 0;
  const uint32_t previous = retained_phase - PHASE_TAG;
  const uint32_t now = millis();
  if (phase != LoopPhase::EVENTS && now - since >= 50 && previous < sizeof(PHASE_NAMES) / sizeof(PHASE_NAMES[0]))
    ESP_LOGW(TAG, "Slow A2DP phase=%s elapsed_ms=%" PRIu32, PHASE_NAMES[previous], now - since);
  since = now;
  mark_phase(phase);
}

static uint32_t ms_to_bytes(uint32_t ms) {
  return static_cast<uint32_t>((static_cast<uint64_t>(ms) * BYTES_PER_SECOND / 1000) & ~(BYTES_PER_FRAME - 1));
}

const char *link_state_to_string(LinkState state) {
  switch (state) {
    case LinkState::IDLE:
      return "idle";
    case LinkState::CONNECTING:
      return "connecting";
    case LinkState::CONNECTED:
      return "connected";
    case LinkState::STARTING:
      return "starting";
    case LinkState::STREAMING:
      return "streaming";
    case LinkState::SUSPENDING:
      return "suspending";
    case LinkState::DISCONNECTING:
      return "disconnecting";
  }
  return "unknown";
}

const char *keep_alive_to_string(KeepAlive keep_alive) {
  switch (keep_alive) {
    case KeepAlive::NONE:
      return "none";
    case KeepAlive::LINK:
      return "link";
    case KeepAlive::STREAM:
      return "stream";
  }
  return "unknown";
}

void A2DPSpeaker::set_address(uint64_t address) {
  for (int i = 0; i < 6; i++)
    this->peer_address_[i] = static_cast<uint8_t>(address >> (8 * (5 - i)));
}

void A2DPSpeaker::setup() {
  if (instance != nullptr) {
    ESP_LOGE(TAG, "Only one a2dp_speaker is supported");
    this->mark_failed();
    return;
  }
  instance = this;
  const uint32_t previous = retained_phase - PHASE_TAG;
  retained_phase = 0;
  if (this->log_stats_interval_ms_ != 0) {
    const auto reason = esp_reset_reason();
    if ((reason == ESP_RST_TASK_WDT || reason == ESP_RST_WDT || reason == ESP_RST_PANIC) &&
        previous < sizeof(PHASE_NAMES) / sizeof(PHASE_NAMES[0]))
      this->previous_phase_ = PHASE_NAMES[previous];
  }

  this->recovery_bytes_ = ms_to_bytes(std::min<uint32_t>(350, this->buffer_duration_ms_ / 2));
  this->event_queue_ = xQueueCreate(EVENT_QUEUE_LENGTH, sizeof(BtEvent));
  this->ring_buffer_ = ring_buffer::RingBuffer::create(std::max<uint32_t>(ms_to_bytes(this->buffer_duration_ms_), 4096));
  if (this->event_queue_ == nullptr || this->ring_buffer_ == nullptr) {
    ESP_LOGE(TAG, "Failed to allocate the audio buffer");
    this->mark_failed();
    return;
  }

  this->set_volume(this->volume_);
#ifdef USE_A2DP_SPEAKER_SELECT
  this->devices_.setup(this->preference_key_, this->scan_limit_, this->restore_device_);
  this->peer_mac_ = this->selected_ = this->devices_.initial_address();
  this->set_address(this->selected_);
  if (this->scan_duration_ && !this->discovery_.setup(this->scan_limit_)) {
    ESP_LOGE(TAG, "Discovery setup failed");
    this->mark_failed();
    return;
  }
#endif

  if (!this->init_bluetooth_()) {
    this->mark_failed();
    return;
  }
  this->last_activity_ = millis();
#ifdef USE_A2DP_SPEAKER_SELECT
  this->refresh_devices_();
  this->preview_(this->selected_);
#endif
}

bool A2DPSpeaker::init_bluetooth_() {
  esp_err_t err;

  if (esp_bt_controller_get_status() == ESP_BT_CONTROLLER_STATUS_IDLE) {
    // Classic only: give the BLE controller memory back to the heap.
    esp_bt_controller_mem_release(ESP_BT_MODE_BLE);
    esp_bt_controller_config_t bt_cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
    bt_cfg.mode = ESP_BT_MODE_CLASSIC_BT;
    if ((err = esp_bt_controller_init(&bt_cfg)) != ESP_OK) {
      ESP_LOGE(TAG, "Controller init failed: %s", esp_err_to_name(err));
      return false;
    }
  }
  if (esp_bt_controller_get_status() == ESP_BT_CONTROLLER_STATUS_INITED) {
    if ((err = esp_bt_controller_enable(ESP_BT_MODE_CLASSIC_BT)) != ESP_OK) {
      ESP_LOGE(TAG, "Controller enable failed: %s", esp_err_to_name(err));
      return false;
    }
  }

  if (esp_bluedroid_get_status() == ESP_BLUEDROID_STATUS_UNINITIALIZED) {
    esp_bluedroid_config_t bluedroid_cfg = BT_BLUEDROID_INIT_CONFIG_DEFAULT();
    bluedroid_cfg.ssp_en = true;
    if ((err = esp_bluedroid_init_with_cfg(&bluedroid_cfg)) != ESP_OK) {
      ESP_LOGE(TAG, "Bluedroid init failed: %s", esp_err_to_name(err));
      return false;
    }
  }
  if (esp_bluedroid_get_status() == ESP_BLUEDROID_STATUS_INITIALIZED) {
    if ((err = esp_bluedroid_enable()) != ESP_OK) {
      ESP_LOGE(TAG, "Bluedroid enable failed: %s", esp_err_to_name(err));
      return false;
    }
  }

  if ((err = esp_bt_gap_register_callback(A2DPSpeaker::gap_callback)) != ESP_OK) {
    ESP_LOGE(TAG, "GAP callback registration failed: %s", esp_err_to_name(err));
    return false;
  }
  esp_bt_gap_set_device_name(this->device_name_);

  // Secure Simple Pairing without input or display ("Just Works"); legacy pairing answers PIN 0000.
  esp_bt_io_cap_t iocap = ESP_BT_IO_CAP_NONE;
  esp_bt_gap_set_security_param(ESP_BT_SP_IOCAP_MODE, &iocap, sizeof(uint8_t));
  esp_bt_pin_code_t pin_code{};
  esp_bt_gap_set_pin(ESP_BT_PIN_TYPE_VARIABLE, 0, pin_code);

  // AVRCP before A2DP: Bluedroid only offers AVRCP if it is up when the A2DP source is enabled. Speakers open an AVRCP
  // channel right after connecting; refusing it makes some of them retry and stutter during the first seconds.
  // Not fatal: A2DP works without it.
  if ((err = esp_avrc_ct_register_callback(A2DPSpeaker::avrc_ct_callback)) != ESP_OK ||
      (err = esp_avrc_ct_init()) != ESP_OK ||
      (err = esp_avrc_tg_register_callback(A2DPSpeaker::avrc_tg_callback)) != ESP_OK ||
      (err = esp_avrc_tg_init()) != ESP_OK) {
    ESP_LOGW(TAG, "AVRCP init failed: %s", esp_err_to_name(err));
  }

  if ((err = esp_a2d_register_callback(A2DPSpeaker::a2dp_callback)) != ESP_OK ||
      (err = esp_a2d_source_register_data_callback(A2DPSpeaker::data_callback)) != ESP_OK ||
      (err = esp_a2d_source_init()) != ESP_OK) {
    ESP_LOGE(TAG, "A2DP source init failed: %s", esp_err_to_name(err));
    return false;
  }

  // Connectable so a speaker that reconnects on power-up can reach us; never discoverable.
  esp_bt_gap_set_scan_mode(ESP_BT_CONNECTABLE, ESP_BT_NON_DISCOVERABLE);
  return true;
}

void A2DPSpeaker::dump_config() {
  if (this->previous_phase_ != nullptr)
    ESP_LOGW(TAG, "Previous reset: last A2DP loop phase=%s", this->previous_phase_);
  ESP_LOGCONFIG(TAG,
                "A2DP Speaker:\n"
                "  Peer: %02X:%02X:%02X:%02X:%02X:%02X\n"
                "  Device name: %s\n"
                "  Connect timeout: %" PRIu32 " ms\n"
                "  Idle disconnect: %" PRIu32 " ms\n"
                "  Preroll: %" PRIu32 " ms\n"
                "  Stream start delay: %" PRIu32 " ms\n"
                "  Keep alive: %s%s\n"
                "  Reconnect interval: %" PRIu32 " ms\n"
                "  Buffer: %" PRIu32 " ms\n"
                "  Timeout: %" PRIu32 " ms",
                this->peer_address_[0], this->peer_address_[1], this->peer_address_[2], this->peer_address_[3],
                this->peer_address_[4], this->peer_address_[5], this->device_name_, this->connect_timeout_ms_,
                this->idle_disconnect_ms_, this->preroll_ms_, this->stream_start_delay_ms_,
                keep_alive_to_string(this->keep_alive_),
                this->keep_alive_dither_ ? " (dither)" : "", this->reconnect_interval_ms_, this->buffer_duration_ms_,
                this->timeout_ms_.value_or(0));
  if (this->is_failed())
    ESP_LOGE(TAG, "  Setup failed");
}

// ---------------------------------------------------------------------------------------------------------------------
// speaker::Speaker

void A2DPSpeaker::set_startup_buffer_ms(uint32_t ms) {
  this->startup_bytes_ = ms_to_bytes(std::min(ms, this->buffer_duration_ms_));
}

void A2DPSpeaker::start() {
  if (this->is_failed())
    return;
  speaker::State state = this->state_;
  if (state == speaker::STATE_STOPPED || state == speaker::STATE_STOPPING) {
    this->finishing_ = false;
    this->wrote_since_start_ = false;
    this->state_ = speaker::STATE_STARTING;
    this->start_requested_ = true;
  }
}

size_t A2DPSpeaker::play(const uint8_t *data, size_t length, TickType_t ticks_to_wait) {
  if (this->is_failed())
    return 0;

  speaker::State state = this->state_;
  if (state == speaker::STATE_STOPPED || state == speaker::STATE_STOPPING)
    this->start();

  if (this->state_ != speaker::STATE_RUNNING) {
    // The main loop has not picked up the start yet; wait like the I2S speaker does.
    vTaskDelay(ticks_to_wait);
    ticks_to_wait = 0;
    if (this->state_ != speaker::STATE_RUNNING)
      return 0;
  }

  // A timeout may have stopped playback between the first state check and this write.
  PlaybackTimeout::Guard guard(this->timeout_);
  if (!guard || this->state_ != speaker::STATE_RUNNING)
    return 0;

  if (length > 0) {
    // Only the direct ESPHome decoder may change its own priority. Never boost a
    // mixer, the main loop, the HTTP reader, or the Bluetooth callback.
    if (!this->wrote_since_start_ && this->decoder_priority_ > 0 && this->decoder_priority_ < configMAX_PRIORITIES) {
      const char *name = pcTaskGetName(nullptr);
      if (std::strcmp(name, "ann_decode") == 0 || std::strcmp(name, "med_decode") == 0)
        vTaskPrioritySet(nullptr, this->decoder_priority_);
    }
  }

  if (this->discard_) {
    if (length > 0) {
      this->timeout_.mark_write(millis());
      this->wrote_since_start_ = true;
    }
    // No speaker to play to: drop the audio, and report it as played so a mixer source in front drains at once.
    if (length >= BYTES_PER_FRAME)
      this->audio_output_callback_.call(length / BYTES_PER_FRAME, esp_timer_get_time());
    return length;
  }

  // Audio is buffered while the link is still coming up; a full buffer blocks the pipeline until it streams.
  const bool timing = this->log_stats_interval_ms_ != 0;
  const uint32_t begin_us = timing ? uint32_t(esp_timer_get_time()) : 0;
  const size_t written = this->ring_buffer_->write_without_replacement(data, length, ticks_to_wait);
  if (timing)
    record_duration(this->max_write_us_, begin_us);
  if (written == 0)
    return 0;
  const uint32_t now = millis();
  this->timeout_.mark_write(now);
  this->wrote_since_start_ = true;
  if (timing) {
    this->pcm_rates_.written.fetch_add(written, std::memory_order_relaxed);
    record_gap(this->max_pcm_gap_ms_, this->last_pcm_ms_.exchange(now), now);
  }
  return written;
}

void A2DPSpeaker::stop() {
  if (this->state_ == speaker::STATE_STOPPED)
    return;
  this->state_ = speaker::STATE_STOPPED;
  this->start_requested_ = false;
  this->disconnect_pending_ = false;
  this->finishing_ = false;
  this->discard_ = false;
  this->reset_buffer_();
  this->last_activity_ = millis();
}

void A2DPSpeaker::finish() {
  speaker::State state = this->state_;
  if (state == speaker::STATE_STARTING || state == speaker::STATE_RUNNING)
    this->finishing_ = true;
}

bool A2DPSpeaker::has_buffered_data() const {
  return this->ring_buffer_ != nullptr && this->ring_buffer_->available() > 0;
}

void A2DPSpeaker::set_volume(float volume) {
  this->volume_ = volume;
  int32_t factor;
  if (volume >= 1.0f) {
    factor = UNITY_Q15;
  } else if (volume < 0.001f) {
    factor = 0;
  } else {
    float db = SOFTWARE_VOLUME_MIN_DB * (1.0f - volume);
    factor = static_cast<int32_t>(std::pow(10.0f, db / 20.0f) * UNITY_Q15);
  }
  this->volume_q15_ = this->mute_state_ ? 0 : factor;
}

void A2DPSpeaker::set_mute_state(bool mute_state) {
  this->mute_state_ = mute_state;
  this->set_volume(this->volume_);
}

void A2DPSpeaker::end_playback_() {
  if (this->discard_)
    this->discard_playback_();  // settle anything written after the discard, before the flag is cleared
  this->finishing_ = false;
  this->discard_ = false;
  this->state_ = speaker::STATE_STOPPED;
  this->last_activity_ = millis();
}

void A2DPSpeaker::reset_buffer_() {
  this->buffering_ = false;
  this->reset_recovery_ = true;
  this->last_pcm_ms_ = 0;
  if (this->ring_buffer_ != nullptr)
    this->ring_buffer_->reset();
}

// ---------------------------------------------------------------------------------------------------------------------
// Link control

void A2DPSpeaker::discard_playback_() {
  this->discard_ = true;
  if (this->ring_buffer_ == nullptr)
    return;
  // Report the dropped frames as played, so a mixer in front settles its pipeline counters.
  // Count only what is really read here: the Bluetooth task may be reading the same buffer, and it reports its own.
  uint8_t scratch[256];
  size_t bytes = 0;
  while (true) {
    size_t got = this->ring_buffer_->read(scratch, sizeof(scratch), 0);
    if (got == 0)
      break;
    bytes += got;
  }
  if (bytes >= BYTES_PER_FRAME)
    this->audio_output_callback_.call(bytes / BYTES_PER_FRAME, esp_timer_get_time());
}

void A2DPSpeaker::connect() {
#ifdef USE_A2DP_SPEAKER_SELECT
  if (!this->selected_ || this->unbond_mac_) {
    ESP_LOGW(TAG, "Select a speaker before connecting");
    return;
  }
#endif
  this->user_disconnected_ = false;
  this->user_wants_link_ = true;
  if (!this->is_connected())
    this->immediate_connect_ = true;
  this->next_connect_at_ = millis();
}

void A2DPSpeaker::disconnect() {
#ifdef USE_A2DP_SPEAKER_SELECT
  this->select_connect_ = false;
#endif
  this->user_wants_link_ = false;
  this->user_disconnected_ = true;  // keep-alive stays off until connect() or the next playback
  this->streaming_ = false;         // before discarding, so the Bluetooth task stops reading
  if (this->start_requested_)
    this->disconnect_pending_ = true;  // loop() has not begun this playback yet: keep the order of start/disconnect
  if (this->state_ != speaker::STATE_STOPPED)
    this->discard_playback_();  // end the current playback; no auto-reconnect until the next one
  switch (this->link_state_) {
    case LinkState::CONNECTED:
    case LinkState::STARTING:
    case LinkState::STREAMING:
    case LinkState::SUSPENDING:
    case LinkState::CONNECTING:
      this->streaming_ = false;
      esp_a2d_source_disconnect(this->peer_address_);
      this->set_link_state_(LinkState::DISCONNECTING);
      break;
    default:
      break;
  }
}

bool A2DPSpeaker::is_connected() const {
  switch (this->link_state_) {
    case LinkState::CONNECTED:
    case LinkState::STARTING:
    case LinkState::STREAMING:
    case LinkState::SUSPENDING:
      return true;
    default:
      return false;
  }
}

bool A2DPSpeaker::is_peer_(const esp_bd_addr_t address) const {
  return std::memcmp(address, this->peer_address_, sizeof(esp_bd_addr_t)) == 0;
}

void A2DPSpeaker::set_link_state_(LinkState state) {
  if (state == this->link_state_)
    return;
  ESP_LOGD(TAG, "Link: %s -> %s", link_state_to_string(this->link_state_), link_state_to_string(state));
  if (this->link_state_ == LinkState::STREAMING) {
    // The deadline for (re)reaching STREAMING counts from here, so a speaker-side pause mid-song gets the full time.
    this->playback_started_at_ = millis();
  }
  this->link_state_ = state;
  this->status_dirty_ = true;
  this->link_state_since_ = millis();
}

void A2DPSpeaker::notify_disconnected_() {
  if (!this->connected_notified_)
    return;
  this->connected_notified_ = false;
  this->disconnected_callback_.call();
}

bool A2DPSpeaker::wants_stream_() const {
#ifdef USE_A2DP_SPEAKER_SELECT
  if (!this->selected_ || this->scanning_ || this->scan_pending_)
    return false;
#endif
  bool playing = this->state_ != speaker::STATE_STOPPED;
  if (playing)
    return !this->discard_;
  return this->keep_alive_ == KeepAlive::STREAM && !this->user_disconnected_;
}

// Longest wait between the A2DP connect and the stream start that stream_start_delay can cause.
uint32_t A2DPSpeaker::stream_settle_ms_() const {
  return this->stream_start_delay_ms_ == 0 ? 0 : AVRCP_WAIT_MS + this->stream_start_delay_ms_;
}

void A2DPSpeaker::begin_connect_() {
  // Keep a selection pending across the retry for a late DISCONNECTED event.
  this->immediate_connect_ = false;
  ESP_LOGI(TAG, "Connecting to %02X:%02X:%02X:%02X:%02X:%02X", this->peer_address_[0], this->peer_address_[1],
           this->peer_address_[2], this->peer_address_[3], this->peer_address_[4], this->peer_address_[5]);
  esp_err_t err = esp_a2d_source_connect(this->peer_address_);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "Connect request failed: %s", esp_err_to_name(err));
    this->connect_failed_();
    return;
  }
  this->set_link_state_(LinkState::CONNECTING);
}

void A2DPSpeaker::connect_failed_() {
#ifdef USE_A2DP_SPEAKER_SELECT
  this->select_connect_ = false;
#endif
  ESP_LOGW(TAG, "Could not connect to the speaker (is it on and in range?)");
  this->streaming_ = false;
  this->set_link_state_(LinkState::IDLE);
  this->next_connect_at_ = millis() + this->reconnect_interval_ms_;
  if (this->state_ != speaker::STATE_STOPPED) {
    // Drop what is buffered and what is still coming so the media player finishes instead of hanging.
    this->discard_playback_();
  }
  if (!this->connect_failed_reported_) {
    this->connect_failed_reported_ = true;
    this->connect_failed_callback_.call();
  }
}

void A2DPSpeaker::start_failed_(const char *reason) {
  this->start_failures_++;
  if (this->start_failures_ >= MAX_START_FAILURES) {
    this->stream_failed_(reason);
    return;
  }
  ESP_LOGW(TAG, "%s, retrying (%u/%u)", reason, this->start_failures_, MAX_START_FAILURES);
  this->next_start_at_ = millis() + STREAM_START_RETRY_MS;
  this->set_link_state_(LinkState::CONNECTED);
}

void A2DPSpeaker::stream_failed_(const char *reason) {
#ifdef USE_A2DP_SPEAKER_SELECT
  this->select_connect_ = false;
#endif
  // The link is up but audio does not flow. Give up on this playback and drop the link: a media ctrl command whose
  // ack never came stays pending in Bluedroid, and only a disconnect clears it.
  ESP_LOGW(TAG, "%s, giving up and disconnecting", reason);
  this->start_failures_ = 0;
  this->streaming_ = false;
  if (this->state_ != speaker::STATE_STOPPED)
    this->discard_playback_();
  const bool report = !this->connect_failed_reported_;
  this->connect_failed_reported_ = true;
  // Between playbacks (keep_alive) back off further, so a speaker that keeps refusing audio is not hammered.
  const uint32_t back_off = this->state_ == speaker::STATE_STOPPED ? 4 * this->reconnect_interval_ms_
                                                                    : this->reconnect_interval_ms_;
  this->next_connect_at_ = millis() + back_off;
  if (this->link_state_ == LinkState::IDLE || this->link_state_ == LinkState::CONNECTING) {
    this->set_link_state_(LinkState::IDLE);
  } else {
    esp_a2d_source_disconnect(this->peer_address_);
    this->set_link_state_(LinkState::DISCONNECTING);
  }
  // Last: the user callback may call connect(), which must not be overwritten by the back-off above.
  if (report)
    this->connect_failed_callback_.call();
}

void A2DPSpeaker::loop() {
  const bool timing = this->log_stats_interval_ms_ != 0;
  const uint32_t entered = timing ? millis() : 0;
  if (timing) {
    if (this->loop_exit_ms_ != 0)
      this->max_outside_ms_ = std::max(this->max_outside_ms_, entered - this->loop_exit_ms_);
    next_phase(LoopPhase::EVENTS);
  }
  this->process_bt_events_();
  if (timing)
    next_phase(LoopPhase::PLAYBACK);

  if (this->start_requested_.exchange(false) && this->state_ == speaker::STATE_STARTING) {
    // New playback: forget a previous failure and connect right away. play() cannot write before RUNNING, so this
    // reset only drops audio left over from the previous playback.
    this->reset_buffer_();
    this->discard_ = false;
    this->start_failures_ = 0;
    this->playback_started_at_ = millis();
    this->connect_failed_reported_ = false;
    this->user_disconnected_ = false;
    if (this->disconnect_pending_.exchange(false)) {
      // disconnect() came after start(): the playback begins already cancelled.
      // The cancelled playback is dropped, but a connect() issued since then is the user's last word on the link.
      this->user_disconnected_ = !this->user_wants_link_;
#ifdef USE_A2DP_SPEAKER_SELECT
      if (this->select_connect_)
        this->user_disconnected_ = false;
#endif
      this->discard_ = true;
    }
    if (!this->is_connected())
      this->immediate_connect_ = true;
    this->next_connect_at_ = millis();
    this->timeout_.mark_write(millis());
    this->buffering_ = this->startup_bytes_ != 0;
    this->state_ = speaker::STATE_RUNNING;
  }

  // A play() that passed the discard check just before it was set may still have written; settle those frames too.
  if (this->discard_ && this->ring_buffer_ != nullptr && this->ring_buffer_->available() > 0)
    this->discard_playback_();

  if (this->state_ == speaker::STATE_RUNNING) {
    const bool drained = this->discard_ || this->ring_buffer_->available() == 0;
    if (this->finishing_ && drained) {
      this->end_playback_();
    } else if (drained && this->wrote_since_start_ && this->timeout_ms_.has_value() &&
               this->timeout_.expired(*this->timeout_ms_, [] { return millis(); })) {
      const bool stopped = this->timeout_.try_stop(
          *this->timeout_ms_, [] { return millis(); },
          [this] {
            return this->state_ == speaker::STATE_RUNNING &&
                   (this->discard_ || this->ring_buffer_->available() == 0);
          },
          [this] { this->end_playback_(); });
      if (stopped && timing)
        ESP_LOGI(TAG, "PCM timeout: no writes for at least %" PRIu32 " ms", *this->timeout_ms_);
    }
  }

#ifdef USE_A2DP_SPEAKER_SELECT
  if (timing)
    next_phase(LoopPhase::DEVICES);
  this->update_devices_();
  if (!this->selected_ && this->state_ == speaker::STATE_RUNNING && !this->discard_) {
    this->discard_playback_();
    if (!this->connect_failed_reported_) {
      this->connect_failed_reported_ = true;
      this->connect_failed_callback_.call();
    }
  }
#endif
  if (timing)
    next_phase(LoopPhase::LINK);
  this->update_link_();
#ifdef USE_A2DP_SPEAKER_TEXT_SENSOR
  if (timing)
    next_phase(LoopPhase::STATUS);
  if (this->status_dirty_)
    this->publish_status_();
#endif
  if (timing) {
    next_phase(LoopPhase::STATS);
    this->log_stats_();
    this->loop_exit_ms_ = millis();
    this->max_loop_ms_ = std::max(this->max_loop_ms_, this->loop_exit_ms_ - entered);
    next_phase(LoopPhase::OUTSIDE);
  }
}

void A2DPSpeaker::media_ctrl_(esp_a2d_media_ctrl_t command) {
  if (this->log_stats_interval_ms_ == 0) {
    esp_a2d_media_ctrl(command);
    return;
  }
  const auto phase = command == ESP_A2D_MEDIA_CTRL_START ? LoopPhase::START
                     : command == ESP_A2D_MEDIA_CTRL_SUSPEND ? LoopPhase::SUSPEND
                                                             : LoopPhase::CHECK;
  const uint32_t parent = retained_phase;
  mark_phase(phase);
  const int64_t begin = esp_timer_get_time();
  const auto result = esp_a2d_media_ctrl(command);
  const int64_t elapsed = esp_timer_get_time() - begin;
  retained_phase = parent;
  ESP_LOGI(TAG, "BT ctrl: cmd=%s submit_us=%" PRId64 " result=%d", PHASE_NAMES[static_cast<uint32_t>(phase)],
           elapsed, int(result));
}

void A2DPSpeaker::update_link_() {
  const uint32_t now = millis();
  const bool playing = this->state_ != speaker::STATE_STOPPED;
  if (playing)
    this->last_activity_ = now;

  const bool want_stream = this->wants_stream_();
  const bool keep_link = this->keep_alive_ != KeepAlive::NONE && !this->user_disconnected_;
  bool want_link = want_stream || keep_link || this->user_wants_link_;
  bool force_connect = this->user_wants_link_;
#ifdef USE_A2DP_SPEAKER_SELECT
  force_connect |= this->select_connect_;
  want_link |= this->select_connect_;
  if (this->link_state_ == LinkState::IDLE &&
      (this->unbond_mac_ || !this->selected_ || this->peer_mac_ != this->selected_ || this->scanning_ || this->scan_pending_))
    return;
#endif
  const uint32_t in_state = now - this->link_state_since_;

  // A playback must reach STREAMING in time, whatever the link does (refused starts, stuck IDF commands).
  if (playing && !this->discard_ && this->link_state_ != LinkState::STREAMING &&
      now - this->playback_started_at_ >=
          this->connect_timeout_ms_ + this->stream_settle_ms_() + 2 * STREAM_START_TIMEOUT_MS) {
    this->stream_failed_("Audio stream did not start in time");
    return;
  }

  switch (this->link_state_) {
    case LinkState::IDLE:
      if (want_link && (!this->discard_ || force_connect) &&
          static_cast<int32_t>(now - this->next_connect_at_) >= 0)
        this->begin_connect_();
      break;

    case LinkState::CONNECTING:
      // Bluedroid cannot cancel a connect in progress (a disconnect request is dropped while opening); it gives up
      // on its own. A late CONNECTED or DISCONNECTED is still handled.
      if (in_state >= this->connect_timeout_ms_)
        this->connect_failed_();
      break;

    case LinkState::CONNECTED:
      if (want_stream) {
        if (static_cast<int32_t>(now - this->next_start_at_) >= 0) {
          this->media_ctrl_(ESP_A2D_MEDIA_CTRL_CHECK_SRC_RDY);
          this->set_link_state_(LinkState::STARTING);
        }
      } else if (!want_link && now - this->last_activity_ >= this->idle_disconnect_ms_) {
        ESP_LOGI(TAG, "Idle, disconnecting");
        esp_a2d_source_disconnect(this->peer_address_);
        this->set_link_state_(LinkState::DISCONNECTING);
      }
      break;

    case LinkState::STARTING:
      if (in_state >= STREAM_START_TIMEOUT_MS)
        this->start_failed_("Audio stream did not start");
      break;

    case LinkState::STREAMING:
      if (!want_stream) {
        this->streaming_ = false;
        this->media_ctrl_(ESP_A2D_MEDIA_CTRL_SUSPEND);
        this->set_link_state_(LinkState::SUSPENDING);
      }
      break;

    case LinkState::SUSPENDING:
      if (in_state >= STREAM_SUSPEND_TIMEOUT_MS)
        this->set_link_state_(LinkState::CONNECTED);
      break;

    case LinkState::DISCONNECTING:
      if (in_state >= DISCONNECT_TIMEOUT_MS) {
        this->set_link_state_(LinkState::IDLE);
        this->old_close_pending_ = true;
        this->notify_disconnected_();
      }
      break;
  }
}

void A2DPSpeaker::log_stats_() {
  if (this->log_stats_interval_ms_ == 0)
    return;
  const uint32_t now = millis();
  const uint32_t elapsed = now - this->last_stats_log_;
  if (elapsed < this->log_stats_interval_ms_)
    return;
  this->last_stats_log_ = now;
  ESP_LOGI(TAG, "Timing: loop_ms=%" PRIu32 " outside_ms=%" PRIu32 " read_us=%" PRIu32 " write_us=%" PRIu32
                " callback_us=%" PRIu32,
           this->max_loop_ms_, this->max_outside_ms_, this->max_read_us_.exchange(0),
           this->max_write_us_.exchange(0), this->max_callback_us_.exchange(0));
  this->max_loop_ms_ = this->max_outside_ms_ = 0;
  const uint32_t initial = this->started_with_bytes_.exchange(0);
  if (initial != 0)
    ESP_LOGI(TAG, "PCM start: buffered=%" PRIu32 " target=%" PRIu32, initial, this->startup_bytes_);
  const uint32_t input = PcmRates::sample(this->pcm_rates_.written, elapsed);
  const uint32_t output = PcmRates::sample(this->pcm_rates_.consumed, elapsed);
  const uint32_t demand = PcmRates::sample(this->pcm_rates_.requested, elapsed);
  ESP_LOGI(TAG, "PCM: in_Bps=%" PRIu32 " out_Bps=%" PRIu32 " bt_request_Bps=%" PRIu32 " window_ms=%" PRIu32,
           input, output, demand, elapsed);
  ESP_LOGI(TAG,
           "Stats: link=%s buffer=%u/%u underruns=%" PRIu32 " dropped_events=%" PRIu32
           " recoveries=%" PRIu32 " pcm_gap_ms=%" PRIu32 " bt_gap_ms=%" PRIu32
           " heap_internal=%u (largest %u) psram=%u",
           link_state_to_string(this->link_state_), (unsigned) this->ring_buffer_->available(),
           (unsigned) (this->ring_buffer_->available() + this->ring_buffer_->free()),
           this->underrun_count_.load(), this->dropped_events_.load(),
           this->recovery_count_.load(), this->max_pcm_gap_ms_.exchange(0), this->max_bt_gap_ms_.exchange(0),
           (unsigned) heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
           (unsigned) heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
           (unsigned) heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}

// ---------------------------------------------------------------------------------------------------------------------
// Bluetooth events (main loop side)

void A2DPSpeaker::process_bt_events_() {
  BtEvent event;
  while (xQueueReceive(this->event_queue_, &event, 0) == pdTRUE)
    this->handle_bt_event_(event);
}

void A2DPSpeaker::handle_bt_event_(const BtEvent &event) {
  switch (event.type) {
    case BtEvent::CONNECTION_STATE: {
      bool accepted_peer = this->is_peer_(event.address);
#ifdef USE_A2DP_SPEAKER_SELECT
      // Still process the old peer's close, but never accept a late open after a switch.
      if (event.value == ESP_A2D_CONNECTION_STATE_CONNECTED && this->peer_mac_ != this->selected_)
        accepted_peer = false;
#endif
      if (!accepted_peer) {
        if (event.value == ESP_A2D_CONNECTION_STATE_CONNECTED) {
          ESP_LOGW(TAG, "Rejecting connection from %02X:%02X:%02X:%02X:%02X:%02X", event.address[0],
                   event.address[1], event.address[2], event.address[3], event.address[4], event.address[5]);
          esp_bd_addr_t address;
          std::memcpy(address, event.address, sizeof(address));
          esp_a2d_source_disconnect(address);
        }
        return;
      }
      if (event.value == ESP_A2D_CONNECTION_STATE_CONNECTING) {
        this->old_close_pending_ = false;
      } else if (event.value == ESP_A2D_CONNECTION_STATE_CONNECTED) {
        this->old_close_pending_ = false;
        if (this->is_connected())
          return;  // A duplicate connection event must not reset the current audio state.
        if (this->link_state_ == LinkState::DISCONNECTING) {
          // The previous disconnect is still in flight, even if another playback has since been requested.
          esp_a2d_source_disconnect(this->peer_address_);
          return;
        }
        ESP_LOGI(TAG, "Connected");
        this->immediate_connect_ = false;
        this->last_activity_ = millis();
        // Let the speaker finish its own connect work before audio starts: it opens AVRCP, then plays its connect
        // prompt and drops audio meanwhile. Count the delay from AVRCP, or after AVRCP_WAIT_MS for one that never
        // opens it. 0 starts at once.
        this->awaiting_avrcp_ = false;
        if (this->stream_start_delay_ms_ == 0) {
          this->next_start_at_ = millis();
        } else if (this->avrc_connected_) {
          this->next_start_at_ = millis() + this->stream_start_delay_ms_;
        } else {
          this->awaiting_avrcp_ = true;
          this->next_start_at_ = millis() + AVRCP_WAIT_MS + this->stream_start_delay_ms_;
        }
        this->start_failures_ = 0;
        if (this->user_disconnected_ && !this->user_wants_link_) {
          // A connect that was in flight when disconnect() was called: honour the disconnect, no on_connected.
          esp_a2d_source_disconnect(this->peer_address_);
          this->set_link_state_(LinkState::DISCONNECTING);
          return;
        }
        this->set_link_state_(LinkState::CONNECTED);
#ifdef USE_A2DP_SPEAKER_SELECT
        this->select_connect_ = false;
        this->devices_.connected(this->peer_mac_);
#endif
        if (!this->connected_notified_) {
          this->connected_notified_ = true;
          this->connected_callback_.call();
        }
      } else if (event.value == ESP_A2D_CONNECTION_STATE_DISCONNECTED) {
        const LinkState was = this->link_state_;
        if (this->old_close_pending_) {
          this->old_close_pending_ = false;
          if (was == LinkState::CONNECTING) {
            // The old close may have blocked our new request. Retry without failing the new playback.
            this->set_link_state_(LinkState::IDLE);
            this->immediate_connect_ = true;
            this->next_connect_at_ = millis();
            return;
          }
          if (was == LinkState::IDLE)
            return;
        }
        this->streaming_ = false;
        this->avrc_connected_ = false;
        this->awaiting_avrcp_ = false;
        if (was == LinkState::CONNECTING) {
          this->connect_failed_();
          return;
        }
        this->set_link_state_(LinkState::IDLE);
        // Only ever move the next attempt later: keep a longer back-off set by stream_failed_().
        const uint32_t candidate = millis() + this->reconnect_interval_ms_;
        // ...but not over an explicit connect() / new playback that arrived while the disconnect was in flight.
        if (!this->immediate_connect_ && static_cast<int32_t>(candidate - this->next_connect_at_) > 0)
          this->next_connect_at_ = candidate;
        if (was != LinkState::IDLE) {
          ESP_LOGI(TAG, "Disconnected");
          if (was != LinkState::DISCONNECTING && this->state_ != speaker::STATE_STOPPED) {
            // Lost the speaker mid-playback: drop the rest instead of blocking the media player.
            this->discard_playback_();
          }
        }
        this->notify_disconnected_();
      }
      break;
    }

    case BtEvent::AUDIO_STATE:
      if (!this->is_peer_(event.address))
        return;
      if (event.value == ESP_A2D_AUDIO_STATE_STARTED) {
        if (!this->is_connected())
          return;  // A late start from a disconnected link must not revive the old stream.
        if (this->link_state_ != LinkState::STREAMING) {
          this->preroll_bytes_ = ms_to_bytes(this->preroll_ms_);
          this->reset_recovery_ = true;
          this->streaming_ = true;
          this->start_failures_ = 0;
          this->connect_failed_reported_ = false;
          this->set_link_state_(LinkState::STREAMING);
        }
      } else {
        this->streaming_ = false;
        if (this->link_state_ == LinkState::STREAMING || this->link_state_ == LinkState::SUSPENDING ||
            this->link_state_ == LinkState::STARTING) {
          if (this->link_state_ != LinkState::SUSPENDING) {
            // The speaker suspended the stream itself; wait before asking to start again.
            this->next_start_at_ = millis() + STREAM_START_RETRY_MS;
          }
          this->set_link_state_(LinkState::CONNECTED);
        }
      }
      break;

    case BtEvent::MEDIA_CTRL_ACK: {
      const bool ok = event.status == ESP_A2D_MEDIA_CTRL_ACK_SUCCESS;
      if (event.value == ESP_A2D_MEDIA_CTRL_CHECK_SRC_RDY) {
        if (this->link_state_ != LinkState::STARTING)
          break;
        if (ok) {
          this->media_ctrl_(ESP_A2D_MEDIA_CTRL_START);
        } else {
          this->start_failed_("Speaker not ready for audio");
        }
      } else if (event.value == ESP_A2D_MEDIA_CTRL_START) {
        if (this->link_state_ != LinkState::STARTING)
          break;
        if (ok) {
          this->preroll_bytes_ = ms_to_bytes(this->preroll_ms_);
          this->reset_recovery_ = true;
          this->streaming_ = true;
          this->start_failures_ = 0;
          this->connect_failed_reported_ = false;
          this->set_link_state_(LinkState::STREAMING);
        } else {
          this->start_failed_("Audio stream start rejected");
        }
      } else if (event.value == ESP_A2D_MEDIA_CTRL_SUSPEND) {
        if (this->link_state_ == LinkState::SUSPENDING)
          this->set_link_state_(LinkState::CONNECTED);
      }
      break;
    }

    case BtEvent::AVRC_CONNECTION:
      if (!this->is_peer_(event.address))
        return;
      if (this->avrc_connected_ != (event.value != 0)) {
        this->avrc_connected_ = event.value != 0;
        ESP_LOGD(TAG, "AVRCP %s", this->avrc_connected_ ? "connected" : "disconnected");
      }
      if (this->avrc_connected_ && this->awaiting_avrcp_) {
        this->awaiting_avrcp_ = false;
        const uint32_t start_at = millis() + this->stream_start_delay_ms_;
        // Only ever earlier: AVRCP shortens the wait, it never cancels a retry back-off set since.
        if (static_cast<int32_t>(start_at - this->next_start_at_) < 0)
          this->next_start_at_ = start_at;
        ESP_LOGD(TAG, "Audio stream starts in %" PRIu32 " ms", this->stream_start_delay_ms_);
      }
      break;

    case BtEvent::BOND_REMOVED:
#ifdef USE_A2DP_SPEAKER_SELECT
      if (this->unbond_sent_) {
        uint64_t mac = 0;
        for (uint8_t b : event.address)
          mac = (mac << 8) | b;
        if (mac == this->unbond_mac_)
          this->finish_forget_(event.value == ESP_BT_STATUS_SUCCESS);
      }
#endif
      break;

    case BtEvent::AUTH_COMPLETE:
      if (event.value == ESP_BT_STATUS_SUCCESS) {
        ESP_LOGI(TAG, "Paired with %02X:%02X:%02X:%02X:%02X:%02X", event.address[0], event.address[1],
                 event.address[2], event.address[3], event.address[4], event.address[5]);
      } else {
        ESP_LOGW(TAG, "Pairing failed (status %u); put the speaker in pairing mode", event.value);
      }
      break;
  }
}

// ---------------------------------------------------------------------------------------------------------------------
// Bluedroid task side: copy events out, never touch main-loop state.

void A2DPSpeaker::queue_event_(const BtEvent &event) {
  if (xQueueSend(this->event_queue_, &event, 0) != pdTRUE)
    this->dropped_events_.fetch_add(1);
}

void A2DPSpeaker::gap_callback(esp_bt_gap_cb_event_t event, esp_bt_gap_cb_param_t *param) {
  A2DPSpeaker *self = instance;
  if (self == nullptr)
    return;
#ifdef USE_A2DP_SPEAKER_SELECT
  if (event == ESP_BT_GAP_DISC_RES_EVT || event == ESP_BT_GAP_DISC_STATE_CHANGED_EVT) {
    self->discovery_.gap_event(event, param);
    return;
  }
  auto allowed = [self](const esp_bd_addr_t address) { return self->pairing_allowed_(address); };
#else
  auto allowed = [self](const esp_bd_addr_t address) { return self->is_peer_(address); };
#endif
  switch (event) {
#ifdef USE_A2DP_SPEAKER_SELECT
    case ESP_BT_GAP_REMOVE_BOND_DEV_COMPLETE_EVT: {
      BtEvent ev{};
      ev.type = BtEvent::BOND_REMOVED;
      ev.value = param->remove_bond_dev_cmpl.status;
      std::memcpy(ev.address, param->remove_bond_dev_cmpl.bda, sizeof(esp_bd_addr_t));
      self->queue_event_(ev);
      break;
    }
#endif
    case ESP_BT_GAP_AUTH_CMPL_EVT: {
      BtEvent ev{};
      ev.type = BtEvent::AUTH_COMPLETE;
      ev.value = static_cast<uint8_t>(param->auth_cmpl.stat);
      std::memcpy(ev.address, param->auth_cmpl.bda, sizeof(esp_bd_addr_t));
      self->queue_event_(ev);
      break;
    }
    case ESP_BT_GAP_PIN_REQ_EVT: {
      esp_bt_pin_code_t pin{'0', '0', '0', '0'};
      // Only pair with the configured speaker.
      esp_bt_gap_pin_reply(param->pin_req.bda, allowed(param->pin_req.bda), 4, pin);
      break;
    }
    case ESP_BT_GAP_CFM_REQ_EVT:
      // SSP numeric comparison: no display here, accept ("Just Works") but only for the configured speaker.
      esp_bt_gap_ssp_confirm_reply(param->cfm_req.bda, allowed(param->cfm_req.bda));
      break;
    default:
      break;
  }
}

// Runs on the Bluetooth task. Bluedroid encodes SBC at bitpool 53 (328 kbps) by default; a lower bitpool cuts
// encoder, controller and radio time, which leaves more of the shared radio for Wi-Fi. Re-requests the codec
// configuration the stack reported with only the bitpool range lowered, so the peer's other choices are kept.
void A2DPSpeaker::limit_sbc_bitpool_(esp_a2d_cb_param_t *param) {
  const uint8_t limit = this->sbc_max_bitpool_.load();
  if (limit == 0 || param->audio_cfg.mcc.type != ESP_A2D_MCT_SBC)
    return;
  const esp_a2d_cie_sbc_t &sbc = param->audio_cfg.mcc.cie.sbc_info;
  if (sbc.max_bitpool <= limit) {
    ESP_LOGD(TAG, "SBC bitpool %u..%u", sbc.min_bitpool, sbc.max_bitpool);
    return;
  }
#if ESP_IDF_VERSION_MAJOR >= 6
  esp_a2d_mcc_t mcc = param->audio_cfg.mcc;
  mcc.cie.sbc_info.max_bitpool = limit;
  if (mcc.cie.sbc_info.min_bitpool > limit)
    mcc.cie.sbc_info.min_bitpool = limit;
  const esp_err_t err = esp_a2d_source_set_pref_mcc(param->audio_cfg.conn_hdl, &mcc);
  if (err == ESP_OK) {
    ESP_LOGI(TAG, "Limiting SBC bitpool %u -> %u", sbc.max_bitpool, limit);
  } else {
    ESP_LOGW(TAG, "Could not limit SBC bitpool: %s", esp_err_to_name(err));
  }
#else
  ESP_LOGW(TAG, "sbc_max_bitpool needs ESP-IDF 6 or newer; keeping bitpool %u", sbc.max_bitpool);
#endif
}

void A2DPSpeaker::a2dp_callback(esp_a2d_cb_event_t event, esp_a2d_cb_param_t *param) {
  A2DPSpeaker *self = instance;
  if (self == nullptr)
    return;
  BtEvent ev{};
  switch (event) {
    case ESP_A2D_CONNECTION_STATE_EVT:
      ev.type = BtEvent::CONNECTION_STATE;
      ev.value = static_cast<uint8_t>(param->conn_stat.state);
      std::memcpy(ev.address, param->conn_stat.remote_bda, sizeof(esp_bd_addr_t));
      break;
    case ESP_A2D_AUDIO_STATE_EVT:
      ev.type = BtEvent::AUDIO_STATE;
      ev.value = static_cast<uint8_t>(param->audio_stat.state);
      std::memcpy(ev.address, param->audio_stat.remote_bda, sizeof(esp_bd_addr_t));
      break;
    case ESP_A2D_AUDIO_CFG_EVT:
      self->limit_sbc_bitpool_(param);
      return;
    case ESP_A2D_MEDIA_CTRL_ACK_EVT:
      ev.type = BtEvent::MEDIA_CTRL_ACK;
      ev.value = static_cast<uint8_t>(param->media_ctrl_stat.cmd);
      ev.status = static_cast<uint8_t>(param->media_ctrl_stat.status);
      break;
    default:
      return;
  }
  self->queue_event_(ev);
}

void A2DPSpeaker::avrc_ct_callback(esp_avrc_ct_cb_event_t event, esp_avrc_ct_cb_param_t *param) {
  A2DPSpeaker *self = instance;
  if (self == nullptr || event != ESP_AVRC_CT_CONNECTION_STATE_EVT)
    return;
  BtEvent ev{};
  ev.type = BtEvent::AVRC_CONNECTION;
  ev.value = param->conn_stat.connected ? 1 : 0;
  std::memcpy(ev.address, param->conn_stat.remote_bda, sizeof(esp_bd_addr_t));
  self->queue_event_(ev);
}

void A2DPSpeaker::avrc_tg_callback(esp_avrc_tg_cb_event_t event, esp_avrc_tg_cb_param_t *param) {
  // Registered only so the speaker's AVRCP target requests are accepted; its commands are not used yet.
}

int32_t A2DPSpeaker::data_callback(uint8_t *data, int32_t length) {
  A2DPSpeaker *self = instance;
  if (self == nullptr || data == nullptr || length <= 0)
    return 0;
  if (self->log_stats_interval_ms_ == 0)
    return self->fill_audio_(data, length);
  const uint32_t begin_us = uint32_t(esp_timer_get_time());
  const int32_t result = self->fill_audio_(data, length);
  record_duration(self->max_callback_us_, begin_us);
  return result;
}

int32_t A2DPSpeaker::fill_audio_(uint8_t *data, int32_t length) {
  const size_t total = static_cast<size_t>(length);
  size_t offset = 0;

  if (this->streaming_) {
    const uint32_t now = millis();
    if (this->reset_recovery_.exchange(false)) {
      this->recovery_.reset();
      this->envelope_.reset();
      this->last_callback_ms_ = 0;
    }
    if (this->log_stats_interval_ms_ != 0) {
      this->pcm_rates_.requested.fetch_add(total, std::memory_order_relaxed);
      record_gap(this->max_bt_gap_ms_, this->last_callback_ms_, now);
      this->last_callback_ms_ = now;
    }
    // Preroll silence first: covers the speaker's connect chime and amplifier wake-up.
    uint32_t preroll = this->preroll_bytes_.load();
    if (preroll > 0) {
      size_t silence = std::min<size_t>(preroll, total);
      std::memset(data, 0, silence);
      this->preroll_bytes_.store(preroll - silence);
      offset = silence;
    }

    if (offset < total) {
      if (this->buffering_) {
        const size_t available = this->ring_buffer_->available();
        // A direct producer may stop writing without finish(). Release its short
        // tail at timeout so the main loop can observe an empty buffer and stop.
        const bool timed_out = this->timeout_ms_.has_value() &&
                               this->timeout_.expired(*this->timeout_ms_, [] { return millis(); });
        if (!startup_ready(available, this->startup_bytes_, this->finishing_ || timed_out)) {
          std::memset(data + offset, 0, total - offset);
          return length;
        }
        this->buffering_ = false;
        this->started_with_bytes_ = available;
      }
      if (this->recovery_.active()) {
        const bool draining = this->finishing_ || this->discard_ || this->state_ != speaker::STATE_RUNNING;
        if (this->recovery_.wait(now, this->ring_buffer_->available(), this->recovery_bytes_, draining)) {
          std::memset(data + offset, 0, total - offset);
          return length;
        }
        if (!draining)
          this->recovery_count_.fetch_add(1);
      }
      size_t wanted = (total - offset) & ~(size_t) (BYTES_PER_FRAME - 1);
      const bool timing = this->log_stats_interval_ms_ != 0;
      const uint32_t begin_us = timing ? uint32_t(esp_timer_get_time()) : 0;
      size_t got = this->ring_buffer_->read(data + offset, wanted, 0);
      if (timing)
        record_duration(this->max_read_us_, begin_us);
      got &= ~(size_t) (BYTES_PER_FRAME - 1);
      if (this->log_stats_interval_ms_ != 0)
        this->pcm_rates_.consumed.fetch_add(got, std::memory_order_relaxed);

      const int32_t factor = this->volume_q15_.load();
      if (factor != UNITY_Q15 && got > 0) {
        int16_t *samples = reinterpret_cast<int16_t *>(data + offset);
        for (size_t i = 0; i < got / sizeof(int16_t); i++)
          samples[i] = static_cast<int16_t>((static_cast<int32_t>(samples[i]) * factor) >> 15);
      }
      if (got > 0) {
        const size_t left = got < wanted ? 0 : this->ring_buffer_->available() / BYTES_PER_FRAME;
        this->envelope_.apply(reinterpret_cast<int16_t *>(data + offset), got / BYTES_PER_FRAME,
                              this->finishing_ ? PlaybackEnvelope::FADE_FRAMES : left);
        this->audio_output_callback_.call(got / BYTES_PER_FRAME, esp_timer_get_time());
      }

      if (got < wanted && this->state_ == speaker::STATE_RUNNING && !this->finishing_ && !this->discard_ &&
          this->wrote_since_start_) {
        this->underrun_count_.fetch_add(1);
        this->envelope_.silence();
        this->recovery_.begin();
      }
      offset += got;
    }
  }

  if (offset < total) {
    if (this->keep_alive_dither_ && this->state_ == speaker::STATE_STOPPED) {
      // Inaudible +-1 LSB noise for speakers that power off on digital silence.
      int16_t *samples = reinterpret_cast<int16_t *>(data + offset);
      for (size_t i = 0; i < (total - offset) / sizeof(int16_t); i++) {
        this->dither_state_ = this->dither_state_ * 1664525u + 1013904223u;
        samples[i] = static_cast<int16_t>((this->dither_state_ >> 30) & 1 ? 1 : -1);
      }
      offset += ((total - offset) / sizeof(int16_t)) * sizeof(int16_t);
    }
    std::memset(data + offset, 0, total - offset);
  }
  return length;
}

}  // namespace esphome::a2dp_speaker

#endif  // USE_ESP32
