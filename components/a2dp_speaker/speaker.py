"""speaker platform: A2DP source to a Bluetooth speaker.  See README.md and DESIGN.md."""

import logging

from esphome import automation
import esphome.codegen as cg
from esphome.components import audio, esp32, speaker
import esphome.config_validation as cv
from esphome.const import (
    CONF_ADDRESS,
    CONF_BITS_PER_SAMPLE,
    CONF_BUFFER_DURATION,
    CONF_ID,
    CONF_NEVER,
    CONF_NUM_CHANNELS,
    CONF_SAMPLE_RATE,
    CONF_TIMEOUT,
)
from esphome.core import CORE
import esphome.final_validate as fv

CODEOWNERS = ["@eigger"]

_LOGGER = logging.getLogger(__name__)

# Default audio buffer: 1 s with PSRAM, 200 ms (about 35 KB) in internal RAM.
BUFFER_DURATION_PSRAM_MS = 1000
BUFFER_DURATION_NO_PSRAM_MS = 200
DEPENDENCIES = ["esp32"]
AUTO_LOAD = ["audio", "ring_buffer"]

CONF_DEVICE_NAME = "device_name"
CONF_CONNECT_TIMEOUT = "connect_timeout"
CONF_IDLE_DISCONNECT = "idle_disconnect"
CONF_PREROLL = "preroll"
CONF_KEEP_ALIVE = "keep_alive"
CONF_KEEP_ALIVE_DITHER = "keep_alive_dither"
CONF_RECONNECT_INTERVAL = "reconnect_interval"
CONF_LOG_STATS_INTERVAL = "log_stats_interval"
CONF_ON_CONNECTED = "on_connected"
CONF_ON_DISCONNECTED = "on_disconnected"
CONF_ON_CONNECT_FAILED = "on_connect_failed"

# A2DP SBC as Bluedroid sets it up: 44.1 kHz, 16-bit, stereo.
A2DP_SAMPLE_RATE = 44100
A2DP_FORMAT = {
    CONF_SAMPLE_RATE: A2DP_SAMPLE_RATE,
    CONF_NUM_CHANNELS: 2,
    CONF_BITS_PER_SAMPLE: 16,
}

# These use the BLE-only controller and Bluedroid set up for BLE; they cannot share the radio with this component.
CONFLICTING_COMPONENTS = (
    "esp32_ble",
    "esp32_ble_tracker",
    "esp32_ble_client",
    "esp32_ble_server",
    "ble_client",
    "bluetooth_proxy",
)

a2dp_speaker_ns = cg.esphome_ns.namespace("a2dp_speaker")
A2DPSpeaker = a2dp_speaker_ns.class_("A2DPSpeaker", cg.Component, speaker.Speaker)
KeepAlive = a2dp_speaker_ns.enum("KeepAlive", is_class=True)
KEEP_ALIVE_OPTIONS = {
    "none": KeepAlive.NONE,
    "link": KeepAlive.LINK,
    "stream": KeepAlive.STREAM,
}

ConnectAction = a2dp_speaker_ns.class_(
    "ConnectAction", automation.Action, cg.Parented.template(A2DPSpeaker)
)
DisconnectAction = a2dp_speaker_ns.class_(
    "DisconnectAction", automation.Action, cg.Parented.template(A2DPSpeaker)
)
IsConnectedCondition = a2dp_speaker_ns.class_(
    "IsConnectedCondition", automation.Condition, cg.Parented.template(A2DPSpeaker)
)

_CALLBACK_AUTOMATIONS = (
    automation.CallbackAutomation(CONF_ON_CONNECTED, "add_on_connected_callback"),
    automation.CallbackAutomation(CONF_ON_DISCONNECTED, "add_on_disconnected_callback"),
    automation.CallbackAutomation(
        CONF_ON_CONNECT_FAILED, "add_on_connect_failed_callback"
    ),
)


def _time(min_ms: int, max_ms: int):
    return cv.All(
        cv.positive_time_period_milliseconds,
        cv.Range(
            min=cv.TimePeriod(milliseconds=min_ms),
            max=cv.TimePeriod(milliseconds=max_ms),
        ),
    )


