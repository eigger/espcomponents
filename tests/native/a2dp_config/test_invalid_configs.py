"""Exercise A2DP configuration validation without compiling firmware.

Run: python tests/native/a2dp_config/test_invalid_configs.py [-k substring] [-j jobs]
Requires the ESPHome Python package and uses the local component source.
"""

import argparse
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[3]
BASE = """\
esphome:
  name: a2dp-config-test
esp32:
  board: esp-wrover-kit
  framework:
    type: esp-idf
external_components:
  - source:
      type: local
      path: {components}
    components: [a2dp_speaker]
logger:
speaker:
  - platform: a2dp_speaker
{block}
"""

SELECT = "device_select: {name: Device}"
SCAN = "scan_button: {name: Scan}"
MANUAL = 'devices: [{name: Office, address: "AA:BB:CC:DD:EE:01"}]'
DISCOVERY = "discovery: {}"
ADDRESS = 'address: "AA:BB:CC:DD:EE:01"'

MIXER = """
  - platform: mixer
    output_speaker: bt_sink
    num_channels: 2
    source_speakers:
      - id: media_spk
      - id: announcement_spk
"""

CASES = [
    ("mixer defaults", f"{ADDRESS}\nid: bt_sink", None, MIXER),
    ("mixer startup", f"{ADDRESS}\nid: bt_sink\nstartup_buffer: 100ms", "requires direct playback", MIXER),
    ("mixer priority", f"{ADDRESS}\nid: bt_sink\ndecoder_priority: 2", "requires a directly connected decoder", MIXER),
    ("direct playback tuning", f"{ADDRESS}\nbuffer_duration: 3s\nstartup_buffer: 1500ms\ndecoder_priority: 2", None),
    ("startup too large", f"{ADDRESS}\nbuffer_duration: 1s\nstartup_buffer: 1500ms", "cannot exceed buffer_duration"),
    ("no PSRAM default capacity", f"{ADDRESS}\nstartup_buffer: 201ms", "cannot exceed buffer_duration"),
    ("decoder priority too high", f"{ADDRESS}\ndecoder_priority: 3", "at most 2"),
    ("decoder priority zero", f"{ADDRESS}\ndecoder_priority: 0", "at least 1"),
    ("sbc bitpool", f"{ADDRESS}\nsbc_max_bitpool: 35", None),
    ("sbc bitpool too high", f"{ADDRESS}\nsbc_max_bitpool: 53", "at most 52"),
    ("sbc bitpool too low", f"{ADDRESS}\nsbc_max_bitpool: 18", "at least 19"),
    ("fixed address", ADDRESS, None),
    ("manual", f"{MANUAL}\n{SELECT}", None),
    ("discovery", f"{DISCOVERY}\n{SELECT}\n{SCAN}", None),
    ("hybrid", f"{MANUAL}\n{DISCOVERY}\n{SELECT}\n{SCAN}", None),
    ("missing target", "", "one of address, devices, or discovery is required"),
    (
        "fixed with devices",
        f"{ADDRESS}\n{MANUAL}\n{SELECT}",
        "address cannot be combined",
    ),
    (
        "fixed with discovery",
        f"{ADDRESS}\n{DISCOVERY}\n{SELECT}\n{SCAN}",
        "address cannot be combined",
    ),
    ("fixed with select", f"{ADDRESS}\n{SELECT}", "device_select cannot be combined"),
    ("manual missing select", MANUAL, "device_select is required"),
    ("discovery missing select", f"{DISCOVERY}\n{SCAN}", "device_select is required"),
    (
        "discovery missing scan button",
        f"{DISCOVERY}\n{SELECT}",
        "scan_button is required",
    ),
    ("scan without discovery", f"{ADDRESS}\n{SCAN}", "require discovery"),
    (
        "forget without discovery",
        f"{ADDRESS}\nforget_button: {{name: Forget}}",
        "require discovery",
    ),
    (
        "preview without discovery",
        f"{ADDRESS}\nscan_preview: {{name: Preview}}",
        "scan_preview requires discovery",
    ),
    ("empty list", f"devices: []\n{SELECT}", "at least 1"),
    (
        "duplicate names",
        'devices: [{name: Office, address: "AA:BB:CC:DD:EE:01"}, {name: Office, address: "AA:BB:CC:DD:EE:02"}]\n'
        + SELECT,
        "must be unique",
    ),
    (
        "duplicate addresses",
        'devices: [{name: Office, address: "AA:BB:CC:DD:EE:01"}, {name: Kitchen, address: "aa:bb:cc:dd:ee:01"}]\n'
        + SELECT,
        "must be unique",
    ),
    ("zero fixed mac", 'address: "00:00:00:00:00:00"', "all-zero and broadcast"),
    ("broadcast fixed mac", 'address: "FF:FF:FF:FF:FF:FF"', "all-zero and broadcast"),
    (
        "zero manual mac",
        'devices: [{name: Bad, address: "00:00:00:00:00:00"}]\n' + SELECT,
        "all-zero and broadcast",
    ),
    ("malformed mac", 'address: "AA:BB:CC:DD:EE"', "MAC Address"),
    (
        "blank name",
        'devices: [{name: "  ", address: "AA:BB:CC:DD:EE:01"}]\n' + SELECT,
        "nonblank",
    ),
    (
        "long UTF-8 name",
        'devices: [{name: "'
        + "가" * 22
        + '", address: "AA:BB:CC:DD:EE:01"}]\n'
        + SELECT,
        "63 UTF-8 bytes",
    ),
    (
        "reserved name",
        'devices: [{name: "(selected)", address: "AA:BB:CC:DD:EE:01"}]\n' + SELECT,
        "reserved",
    ),
    (
        "max devices zero",
        f"discovery: {{max_devices: 0}}\n{SELECT}\n{SCAN}",
        "at least 1",
    ),
    (
        "max devices too large",
        f"discovery: {{max_devices: 21}}\n{SELECT}\n{SCAN}",
        "at most 20",
    ),
]


def run(case):
    name, block, expected, *extra = case
    indented = "\n".join("    " + line for line in block.splitlines())
    text = BASE.format(components=(ROOT / "components").as_posix(), block=indented) + "".join(extra)
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / "test.yaml"
        path.write_text(text, encoding="utf-8")
        proc = subprocess.run(
            [sys.executable, "-m", "esphome", "config", str(path)],
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            cwd=tmp,
        )
    output = proc.stdout + proc.stderr
    ok = (
        proc.returncode == 0
        if expected is None
        else proc.returncode != 0 and expected in output
    )
    return name, ok, output


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("-k", default="")
    parser.add_argument("-j", type=int, default=4)
    args = parser.parse_args()
    cases = [case for case in CASES if args.k in case[0]]
    failed = 0
    with ThreadPoolExecutor(args.j) as pool:
        for name, ok, output in pool.map(run, cases):
            print(("PASS " if ok else "FAIL ") + name)
            if not ok:
                failed += 1
                print(
                    "\n".join(
                        "    " + line for line in output.strip().splitlines()[-15:]
                    )
                )
    print(f"{len(cases) - failed}/{len(cases)} passed")
    return int(failed != 0)


if __name__ == "__main__":
    sys.exit(main())
