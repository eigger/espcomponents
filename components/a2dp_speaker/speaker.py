"""speaker platform: A2DP source to a Bluetooth speaker.  See README.md and DESIGN.md."""

import hashlib
import logging

from esphome import automation
import esphome.codegen as cg
from esphome.components import audio, button, esp32, select, speaker, text_sensor
import esphome.config_validation as cv
from esphome.const import (
    CONF_ADDRESS,
    CONF_BITS_PER_SAMPLE,
    CONF_BUFFER_DURATION,
    CONF_ID,
    CONF_NEVER,
    CONF_NAME,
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


def AUTO_LOAD(config):
    components = ["audio", "ring_buffer"]
    if "device_select" in config:
        components.append("select")
    if any(
        key in config
        for key in (
            "scan_button",
            "forget_button",
            "connect_button",
            "disconnect_button",
        )
    ):
        components.append("button")
    if any(
        key in config
        for key in (
            "discovery",
            "connected_device",
            "connection_status",
            "scan_preview",
        )
    ):
        components.append("text_sensor")
    return components


CONF_DEVICE_NAME = "device_name"
CONF_CONNECT_TIMEOUT = "connect_timeout"
CONF_IDLE_DISCONNECT = "idle_disconnect"
CONF_PREROLL = "preroll"
CONF_STARTUP_BUFFER = "startup_buffer"
CONF_DECODER_PRIORITY = "decoder_priority"
CONF_SBC_MAX_BITPOOL = "sbc_max_bitpool"
CONF_STREAM_START_DELAY = "stream_start_delay"
CONF_KEEP_ALIVE = "keep_alive"
CONF_KEEP_ALIVE_DITHER = "keep_alive_dither"
CONF_RECONNECT_INTERVAL = "reconnect_interval"
CONF_LOG_STATS_INTERVAL = "log_stats_interval"
CONF_DEVICES = "devices"
CONF_DISCOVERY = "discovery"
CONF_SCAN_DURATION = "scan_duration"
CONF_MAX_DEVICES = "max_devices"
CONF_RESTORE_DEVICE = "restore_device"
CONF_DEVICE_SELECT = "device_select"
CONF_SCAN_BUTTON = "scan_button"
CONF_FORGET_BUTTON = "forget_button"
CONF_CONNECT_BUTTON = "connect_button"
CONF_DISCONNECT_BUTTON = "disconnect_button"
CONF_CONNECTED_DEVICE = "connected_device"
CONF_CONNECTION_STATUS = "connection_status"
CONF_SCAN_PREVIEW = "scan_preview"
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
DeviceSelect = a2dp_speaker_ns.class_("DeviceSelect", select.Select)
ScanButton = a2dp_speaker_ns.class_(
    "ScanButton", button.Button, cg.Parented.template(A2DPSpeaker)
)
ForgetButton = a2dp_speaker_ns.class_(
    "ForgetButton", button.Button, cg.Parented.template(A2DPSpeaker)
)
ConnectButton = a2dp_speaker_ns.class_(
    "ConnectButton", button.Button, cg.Parented.template(A2DPSpeaker)
)
DisconnectButton = a2dp_speaker_ns.class_(
    "DisconnectButton", button.Button, cg.Parented.template(A2DPSpeaker)
)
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


def _validate_devices(config):
    if CONF_ADDRESS in config and (CONF_DEVICES in config or CONF_DISCOVERY in config):
        raise cv.Invalid("address cannot be combined with devices or discovery")
    if not any(key in config for key in (CONF_ADDRESS, CONF_DEVICES, CONF_DISCOVERY)):
        raise cv.Invalid("one of address, devices, or discovery is required")
    if (
        CONF_DEVICES in config or CONF_DISCOVERY in config
    ) and CONF_DEVICE_SELECT not in config:
        raise cv.Invalid("device_select is required with devices or discovery")
    if CONF_DISCOVERY in config and CONF_SCAN_BUTTON not in config:
        raise cv.Invalid("scan_button is required with discovery")
    if CONF_ADDRESS in config and CONF_DEVICE_SELECT in config:
        raise cv.Invalid("device_select cannot be combined with address")
    if CONF_DISCOVERY not in config and CONF_SCAN_PREVIEW in config:
        raise cv.Invalid("scan_preview requires discovery")
    if CONF_DISCOVERY not in config and (
        CONF_SCAN_BUTTON in config or CONF_FORGET_BUTTON in config
    ):
        raise cv.Invalid("scan_button and forget_button require discovery")
    if CONF_DISCOVERY in config and CONF_SCAN_PREVIEW not in config:
        config[CONF_SCAN_PREVIEW] = text_sensor.text_sensor_schema()(
            {CONF_NAME: "Bluetooth device preview"}
        )
    if CONF_DISCOVERY in config and CONF_CONNECTED_DEVICE not in config:
        config[CONF_CONNECTED_DEVICE] = text_sensor.text_sensor_schema()(
            {CONF_NAME: "Bluetooth connected device"}
        )
    devices = config.get(CONF_DEVICES, [])
    names = [device[CONF_NAME] for device in devices]
    addresses = [str(device[CONF_ADDRESS]) for device in devices]
    if any(
        not name.strip() or "\0" in name or len(name.encode("utf-8")) > 63
        for name in names
    ):
        raise cv.Invalid(
            "device names must be nonblank, contain no NUL, and be at most 63 UTF-8 bytes"
        )
    all_addresses = addresses + (
        [str(config[CONF_ADDRESS])] if CONF_ADDRESS in config else []
    )
    if any(
        address.upper() in {"00:00:00:00:00:00", "FF:FF:FF:FF:FF:FF"}
        for address in all_addresses
    ):
        raise cv.Invalid("all-zero and broadcast addresses are invalid")
    if any(name in {"(none)", "(next)", "(choose)", "(selected)"} for name in names):
        raise cv.Invalid(
            "device names '(none)', '(next)', '(choose)', and '(selected)' are reserved"
        )
    if len(names) != len(set(names)) or len(addresses) != len(set(addresses)):
        raise cv.Invalid("device names and addresses must be unique")
    return config


CONFIG_SCHEMA = cv.All(
    speaker.SPEAKER_SCHEMA.extend(
        {
            cv.GenerateID(): cv.declare_id(A2DPSpeaker),
            cv.Optional(CONF_ADDRESS): cv.mac_address,
            cv.Optional(CONF_DEVICES): cv.All(
                cv.ensure_list(
                    cv.Schema(
                        {
                            cv.Required(CONF_NAME): cv.All(
                                cv.string_strict, cv.Length(min=1)
                            ),
                            cv.Required(CONF_ADDRESS): cv.mac_address,
                        }
                    )
                ),
                cv.Length(min=1),
            ),
            cv.Optional(CONF_DISCOVERY): cv.Schema(
                {
                    cv.Optional(CONF_SCAN_DURATION, default="10s"): _time(1000, 60000),
                    cv.Optional(CONF_MAX_DEVICES, default=10): cv.int_range(
                        min=1, max=20
                    ),
                }
            ),
            cv.Optional(CONF_RESTORE_DEVICE, default=True): cv.boolean,
            cv.Optional(CONF_DEVICE_SELECT): select.select_schema(DeviceSelect),
            cv.Optional(CONF_SCAN_BUTTON): button.button_schema(ScanButton),
            cv.Optional(CONF_FORGET_BUTTON): button.button_schema(ForgetButton),
            cv.Optional(CONF_CONNECT_BUTTON): button.button_schema(ConnectButton),
            cv.Optional(CONF_DISCONNECT_BUTTON): button.button_schema(DisconnectButton),
            cv.Optional(CONF_CONNECTED_DEVICE): text_sensor.text_sensor_schema(),
            cv.Optional(CONF_CONNECTION_STATUS): text_sensor.text_sensor_schema(),
            cv.Optional(CONF_SCAN_PREVIEW): text_sensor.text_sensor_schema(),
            # Bluetooth classic names can be up to 248 bytes; keep it short for speaker displays and apps.
            cv.Optional(CONF_DEVICE_NAME, default="ESPHome"): cv.All(
                cv.string_strict, cv.Length(min=1, max=32)
            ),
            cv.Optional(CONF_CONNECT_TIMEOUT, default="8s"): _time(1000, 60000),
            cv.Optional(CONF_IDLE_DISCONNECT, default="60s"): _time(
                0, 24 * 3600 * 1000
            ),
            cv.Optional(CONF_PREROLL, default="800ms"): _time(0, 5000),
            # After a fresh connect: wait for the speaker's AVRCP connect (max 3 s), then this long, before the stream.
            cv.Optional(CONF_STREAM_START_DELAY, default="0ms"): _time(0, 10000),
            cv.Optional(CONF_KEEP_ALIVE, default="none"): cv.enum(
                KEEP_ALIVE_OPTIONS, lower=True
            ),
            cv.Optional(CONF_KEEP_ALIVE_DITHER, default=False): cv.boolean,
            cv.Optional(CONF_RECONNECT_INTERVAL, default="15s"): _time(
                1000, 3600 * 1000
            ),
            cv.Optional(CONF_BUFFER_DURATION): _time(100, 10000),
            cv.Optional(CONF_STARTUP_BUFFER, default="0ms"): _time(0, 10000),
            # Limit tuning to the normal ESPHome decoder priority and one step above it.
            cv.Optional(CONF_DECODER_PRIORITY): cv.int_range(min=1, max=2),
            # SBC bitpool 53 is 328 kbps; 35 is about 229 kbps and roughly halves the Bluetooth task load.
            cv.Optional(CONF_SBC_MAX_BITPOOL): cv.int_range(min=19, max=52),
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
    _validate_devices,
)


def _buffer_ms(config, has_psram):
    if CONF_BUFFER_DURATION in config:
        return config[CONF_BUFFER_DURATION].total_milliseconds
    return BUFFER_DURATION_PSRAM_MS if has_psram else BUFFER_DURATION_NO_PSRAM_MS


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
    startup = config[CONF_STARTUP_BUFFER].total_milliseconds
    capacity = _buffer_ms(config, "psram" in full_config)
    if startup > capacity:
        raise cv.Invalid(
            f"startup_buffer cannot exceed buffer_duration ({capacity}ms)",
            path=[CONF_STARTUP_BUFFER],
        )
    for conf in full_config.get("speaker", []):
        if conf.get("platform") != "mixer" or conf.get("output_speaker") != config[CONF_ID]:
            continue
        if config[CONF_TIMEOUT] == CONF_NEVER:
            raise cv.Invalid(
                "timeout: never cannot be used behind a mixer: the mixer never ends playback on its output "
                "speaker, so the Bluetooth stream would never stop",
                path=[CONF_TIMEOUT],
            )
        if startup:
            raise cv.Invalid(
                "startup_buffer requires direct playback because a mixer never calls finish() for short clips",
                path=[CONF_STARTUP_BUFFER],
            )
        if CONF_DECODER_PRIORITY in config:
            raise cv.Invalid(
                "decoder_priority requires a directly connected decoder",
                path=[CONF_DECODER_PRIORITY],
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

    if CONF_ADDRESS in config:
        cg.add(var.set_address(config[CONF_ADDRESS].as_hex))
    for device in config.get(CONF_DEVICES, []):
        cg.add(var.add_device(device[CONF_ADDRESS].as_hex, device[CONF_NAME]))
    if CONF_DISCOVERY in config:
        discovery = config[CONF_DISCOVERY]
        cg.add(
            var.set_discovery(
                discovery[CONF_SCAN_DURATION].total_milliseconds,
                discovery[CONF_MAX_DEVICES],
            )
        )
    if CONF_DEVICE_SELECT in config:
        cg.add(var.set_restore_device(config[CONF_RESTORE_DEVICE]))
        preference_key = int.from_bytes(
            hashlib.sha256(
                f"{CORE.name}:{config[CONF_ID]}:a2dp_speaker:{'discovery' if CONF_DISCOVERY in config else 'manual'}".encode()
            ).digest()[:4],
            "big",
        )
        cg.add(var.set_preference_key(preference_key))
        cg.add_define("USE_A2DP_SPEAKER_SELECT")
        options = ["(none)"] + [
            device[CONF_NAME] for device in config.get(CONF_DEVICES, [])
        ]
        if CONF_DISCOVERY in config:
            options += ["(next)", "(choose)", "(selected)"]
        entity = await select.new_select(config[CONF_DEVICE_SELECT], options=options)
        cg.add(var.set_device_select(entity))
    for key in (
        CONF_SCAN_BUTTON,
        CONF_FORGET_BUTTON,
        CONF_CONNECT_BUTTON,
        CONF_DISCONNECT_BUTTON,
    ):
        if key in config:
            cg.add_define("USE_A2DP_SPEAKER_BUTTON")
            entity = await button.new_button(config[key])
            await cg.register_parented(entity, config[CONF_ID])
    for key, setter in (
        (CONF_CONNECTED_DEVICE, var.set_connected_device),
        (CONF_CONNECTION_STATUS, var.set_connection_status),
        (CONF_SCAN_PREVIEW, var.set_scan_preview),
    ):
        if key in config:
            cg.add_define("USE_A2DP_SPEAKER_TEXT_SENSOR")
            entity = await text_sensor.new_text_sensor(config[key])
            cg.add(setter(entity))
    cg.add(var.set_device_name(config[CONF_DEVICE_NAME]))
    cg.add(var.set_connect_timeout(config[CONF_CONNECT_TIMEOUT]))
    cg.add(var.set_idle_disconnect(config[CONF_IDLE_DISCONNECT]))
    cg.add(var.set_preroll(config[CONF_PREROLL]))
    cg.add(var.set_stream_start_delay(config[CONF_STREAM_START_DELAY]))
    cg.add(var.set_keep_alive(config[CONF_KEEP_ALIVE]))
    cg.add(var.set_keep_alive_dither(config[CONF_KEEP_ALIVE_DITHER]))
    cg.add(var.set_reconnect_interval(config[CONF_RECONNECT_INTERVAL]))
    cg.add(var.set_buffer_duration(_buffer_ms(config, "psram" in CORE.config)))
    cg.add(var.set_startup_buffer_ms(config[CONF_STARTUP_BUFFER].total_milliseconds))
    if CONF_DECODER_PRIORITY in config:
        cg.add(var.set_decoder_priority(config[CONF_DECODER_PRIORITY]))
    if CONF_SBC_MAX_BITPOOL in config:
        cg.add(var.set_sbc_max_bitpool(config[CONF_SBC_MAX_BITPOOL]))
    cg.add(var.set_log_stats_interval(config[CONF_LOG_STATS_INTERVAL]))
    if config[CONF_TIMEOUT] != CONF_NEVER:
        cg.add(var.set_timeout(config[CONF_TIMEOUT]))

    await automation.build_callback_automations(var, config, _CALLBACK_AUTOMATIONS)

    # Build the IDF `bt` component (excluded by default) and keep Wi-Fi / BT coexistence on.
    esp32.request_bluetooth()
    if "wifi" in CORE.config:
        esp32.request_software_coexistence()

    # Bluedroid with Classic BT, the A2DP source profile and AVRCP (accepted so the speaker's AVRCP setup succeeds).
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
