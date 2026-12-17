#pragma once

#ifdef USE_ESP32

#include <atomic>
#include <memory>

#include <esp_a2dp_api.h>
#include <esp_gap_bt_api.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

#include "esphome/components/ring_buffer/ring_buffer.h"
#include "esphome/components/speaker/speaker.h"
#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"

namespace esphome::a2dp_speaker {

/// How the link to the Bluetooth speaker is kept between playbacks.
enum class KeepAlive : uint8_t {
  NONE,    // connect when playback starts, disconnect after idle_disconnect
  LINK,    // stay connected, start the audio stream only while playing
  STREAM,  // stay connected and keep the audio stream running (silence between playbacks)
};

/// State of the Bluetooth link, owned by the main loop.
enum class LinkState : uint8_t {
  IDLE,           // not connected
  CONNECTING,     // esp_a2d_source_connect() sent
  CONNECTED,      // connected, audio stream suspended
  STARTING,       // media start requested
  STREAMING,      // audio stream running, the data callback is pulling audio
  SUSPENDING,     // media suspend requested
  DISCONNECTING,  // esp_a2d_source_disconnect() sent
};

const char *link_state_to_string(LinkState state);
const char *keep_alive_to_string(KeepAlive keep_alive);

class A2DPSpeaker : public speaker::Speaker, public Component {
 public:
  float get_setup_priority() const override { return setup_priority::BLUETOOTH; }
  void setup() override;
  void loop() override;
  void dump_config() override;

  // speaker::Speaker
  size_t play(const uint8_t *data, size_t length, TickType_t ticks_to_wait) override;
  size_t play(const uint8_t *data, size_t length) override { return this->play(data, length, 0); }
  void start() override;
  void stop() override;
  void finish() override;
  bool has_buffered_data() const override;
  void set_volume(float volume) override;
  void set_mute_state(bool mute_state) override;

  // Link control (main loop)
  void connect();
  void disconnect();
  bool is_connected() const;
  LinkState get_link_state() const { return this->link_state_; }

  // Configuration (codegen)
  void set_address(uint64_t address);
  void set_device_name(const char *name) { this->device_name_ = name; }
  void set_connect_timeout(uint32_t ms) { this->connect_timeout_ms_ = ms; }
  void set_idle_disconnect(uint32_t ms) { this->idle_disconnect_ms_ = ms; }
  void set_preroll(uint32_t ms) { this->preroll_ms_ = ms; }
  void set_keep_alive(KeepAlive keep_alive) { this->keep_alive_ = keep_alive; }
  void set_keep_alive_dither(bool dither) { this->keep_alive_dither_ = dither; }
  void set_reconnect_interval(uint32_t ms) { this->reconnect_interval_ms_ = ms; }
  void set_buffer_duration(uint32_t ms) { this->buffer_duration_ms_ = ms; }
  void set_timeout(uint32_t ms) { this->timeout_ms_ = ms; }
  void set_log_stats_interval(uint32_t ms) { this->log_stats_interval_ms_ = ms; }

  template<typename F> void add_on_connected_callback(F &&callback) {
    this->connected_callback_.add(std::forward<F>(callback));
  }
  template<typename F> void add_on_disconnected_callback(F &&callback) {
    this->disconnected_callback_.add(std::forward<F>(callback));
  }
  template<typename F> void add_on_connect_failed_callback(F &&callback) {
    this->connect_failed_callback_.add(std::forward<F>(callback));
  }

 protected:
  /// Bluetooth events copied out of the Bluedroid task and handled in loop().
  struct BtEvent {
    enum Type : uint8_t { CONNECTION_STATE, AUDIO_STATE, MEDIA_CTRL_ACK, AUTH_COMPLETE } type;
    uint8_t value;   // connection / audio state, media ctrl command, auth status
    uint8_t status;  // media ctrl ack status
    esp_bd_addr_t address;
  };

  bool init_bluetooth_();
  void process_bt_events_();
  void handle_bt_event_(const BtEvent &event);
  void update_link_();
  void begin_connect_();
  void connect_failed_();
  void start_failed_(const char *reason);
  void stream_failed_(const char *reason);
  void set_link_state_(LinkState state);
  bool wants_stream_() const;
  bool is_peer_(const esp_bd_addr_t address) const;
  void reset_buffer_();
  void discard_playback_();
  void end_playback_();
  void log_stats_();

