import esphome.codegen as cg
from esphome.components import binary_sensor
from esphome.const import DEVICE_CLASS_OCCUPANCY

from . import CONF_HS1811_ID, platform_schema

DEPENDENCIES = ["hs1811"]
CONFIG_SCHEMA = platform_schema(
    {
        "presence": binary_sensor.binary_sensor_schema(
            device_class=DEVICE_CLASS_OCCUPANCY, icon="mdi:home-account",
        )
    }
)


async def to_code(config):
    hub = await cg.get_variable(config[CONF_HS1811_ID])
    cg.add(hub.set_presence(await binary_sensor.new_binary_sensor(config["presence"])))
