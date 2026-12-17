#include "bt_discovery.h"
#include <cassert>
#include <cstdint>
#include <iostream>
#include <vector>

using esphome::a2dp_speaker::BtDiscovery;
static int64_t clock_us = 0;
static int cancellations = 0;
static uint8_t inquiry_units = 0;
int64_t esp_timer_get_time() {
  return clock_us;
}
int esp_bt_gap_start_discovery(int, uint8_t units, uint8_t) {
  inquiry_units = units;
  return ESP_OK;
}
int esp_bt_gap_cancel_discovery() {
  ++cancellations;
  return ESP_OK;
}

static void state(BtDiscovery &d, int value) {
  esp_bt_gap_cb_param_t p{};
  p.disc_st_chg.state = value;
  d.gap_event(ESP_BT_GAP_DISC_STATE_CHANGED_EVT, &p);
}
static void result(BtDiscovery &d, uint64_t mac, std::vector<esp_bt_gap_dev_prop_t> &props) {
  esp_bt_gap_cb_param_t p{};
  for (int i = 5; i >= 0; --i) {
    p.disc_res.bda[i] = static_cast<uint8_t>(mac);
    mac >>= 8;
  }
  p.disc_res.num_prop = static_cast<int>(props.size());
  p.disc_res.prop = props.data();
  d.gap_event(ESP_BT_GAP_DISC_RES_EVT, &p);
}
static esp_bt_gap_dev_prop_t cod(uint32_t &value) {
  return {ESP_BT_GAP_DEV_PROP_COD, 4, &value};
}
static void start(BtDiscovery &d, uint32_t ms = 1000, std::vector<uint64_t> excluded = {}) {
  assert(d.start(ms, std::move(excluded)));
  state(d, ESP_BT_GAP_DISCOVERY_STARTED);
}
static void stop(BtDiscovery &d) {
  clock_us += inquiry_units * 1280000LL;
  state(d, ESP_BT_GAP_DISCOVERY_STOPPED);
  assert(d.poll());
  assert(!d.poll());
}

static void filter_excluded_and_capacity() {
  BtDiscovery d;
  assert(d.setup(1));
  start(d, 1000, {0x010203040506ULL});
  uint32_t audio = 4 << 8;
  uint32_t other = 1 << 8;
  std::vector<esp_bt_gap_dev_prop_t> a{cod(audio)}, b{cod(other)};
  result(d, 0x010203040506ULL, a);  // Excluded device cannot consume the only slot.
  result(d, 0x111111111111ULL, b);  // A non-audio device is evicted for an audio result.
  result(d, 0x222222222222ULL, a);
  stop(d);
  assert(d.results().size() == 1);
  assert(d.results()[0].mac == 0x222222222222ULL);
  assert(d.results()[0].name == "Unnamed");
  start(d);
  result(d, 0x111111111111ULL, b);
  stop(d);
  assert(d.results().empty());
}

static void duplicate_name_and_eir() {
  BtDiscovery d;
  assert(d.setup(2));
  start(d);
  uint32_t audio = 1 << 18;
  std::vector<esp_bt_gap_dev_prop_t> a{cod(audio)};
  result(d, 0xABCDEF123456ULL, a);
  uint8_t short_name[] = {4, ESP_BT_EIR_TYPE_SHORT_LOCAL_NAME, 'O', 'l', 'd', 0};
  std::vector<esp_bt_gap_dev_prop_t> s{{ESP_BT_GAP_DEV_PROP_EIR, sizeof(short_name), short_name}};
  result(d, 0xABCDEF123456ULL, s);
  uint8_t full_name[] = {7, ESP_BT_EIR_TYPE_CMPL_LOCAL_NAME, 'S', 'p', 'e', 'a', 'k', 'r', 0};
  std::vector<esp_bt_gap_dev_prop_t> f{{ESP_BT_GAP_DEV_PROP_EIR, sizeof(full_name), full_name}};
  result(d, 0xABCDEF123456ULL, f);
  result(d, 0xABCDEF123456ULL, s);
  stop(d);
  assert(d.results().size() == 1);
  assert(d.results()[0].mac == 0xABCDEF123456ULL);
  assert(d.results()[0].name == "Speakr");
}

static void cancel_restart_and_timeout() {
  BtDiscovery d;
  assert(d.setup(2));
  start(d);
  uint32_t audio = 4 << 8;
  std::vector<esp_bt_gap_dev_prop_t> a{cod(audio)};
  result(d, 1, a);
  int before = cancellations;
  d.cancel();
  assert(!d.active() && cancellations == before + 1);
  assert(d.poll() && d.results().empty() && !d.poll());
  assert(!d.start(1000, {}));  // wait for the old inquiry to drain
  state(d, ESP_BT_GAP_DISCOVERY_STOPPED);
  assert(d.start(1000, {}));
  state(d, ESP_BT_GAP_DISCOVERY_STOPPED);  // old stop before new start does not finish it
  assert(d.active() && !d.poll());
  state(d, ESP_BT_GAP_DISCOVERY_STARTED);
  state(d, ESP_BT_GAP_DISCOVERY_STOPPED);  // second cancel completion after the next STARTED
  assert(d.active() && !d.poll());
  result(d, 2, a);
  clock_us += 1300000;
  state(d, ESP_BT_GAP_DISCOVERY_STOPPED);  // delayed completion during remote name resolution
  assert(d.active() && !d.poll());
  char name[] = "Late name";
  std::vector<esp_bt_gap_dev_prop_t> props{{ESP_BT_GAP_DEV_PROP_BDNAME, sizeof(name), name}};
  result(d, 2, props);
  clock_us += 4980000;
  assert(d.poll() && !d.poll());
  assert(d.results().size() == 1 && d.results()[0].mac == 2 && d.results()[0].name == "Late name");
  start(d, 1300);
  assert(inquiry_units == 2);
  result(d, 3, a);
  clock_us += 7559000;  // rounded 2560 ms plus 5000 ms grace
  assert(!d.poll());
  clock_us += 1000;
  assert(d.poll() && d.results().size() == 1 && d.results()[0].mac == 3);
  assert(!d.start(1000, {}));
  clock_us += 5000000;
  assert(d.start(1000, {}));  // drain has bounded expiry even without STOPPED
}

int main() {
  filter_excluded_and_capacity();
  duplicate_name_and_eir();
  cancel_restart_and_timeout();
  std::cout << "a2dp discovery tests passed\n";
}
