"""Run with ESPHome installed on Linux: python tests/test_garage_contact.py"""

import os
from pathlib import Path
import subprocess
import sys
import tempfile

import yaml


def host_config(config):
    def component(domain, name):
        return next(item for item in config[domain] if item.get("id") == name)

    # Only the GPIO input and relay are simulated. Any unexpected pulse fails.
    relay = {
        "platform": "template",
        "id": "relay",
        "optimistic": True,
        "on_turn_on": {"lambda": "exit(9);"},
    }
    steps = [
        {"delay": "200ms"},
        {"lambda": 'if (id(invert_contact).state != (getenv("SECOND_BOOT") != nullptr)) exit(1);'},
    ]
    for level in (False, True):
        steps.append({"binary_sensor.template.publish": {"id": "contact_input", "state": level}})
        for invert in (False, True):
            expected = int(level != invert)
            steps.extend([
                {"switch.turn_on" if invert else "switch.turn_off": "invert_contact"},
                {"delay": "200ms"},
                {"lambda": f"if (id(contact).state != {expected} || "
                           f"id(template_garage_door).position != {expected}) exit(2);"},
                {"cover.open" if expected else "cover.close": "template_garage_door"},
            ])
    steps.extend([{"delay": "100ms"}, {"lambda": "global_preferences->sync(); exit(0);"}])
    return {
        "esphome": {"name": "athom-test", "on_boot": {"priority": -100, "then": steps}},
        "host": {},
        "logger": {},
        "binary_sensor": [{"platform": "template", "id": "contact_input"},
                          component("binary_sensor", "contact")],
        "switch": [component("switch", "invert_contact"), relay],
        "cover": config["cover"],
    }


def test_garage_contact():
    path = Path(__file__).resolve().parents[1] / "athom-garage-door.yaml"
    config = yaml.load(path.read_text(encoding="utf-8"), Loader=yaml.BaseLoader)
    with tempfile.TemporaryDirectory() as tmp:
        source = Path(tmp) / "host.yaml"
        source.write_text(yaml.safe_dump(host_config(config)), encoding="utf-8")
        env = dict(os.environ, ESPHOME_PREFDIR=tmp, ESPHOME_BUILD_PATH=tmp)
        env.pop("SECOND_BOOT", None)
        subprocess.run([sys.executable, "-m", "esphome", "compile", source], env=env, check=True)
        program = Path(tmp) / "athom-test" / ".pioenvs" / "athom-test" / "program"
        subprocess.run([program], env=env, check=True, timeout=10)
        subprocess.run([program], env=dict(env, SECOND_BOOT="1"), check=True, timeout=10)


if __name__ == "__main__":
    test_garage_contact()
