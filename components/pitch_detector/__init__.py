import logging

import esphome.codegen as cg
import esphome.config_validation as cv
import esphome.final_validate as fv
from esphome import automation
from esphome.components import microphone
from esphome.const import (
    CONF_ID,
    CONF_MICROPHONE,
    CONF_MIN_LEVEL,
    CONF_SAMPLE_RATE,
    CONF_SOURCE,
)

from .const import (
    CONF_A4_REFERENCE,
    CONF_AUTO_START,
    CONF_CONFIDENCE_THRESHOLD,
    CONF_MAX_FREQUENCY,
    CONF_MIN_FREQUENCY,
    CONF_NOTE_NAMES,
    CONF_PASSIVE,
    CONF_PUBLISH_INTERVAL,
)

CODEOWNERS = ["@eigger"]
DEPENDENCIES = ["esp32"]
AUTO_LOAD = ["audio", "ring_buffer"]

_LOGGER = logging.getLogger(__name__)

pitch_detector_ns = cg.esphome_ns.namespace("pitch_detector")
PitchDetector = pitch_detector_ns.class_("PitchDetector", cg.Component)

StartAction = pitch_detector_ns.class_("StartAction", automation.Action)
StopAction = pitch_detector_ns.class_("StopAction", automation.Action)
IsRunningCondition = pitch_detector_ns.class_("IsRunningCondition", automation.Condition)

# Design 4.5. min_note_duration (ms) and hysteresis (cent) are used by the NoteTracker (P3); stored here so the
# presets stay in one place.
SOURCE_PRESETS = {
    "whistle": {"min_frequency": 400.0, "max_frequency": 3500.0, "min_note_duration": 80, "hysteresis": 40},
    "voice": {"min_frequency": 70.0, "max_frequency": 1000.0, "min_note_duration": 120, "hysteresis": 60},
    "instrument": {"min_frequency": 60.0, "max_frequency": 2500.0, "min_note_duration": 60, "hysteresis": 40},
    "any": {"min_frequency": 70.0, "max_frequency": 3000.0, "min_note_duration": 100, "hysteresis": 50},
}

NOTE_NAMES = {"english": False, "solfege": True}

SUPPORTED_SAMPLE_RATES = (8000, 16000)


def apply_source_preset(config):
    preset = SOURCE_PRESETS[config[CONF_SOURCE]]
    config = dict(config)
    config.setdefault(CONF_MIN_FREQUENCY, preset["min_frequency"])
    config.setdefault(CONF_MAX_FREQUENCY, preset["max_frequency"])
    if config[CONF_MIN_FREQUENCY] >= config[CONF_MAX_FREQUENCY]:
        raise cv.Invalid(
            f"'{CONF_MIN_FREQUENCY}' ({config[CONF_MIN_FREQUENCY]:g} Hz) must be lower than "
            f"'{CONF_MAX_FREQUENCY}' ({config[CONF_MAX_FREQUENCY]:g} Hz)"
        )
    return config


def validate_frequency(value):
    value = cv.frequency(value)
    if not 20.0 <= value <= 8000.0:
        raise cv.Invalid("Frequency must be between 20 Hz and 8000 Hz")
    return value


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(PitchDetector),
            cv.Required(CONF_MICROPHONE): microphone.microphone_source_schema(
                min_bits_per_sample=16,
                max_bits_per_sample=16,
                min_channels=1,
                max_channels=1,
            ),
            cv.Optional(CONF_SOURCE, default="any"): cv.one_of(*SOURCE_PRESETS, lower=True),
            # Defaults come from the `source` preset (apply_source_preset).
            cv.Optional(CONF_MIN_FREQUENCY): validate_frequency,
            cv.Optional(CONF_MAX_FREQUENCY): validate_frequency,
            cv.Optional(CONF_MIN_LEVEL, default=-50.0): cv.All(cv.decibel, cv.float_range(min=-120.0, max=0.0)),
            cv.Optional(CONF_CONFIDENCE_THRESHOLD, default=0.85): cv.float_range(min=0.0, max=1.0),
            cv.Optional(CONF_A4_REFERENCE, default="440Hz"): cv.All(
                cv.frequency, cv.float_range(min=400.0, max=480.0)
            ),
            cv.Optional(CONF_NOTE_NAMES, default="english"): cv.enum(NOTE_NAMES, lower=True),
            cv.Optional(CONF_AUTO_START, default=True): cv.boolean,
            cv.Optional(CONF_PASSIVE, default=False): cv.boolean,
            cv.Optional(CONF_PUBLISH_INTERVAL, default="500ms"): cv.positive_time_period_milliseconds,
        }
    ).extend(cv.COMPONENT_SCHEMA),
    apply_source_preset,
    cv.only_with_framework("esp-idf"),
)


def _final_validate_sample_rate(config):
    # Sample rate: 8 kHz and 16 kHz are supported (design D6); anything else only warns.
    full = fv.full_config.get()
    try:
        mic_path = full.get_path_for_id(config[CONF_MICROPHONE][CONF_MICROPHONE])[:-1]
        mic_conf = full.get_config_for_path(mic_path)
    except KeyError:
        return config
    rate = mic_conf.get(CONF_SAMPLE_RATE)
    if rate is not None and rate not in SUPPORTED_SAMPLE_RATES:
        _LOGGER.warning(
            "pitch_detector: microphone sample_rate is %s Hz; 8000 and 16000 Hz are supported. "
            "Other rates need more CPU and memory.",
            rate,
        )
    return config


FINAL_VALIDATE_SCHEMA = cv.All(
    cv.Schema(
        {
            # Channel availability (e.g. channels: [1] on a mono microphone).
            cv.Required(CONF_MICROPHONE): microphone.final_validate_microphone_source_schema("pitch_detector"),
        },
        extra=cv.ALLOW_EXTRA,
    ),
    _final_validate_sample_rate,
)

PITCH_ACTION_SCHEMA = automation.maybe_simple_id({cv.Required(CONF_ID): cv.use_id(PitchDetector)})


@automation.register_action("pitch_detector.start", StartAction, PITCH_ACTION_SCHEMA, synchronous=True)
@automation.register_action("pitch_detector.stop", StopAction, PITCH_ACTION_SCHEMA, synchronous=True)
async def pitch_detector_action_to_code(config, action_id, template_arg, args):
    return cg.new_Pvariable(action_id, template_arg, await cg.get_variable(config[CONF_ID]))


@automation.register_condition("pitch_detector.is_running", IsRunningCondition, PITCH_ACTION_SCHEMA)
async def pitch_detector_condition_to_code(config, condition_id, template_arg, args):
    return cg.new_Pvariable(condition_id, template_arg, await cg.get_variable(config[CONF_ID]))


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)

    mic_source = await microphone.microphone_source_to_code(
        config[CONF_MICROPHONE], passive=config[CONF_PASSIVE]
    )
    cg.add(var.set_microphone_source(mic_source))

    cg.add(var.set_min_frequency(config[CONF_MIN_FREQUENCY]))
    cg.add(var.set_max_frequency(config[CONF_MAX_FREQUENCY]))
    cg.add(var.set_min_level(config[CONF_MIN_LEVEL]))
    cg.add(var.set_confidence_threshold(config[CONF_CONFIDENCE_THRESHOLD]))
    cg.add(var.set_a4_reference(config[CONF_A4_REFERENCE]))
    cg.add(var.set_solfege(config[CONF_NOTE_NAMES]))
    cg.add(var.set_auto_start(config[CONF_AUTO_START]))
    cg.add(var.set_publish_interval(config[CONF_PUBLISH_INTERVAL].total_milliseconds))
