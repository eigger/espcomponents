#include "device_registry.h"
#include <algorithm>
#include <cassert>
#include <iostream>
#include <string>

using esphome::a2dp_speaker::DeviceRegistry;
namespace esphome {
Preferences *global_preferences = nullptr;
}
constexpr uint64_t MANUAL = 0x112233445566ULL;
constexpr uint64_t A = 0xAABBCCDDEE01ULL;
constexpr uint64_t B = 0xAABBCCDDEE02ULL;
constexpr uint64_t C = 0xAABBCCDDEE03ULL;

void persistence_and_selection() {
  esphome::Preferences prefs;
  esphome::global_preferences = &prefs;
  DeviceRegistry r;
  r.add_manual(MANUAL, "Living room");
  r.setup(100, 2, true);
  assert(r.initial_address() == MANUAL && prefs.writes == 0);
  assert(r.discover(A, "Speaker"));
  assert(!r.discover(A, "Duplicate") && !r.discover(MANUAL, "Manual"));
  assert(!r.discover(0, "Invalid") && !r.discover(0x1000000000000ULL, "Invalid"));
  assert(r.discover(B, "Other") && !r.discover(C, "Full scan"));
  assert(prefs.writes == 0);
  r.clear_scan(A);
  assert(r.lookup(r.label(A)) == A && r.label(B).empty());
  r.connected(A);
  assert(r.is_saved(A) && prefs.writes == 1);
  r.connected(A);
  assert(prefs.writes == 1);
  DeviceRegistry restored;
  restored.add_manual(MANUAL, "Living room");
  restored.setup(100, 2, true);
  assert(restored.initial_address() == A && restored.is_saved(A));
  assert(restored.label(MANUAL) == "Living room");
  assert(restored.options().size() == 2);
  DeviceRegistry disabled;
  disabled.add_manual(MANUAL, "Living room");
  disabled.setup(100, 2, false);
  assert(disabled.initial_address() == MANUAL);
  DeviceRegistry isolated;
  isolated.setup(101, 2, true);
  assert(isolated.initial_address() == 0 && isolated.options().empty());
  assert(!restored.forget(MANUAL));
  assert(restored.forget(A) && !restored.is_saved(A));
  assert(!restored.forget(A));
  DeviceRegistry forgotten;
  forgotten.add_manual(MANUAL, "Living room");
  forgotten.setup(100, 2, true);
  assert(forgotten.initial_address() == MANUAL && !forgotten.is_saved(A));
}

void capacity_and_manual_restore() {
  esphome::Preferences prefs;
  esphome::global_preferences = &prefs;
  DeviceRegistry r;
  r.add_manual(MANUAL, "Manual");
  r.setup(200, 1, true);
  r.connected(MANUAL);
  assert(prefs.writes == 1);
  r.connected(MANUAL);
  assert(prefs.writes == 1);
  assert(r.discover(A, "A"));
  r.connected(A);
  assert(r.full() && r.is_saved(A));
  r.clear_scan(A);  // The selected speaker is already saved and must not consume a scan slot.
  assert(r.lookup(r.label(A)) == A);
  assert(r.discover(B, "B"));
  const unsigned writes = prefs.writes;
  r.connected(B);
  assert(!r.is_saved(B) && r.is_saved(A) && prefs.writes == writes);
  DeviceRegistry restored;
  restored.add_manual(MANUAL, "Manual");
  restored.setup(200, 1, true);
  assert(restored.initial_address() == A && !restored.is_saved(B));
  assert(restored.forget(A) && !restored.full());
  assert(restored.discover(B, "B"));
  restored.connected(B);
  assert(restored.is_saved(B));
}

void manual_only_and_known_addresses() {
  esphome::Preferences prefs;
  esphome::global_preferences = &prefs;
  DeviceRegistry discovery;
  discovery.add_manual(MANUAL, "Manual");
  discovery.setup(400, 2, true);
  assert(discovery.discover(A, "Saved"));
  discovery.connected(A);
  assert(discovery.discover(B, "Scan only"));
  auto known = discovery.known_addresses();
  assert(known.size() == 2 && known[0] == MANUAL && known[1] == A);
  DeviceRegistry manual;
  manual.add_manual(MANUAL, "Manual");
  manual.setup(400, 0, true);
  assert(manual.initial_address() == MANUAL && !manual.is_saved(A));
  assert(manual.options().size() == 1 && manual.label(A).empty());
  assert(!manual.discover(B, "Disabled") && manual.full());
  known = manual.known_addresses();
  assert(known.size() == 1 && known[0] == MANUAL);
  DeviceRegistry no_manual;
  no_manual.setup(400, 0, true);
  assert(no_manual.initial_address() == 0 && no_manual.options().empty());
}

void labels_and_utf8() {
  esphome::Preferences prefs;
  esphome::global_preferences = &prefs;
  DeviceRegistry r;
  r.add_manual(MANUAL, "Speaker (AA:BB:CC:DD:EE:01)");
  r.add_manual(C, "Speaker (AA:BB:CC:DD:EE:01)*");
  r.setup(300, 3, true);
  assert(r.discover(A, "Speaker"));
  assert(r.label(A) == "Speaker (AA:BB:CC:DD:EE:01)**");
  assert(r.lookup(r.label(A)) == A && r.lookup(r.label(MANUAL)) == MANUAL);
  std::string utf8(62, 'x');
  utf8 += "\xE2\x82\xAC";  // Euro sign crosses the 63-byte name limit.
  assert(r.discover(B, utf8.c_str()));
  assert(r.label(B) == std::string(62, 'x') + " (AA:BB:CC:DD:EE:02)");
  r.connected(B);
  DeviceRegistry restored;
  restored.add_manual(MANUAL, "Speaker (AA:BB:CC:DD:EE:01)");
  restored.add_manual(C, "Speaker (AA:BB:CC:DD:EE:01)*");
  restored.setup(300, 3, true);
  assert(restored.label(B) == r.label(B));
  assert(restored.discover(A, "Speaker"));
  assert(restored.label(A) == r.label(A));
}

int main() {
  persistence_and_selection();
  capacity_and_manual_restore();
  labels_and_utf8();
  manual_only_and_known_addresses();
  std::cout << "DeviceRegistry tests passed\n";
}
