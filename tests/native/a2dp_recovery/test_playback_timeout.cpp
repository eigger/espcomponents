#include "../../../components/a2dp_speaker/playback_timeout.h"
#include <cassert>

int main() {
  using esphome::a2dp_speaker::PlaybackTimeout;
  PlaybackTimeout timeout;
  uint32_t now = 1000;
  auto clock = [&] { return now; };
  timeout.mark_write(now);
  // A newer write between clock sampling and the comparison must not look like a 32-bit wrap.
  assert(!timeout.expired(2000, [&] {
    timeout.mark_write(1001);
    return now;
  }));
  now = 3000;
  assert(!timeout.expired(2000, clock));
  now++;
  assert(timeout.expired(2000, clock));

  bool empty = true;
  int stops = 0;
  auto attempt = [&] {
    return timeout.try_stop(2000, clock, [&] { return empty; }, [&] {
      PlaybackTimeout::Guard competing_writer(timeout);
      assert(!competing_writer);
      ++stops;
    });
  };
  {
    PlaybackTimeout::Guard producer(timeout);
    assert(producer);
    assert(!attempt());
    assert(!attempt());  // an unsuccessful guard must not release the producer
    timeout.mark_write(now);
  }
  assert(!attempt());  // a write completed after the loop's initial empty check
  now += 2000;
  empty = false;
  assert(!attempt());
  empty = true;
  assert(stops == 0);
  assert(attempt() && stops == 1);

  timeout.mark_write(UINT32_MAX - 999);
  now = 999;
  assert(!attempt());
  now++;
  assert(attempt() && stops == 2);
}
