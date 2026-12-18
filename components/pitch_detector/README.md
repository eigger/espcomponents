# pitch_detector

[Installation](#installation) · [Quick start](#quick-start) · [Configuration](#configuration) ·
[Melodies](#melodies-on_melody) · [Entities](#entities) · [Actions](#actions-and-condition) ·
[Tuning](#tuning) · [Caveats](#caveats)

Real-time pitch detection from a microphone: the note being whistled, sung, hummed or played (`A4`, 440.0 Hz,
+3 cent) as Home Assistant sensors, note start / end triggers, and **melody triggers**: whistle "E D C D E E E" and
run an automation.

- Single notes (monophonic), detected with the YIN algorithm; whistle, voice and instruments.
- Uses an ESPHome `microphone` as a source (I2S or PDM), so the mic can be shared with `voice_assistant`,
  `micro_wake_word` or `sip_client`.
- Analysis runs in its own FreeRTOS task; `loop()` only publishes and runs triggers.
- English (`C#4`) or Korean solfege (`도#4`) note names, in sensors and in melody patterns.

Tested on M5Stack Atom Echo (ESP32, PDM mic, 16 kHz, no PSRAM). ESP-IDF only.

## Installation

```yaml
external_components:
  - source: github://eigger/espcomponents@master
    components: [ pitch_detector ]
```

Until the next release tag contains this component, use `@master` rather than `@latest`.

Ready-made device configurations: [Atom Echo](../../packages/pitch_detector/atom_echo) ·
[Voice PE](../../packages/pitch_detector/voice_pe) (with live tuning numbers, start/stop switch and a demo melody).

## Quick start

```yaml
esp32:
  framework:
    type: esp-idf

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
    sample_rate: 16000
    correct_dc_offset: true

pitch_detector:
  id: pitch
  microphone:
    microphone: mic
    channels: [0]
  source: whistle
  on_melody:
    - notes: "E D C D E E E"
      then:
        - light.toggle: living_room

sensor:
  - platform: pitch_detector
    frequency:
      name: "Pitch"

text_sensor:
  - platform: pitch_detector
    note:
      name: "Note"
    history:
      name: "Recent notes"
```

Pin numbers above are for the Atom Echo.

## Configuration

| Option | Default | Meaning |
| --- | --- | --- |
| `id` | generated | Component id |
| `microphone` | required | [Microphone source](https://esphome.io/components/microphone/): `microphone`, `channels` (one channel), `gain_factor`. 16/32-bit mono or stereo mics are converted to 16-bit mono |
| `source` | `any` | Preset for the sound source: `whistle`, `voice`, `instrument`, `any` (table below) |
| `min_frequency` / `max_frequency` | from `source` | Detection range, 20–8000 Hz |
| `min_level` | `-50dB` | Level gate (dBFS). Quieter frames are skipped as silence |
| `confidence_threshold` | `0.85` | 0..1. Frames below it count as unvoiced |
| `min_note_duration` | from `source` | A note must stay this long before it is confirmed (`on_note`) |
| `hysteresis` | from `source` | 10–100 cent. Drift within this stays the same note (vibrato) |
| `release` | `80ms` | Unvoiced time that ends a note (`on_note_end`) |
| `a4_reference` | `440Hz` | Tuning reference, 400–480 Hz |
| `note_names` | `english` | `english` (`C#4`) or `solfege` (`도#4`) for `note`, `history` and `x.name` |
| `auto_start` | `true` | Start the analysis at boot. `false`: call `pitch_detector.start` |
| `passive` | `false` | `true`: never turn the microphone on, only listen while another component (e.g. `micro_wake_word`) has it running |
| `publish_interval` | `500ms` | Throttle for `frequency`, `cents`, `confidence`, `level` (analysis runs about 31 times per second) |
| `on_note` | | A note was confirmed. `x` is a `NoteEvent` |
| `on_note_end` | | A note ended. `x` is a `NoteEvent` with `duration_ms` |
| `on_melody` | | List of melodies, see [below](#melodies-on_melody) |

### Source presets

| `source` | Range | `min_note_duration` | `hysteresis` | Use for |
| --- | --- | --- | --- | --- |
| `whistle` | 400–3500 Hz | 80 ms | 40 cent | Whistling, clean single tones |
| `voice` | 70–1000 Hz | 120 ms | 60 cent | Singing and humming (vibrato, slides) |
| `instrument` | 60–2500 Hz | 60 ms | 40 cent | Recorder, piano, guitar single notes |
| `any` | 70–3000 Hz | 100 ms | 50 cent | All of the above |

Each value can be overridden by the option of the same name.

### Sample rate

8 kHz and 16 kHz are supported; other rates only log a warning and cost more CPU. **Use 16 kHz** where you can: at
8 kHz `max_frequency` is capped at 1500 Hz and high whistles are not detected reliably. A mic shared with an 8 kHz SIP
call (`sip_client` with G.711) still works for voice and low instruments.

### NoteEvent (`x` in `on_note` / `on_note_end`)

| Field | Type | Meaning |
| --- | --- | --- |
| `midi` | `int` | MIDI note number (C4 = 60, A4 = 69) |
| `name` | `std::string` | `A4` or `라4` (per `note_names`) |
| `frequency` | `float` | Hz at confirmation |
| `cents` | `float` | Offset from the note, -50..+50 |
| `duration_ms` | `uint32_t` | Note length, set in `on_note_end` |

```yaml
pitch_detector:
  on_note:
    - logger.log:
        format: "note %s (%.1f Hz)"
        args: [ x.name.c_str(), x.frequency ]
  on_note_end:
    - if:
        condition:
          lambda: return x.midi == 69 && x.duration_ms > 2000;
        then:
          - logger.log: "Long A4"
```

Every `on_note` gets a matching `on_note_end`, also when the analysis is stopped mid-note.

## Melodies (`on_melody`)

```yaml
pitch_detector:
  on_melody:
    - notes: "E D C D E E E"          # or "미 레 도 레 미 미 미", or a list: [E4, D4, C4]
      match: relative
      max_gap: 2s
      cooldown: 3s
      then:
        - homeassistant.event:
            event: esphome.pitch_melody
    - notes: "C4 E4 G4 C5"
      match: absolute
      then:
        - switch.toggle: relay
```

| Option | Default | Meaning |
| --- | --- | --- |
| `notes` | required | Space separated string or list. At least 3 notes; fewer than 5 logs a warning (false triggers) |
| `match` | `relative` | Comparison mode (table below) |
| `merge_repeats` | `true` | Collapse consecutive equal notes in both the pattern and the input |
| `tolerance` | `0` | 0–12 semitones of allowed error per step |
| `max_gap` | `2s` | Longest silence between two notes; a longer pause starts over |
| `cooldown` | `3s` | The same melody does not fire again within this time |

| `match` | Compares | Good for |
| --- | --- | --- |
| `relative` | Intervals only; any key, any octave | Singing, humming (nobody sings in the same key twice) |
| `pitch_class` | Note names, octave ignored | Whistling, instruments, when the exact notes matter |
| `absolute` | Notes including octave; octaves required in `notes` | Instrument puzzles (a specific key on a piano) |

The matcher checks the **last** notes played, so extra notes before the melody do not matter.

Note syntax:

- English: `C D E F G A B`, upper case, with `#` or `b` (`C#`, `Db`, `Bb3`) and an optional octave.
- Korean solfege: `도 레 미 파 솔 라 시`, `도#`, `레b4`. English and solfege can be mixed.
- A note without an octave is read as octave 4. In `relative` mode this means "as written within one octave":
  `C D E` rises, `B C` falls by 11 semitones. Write octaves where a melody crosses an octave (`A4 B4 C5`).
- With `merge_repeats: true` the pattern must still have 3 notes after merging (`C C C C C` is an error).

**Finding a pattern:** play your melody and read the `history` text sensor (`Recent notes`), then copy what the
device heard into `notes`. It is the most reliable way to account for how the mic hears you.

## Entities

```yaml
sensor:
  - platform: pitch_detector
    pitch_detector_id: pitch           # optional with a single component
    frequency:  { name: "Pitch" }      # Hz; unknown while silent
    cents:      { name: "Pitch cents" } # offset from the nearest note; unknown while silent
    confidence: { name: "Pitch confidence" }  # 0..1, diagnostic
    level:      { name: "Mic level" }  # dBFS, diagnostic; use it to set min_level

text_sensor:
  - platform: pitch_detector
    note:    { name: "Note" }          # "A4", "" while silent
    history:
      name: "Recent notes"             # last 16 notes, "E D C D E"
      max_gap: 1s                      # optional: after a longer pause, start a new line

binary_sensor:
  - platform: pitch_detector
    voiced: { name: "Note playing" }
```

`note`, `history` and `voiced` publish only on change. The four numeric sensors are throttled by `publish_interval`.
All entries are optional.

## Actions and condition

```yaml
- pitch_detector.start: pitch          # start the analysis (and the mic unless passive)
- pitch_detector.stop: pitch           # stop; note / voiced are cleared
- pitch_detector.reset_melody: pitch   # clear history and the melody buffer and cooldowns
```

Condition: `pitch_detector.is_running`.

Pausing melody matching while the shared mic is busy, for example during a voice assistant run:

```yaml
voice_assistant:
  on_start:
    - pitch_detector.stop: pitch
  on_end:
    - pitch_detector.start: pitch
```

### C++ API (for lambdas)

Live tuning without reflashing, for example from a template `number`:

```cpp
id(pitch).set_min_level(-45.0f);              // dBFS
id(pitch).set_confidence_threshold(0.8f);
id(pitch).set_history_max_gap(1000);          // ms
bool on = id(pitch).is_running();
```

The [Atom Echo package](../../packages/pitch_detector/atom_echo) wires these to Home Assistant numbers and restores
them at boot.

## Tuning

1. Watch `Mic level` while the room is quiet, then set `min_level` about 10 dB above it.
2. Pick the matching `source`. `whistle` ignores everything below 400 Hz, which rejects most speech and TV.
3. If notes flicker on and off, lower `confidence_threshold` (0.7–0.8); if noise produces notes, raise it.
4. If a melody does not fire, play it and compare `Recent notes` with the pattern. Missing or extra notes usually
   mean too fast playing (`min_note_duration`), and wrong notes can be absorbed with `tolerance: 1` or
   `match: pitch_class`.
5. For debugging, `logger: logs: pitch_detector: VERBOSE` logs frames, dropped frames, the longest frame time (µs)
   and the task's free stack every 10 seconds. At `DEBUG` there is one line per note.

## Caveats

- Single notes only: chords, two people singing, or music in the background give no or wrong notes.
- Rhythm is not compared, only the order of notes.
- Instruments rich in overtones can produce octave errors (`relative` and `pitch_class` matching are less affected).
- On Voice PE the XMOS front end applies noise suppression / AGC, which can damp whistles and long tones. Compare
  mic channel 0 and 1 (see the [Voice PE package](../../packages/pitch_detector/voice_pe)).
- The Atom Echo has no PSRAM; combining `pitch_detector` with `sip_client` on it is tight on memory.

### Security

A melody can be overheard and copied, and a recording of it works too. **Do not use a melody as the only lock for a
real door or safe.** Good uses: escape-room puzzles, toys, lights and devices indoors, or as one factor together with
NFC or presence detection.
