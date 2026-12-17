import esphome.codegen as cg
from esphome.components import sensor
from esphome.const import DEVICE_CLASS_DISTANCE, STATE_CLASS_MEASUREMENT, UNIT_METER

from . import CONF_HS1811_ID, platform_schema

DEPENDENCIES = ["hs1811"]
CONFIG_SCHEMA = platform_schema(
    {
        "target_distance": sensor.sensor_schema(
            icon="mdi:map-marker-distance",
            device_class=DEVICE_CLASS_DISTANCE,
            unit_of_measurement=UNIT_METER,
            accuracy_decimals=3,
            state_class=STATE_CLASS_MEASUREMENT,
        ),
        "target_snr": sensor.sensor_schema(
            icon="mdi:signal", accuracy_decimals=3, state_class=STATE_CLASS_MEASUREMENT,
        ),
    }
)


async def to_code(config):
    hub = await cg.get_variable(config[CONF_HS1811_ID])
    for key in ("target_distance", "target_snr"):
        if key in config:
            cg.add(getattr(hub, f"set_{key}")(await sensor.new_sensor(config[key])))
