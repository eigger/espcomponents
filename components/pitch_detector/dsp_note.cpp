#include "dsp_note.h"

#include <cmath>
#include <cstdio>
#include <cstring>

namespace esphome {
namespace pitch_detector {
namespace dsp {

static const char *const NAMES_EN[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
static const char *const NAMES_KO[12] = {"도", "도#", "레", "레#", "미", "파", "파#", "솔", "솔#", "라", "라#", "시"};

float frequency_to_midi(float frequency, float a4_reference) {
  return 69.0f + 12.0f * log2f(frequency / a4_reference);
}

float midi_to_frequency(float midi, float a4_reference) { return a4_reference * exp2f((midi - 69.0f) / 12.0f); }

NoteInfo nearest_note(float frequency, float a4_reference) {
  NoteInfo n;
  float m = frequency_to_midi(frequency, a4_reference);
  float r = roundf(m);
  n.midi = static_cast<int>(r);
  n.cents = (m - r) * 100.0f;
  return n;
}

size_t format_note_name(char *buf, size_t len, int midi, NoteNaming naming) {
  if (len == 0)
    return 0;
  int pc = ((midi % 12) + 12) % 12;
  int octave = (midi - pc) / 12 - 1;  // MIDI 60 = C4
  const char *name = naming == NoteNaming::SOLFEGE ? NAMES_KO[pc] : NAMES_EN[pc];
  char tmp[16];
  int n = snprintf(tmp, sizeof(tmp), "%s%d", name, octave);
  if (n < 0)
    n = 0;
  size_t out = static_cast<size_t>(n) < len - 1 ? static_cast<size_t>(n) : len - 1;
  memcpy(buf, tmp, out);
  buf[out] = '\0';
  return out;
}

}  // namespace dsp
}  // namespace pitch_detector
}  // namespace esphome
