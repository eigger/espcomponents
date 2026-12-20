# M5Stack Fire · Bluetooth speaker selector

[Fire Audio](fire.yaml) turns an [M5Stack Fire (K007)](https://docs.m5stack.com/en/core/Fire)
into a Home Assistant media player with a local Bluetooth output selector. The original
ESP32 sends stereo audio to one external Classic Bluetooth speaker at a time.
Home Assistant keeps the same media player when you change outputs. Switching
speakers ends the current playback. Start the track again on the new speaker.

![Player, speaker selection and discovery on the M5Stack Fire](preview.png)

These LVGL 9.6 host renders show the default English configuration with
Montserrat for both controls and speaker names. Actual LCD colors may vary.

## Install

1. Copy [fire.yaml](fire.yaml) into your ESPHome configuration directory.
   The English default uses LVGL's built-in Montserrat 18 for speaker names
   and needs no extra font files. For [Korean speaker names](#optional-korean-speaker-names),
   follow the instructions below before building.
   Use ESPHome 2026.12.1 with ESP-IDF. The configuration
   downloads the external components from this repository's `master` branch.
   For a repository checkout you can replace the source with
   `{type: local, path: ../../../components}`.
2. Put these entries in `secrets.yaml` alongside `fire.yaml`. Use your own values.

   ```yaml
   wifi_ssid: "Your 2.4 GHz network"
   wifi_password: "Your wireless password"
   ota_password: "Your unique OTA password"
   ```

3. Run `esphome config fire.yaml`, then `esphome compile fire.yaml`.
   Flash over USB with `esphome run fire.yaml`. For Korean names, use
   `fire-ko.yaml` in all three commands. Add the ESPHome node in Home
   Assistant. The native API uses its default settings. Configure API encryption
   before deploying on a shared network.
4. Put the speaker in pairing mode. Press **B**, choose **+ Scan speakers** and
   press **B**. Wait for discovery and name resolution, then choose an output.
   Test a TTS announcement and an audio stream from Home Assistant.

This is a standalone device configuration. The shared Wi-Fi base uses a power
mode incompatible with Classic Bluetooth. Leave `power_save_mode: light` enabled
and omit BLE proxies and trackers. The display and buttons can select devices
without Home Assistant. The node needs a network audio source for playback.

## Optional Korean speaker names

Keep [fire.yaml](fire.yaml) and copy [fire-ko.yaml](fire-ko.yaml) and
[hangul.yaml](hangul.yaml) into the same directory. Build **fire-ko.yaml**
for names such as `거실` or `침실 스피커`. The controls stay in English.

```sh
esphome config fire-ko.yaml
esphome compile fire-ko.yaml
esphome run fire-ko.yaml
```

Both configurations target the same node. Edit shared settings and fixed
speakers in `fire.yaml`. To return to English only, build and flash `fire.yaml`.

The Korean configuration downloads [Nanum Gothic Bold](https://github.com/google/fonts/tree/main/ofl/nanumgothic)
under the SIL Open Font License. It embeds Latin characters and 2,350 common
Hangul syllables from KS X 1001. The strings in `hangul.yaml` list individual
glyphs in character set order. Append any missing syllables as extra list entries.

## Controls

| Button | Player | Speaker list |
| --- | --- | --- |
| A · left | Volume down by 5%, hold to repeat | Previous row |
| B · center | Open outputs | Connect or start discovery |
| C · right | Volume up by 5%, hold to repeat | Next row |
| B · hold 600 ms, release | Clear feedback | Back without changing output |

When muted, the first volume press unmutes. The display follows volume and mute
changes from Home Assistant. Browsing leaves the active connection alone.
**LINKED** marks a connected speaker and **TARGET** marks a selected offline output.
The address suffix distinguishes similarly named discovery results. Scroll to the
scan row to look again. Stop playback before scanning. A failed connection can be
retried by opening the list and selecting the same speaker.

The player keeps its Bluetooth connection between tracks and suspends the audio stream while idle. A successful selection is
saved and restored on boot after preferences have been written. The default limit
is eight saved speakers. To free a slot, select a saved speaker and press **Forget
speaker** in Home Assistant. The **Bluetooth speaker** select supports `(next)`
to cycle the **Speaker preview** and `(choose)` to connect it even when Home
Assistant still has the pre-scan list. See the [A2DP guide](../../../components/a2dp_speaker/README.md)
for connection policies and registry behavior.

To include fixed speakers, insert a list alongside `discovery` under the same
`platform: a2dp_speaker` item and replace these sample addresses.

```yaml
    devices:
      - name: Living Room
        address: "AA:BB:CC:DD:EE:01"
      - name: Bedroom
        address: "AA:BB:CC:DD:EE:02"
```

## Hardware and display

| Function | Configuration |
| --- | --- |
| Board | Original M5Stack Fire, 16 MB flash, quad PSRAM |
| Display | 320 × 240 ILI9342C, ESPHome `mipi_spi` model `M5CORE` |
| LCD wiring | CLK 18, MOSI 23, CS 14, DC 27, reset 33, backlight 32 |
| Controls | Active-low GPIO 39, 38 and 37. GPIO 4 deselects the SD card. |

The screen updates when player state or controls change. The decorative bars are
static. Continuous LVGL animation coincided with a core 1 watchdog reset during
playback on the test device. The static layout reduces redraws, but it does
not eliminate every underrun or watchdog reset during music playback.

The Fire runs at 240 MHz with Wi-Fi and TCP/IP on core 0 and Classic Bluetooth on
core 1. The MP3 decoder runs at priority 2 with no explicit CPU affinity. A three-second
PCM buffer uses about 529 KB of PSRAM. The player queues 1.5 seconds of audio at
startup unless the clip ends sooner. Watch the 30-second stats for underruns and
internal heap pressure. For a short test, set `log_stats_interval: 1s`.
