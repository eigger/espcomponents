# a2dp_speaker

[Installation](#installation) · [Quick start](#quick-start) · [Configuration](#configuration) ·
[Actions](#actions-and-conditions) · [Connection behaviour](#connection-behaviour) · [Caveats](#caveats)

> [!WARNING]
> **Limited ESP32 performance:** The original ESP32 does not have enough CPU, RAM, and shared Wi-Fi/Bluetooth radio
> headroom for reliable A2DP streaming. For stable Bluetooth speaker playback with Home Assistant, use a Raspberry Pi
> or another SBC instead — for example with [Bluadio](https://github.com/eigger/bluadio).

> **Status: partly verified on hardware.** It compiles against ESPHome 2026.12.1. On an M5Stack Fire with a
> Divoom Ditoo Bluetooth speaker, playback works when the speaker is already connected and when it is not (the ESP32
> connects on demand, then plays), and speaker discovery and registration work. Not yet verified: long playback, the
> `mixer` setup and the setup without PSRAM. See [DESIGN.md](DESIGN.md) for the design and the test plan.

Plays a [speaker media player](https://esphome.io/components/media_player/speaker/) through a **Bluetooth speaker**:
the ESP32 acts as an A2DP source, so Home Assistant TTS, announcements and music (Music Assistant included) come out
of an ordinary Bluetooth speaker.

It is an ESPHome `speaker` platform. Decoding, mixing, announcement ducking and the Home Assistant media player are
all the official speaker media player; this component only replaces the I2S output with Bluetooth.

## Requirements

- **Original ESP32 only.** The S3, C3, C6 and H2 have no Bluetooth Classic, so they cannot do A2DP.
- **PSRAM strongly recommended** (ESP32-WROVER boards such as M5Stack Fire or TTGO T-Watch, with `psram:`
  configured). Bluetooth Classic, Wi-Fi, the API, the decoder and the audio buffers compete for internal RAM.
  Without PSRAM the configuration is accepted with a warning, but it is unverified and likely to run out of memory;
  see [Without PSRAM](#without-psram-untested).
- Cannot be combined with `esp32_ble`, `esp32_ble_tracker`, `ble_client`, `esp32_ble_server` or `bluetooth_proxy`:
  those set up the radio for BLE only.
- Wi-Fi `power_save_mode` must not be `none`. ESP-IDF requires modem sleep while Wi-Fi and Bluetooth share the radio.

## Installation

```yaml
external_components:
  - source: github://eigger/espcomponents@master
    components: [ a2dp_speaker ]
```

Until a release tag contains this component, use `@master` rather than `@latest`.

## Quick start

A2DP audio is fixed at 44.1 kHz, 16-bit stereo. Ask Home Assistant for exactly that format so the ESP32 only decodes
and never resamples.

The recommended setup uses **only the announcement pipeline, wired straight to the Bluetooth speaker**. The media
player then plays everything (TTS and music) through that one pipeline, and a new announcement replaces the music
instead of ducking it. This path waits for the Bluetooth connection without a time limit, so a TTS clip played while
the speaker is disconnected comes out whole after the connection delay.

```yaml
esp32:
  board: esp-wrover-kit
  framework:
    type: esp-idf

psram:

wifi:
  ssid: !secret wifi_ssid
  password: !secret wifi_password
  power_save_mode: light

speaker:
  - platform: a2dp_speaker
    id: bt_speaker
    address: "AA:BB:CC:DD:EE:FF"   # the Bluetooth speaker's address

media_player:
  - platform: speaker
    name: "BT Speaker"
    announcement_pipeline:
      speaker: bt_speaker
      format: FLAC
      sample_rate: 44100
      num_channels: 2
```

### Music with ducked announcements (mixer)

To duck music under announcements, put a `mixer` in front with one source speaker per pipeline. **Use
`keep_alive: link` then.** A mixer source force-stops its output speaker if its audio has not played out within about
5 s of the pipeline finishing. With connect-on-demand, connecting (2-5 s) plus `stream_start_delay`, stream start and preroll can exceed that,
and a short TTS clip would be cut off. With the link kept up only the stream start and preroll remain.

```yaml
speaker:
  - platform: a2dp_speaker
    id: bt_speaker
    address: "AA:BB:CC:DD:EE:FF"
    keep_alive: link

  - platform: mixer
    output_speaker: bt_speaker
    num_channels: 2
    source_speakers:
      - id: media_spk
      - id: announce_spk

media_player:
  - platform: speaker
    name: "BT Speaker"
    media_pipeline:
      speaker: media_spk
      format: FLAC
      sample_rate: 44100
      num_channels: 2
    announcement_pipeline:
      speaker: announce_spk
      format: FLAC
      sample_rate: 44100
      num_channels: 2
```

The first connection pairs the speaker. Most speakers only accept a new pairing in **pairing mode**, so put the
speaker in pairing mode before the first playback, or press a button wired to `a2dp_speaker.connect`.

## Configuration

| Option | Default | Description |
| --- | --- | --- |
| `address` | - | Fixed speaker address, e.g. `"AA:BB:CC:DD:EE:FF"`. Use this or `devices` and/or `discovery`. |
| `devices` | - | List of manually configured `name` and `address` entries. Requires `device_select`. |
| `discovery` | - | Enable scanning. `scan_duration` defaults to `10s`; `max_devices` defaults to `10` and must be 1–20. Requires `device_select` and `scan_button`. |
| `restore_device` | `true` | Restore the last successfully connected selection on restart, when a select is configured. |
| `device_select` | - | Select the target. Required with `devices` or `discovery`; unavailable with fixed `address`. |
| `scan_button`, `forget_button` | - | Start a scan or forget the selected discovered device; available only with `discovery`. Scan is required with discovery. |
| `connect_button`, `disconnect_button` | - | Optional buttons to connect or disconnect the selected speaker. |
| `connected_device`, `connection_status` | - | Optional text sensors for the connected speaker and connection state. Discovery creates `connected_device` automatically if omitted. |
| `scan_preview` | - | Discovery preview text sensor; created automatically if omitted. |
| `device_name` | `ESPHome` | The name the ESP32 shows over Bluetooth (1-32 characters). |
| `connect_timeout` | `8s` | Give up connecting after this long. The audio of that playback is then dropped so the media player finishes instead of hanging, and `on_connect_failed` runs. The same happens when the speaker is connected but refuses to start the audio stream (after 3 attempts, or `connect_timeout` + 10 s from the start of the playback); the ESP32 then also disconnects. |
| `idle_disconnect` | `60s` | With `keep_alive: none`, disconnect this long after the last playback. |
| `preroll` | `800ms` | Silence sent at every stream start, so the speaker's connect chime and amplifier wake-up do not swallow the first syllable. |
| `stream_start_delay` | `0ms` | After a fresh connect, wait for the speaker to open AVRCP, then wait this long before starting the audio stream (up to `10s`). Many speakers play a connect prompt right after AVRCP is up and drop the audio sent meanwhile; set this to the prompt's length (often `1s`-`2s`) if audio played right after connecting is cut off while playback on an already connected link is clean. A speaker that does not open AVRCP within 3 s is waited for no longer. Only playback that has to connect first is delayed; `0ms` starts at once. |
| `keep_alive` | `none` | `none`: connect when playback starts. `link`: stay connected, start the audio stream only while playing. `stream`: stay connected and keep the stream running with silence (no start delay; keeps many speakers from powering off). |
| `keep_alive_dither` | `false` | With `keep_alive: stream`, send inaudible ±1 LSB noise instead of digital silence, for speakers that power off on silence. |
| `reconnect_interval` | `15s` | Wait between automatic connection attempts (`keep_alive: link` / `stream`, or after a failure). |
| `buffer_duration` | `1s` (`200ms` without PSRAM) | Audio buffer (PSRAM first). While the link comes up the media player fills it and then waits. 44.1 kHz stereo needs about 176 KB per second. |
| `startup_buffer` | `0ms` | Wait for this much decoded audio before starting. Must fit in `buffer_duration`. Use only on a direct speaker pipeline. |
| `decoder_priority` | unchanged | Set the direct ESPHome decoder task to priority 1 or 2. Higher priority can delay UI and network housekeeping. |
| `sbc_max_bitpool` | stack default (53) | Cap the SBC bitpool the stream is encoded with (`19`-`52`). Bluedroid uses 53, about 328 kbps. `35` is about 229 kbps and roughly halved the Bluetooth task load on an ESP32 playing to a Divoom speaker, which leaves more CPU and radio time for Wi-Fi and decoding. Lower values cost audio quality. The peer's other codec choices are kept. Needs ESP-IDF 6 or newer; older versions log a warning and keep the default. |
| `timeout` | `2s` | Stop the speaker after this long without new audio once the buffer is empty, like the I2S speaker (at least `100ms`; `never` disables it, not allowed behind a `mixer`). A `mixer` never tells its output speaker that playback ended, so this is what ends playback there. Longer than the I2S default because every stop suspends the Bluetooth stream and the next start costs a `preroll`. |
| `log_stats_interval` | `0s` | Log link state, buffer level, underruns, recoveries, timing and free memory at INFO level. `0s` disables it. |
| `on_connected` | - | Automation run when the speaker connects. |
| `on_disconnected` | - | Automation run when a connected speaker disconnects. |
| `on_connect_failed` | - | Automation run when connecting fails or the speaker refuses the audio stream. It runs once per outage: again only after audio has flowed or a new playback has started. |

`sample_rate`, `num_channels` and `bits_per_sample` may be given but must be 44100, 2 and 16.

### Choosing speakers

Choose one of four configurations: a fixed `address`, a manual `devices` list, `discovery` alone, or a hybrid
of `devices` and `discovery`. `address` cannot be combined with the other modes. Names and addresses in a manual
list must be unique; names must fit in 63 UTF-8 bytes. The names `(none)`, `(next)`, `(choose)` and `(selected)`
are reserved.

This hybrid example keeps one known speaker and allows discovery of others. It can replace the `speaker` block
in the quick start above:

```yaml
speaker:
  - platform: a2dp_speaker
    id: bt_speaker
    devices:
      - name: Office
        address: "AA:BB:CC:DD:EE:01"
    discovery:
      scan_duration: 10s
      max_devices: 10
    restore_device: true
    device_select:
      name: Bluetooth speaker
    scan_button:
      name: Scan Bluetooth speakers
    forget_button:
      name: Forget Bluetooth speaker
    connect_button:
      name: Connect Bluetooth speaker
    disconnect_button:
      name: Disconnect Bluetooth speaker
    scan_preview:
      name: Bluetooth device preview
    connected_device:
      name: Bluetooth connected device
    connection_status:
      name: Bluetooth connection status
```

Stop playback and wait for any connection or disconnection to finish before pressing **Scan**. Results include
only devices reporting an audio/video Class of Device or rendering service; a speaker that omits those flags may
not appear. Put a new speaker into pairing mode. Discovery is a Bluetooth Classic inquiry, not a BLE scan.

Inquiry duration is rounded up to 1.28-second units. Allow up to five more seconds for name resolution,
especially after canceling a scan.

The native API supplies select options when an entity is listed, so Home Assistant may retain an older list after
a scan. The stable select options work with that list:

- `(next)` advances through the available manual, saved and scan results; read the name and address in the preview
  text sensor. Repeated selections cycle through the list.
- `(choose)` selects and connects the previewed device. A configured manual name can also be chosen directly.
- `(selected)` puts the current target back in the preview. A discovered target is shown as `(selected)` in the
  select; use the preview to identify the target and the connected-device sensor to see the actual connected speaker.
- `(none)` clears the target and disconnects it.

Only one target is connected at a time. Switching targets disconnects the previous link and requests a connection to
the new one. The rest of the current playback is discarded. For a live radio stream, stop the source and start it
again after the switch. Starting playback during a scan cancels the scan. Discovered results are temporary until a successful connection, when they are saved. With
`restore_device: true`, the last successfully connected target is restored on restart; otherwise the first manual
entry is the initial target, or no target if there is no manual list. Keep the node name, speaker ID and discovery
mode stable to retain the same preference key. Forget applies only to the currently selected
non-manual speaker: it disconnects and removes the saved entry and Bluetooth bond. If bond removal fails, the entry
is retained for retry. Manual entries are managed in YAML. When the saved discovery list reaches `max_devices`,
forget a saved speaker before selecting another unsaved result.

### Without PSRAM (untested)

Allowed for experiments on a board without PSRAM, but not verified on hardware. A build estimate leaves little
internal RAM once Wi-Fi, Bluetooth and a FLAC decoder are running, so expect allocation failures or stutter.
To give it the best chance:

```yaml
speaker:
  - platform: a2dp_speaker
    id: bt_speaker
    address: "AA:BB:CC:DD:EE:FF"
    buffer_duration: 200ms   # the default without PSRAM (about 35 KB)

media_player:
  - platform: speaker
    name: "BT Speaker"
    buffer_size: 32000       # the default 1000000 needs PSRAM
    announcement_pipeline:
      speaker: bt_speaker
      format: WAV            # no decoder buffers; FLAC needs the most RAM
      sample_rate: 44100
      num_channels: 2
```

Keep the rest of the device small (no web server, few sensors), and set `log_stats_interval` to watch
`heap_internal` and its largest block.

## Actions and conditions

```yaml
- a2dp_speaker.connect: bt_speaker      # connect now and stay connected until disconnect
- a2dp_speaker.disconnect: bt_speaker   # disconnect now; keep_alive pauses until connect or the next playback
- if:
    condition:
      a2dp_speaker.is_connected: bt_speaker
    then:
      - logger.log: "connected"
```

From a lambda: `id(bt_speaker).connect()`, `id(bt_speaker).disconnect()`, `id(bt_speaker).is_connected()`,
and `a2dp_speaker::link_state_to_string(id(bt_speaker).get_link_state())` for a state text
(`idle`, `connecting`, `connected`, `starting`, `streaming`, `suspending`, `disconnecting`).

## Connection behaviour

With the default `keep_alive: none`:

1. A playback request arrives. The ESP32 connects to the speaker (typically 2-5 s) while the media player keeps
   filling the buffer. Nothing is cut off; playback only starts later.
2. With `stream_start_delay` set, the ESP32 waits for the speaker's AVRCP connect and then that delay. The audio stream
   starts, `preroll` silence is sent, then the audio.
3. When playback ends the stream is suspended. A new playback within `idle_disconnect` starts without reconnecting.
4. After `idle_disconnect` the ESP32 disconnects, so the speaker is free for a phone and can go to sleep.

If the speaker is off (most Bluetooth speakers power off after some minutes without a connection), the ESP32
cannot wake it: the connection fails after `connect_timeout`, the audio is dropped and `on_connect_failed` runs.
A speaker that stays powered, or one whose auto power-off can be disabled, works best.

## Caveats

- Verified on hardware (M5Stack Fire, Divoom Ditoo) for playback, connect-on-demand and discovery/registration. Long playback, `mixer` and PSRAM-less are not verified. See the test plan in [DESIGN.md](DESIGN.md).
- SBC codec only, software volume only. AVRCP is registered so the speaker's AVRCP connection is accepted, but
  volume sync and speaker buttons are not used yet.
- One `a2dp_speaker` per device; it connects to one selected speaker at a time.
- Bluetooth latency is about 150-300 ms. Fine for TTS and music, not for multi-room sync.
- Wi-Fi and Bluetooth share one radio. Streaming over Wi-Fi while sending over Bluetooth is the main risk for
  dropouts; `log_stats_interval` reports underruns.

### Diagnosing dropouts

After an underrun the speaker sends silence until it has 350 ms of PCM or half the buffer,
whichever is smaller. Playback resumes at most 500 ms after the first new data arrives.
Calling `finish()` bypasses the wait so the last samples can play immediately.

With `logger.level: INFO` and `log_stats_interval: 5s`, compare the following during continuous playback.

- `underruns` counts shortages and `recoveries` counts resumes. Both accumulate since boot.
- `pcm_gap_ms` is the longest interval between successful PCM writes in the reporting period.
  A full buffer also delays writes. Check the buffer level and underrun count before attributing gaps to input stalls.
- `bt_gap_ms` is the longest interval between Bluetooth audio requests in the reporting period.
  Neither gap measures Wi-Fi packet loss directly.

Set `log_stats_interval: 1s` to measure PCM throughput once per second. Each `PCM:` line
reports bytes per second over the actual `window_ms` interval.

- `in_Bps` counts PCM bytes accepted into the ring buffer.
- `out_Bps` counts PCM bytes read for Bluetooth playback, excluding inserted silence.
- `bt_request_Bps` counts all bytes requested while streaming, including preroll and rebuffering silence.

Continuous 44.1 kHz stereo at 16 bits per sample requires 176,400 B/s. Compare several full
windows during playback because the decoder writes in bursts and playback may start or stop
mid-window. These rates describe decoded audio, not compressed network traffic.

With statistics enabled, `Timing` reports maxima for completed operations. Times include
preemption by other tasks. The decoder and Bluetooth callback record counters only.

| Field | What it measures |
| --- | --- |
| `loop_ms` | Time inside one A2DP component loop, including logging. A call that prints a report contributes to the next report. |
| `outside_ms` | Time from leaving the A2DP component to its next invocation. Includes other components, scheduling and normal sleep. Compare with LVGL warnings. |
| `read_us`, `write_us` | PCM ring buffer calls on the Bluetooth and producer tasks. Writes include waiting for space. These are elapsed times, not lock hold times. |
| `callback_us` | Entire Bluetooth audio fill, including silence, recovery and volume processing. |

`Slow A2DP phase` identifies a loop phase taking at least 50 ms. `BT ctrl` reports
the submission time and ESP-IDF result for check, start and suspend commands. The
asynchronous Bluetooth acknowledgment can arrive later. `PCM timeout` records when
the speaker stops after an input gap. A concurrent PCM write defers that decision
until a later loop iteration.

After a watchdog or panic reset, check the configuration dump for `last A2DP loop phase`.
This requires retained RTC memory. A command name means the loop was submitting that
command, while `outside` means it had returned to ESPHome. The marker alone cannot
identify which task occupied the CPU. Set `log_stats_interval: 0s` to disable diagnostics.

### Tuning a direct speaker pipeline

The [M5Stack Fire example](../../packages/media_player/m5stack_fire/fire.yaml) uses the
following settings with PSRAM and a single MP3 pipeline.

```yaml
speaker:
  - platform: a2dp_speaker
    address: "AA:BB:CC:DD:EE:FF"
    buffer_duration: 3s
    startup_buffer: 1500ms
    decoder_priority: 2
```

Buffering overlaps preroll. Playback starts once 264,600 bytes have arrived or the
decoder signals `finish()` for a short clip. A finite `timeout` also releases partial
audio if the producer stops writing. The first stats report after playback starts
includes the starting buffer level and target in bytes.

The priority override applies only to ESPHome's `ann_decode` and `med_decode` tasks
on their first nonempty write. Other task names keep their original priority.
Leave both options unset behind a mixer. Mixers write from their own task and do
not signal `finish()` to the output speaker.

The component automatically fades the last 256 stereo frames as the buffer runs
out and fades back in after recovery (about 5.8 ms in each direction). Existing
configs keep their original startup latency settings, buffer sizes and task priorities.
