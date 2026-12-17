import esphome.codegen as cg
from esphome.components import number
from esphome.const import ENTITY_CATEGORY_CONFIG, UNIT_METER, UNIT_SECOND

from . import CONF_HS1811_ID, hs1811_ns, platform_schema

DEPENDENCIES = ["hs1811"]
RadarNumber = hs1811_ns.class_("RadarNumber", number.Number)
Setting = hs1811_ns.enum("Setting", is_class=True)

# key: minimum, maximum, step, unit, icon
SETTINGS = {
    "max_distance": (2.4, 10, 0.1, UNIT_METER, "mdi:arrow-expand-horizontal"),
    "range_reduction": (0, 12, 0.1, UNIT_METER, "mdi:arrow-collapse-horizontal"),
    "maintain_sensitivity": (0, 9, 1, None, "mdi:human"),
    "trigger_sensitivity": (0, 9, 1, None, "mdi:motion-sensor"),
    "detection_delay": (0, 100, 0.05, UNIT_SECOND, "mdi:timer-play-outline"),
    "fading_time": (0.5, 1500, 0.1, UNIT_SECOND, "mdi:timer-sand"),
    "inhibit_time": (0.1, 255, 0.1, UNIT_SECOND, "mdi:timer-lock-outline"),
}

CONFIG_SCHEMA = platform_schema(
    {
        key: number.number_schema(
            RadarNumber, icon=icon, entity_category=ENTITY_CATEGORY_CONFIG,
            **({"unit_of_measurement": unit} if unit else {}),
        )
        for key, (_, _, _, unit, icon) in SETTINGS.items()
    }
)


async def to_code(config):
    hub = await cg.get_variable(config[CONF_HS1811_ID])
    for key, (low, high, step, _, _) in SETTINGS.items():
        if key in config:
            setting = getattr(Setting, key.upper())
            entity = await number.new_number(
                config[key], hub, setting, min_value=low, max_value=high, step=step
            )
            cg.add(hub.set_number(setting, entity))
