"""HS1811 UART presence radar."""
import esphome.codegen as cg
from esphome.components import uart
import esphome.config_validation as cv
from esphome.const import CONF_ID

DEPENDENCIES = ["uart"]
MULTI_CONF = True

hs1811_ns = cg.esphome_ns.namespace("hs1811")
HS1811 = hs1811_ns.class_("HS1811", cg.Component, uart.UARTDevice)
CONF_HS1811_ID = "hs1811_id"

CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(HS1811),
            cv.Optional("auto_configure", default=True): cv.boolean,
            cv.Optional("config_debounce", default="2s"): cv.All(
                cv.positive_time_period_milliseconds,
                cv.Range(min=cv.TimePeriod(milliseconds=100), max=cv.TimePeriod(seconds=60)),
            ),
        }
    )
    .extend(uart.UART_DEVICE_SCHEMA)
    .extend(cv.COMPONENT_SCHEMA)
)

FINAL_VALIDATE_SCHEMA = uart.final_validate_device_schema(
    "hs1811", require_rx=True, require_tx=True, data_bits=8, parity="NONE", stop_bits=1
)


def platform_schema(entities):
    return cv.Schema(
        {
            cv.GenerateID(CONF_ID): cv.declare_id(cg.EntityBase),
            cv.GenerateID(CONF_HS1811_ID): cv.use_id(HS1811),
            **{cv.Optional(key): schema for key, schema in entities.items()},
        }
    ).add_extra(cv.has_at_least_one_key(*entities))


async def to_code(config):
    hub = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(hub, config)
    await uart.register_uart_device(hub, config)
    cg.add(hub.set_auto_configure(config["auto_configure"]))
    cg.add(hub.set_config_debounce(config["config_debounce"].total_milliseconds))
