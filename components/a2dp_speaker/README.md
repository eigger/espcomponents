# a2dp_speaker

[Installation](#installation) · [Quick start](#quick-start) · [Configuration](#configuration) ·
[Actions](#actions-and-conditions) · [Connection behaviour](#connection-behaviour) · [Caveats](#caveats)

> **Status: experimental, not yet verified on hardware.** It compiles against ESPHome 2026.12.1, but nobody has
> played audio through it yet. See [DESIGN.md](DESIGN.md) for the design, the current status and the hardware test plan.

Plays a [speaker media player](https://esphome.io/components/media_player/speaker/) through a **Bluetooth speaker**:
the ESP32 acts as an A2DP source, so Home Assistant TTS, announcements and music (Music Assistant included) come out
of an ordinary Bluetooth speaker.

It is an ESPHome `speaker` platform. Decoding, mixing, announcement ducking and the Home Assistant media player are
all the official speaker media player; this component only replaces the I2S output with Bluetooth.

## Requirements

- **Original ESP32 only.** The S3, C3, C6 and H2 have no Bluetooth Classic, so they cannot do A2DP.
- **PSRAM strongly recommended** (ESP32-WROVER boards such as M5Stack Fire or TTGO T-Watch, with `psram:`
  configured). Bluetooth Classic, Wi-Fi, the API, the decoder and the audio buffers compete for internal RAM.
  Without PSRAM the configuration is accepted with a warning, but it is untested and likely to run out of memory;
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
5 s of the pipeline finishing. With connect-on-demand, connecting (2-5 s) plus stream start and preroll can exceed that,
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
| `address` | required | The Bluetooth speaker's address, e.g. `"AA:BB:CC:DD:EE:FF"`. Other devices that try to connect are rejected. |
| `device_name` | `ESPHome` | The name the ESP32 shows over Bluetooth (1-32 characters). |
| `connect_timeout` | `8s` | Give up connecting after this long. The audio of that playback is then dropped so the media player finishes instead of hanging, and `on_connect_failed` runs. The same happens when the speaker is connected but refuses to start the audio stream (after 3 attempts, or `connect_timeout` + 10 s from the start of the playback); the ESP32 then also disconnects. |
| `idle_disconnect` | `60s` | With `keep_alive: none`, disconnect this long after the last playback. |
| `preroll` | `800ms` | Silence sent at every stream start, so the speaker's connect chime and amplifier wake-up do not swallow the first syllable. |
| `keep_alive` | `none` | `none`: connect when playback starts. `link`: stay connected, start the audio stream only while playing. `stream`: stay connected and keep the stream running with silence (no start delay; keeps many speakers from powering off). |
| `keep_alive_dither` | `false` | With `keep_alive: stream`, send inaudible ±1 LSB noise instead of digital silence, for speakers that power off on silence. |
| `reconnect_interval` | `15s` | Wait between automatic connection attempts (`keep_alive: link` / `stream`, or after a failure). |
| `buffer_duration` | `1s` (`200ms` without PSRAM) | Audio buffer (PSRAM first). While the link comes up the media player fills it and then waits. 44.1 kHz stereo needs about 176 KB per second. |
| `timeout` | `2s` | Stop the speaker after this long without new audio once the buffer is empty, like the I2S speaker (at least `100ms`; `never` disables it, not allowed behind a `mixer`). A `mixer` never tells its output speaker that playback ended, so this is what ends playback there. Longer than the I2S default because every stop suspends the Bluetooth stream and the next start costs a `preroll`. |
| `log_stats_interval` | `0s` | Log link state, buffer level, underruns and free memory at this interval. `0s` disables it. Useful while testing. |
| `on_connected` | - | Automation run when the speaker connects. |
| `on_disconnected` | - | Automation run when a connected speaker disconnects. |
| `on_connect_failed` | - | Automation run when connecting fails or the speaker refuses the audio stream. It runs once per outage: again only after audio has flowed or a new playback has started. |

`sample_rate`, `num_channels` and `bits_per_sample` may be given but must be 44100, 2 and 16.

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
2. The audio stream starts, `preroll` silence is sent, then the audio.
3. When playback ends the stream is suspended. A new playback within `idle_disconnect` starts without reconnecting.
4. After `idle_disconnect` the ESP32 disconnects, so the speaker is free for a phone and can go to sleep.

If the speaker is off (most Bluetooth speakers power off after some minutes without a connection), the ESP32
cannot wake it: the connection fails after `connect_timeout`, the audio is dropped and `on_connect_failed` runs.
A speaker that stays powered, or one whose auto power-off can be disabled, works best.

## Caveats

- **Experimental.** Not yet tested on hardware; see the test plan in [DESIGN.md](DESIGN.md).
- SBC codec only, software volume only (no AVRCP volume sync yet).
- One `a2dp_speaker` per device, one paired speaker per `a2dp_speaker`.
- Bluetooth latency is about 150-300 ms. Fine for TTS and music, not for multi-room sync.
- Wi-Fi and Bluetooth share one radio. Streaming over Wi-Fi while sending over Bluetooth is the main risk for
  dropouts; `log_stats_interval` reports underruns.
