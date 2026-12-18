import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import text_sensor

from . import PitchDetector
from .const import CONF_HISTORY, CONF_MAX_GAP, CONF_NOTE, CONF_PITCH_DETECTOR_ID

DEPENDENCIES = ["pitch_detector"]

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_PITCH_DETECTOR_ID): cv.use_id(PitchDetector),
        cv.Optional(CONF_NOTE): text_sensor.text_sensor_schema(icon="mdi:music-note"),
        cv.Optional(CONF_HISTORY): text_sensor.text_sensor_schema(icon="mdi:playlist-music").extend(
            {cv.Optional(CONF_MAX_GAP): cv.positive_time_period_milliseconds}
        ),
    }
)


async def to_code(config):
    parent = await cg.get_variable(config[CONF_PITCH_DETECTOR_ID])
    if CONF_NOTE in config:
        sens = await text_sensor.new_text_sensor(config[CONF_NOTE])
        cg.add(parent.set_note_text_sensor(sens))
    if CONF_HISTORY in config:
        sens = await text_sensor.new_text_sensor(config[CONF_HISTORY])
        cg.add(parent.set_history_text_sensor(sens))
        if CONF_MAX_GAP in config[CONF_HISTORY]:
            cg.add(parent.set_history_max_gap(config[CONF_HISTORY][CONF_MAX_GAP].total_milliseconds))