def _set_stream_limits(config):
    # The format is fixed by A2DP. Record it in the config so a mixer / resampler in front inherits it.
    for key, value in A2DP_FORMAT.items():
        if config.setdefault(key, value) != value:
            raise cv.Invalid(f"A2DP audio is fixed at {value} for '{key}'", path=[key])
    audio.set_stream_limits(
        min_bits_per_sample=16,
        max_bits_per_sample=16,
        min_channels=2,
        max_channels=2,
        min_sample_rate=A2DP_SAMPLE_RATE,
        max_sample_rate=A2DP_SAMPLE_RATE,
    )(config)
    return config


CONFIG_SCHEMA = cv.All(
    speaker.SPEAKER_SCHEMA.extend(
        {
            cv.GenerateID(): cv.declare_id(A2DPSpeaker),
            cv.Required(CONF_ADDRESS): cv.mac_address,
            # Bluetooth classic names can be up to 248 bytes; keep it short for speaker displays and apps.
            cv.Optional(CONF_DEVICE_NAME, default="ESPHome"): cv.All(
                cv.string_strict, cv.Length(min=1, max=32)
            ),
            cv.Optional(CONF_CONNECT_TIMEOUT, default="8s"): _time(1000, 60000),
            cv.Optional(CONF_IDLE_DISCONNECT, default="60s"): _time(0, 24 * 3600 * 1000),
            cv.Optional(CONF_PREROLL, default="800ms"): _time(0, 5000),
            cv.Optional(CONF_KEEP_ALIVE, default="none"): cv.enum(
                KEEP_ALIVE_OPTIONS, lower=True
            ),
            cv.Optional(CONF_KEEP_ALIVE_DITHER, default=False): cv.boolean,
            cv.Optional(CONF_RECONNECT_INTERVAL, default="15s"): _time(1000, 3600 * 1000),
            cv.Optional(CONF_BUFFER_DURATION): _time(100, 10000),
            cv.Optional(CONF_LOG_STATS_INTERVAL, default="0s"): _time(0, 3600 * 1000),
            # Like the I2S speaker: stop after this long without new audio. Needed behind a mixer, which never calls
            # finish(). Longer than the I2S default: every stop suspends the stream, and restarting costs a preroll.
            cv.Optional(CONF_TIMEOUT, default="2s"): cv.Any(
                _time(100, 3600 * 1000), cv.one_of(CONF_NEVER, lower=True)
            ),
            cv.Optional(CONF_ON_CONNECTED): automation.validate_automation({}),
            cv.Optional(CONF_ON_DISCONNECTED): automation.validate_automation({}),
            cv.Optional(CONF_ON_CONNECT_FAILED): automation.validate_automation({}),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_on_esp32,
    esp32.only_on_variant(
        supported=[esp32.VARIANT_ESP32],
        msg_prefix="a2dp_speaker (Bluetooth Classic)",
    ),
    _set_stream_limits,
)


def _final_validate(config):
    full_config = fv.full_config.get()
    for component in CONFLICTING_COMPONENTS:
        if component in full_config:
            raise cv.Invalid(
                f"a2dp_speaker uses the Bluetooth radio in Classic mode and cannot be combined with '{component}'"
            )
    # ESP-IDF requires Wi-Fi modem sleep while Bluetooth is enabled (Wi-Fi / BT coexistence).
    wifi_config = full_config.get("wifi") or {}
    if str(wifi_config.get("power_save_mode", "")).upper() == "NONE":
        raise cv.Invalid(
            "a2dp_speaker needs Wi-Fi modem sleep for Wi-Fi / Bluetooth coexistence; "
            "set wifi power_save_mode to 'light' (not 'none')"
        )
    if "psram" not in full_config:
        # Allowed but untested: Bluetooth Classic, Wi-Fi and the audio buffers compete for internal RAM.
        _LOGGER.warning(
            "a2dp_speaker without PSRAM is untested: Bluetooth Classic, Wi-Fi and the audio buffers share internal "
            "RAM, so allocations may fail or audio may stutter. Keep buffer_duration small (default %d ms without "
            "PSRAM) and lower the media player's buffer_size (default 1000000 needs PSRAM).",
            BUFFER_DURATION_NO_PSRAM_MS,
        )
    my_id = config[CONF_ID]
    if config[CONF_TIMEOUT] == CONF_NEVER:
        for conf in full_config.get("speaker", []):
            if conf.get("platform") == "mixer" and conf.get("output_speaker") == my_id:
                raise cv.Invalid(
                    "timeout: never cannot be used behind a mixer: the mixer never ends playback on its output "
                    "speaker, so the Bluetooth stream would never stop",
                    path=[CONF_TIMEOUT],
                )
    speakers = [
        conf
        for conf in full_config.get("speaker", [])
        if conf.get("platform") == "a2dp_speaker"
    ]
    if len(speakers) > 1:
        raise cv.Invalid("Only one a2dp_speaker is supported")
    return config


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await speaker.register_speaker(var, config)

    cg.add(var.set_address(config[CONF_ADDRESS].as_hex))
    cg.add(var.set_device_name(config[CONF_DEVICE_NAME]))
    cg.add(var.set_connect_timeout(config[CONF_CONNECT_TIMEOUT]))
    cg.add(var.set_idle_disconnect(config[CONF_IDLE_DISCONNECT]))
    cg.add(var.set_preroll(config[CONF_PREROLL]))
    cg.add(var.set_keep_alive(config[CONF_KEEP_ALIVE]))
    cg.add(var.set_keep_alive_dither(config[CONF_KEEP_ALIVE_DITHER]))
    cg.add(var.set_reconnect_interval(config[CONF_RECONNECT_INTERVAL]))
    buffer_duration = config.get(CONF_BUFFER_DURATION)
    if buffer_duration is None:
        buffer_duration = (
            BUFFER_DURATION_PSRAM_MS if "psram" in CORE.config else BUFFER_DURATION_NO_PSRAM_MS
        )
    cg.add(var.set_buffer_duration(buffer_duration))
    cg.add(var.set_log_stats_interval(config[CONF_LOG_STATS_INTERVAL]))
    if config[CONF_TIMEOUT] != CONF_NEVER:
        cg.add(var.set_timeout(config[CONF_TIMEOUT]))

    await automation.build_callback_automations(var, config, _CALLBACK_AUTOMATIONS)

    # Build the IDF `bt` component (excluded by default) and keep Wi-Fi / BT coexistence on.
    esp32.request_bluetooth()
    if "wifi" in CORE.config:
        esp32.request_software_coexistence()

    # Bluedroid with Classic BT and the A2DP source profile only.
    esp32.add_idf_sdkconfig_option("CONFIG_BT_ENABLED", True)
    esp32.add_idf_sdkconfig_option("CONFIG_BT_BLUEDROID_ENABLED", True)
    esp32.add_idf_sdkconfig_option("CONFIG_BT_CLASSIC_ENABLED", True)
    esp32.add_idf_sdkconfig_option("CONFIG_BT_A2DP_ENABLE", True)
    esp32.add_idf_sdkconfig_option("CONFIG_BT_BLE_ENABLED", False)
    esp32.add_idf_sdkconfig_option("CONFIG_BTDM_CTRL_MODE_BR_EDR_ONLY", True)
    esp32.add_idf_sdkconfig_option("CONFIG_BTDM_CTRL_MODE_BLE_ONLY", False)
    esp32.add_idf_sdkconfig_option("CONFIG_BTDM_CTRL_MODE_BTDM", False)
    if "psram" in CORE.config:
        # Leave internal RAM for WiFi and the audio tasks.
        esp32.add_idf_sdkconfig_option("CONFIG_BT_ALLOCATION_FROM_SPIRAM_FIRST", True)


SIMPLE_ACTION_SCHEMA = automation.maybe_simple_id(
    {cv.GenerateID(): cv.use_id(A2DPSpeaker)}
)


@automation.register_action(
    "a2dp_speaker.connect", ConnectAction, SIMPLE_ACTION_SCHEMA, synchronous=True
)
@automation.register_action(
    "a2dp_speaker.disconnect", DisconnectAction, SIMPLE_ACTION_SCHEMA, synchronous=True
)
async def link_action_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    return var


@automation.register_condition(
    "a2dp_speaker.is_connected", IsConnectedCondition, SIMPLE_ACTION_SCHEMA
)
async def is_connected_to_code(config, condition_id, template_arg, args):
    var = cg.new_Pvariable(condition_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    return var
