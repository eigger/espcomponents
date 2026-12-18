#!/usr/bin/env bash
# Host tests for the ESPHome-independent DSP core of components/pitch_detector.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
SRC="$ROOT/components/pitch_detector"
OUT="${TMPDIR:-/tmp}"

g++ -std=c++17 -O2 -Wall -Wextra -Werror -I"$SRC" \
  "$ROOT/tests/native/pitch_detector_dsp/test_pitch_dsp.cpp" \
  "$SRC/dsp_yin.cpp" "$SRC/dsp_note.cpp" "$SRC/dsp_preprocess.cpp" \
  -o "$OUT/pitch_detector_dsp_test"
"$OUT/pitch_detector_dsp_test"

g++ -std=c++17 -O2 -Wall -Wextra -Werror -I"$SRC" \
  "$ROOT/tests/native/pitch_detector_dsp/test_tracker_matcher.cpp" \
  "$SRC/dsp_note.cpp" "$SRC/dsp_note_tracker.cpp" "$SRC/dsp_melody_matcher.cpp" \
  -o "$OUT/pitch_detector_tracker_test"
"$OUT/pitch_detector_tracker_test"