  // Called from the Bluedroid task
  static void gap_callback(esp_bt_gap_cb_event_t event, esp_bt_gap_cb_param_t *param);
  static void a2dp_callback(esp_a2d_cb_event_t event, esp_a2d_cb_param_t *param);
  static int32_t data_callback(uint8_t *data, int32_t length);
  int32_t fill_audio_(uint8_t *data, int32_t length);
  void queue_event_(const BtEvent &event);

  static A2DPSpeaker *instance;  // Bluedroid callbacks carry no user context

  // Configuration
  esp_bd_addr_t peer_address_{};
  const char *device_name_{"ESPHome"};
  uint32_t connect_timeout_ms_{8000};
  uint32_t idle_disconnect_ms_{60000};
  uint32_t preroll_ms_{800};
  KeepAlive keep_alive_{KeepAlive::NONE};
  bool keep_alive_dither_{false};
  uint32_t reconnect_interval_ms_{15000};
  uint32_t buffer_duration_ms_{1000};
  uint32_t log_stats_interval_ms_{0};
  optional<uint32_t> timeout_ms_{};  // stop after this long without new audio (the mixer never calls finish())

  // Main loop state
  LinkState link_state_{LinkState::IDLE};
  uint32_t link_state_since_{0};
  uint32_t last_activity_{0};     // last time audio was played or requested (idle_disconnect)
  uint32_t next_connect_at_{0};   // reconnect back-off
  uint32_t next_start_at_{0};     // stream start retry back-off
  uint32_t playback_started_at_{0};  // deadline base for reaching STREAMING
  uint8_t start_failures_{0};     // consecutive failed stream starts
  uint32_t last_stats_log_{0};
  bool user_wants_link_{false};   // connect() action
  bool immediate_connect_{false};  // connect()/new playback asked to connect now: skip the reconnect back-off
  bool user_disconnected_{false}; // disconnect() action: no keep-alive until connect() or the next playback
  bool connect_failed_reported_{false};

  QueueHandle_t event_queue_{nullptr};
  std::unique_ptr<ring_buffer::RingBuffer> ring_buffer_;

  // Shared with the Bluedroid / audio tasks
  std::atomic<bool> start_requested_{false};
  std::atomic<bool> disconnect_pending_{false};  // disconnect() called while a start was still queued
  std::atomic<bool> finishing_{false};        // finish(): stop once the buffer has played out
  std::atomic<uint32_t> last_write_ms_{0};    // last play() call that delivered audio (timeout)
  std::atomic<bool> wrote_since_start_{false};  // timeout only counts once this playback delivered audio
  std::atomic<bool> discard_{false};          // connect failed: accept and drop audio so the pipeline can finish
  std::atomic<bool> streaming_{false};        // the data callback may consume the ring buffer
  std::atomic<uint32_t> preroll_bytes_{0};    // silence still to send before audio after a stream start
  std::atomic<int32_t> volume_q15_{32768};    // software volume, 32768 = unity
  std::atomic<uint32_t> underrun_count_{0};   // data callback found too little audio while playing
  std::atomic<uint32_t> dropped_events_{0};
  uint32_t dither_state_{0x12345678};

  CallbackManager<void()> connected_callback_;
  CallbackManager<void()> disconnected_callback_;
  CallbackManager<void()> connect_failed_callback_;
};

template<typename... Ts> class ConnectAction : public Action<Ts...>, public Parented<A2DPSpeaker> {
 public:
  void play(const Ts &...x) override { this->parent_->connect(); }
};

template<typename... Ts> class DisconnectAction : public Action<Ts...>, public Parented<A2DPSpeaker> {
 public:
  void play(const Ts &...x) override { this->parent_->disconnect(); }
};

template<typename... Ts> class IsConnectedCondition : public Condition<Ts...>, public Parented<A2DPSpeaker> {
 public:
  bool check(const Ts &...x) override { return this->parent_->is_connected(); }
};

}  // namespace esphome::a2dp_speaker

#endif  // USE_ESP32
