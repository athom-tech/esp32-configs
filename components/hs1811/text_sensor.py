import esphome.codegen as cg
from esphome.components import text_sensor
from esphome.const import ENTITY_CATEGORY_DIAGNOSTIC

from . import CONF_HS1811_ID, platform_schema

DEPENDENCIES = ["hs1811"]
ICONS = {
    "hardware_version": "mdi:chip",
    "firmware_version": "mdi:file-code-outline",
    "status": "mdi:radar",
}
CONFIG_SCHEMA = platform_schema(
    {
        key: text_sensor.text_sensor_schema(icon=icon, entity_category=ENTITY_CATEGORY_DIAGNOSTIC)
        for key, icon in ICONS.items()
    }
)


async def to_code(config):
    hub = await cg.get_variable(config[CONF_HS1811_ID])
    for key in ICONS:
        if key in config:
            cg.add(getattr(hub, f"set_{key}")(await text_sensor.new_text_sensor(config[key])))
