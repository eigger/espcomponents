#include "../../../components/a2dp_speaker/playback_recovery.h"
#include <cassert>

int main() {
  esphome::a2dp_speaker::PlaybackRecovery recovery;
  assert(!recovery.wait(0, 4, 100, false));
  recovery.begin();
  assert(recovery.wait(10, 0, 100, false));
  assert(recovery.wait(900, 4, 100, false));
  assert(recovery.wait(1100, 96, 100, false));
  assert(!recovery.wait(1101, 100, 100, false));
  assert(!recovery.active());

  // A mixer may never finish. A short tail must drain even across millis() rollover.
  recovery.begin();
  assert(recovery.wait(UINT32_MAX - 99, 4, 100, false));
  assert(recovery.wait(399, 4, 100, false));
  assert(!recovery.wait(400, 4, 100, false));
  recovery.begin();
  assert(!recovery.wait(501, 4, 100, true));
  recovery.begin();
  recovery.reset();
  assert(!recovery.wait(502, 0, 100, false));
}
