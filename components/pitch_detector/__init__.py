import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.const import CONF_ID

CODEOWNERS = ["@eigger"]
DEPENDENCIES = ["esp32"]

pitch_detector_ns = cg.esphome_ns.namespace("pitch_detector")
PitchDetector = pitch_detector_ns.class_("PitchDetector", cg.Component)

# P1 skeleton: only loads the DSP core. Microphone wiring, analysis task and sensors arrive in P2.
CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(PitchDetector),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_with_framework("esp-idf"),
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
