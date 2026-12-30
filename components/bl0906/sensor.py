from esphome import automation
from esphome.automation import maybe_simple_id
import esphome.codegen as cg
from esphome.components import sensor, uart
import esphome.config_validation as cv
from esphome.const import (
    CONF_CHANNEL,
    CONF_CURRENT,
    CONF_ENERGY,
    CONF_FREQUENCY,
    CONF_ID,
    CONF_NAME,
    CONF_POWER,
    CONF_POWER_FACTOR,
    CONF_TEMPERATURE,
    CONF_TOTAL_POWER,
    CONF_VOLTAGE,
    ICON_THERMOMETER,
)
from esphome.types import ConfigType

# Import ICONS not included in esphome's const.py, from the local components const.py
from .const import ICON_FREQUENCY

DEPENDENCIES = ["uart"]
AUTO_LOAD = ["bl0906"]
CONF_TOTAL_ENERGY = "total_energy"
CONF_IMPORT_POWER = "import_power"
CONF_EXPORT_POWER = "export_power"
CONF_IMPORT_ENERGY = "import_energy"
CONF_EXPORT_ENERGY = "export_energy"

bl0906_ns = cg.esphome_ns.namespace("bl0906")
BL0906 = bl0906_ns.class_("BL0906", cg.PollingComponent, uart.UARTDevice)

CHANNEL_SENSORS = {
    CONF_CURRENT: sensor.sensor_schema(kind=sensor.CURRENT, accuracy_decimals=3),
    CONF_POWER: sensor.sensor_schema(kind=sensor.POWER, accuracy_decimals=0),
    CONF_ENERGY: sensor.sensor_schema(kind=sensor.ENERGY_KWH),
    CONF_POWER_FACTOR: sensor.sensor_schema(kind=sensor.POWER_FACTOR, accuracy_decimals=2),
    CONF_IMPORT_POWER: sensor.sensor_schema(kind=sensor.POWER, accuracy_decimals=1),
    CONF_EXPORT_POWER: sensor.sensor_schema(kind=sensor.POWER, accuracy_decimals=1),
    CONF_IMPORT_ENERGY: sensor.sensor_schema(kind=sensor.ENERGY_KWH),
    CONF_EXPORT_ENERGY: sensor.sensor_schema(kind=sensor.ENERGY_KWH),
}
CHANNEL_SCHEMA = cv.Schema(
    {
        cv.Optional(key): cv.maybe_simple_value(schema, key=CONF_NAME)
        for key, schema in CHANNEL_SENSORS.items()
    }
)

CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(BL0906),
            cv.Optional(CONF_FREQUENCY): sensor.sensor_schema(
                kind=sensor.FREQUENCY, icon=ICON_FREQUENCY, accuracy_decimals=0
            ),
            cv.Optional(CONF_TEMPERATURE): sensor.sensor_schema(
                kind=sensor.TEMPERATURE, icon=ICON_THERMOMETER, accuracy_decimals=0
            ),
            cv.Optional(CONF_VOLTAGE): sensor.sensor_schema(
                kind=sensor.VOLTAGE, accuracy_decimals=1
            ),
            cv.Optional(CONF_TOTAL_POWER): sensor.sensor_schema(
                kind=sensor.POWER, accuracy_decimals=3
            ),
            cv.Optional(CONF_TOTAL_ENERGY): sensor.sensor_schema(
                kind=sensor.ENERGY_KWH
            ),
        }
    )
    .extend(
        cv.Schema(
            {
                cv.Optional(f"{CONF_CHANNEL}_{i + 1}"): CHANNEL_SCHEMA
                for i in range(6)
            }
        )
    )
    .extend(uart.UART_DEVICE_SCHEMA)
    .extend(cv.polling_component_schema("60s"))
)

FINAL_VALIDATE_SCHEMA = uart.final_validate_device_schema(
    "bl0906", baud_rate=19200, require_tx=True, require_rx=True
)


automation.register_apply_action(
    "bl0906.reset_energy",
    maybe_simple_id(
        {
            cv.Required(CONF_ID): cv.use_id(BL0906),
        }
    ),
    automation.ApplyCall("reset_energy()"),
)


async def to_code(config: ConfigType) -> None:
    var = await uart.new_uart_component(config)
    sensors = sensor.sub_sensors(config)
    await sensors(CONF_FREQUENCY, var.set_frequency_sensor)
    await sensors(CONF_TEMPERATURE, var.set_temperature_sensor)
    await sensors(CONF_VOLTAGE, var.set_voltage_sensor)

    for i in range(6):
        if channel_config := config.get(f"{CONF_CHANNEL}_{i + 1}"):
            for key in CHANNEL_SENSORS:
                if sensor_config := channel_config.get(key):
                    sens = await sensor.new_sensor(sensor_config)
                    cg.add(getattr(var, f"set_{key}_sensor")(i, sens))

    await sensors(CONF_TOTAL_POWER, var.set_total_power_sensor)
    await sensors(CONF_TOTAL_ENERGY, var.set_total_energy_sensor)
