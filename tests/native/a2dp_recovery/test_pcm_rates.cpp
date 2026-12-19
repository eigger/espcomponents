#include "../../../components/a2dp_speaker/pcm_rates.h"
#include <cassert>

int main() {
  using esphome::a2dp_speaker::PcmRates;
  PcmRates rates;
  rates.written.fetch_add(88200);
  rates.written.fetch_add(92610);
  rates.consumed.fetch_add(90405);
  rates.requested.fetch_add(180810);
  // A delayed sample, with half the Bluetooth payload filled with silence.
  assert(PcmRates::sample(rates.written, 1025) == 176400);
  assert(PcmRates::sample(rates.consumed, 1025) == 88200);
  assert(PcmRates::sample(rates.requested, 1025) == 176400);
  assert(PcmRates::sample(rates.written, 1000) == 0);
  rates.written.fetch_add(176400 * 60);
  assert(PcmRates::sample(rates.written, 0) == 0);
  assert(PcmRates::sample(rates.written, 60000) == 176400);
}
