import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import event, uartex
from esphome.const import CONF_EVENT_TYPES, CONF_LAMBDA
from .. import uartex_ns, UARTExDevice, \
    state_string_expression, state_hex_expression, state_schema
from ..const import CONF_COMMAND_ON, CONF_COMMAND_OFF, CONF_COMMAND_UPDATE, CONF_STATE_ON, CONF_STATE_OFF, \
    CONF_STATE_EVENT

DEPENDENCIES = ['uartex']
UARTExEvent = uartex_ns.class_('UARTExEvent', event.Event, UARTExDevice)


def validate_state_event(config):
    for key in config.get(CONF_STATE_EVENT, {}):
        if not key:
            raise cv.Invalid("state_event event type name must not be empty", [CONF_STATE_EVENT])
    if CONF_EVENT_TYPES not in config:
        if CONF_STATE_EVENT not in config:
            raise cv.Invalid("event_types is required when using lambda", [CONF_EVENT_TYPES])
        # Derive event types from the state_event keys, keeping their order.
        config = dict(config)
        config[CONF_EVENT_TYPES] = list(config[CONF_STATE_EVENT])
        return config
    types = config[CONF_EVENT_TYPES]
    for key in config.get(CONF_STATE_EVENT, {}):
        if key not in types:
            raise cv.Invalid(
                f"state_event key '{key}' is not listed in event_types {types}",
                [CONF_STATE_EVENT, key],
            )
    return config


CONFIG_SCHEMA = cv.All(
    event.event_schema(UARTExEvent).extend(uartex.UARTEX_DEVICE_SCHEMA).extend({
        cv.Optional(CONF_EVENT_TYPES): cv.All(cv.ensure_list(cv.All(cv.string_strict, cv.Length(min=1))), cv.Length(min=1), cv.Unique()),
        cv.Optional(CONF_STATE_EVENT): cv.All(cv.Schema({cv.string_strict: state_schema}), cv.Length(min=1)),
        cv.Optional(CONF_LAMBDA): cv.returning_lambda,
        cv.Optional(CONF_COMMAND_ON): cv.invalid("UARTEx Event do not support command_on!"),
        cv.Optional(CONF_COMMAND_OFF): cv.invalid("UARTEx Event do not support command_off!"),
        cv.Optional(CONF_COMMAND_UPDATE): cv.invalid("UARTEx Event do not support command_update!"),
        cv.Optional(CONF_STATE_ON): cv.invalid("UARTEx Event do not support state_on!"),
        cv.Optional(CONF_STATE_OFF): cv.invalid("UARTEx Event do not support state_off!"),
    }).extend(cv.COMPONENT_SCHEMA),
    cv.has_exactly_one_key(CONF_STATE_EVENT, CONF_LAMBDA),
    validate_state_event,
)


async def to_code(config):
    var = await event.new_event(config, event_types=config[CONF_EVENT_TYPES])
    await cg.register_component(var, config)
    await uartex.register_uartex_device(var, config)

    # Matchers are evaluated in event_types order; the first match wins.
    matchers = config.get(CONF_STATE_EVENT, {})
    for event_type in config[CONF_EVENT_TYPES]:
        if event_type in matchers:
            cg.add(var.add_event_matcher(event_type, state_hex_expression(matchers[event_type])))

    if CONF_LAMBDA in config:
        state = await state_string_expression(config[CONF_LAMBDA])
        cg.add(var.set_state(CONF_LAMBDA, state))
