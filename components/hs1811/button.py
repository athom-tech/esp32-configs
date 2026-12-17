import esphome.codegen as cg
from esphome.components import button
from esphome.const import ENTITY_CATEGORY_CONFIG

from . import CONF_HS1811_ID, hs1811_ns, platform_schema

DEPENDENCIES = ["hs1811"]
RadarButton = hs1811_ns.class_("RadarButton", button.Button)
ButtonAction = hs1811_ns.enum("ButtonAction", is_class=True)
CONFIG_SCHEMA = platform_schema(
    {
        "factory_reset": button.button_schema(
            RadarButton, icon="mdi:factory", entity_category=ENTITY_CATEGORY_CONFIG,
        ),
        "restart": button.button_schema(
            RadarButton, icon="mdi:restart", entity_category=ENTITY_CATEGORY_CONFIG,
        ),
        "read_configuration": button.button_schema(
            RadarButton, icon="mdi:refresh", entity_category=ENTITY_CATEGORY_CONFIG,
        ),
    }
)


async def to_code(config):
    hub = await cg.get_variable(config[CONF_HS1811_ID])
    for key in ("restart", "read_configuration", "factory_reset"):
        if key in config:
            await button.new_button(config[key], hub, getattr(ButtonAction, key.upper()))
