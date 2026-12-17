#pragma once

#ifdef USE_ESP32

#include <cstdint>
#include <string>
#include <vector>

#include <esp_gap_bt_api.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

namespace esphome::a2dp_speaker {

struct DiscoveredDevice {
  uint64_t mac;
  std::string name;
};

class BtDiscovery {
 public:
  BtDiscovery() = default;
  ~BtDiscovery();
  BtDiscovery(const BtDiscovery &) = delete;
  BtDiscovery &operator=(const BtDiscovery &) = delete;
  bool setup(uint8_t max_devices);
  bool start(uint32_t duration_ms, std::vector<uint64_t> excluded);
  void cancel();
  bool active() const;
  void gap_event(esp_bt_gap_cb_event_t event, esp_bt_gap_cb_param_t *param);
  bool poll();
  const std::vector<DiscoveredDevice> &results() const { return this->results_; }

 protected:
  void cancel_(bool discard_results);

  struct Candidate {
    uint64_t mac;
    std::string name;
    uint8_t name_quality{0};
    bool audio{false};
  };
  SemaphoreHandle_t mutex_{nullptr};
  uint8_t max_devices_{0};
  bool active_{false};
  bool started_{false};
  bool draining_{false};
  bool after_cancel_{false};
  bool stop_seen_{false};
  bool finished_{false};
  uint64_t deadline_ms_{0};
  uint64_t drain_deadline_ms_{0};
  std::vector<uint64_t> excluded_;
  std::vector<Candidate> candidates_;
  std::vector<DiscoveredDevice> results_;
};

}  // namespace esphome::a2dp_speaker
#endif
