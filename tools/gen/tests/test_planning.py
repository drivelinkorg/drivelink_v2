import json
import unittest

from test_gen import TempCase
import descriptor_hash
import emit_planning
import gen
import model


class PlanningCatalogue(TempCase):
    def test_generation_and_staleness(self):
        self.assertEqual(self.run_gen()[0], 0)
        path = self.out / emit_planning.PATH
        original = path.read_bytes()
        self.assertEqual(self.run_gen(check=True)[0], 0)
        path.unlink()
        self.assertEqual(self.run_gen(check=True)[0], 1)
        self.assertEqual(self.run_gen()[0], 0)
        self.assertEqual(path.read_bytes(), original)
        path.write_text("{}", encoding="utf-8")
        self.assertEqual(self.run_gen(check=True)[0], 1)

    def test_projection_preserves_configuration(self):
        defs = model.load_defs(self.defs)
        data = json.loads(emit_planning.emit(defs))
        self.assertEqual(data["common_hash"], descriptor_hash.common_hash(defs))
        fixture = next(t for t in data["types"] if t["name"] == "fixture.full")
        source = next(t for t in defs["types"] if t["type"] == fixture["name"])
        self.assertEqual(fixture["hash"], descriptor_hash.type_hash(source))
        items = {i["name"]: i for i in fixture["items"]}
        self.assertEqual(items["gain"]["default_bits"], 0x3FC00000)
        self.assertEqual(items["offset"]["default_bits"], 0xFFFFFFFB)
        self.assertEqual(items["mode"]["values"][1], {"name": "b_mode", "value": 1})
        self.assertEqual(items["actuator"]["ref"], "actuator")
        self.assertEqual(items["velocity_sp"]["kind"], "input")
        self.assertNotIn("old_thing", items)
        self.assertNotIn("calibrate", items)

    def test_shipped_local_and_remote_needs(self):
        defs = model.load_defs(gen.DEFAULT_DEFS)
        data = json.loads(emit_planning.emit(defs, gen.DEFAULT_DEFS / model.PLANNING_FILE))
        self.assertEqual(data["version"], 2)
        types = {t["name"]: t for t in data["types"]}
        local = types["actuator.servo_pwm"]
        self.assertEqual(local["pins"], [
            {"param": 1, "function": "servo_pwm", "group": 0, "unit": 14, "sub_unit": 15, "remote": False,
             "required": True, "spi_slot": None},
        ])
        self.assertEqual(local["frequency"], 2)
        self.assertIsNone(local["remote_node"])
        remote = types["feedback.aux_quadrature"]
        self.assertEqual(remote["remote_node"], 9)
        self.assertEqual([p["group"] for p in remote["pins"]], [1, 1])
        self.assertTrue(all(p["remote"] for p in remote["pins"]))
        self.assertTrue(all(p["unit"] is not None for p in remote["pins"]))
        self.assertFalse(types["link.aux"]["pins"][0]["required"])
        self.assertEqual(types["link.aux"]["spi_attachment"], {"bus": 1, "slot": 2})
        self.assertEqual([p["spi_slot"] for p in types["bus.spi"]["pins"] if p["function"] == "spi_cs"],
                         [0, 1, 2, 3])

    def test_planning_rules_have_no_effect_on_descriptors(self):
        path = self.defs / model.PLANNING_FILE
        before = gen.generate(self.defs, self.out)
        path.write_text("pins: {fixture.wired: {pin_a: optional}}\n", encoding="utf-8")
        after = gen.generate(self.defs, self.out)
        self.assertNotEqual(before.pop(emit_planning.PATH), after.pop(emit_planning.PATH))
        self.assertEqual(before, after)
        path.write_text("pins: {fixture.wired: {missing: optional}}\n", encoding="utf-8")
        with self.assertRaisesRegex(model.SpecError, "expected a pin need"):
            gen.generate(self.defs, self.out)
