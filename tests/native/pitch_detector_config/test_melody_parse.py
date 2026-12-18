"""Unit tests for the melody pattern parser of pitch_detector (components/pitch_detector/melody.py).

Run: python tests/native/pitch_detector_config/test_melody_parse.py   (needs the esphome Python package)
"""

import importlib.util
from pathlib import Path
import sys

import esphome.config_validation as cv

ROOT = Path(__file__).resolve().parents[3]
spec = importlib.util.spec_from_file_location("melody", ROOT / "components" / "pitch_detector" / "melody.py")
melody = importlib.util.module_from_spec(spec)
spec.loader.exec_module(melody)

FAILED = 0


def check(name, actual, expected):
    global FAILED
    ok = actual == expected
    print(("PASS " if ok else "FAIL ") + name + ("" if ok else f": got {actual!r}, expected {expected!r}"))
    FAILED += not ok


def invalid(name, value, mode, message):
    global FAILED
    try:
        result = melody.parse_notes(value, mode)
    except cv.Invalid as err:
        ok = message in str(err)
        print(("PASS " if ok else "FAIL ") + name + ("" if ok else f": message was {err!s}"))
        FAILED += not ok
        return
    print(f"FAIL {name}: accepted, got {result!r}")
    FAILED += 1


# English, octave 4 when omitted
check("english string", melody.parse_notes("E D C D E E E"), [64, 62, 60, 62, 64, 64, 64])
check("english list with octaves", melody.parse_notes(["E4", "D4", "C4", "D4", "E4"]), [64, 62, 60, 62, 64])
check("accidentals", melody.parse_notes("C# Db Bb3 F#5"), [61, 61, 58, 78])
check("edge accidentals", melody.parse_notes("Cb4 B#3 E#4 Fb4"), [59, 60, 65, 64])
check("lowest and highest", melody.parse_notes("C-1 G9 A0"), [0, 127, 21])
# Korean solfege
check("korean", melody.parse_notes("도 레 미 파 솔 라 시"), [60, 62, 64, 65, 67, 69, 71])
check("korean accidentals and octave", melody.parse_notes("도# 레b4 솔5"), [61, 61, 79])
check("korean list", melody.parse_notes(["미", "레", "도"]), [64, 62, 60])
# Mixed
check("mixed", melody.parse_notes(["E4", "레4", "C4"]), [64, 62, 60])
check("mixed string", melody.parse_notes("E 레 C4 레#3"), [64, 62, 60, 51])
check("A4 is 69", melody.parse_notes("라4 A4 A5"), [69, 69, 81])
check("extra spaces", melody.parse_notes("  C   D\tE "), [60, 62, 64])
# Modes
check("absolute with octaves", melody.parse_notes("C4 D4 E4", "absolute"), [60, 62, 64])
check("pitch_class without octave", melody.parse_notes("C D E", "pitch_class"), [60, 62, 64])
invalid("absolute needs octave", "C4 D E4", "absolute", "needs an octave")
invalid("absolute needs octave (korean)", "도4 레4 미", "absolute", "needs an octave")
# Errors
invalid("too few notes", "C D", "relative", "at least 3 notes")
invalid("empty", "", "relative", "at least 3 notes")
invalid("unknown letter", "C D H", "relative", "Invalid note 'H'")
invalid("lowercase", "c d e", "relative", "Invalid note 'c'")
invalid("double sharp", "C## D E", "relative", "Invalid note 'C##'")
invalid("flat sign", "C D E♭", "relative", "Invalid note 'E♭'")
invalid("octave too high", "C D G10", "relative", "Invalid note 'G10'")
invalid("above MIDI range", "C D A9", "relative", "MIDI range")
invalid("not a list or string", 5, "relative", "space separated string")

check("merged length", melody.merged_length([64, 64, 62, 62, 60], "relative"), 3)
check("merged length pitch class", melody.merged_length([60, 72, 62, 62], "pitch_class"), 2)

print("failed" if FAILED else "all passed")
sys.exit(1 if FAILED else 0)
