"""Config-validation tests for pitch_detector: every rejected configuration must fail `esphome config` with its message.

Run: python tests/native/pitch_detector_config/test_invalid_configs.py [-k substring] [-j jobs]
Requires the esphome Python package.  Each case is (name, framework, pitch_detector block, expected message part); the
first cases are positive controls (expected message None).  The full compile tests live in tests/components/pitch_detector.
"""

import argparse
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[3]
COMPONENTS = ROOT / "components"

BASE = """
esphome:
  name: pitch-invalid
{platform_block}
external_components:
  - source:
      type: local
      path: {components}
    components: [ pitch_detector ]
logger:
i2s_audio:
  - id: i2s_bus
    i2s_lrclk_pin: GPIO33
    i2s_bclk_pin: GPIO19
microphone:
  - platform: i2s_audio
    id: mic
    i2s_audio_id: i2s_bus
    i2s_din_pin: GPIO23
    adc_type: external
    pdm: true
    sample_rate: {sample_rate}
{block}
"""

ESP_IDF = """esp32:
  board: m5stack-atom
  framework:
    type: esp-idf"""

ARDUINO = """esp32:
  board: m5stack-atom
  framework:
    type: arduino"""

OK = "pitch_detector:\n  microphone: mic"


def pd(extra):
    return OK + "\n" + extra


def mel(notes, extra=""):
    return pd("  on_melody:\n    - notes: " + notes + "\n" + extra + "      then:\n        - logger.log: hit")


CASES = [
    # (name, framework, block, expected message part or None, sample rate)
    ("minimal (positive control)", ESP_IDF, OK, None, 16000),
    ("full (positive control)", ESP_IDF, pd(
        "  source: whistle\n  min_frequency: 500Hz\n  max_frequency: 2000Hz\n  min_level: -40dB\n"
        "  confidence_threshold: 0.9\n  a4_reference: 442Hz\n  note_names: solfege\n  auto_start: false\n"
        "  passive: true\n  publish_interval: 1s"), None, 16000),
    ("8 kHz is supported (positive control)", ESP_IDF, OK, None, 8000),
    ("unusual sample rate only warns (positive control)", ESP_IDF, OK, None, 22050),
    ("min_frequency >= max_frequency", ESP_IDF, pd("  min_frequency: 2000Hz\n  max_frequency: 1000Hz"), "must be lower than", 16000),
    ("min_frequency above preset max", ESP_IDF, pd("  source: voice\n  min_frequency: 1500Hz"), "must be lower than", 16000),
    ("bad source preset", ESP_IDF, pd("  source: kazoo"), "kazoo", 16000),
    ("confidence above 1", ESP_IDF, pd("  confidence_threshold: 1.5"), "confidence_threshold", 16000),
    ("negative confidence", ESP_IDF, pd("  confidence_threshold: -0.1"), "confidence_threshold", 16000),
    ("bad note_names", ESP_IDF, pd("  note_names: german"), "german", 16000),
    ("a4_reference out of range", ESP_IDF, pd("  a4_reference: 300Hz"), "a4_reference", 16000),
    ("min_level above 0 dB", ESP_IDF, pd("  min_level: 5dB"), "min_level", 16000),
    ("passive must be boolean", ESP_IDF, pd("  passive: maybe"), "passive", 16000),
    ("unsupported framework", ARDUINO, OK, "esp-idf", 16000),
    ("missing microphone", ESP_IDF, "pitch_detector:", "'microphone' is a required option", 16000),
    ("microphone channel not available", ESP_IDF, "pitch_detector:\n  microphone:\n    microphone: mic\n    channels: [1]", "channel 1", 16000),
    ("two channels", ESP_IDF, "pitch_detector:\n  microphone:\n    microphone: mic\n    channels: [0, 1]", "channels", 16000),
    ("unknown microphone id", ESP_IDF, "pitch_detector:\n  microphone: nope", "nope", 16000),
    ("unknown option", ESP_IDF, pd("  history: true"), "[history] is an invalid option", 16000),
    # NoteTracker options and triggers
    ("tracker options (positive control)", ESP_IDF, pd(
        "  min_note_duration: 60ms\n  hysteresis: 35\n  release: 120ms\n"
        "  on_note:\n    - logger.log: note\n  on_note_end:\n    - logger.log: ended"), None, 16000),
    ("hysteresis too small", ESP_IDF, pd("  hysteresis: 2"), "hysteresis", 16000),
    ("min_note_duration not a time", ESP_IDF, pd("  min_note_duration: fast"), "min_note_duration", 16000),
    # melodies
    ("english string pattern (positive control)", ESP_IDF, mel('"E D C D E E E"'), None, 16000),
    ("english list pattern (positive control)", ESP_IDF, mel("[E4, D4, C4, D4, E4]"), None, 16000),
    ("korean pattern with accidentals (positive control)", ESP_IDF, mel('"도 레b4 미 파# 솔"'), None, 16000),
    ("mixed pattern (positive control)", ESP_IDF, mel("[E4, 레4, C4, D4, 미]"), None, 16000),
    ("all melody options (positive control)", ESP_IDF, mel(
        '"C D E F G"', "      match: pitch_class\n      merge_repeats: false\n      tolerance: 1\n"
        "      max_gap: 1500ms\n      cooldown: 10s\n"), None, 16000),
    ("absolute with octaves (positive control)", ESP_IDF, mel('"C4 D4 E4 F4 G4"', "      match: absolute\n"), None, 16000),
    ("two melodies and reset_melody (positive control)", ESP_IDF, pd(
        "  id: pitch\n  on_melody:\n    - notes: C D E F G\n      then:\n        - pitch_detector.reset_melody: pitch\n"
        "    - notes: 도 레 미 파 솔\n      then:\n        - logger.log: second"), None, 16000),
    ("absolute without octave", ESP_IDF, mel('"C D E F G"', "      match: absolute\n"), "needs an octave", 16000),
    ("absolute with korean without octave", ESP_IDF, mel('"도 레 미 파 솔"', "      match: absolute\n"), "needs an octave", 16000),
    ("too few notes", ESP_IDF, mel('"C D"'), "at least 3 notes", 16000),
    ("bad note name", ESP_IDF, mel('"C D H E F"'), "Invalid note 'H'", 16000),
    ("lowercase note name", ESP_IDF, mel('"c d e f g"'), "Invalid note 'c'", 16000),
    ("bad accidental", ESP_IDF, mel('"C D E# F## G"'), "Invalid note 'F##'", 16000),
    ("note outside MIDI range", ESP_IDF, mel('"C4 D4 E4 F4 A9"'), "MIDI range", 16000),
    ("repeats leave too few notes", ESP_IDF, mel('"C C C C C"'), "different consecutive notes", 16000),
    ("repeated notes are fine without merge_repeats", ESP_IDF, mel('"C C C C C"', "      merge_repeats: false\n"), None, 16000),
    ("unknown match mode", ESP_IDF, mel('"C D E F G"', "      match: fuzzy\n"), "fuzzy", 16000),
    ("negative tolerance", ESP_IDF, mel('"C D E F G"', "      tolerance: -1\n"), "tolerance", 16000),
    ("melody without then", ESP_IDF, pd("  on_melody:\n    - notes: C D E F G"), "then", 16000),
    ("melody without notes", ESP_IDF, pd("  on_melody:\n    - match: relative\n      then:\n        - logger.log: hit"), "notes", 16000),
]

