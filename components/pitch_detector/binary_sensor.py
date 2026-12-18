import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import binary_sensor

from . import PitchDetector
from .const import CONF_PITCH_DETECTOR_ID, CONF_VOICED

DEPENDENCIES = ["pitch_detector"]

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_PITCH_DETECTOR_ID): cv.use_id(PitchDetector),
        cv.Optional(CONF_VOICED): binary_sensor.binary_sensor_schema(icon="mdi:music-note"),
    }
)


async def to_code(config):
    parent = await cg.get_variable(config[CONF_PITCH_DETECTOR_ID])
    if CONF_VOICED in config:
        sens = await binary_sensor.new_binary_sensor(config[CONF_VOICED])
        cg.add(parent.set_voiced_binary_sensor(sens))
