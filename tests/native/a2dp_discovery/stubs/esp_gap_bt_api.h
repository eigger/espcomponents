#pragma once
#include <cstdint>
#define ESP_BT_GAP_MAX_BDNAME_LEN 248
#define ESP_BT_GAP_EIR_DATA_LEN 240
#define ESP_BT_EIR_TYPE_SHORT_LOCAL_NAME 0x08
#define ESP_BT_EIR_TYPE_CMPL_LOCAL_NAME 0x09
#define ESP_OK 0
#define ESP_BT_INQ_MODE_GENERAL_INQUIRY 0
enum esp_bt_gap_cb_event_t { ESP_BT_GAP_DISC_RES_EVT, ESP_BT_GAP_DISC_STATE_CHANGED_EVT };
enum { ESP_BT_GAP_DISCOVERY_STOPPED, ESP_BT_GAP_DISCOVERY_STARTED };
enum { ESP_BT_GAP_DEV_PROP_BDNAME = 1, ESP_BT_GAP_DEV_PROP_COD, ESP_BT_GAP_DEV_PROP_RSSI, ESP_BT_GAP_DEV_PROP_EIR };
struct esp_bt_gap_dev_prop_t { int type; int len; void *val; };
struct esp_bt_gap_cb_param_t {
  struct { uint8_t bda[6]; int num_prop; esp_bt_gap_dev_prop_t *prop; } disc_res;
  struct { int state; } disc_st_chg;
};
int esp_bt_gap_start_discovery(int mode, uint8_t units, uint8_t responses);
int esp_bt_gap_cancel_discovery();
