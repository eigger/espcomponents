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
]

# Not an error, but the warning must be shown for rates other than 8/16 kHz.
WARNING_CASES = [("unusual sample rate warns", "22050", "8000 and 16000 Hz are supported")]


def render(framework, block, sample_rate):
    return BASE.format(platform_block=framework, components=COMPONENTS, block=block, sample_rate=sample_rate)


def esphome_config(text):
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / "test.yaml"
        path.write_text(text)
        proc = subprocess.run([sys.executable, "-m", "esphome", "config", str(path)], capture_output=True, text=True, cwd=tmp)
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


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("-k", default="")
    parser.add_argument("-j", type=int, default=4)
    args = parser.parse_args()
    cases = [c for c in CASES if args.k in c[0]]
    warnings = [c for c in WARNING_CASES if args.k in c[0]]
    failed = 0
    total = len(cases) + len(warnings)
    with ThreadPoolExecutor(args.j) as pool:
        results = list(pool.map(run, cases)) + list(pool.map(run_warning, warnings))
    for name, ok, out in results:
        print(("PASS " if ok else "FAIL ") + name)
        if not ok:
            failed += 1
            print("\n".join("    " + line for line in out.strip().splitlines()[-15:]))
    print(f"{total - failed}/{total} passed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
