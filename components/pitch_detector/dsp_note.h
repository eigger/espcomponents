#pragma once
// ESPHome-independent note math: frequency <-> MIDI, cents, note names (UTF-8).
#include <cstddef>

namespace esphome {
namespace pitch_detector {
namespace dsp {

enum class NoteNaming { ENGLISH, SOLFEGE };  // "A4" / "라4"

struct NoteInfo {
  int midi{0};        // nearest MIDI note number (69 = A4)
  float cents{0.0f};  // deviation from that note, -50..+50 (positive = sharp)
};

// Fractional MIDI number: 69 + 12 * log2(f / a4).
float frequency_to_midi(float frequency, float a4_reference = 440.0f);
float midi_to_frequency(float midi, float a4_reference = 440.0f);
NoteInfo nearest_note(float frequency, float a4_reference = 440.0f);

// Writes e.g. "C#5" (sharps only) or "도#5" into buf; always NUL terminated when len > 0.
// Returns the number of bytes written (excluding NUL). 16 bytes are always enough.
size_t format_note_name(char *buf, size_t len, int midi, NoteNaming naming = NoteNaming::ENGLISH);

}  // namespace dsp
}  // namespace pitch_detector
}  // namespace esphome
