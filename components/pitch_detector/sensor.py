import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import sensor
from esphome.const import (
    CONF_FREQUENCY,
    CONF_LEVEL,
    ENTITY_CATEGORY_DIAGNOSTIC,
    STATE_CLASS_MEASUREMENT,
    UNIT_HERTZ,
)

from . import PitchDetector
from .const import CONF_CENTS, CONF_CONFIDENCE, CONF_PITCH_DETECTOR_ID

DEPENDENCIES = ["pitch_detector"]

UNIT_CENT = "cent"
UNIT_DBFS = "dBFS"

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_PITCH_DETECTOR_ID): cv.use_id(PitchDetector),
        cv.Optional(CONF_FREQUENCY): sensor.sensor_schema(
            unit_of_measurement=UNIT_HERTZ,
            accuracy_decimals=1,
            state_class=STATE_CLASS_MEASUREMENT,
            icon="mdi:sine-wave",
        ),
        cv.Optional(CONF_CENTS): sensor.sensor_schema(
            unit_of_measurement=UNIT_CENT,
            accuracy_decimals=0,
            state_class=STATE_CLASS_MEASUREMENT,
            icon="mdi:tune-vertical",
        ),
        cv.Optional(CONF_CONFIDENCE): sensor.sensor_schema(
            accuracy_decimals=2,
            state_class=STATE_CLASS_MEASUREMENT,
            icon="mdi:check-decagram",
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
        ),
        cv.Optional(CONF_LEVEL): sensor.sensor_schema(
            unit_of_measurement=UNIT_DBFS,
            accuracy_decimals=1,
            state_class=STATE_CLASS_MEASUREMENT,
            icon="mdi:microphone",
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
        ),
    }
)

_SETTERS = {
    CONF_FREQUENCY: "set_frequency_sensor",
    CONF_CENTS: "set_cents_sensor",
    CONF_CONFIDENCE: "set_confidence_sensor",
    CONF_LEVEL: "set_level_sensor",
}


async def to_code(config):
    parent = await cg.get_variable(config[CONF_PITCH_DETECTOR_ID])
    for key, setter in _SETTERS.items():
        if key in config:
            sens = await sensor.new_sensor(config[key])
            cg.add(getattr(parent, setter)(sens))