# Not an error, but the warning must be shown for rates other than 8/16 kHz.
WARNING_CASES = [("unusual sample rate warns", "22050", "8000 and 16000 Hz are supported")]
# A melody shorter than 5 notes is accepted with a warning.
SHORT_MELODY_WARNING = ("short melody warns", "may trigger by accident")


def render(framework, block, sample_rate):
    return BASE.format(platform_block=framework, components=COMPONENTS, block=block, sample_rate=sample_rate)


def esphome_config(text):
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / "test.yaml"
        path.write_text(text, encoding="utf-8")
        proc = subprocess.run([sys.executable, "-m", "esphome", "config", str(path)], capture_output=True, text=True, encoding="utf-8", errors="replace", cwd=tmp)
    return proc.returncode, proc.stdout + proc.stderr


def run(case):
    name, framework, block, expected, rate = case
    code, out = esphome_config(render(framework, block, rate))
    if expected is None:
        ok = code == 0
    else:
        ok = code != 0 and expected in out
    return name, ok, out


def run_warning(case):
    name, rate, expected = case
    code, out = esphome_config(render(ESP_IDF, OK, rate))
    return name, code == 0 and expected in out, out


def run_short_melody_warning(case):
    name, expected = case
    code, out = esphome_config(render(ESP_IDF, mel('"C D E F"'), 16000))
    return name, code == 0 and expected in out, out


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("-k", default="")
    parser.add_argument("-j", type=int, default=4)
    args = parser.parse_args()
    cases = [c for c in CASES if args.k in c[0]]
    warnings = [c for c in WARNING_CASES if args.k in c[0]]
    failed = 0
    short = [SHORT_MELODY_WARNING] if args.k in SHORT_MELODY_WARNING[0] else []
    total = len(cases) + len(warnings) + len(short)
    with ThreadPoolExecutor(args.j) as pool:
        results = (
            list(pool.map(run, cases))
            + list(pool.map(run_warning, warnings))
            + list(pool.map(run_short_melody_warning, short))
        )
    for name, ok, out in results:
        print(("PASS " if ok else "FAIL ") + name)
        if not ok:
            failed += 1
            print("\n".join("    " + line for line in out.strip().splitlines()[-15:]))
    print(f"{total - failed}/{total} passed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
