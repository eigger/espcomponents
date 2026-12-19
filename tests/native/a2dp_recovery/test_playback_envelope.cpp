#include "../../../components/a2dp_speaker/playback_envelope.h"
#include <array>
#include <cassert>
#include <climits>

using namespace esphome::a2dp_speaker;

int main() {
  constexpr size_t target = 44100 * 4 * 3 / 2;
  static_assert(target == 264600);
  assert(!startup_ready(0, target, false));
  assert(!startup_ready(target - 4, target, false));
  assert(startup_ready(target, target, false));
  assert(startup_ready(target + 4, target, false));
  assert(startup_ready(4, target, true));
  assert(!startup_ready(0, target, true));

  PlaybackEnvelope fade;
  constexpr auto n = PlaybackEnvelope::FADE_FRAMES;
  std::array<int16_t, 2 * (n + 1)> pcm{};
  auto fill = [&]() {
    for (size_t i = 0; i <= n; ++i) {
      pcm[i * 2] = INT16_MIN;
      pcm[i * 2 + 1] = INT16_MAX;
    }
  };
  fill();
  const auto original = pcm;
  fade.apply(pcm.data(), n + 1, n);
  assert(pcm == original);

  // Exact callback boundary starvation with no short read before the buffer empties.
  fade.apply(pcm.data(), 128, 129);
  fade.apply(pcm.data() + 256, 129, 0);
  assert(pcm[0] == INT16_MIN && pcm[1] == INT16_MAX);
  assert(pcm[n * 2] == 0 && pcm[n * 2 + 1] == 0);
  for (size_t i = 1; i <= n; ++i) {
    assert(pcm[i * 2] - pcm[i * 2 - 2] == 128);
    assert(pcm[i * 2 + 1] < pcm[i * 2 - 1]);
  }
  fade.silence();
  fill();
  fade.apply(pcm.data(), 128, n);
  fade.apply(pcm.data() + 256, 129, n);
  assert(pcm[0] == 0 && pcm[1] == 0);
  assert(pcm[n * 2] == INT16_MIN && pcm[n * 2 + 1] == INT16_MAX);
  for (size_t i = 1; i <= n; ++i)
    assert(pcm[i * 2] - pcm[i * 2 - 2] == -128);

  // Producer catches up halfway through a fade. No abrupt return to full gain.
  fill();
  fade.apply(pcm.data(), 128, 128);
  fade.apply(pcm.data() + 256, 1, n);
  assert(pcm[254] == -16384 && pcm[256] == -16512);
  fade.reset();
  fill();
  fade.apply(pcm.data(), 1, n);
  assert(pcm == original);
}
