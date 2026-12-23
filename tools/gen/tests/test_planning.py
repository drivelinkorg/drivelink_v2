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
             "required": True, "spi_slot": None, "drive": 16},
        ])
        self.assertEqual(local["frequency"], 2)
        self.assertIsNone(local["remote_node"])
        remote = types["feedback.aux_quadrature"]
        self.assertEqual(remote["remote_node"], 9)
        self.assertEqual([p["group"] for p in remote["pins"]], [1, 1])
        self.assertTrue(all(p["remote"] for p in remote["pins"]))
        self.assertTrue(all(p["unit"] is not None for p in remote["pins"]))
        self.assertTrue(all("drive" not in p for p in remote["pins"]))
        for name, ids in (("actuator.aux_pwm_dir", [8, 9]), ("actuator.aux_servo_pwm", [17]),
                          ("controller.aux_cascade_pid", [13, 14, None, None])):
            self.assertEqual([p.get("drive") for p in types[name]["pins"]], ids)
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

    def test_planning_rules_reject_invalid_slots_bindings_and_missing_file(self):
        (self.defs / "bus.fixture.yaml").write_text(
            "type: bus.fixture\n"
            "type_id: 0x18\n"
            "description: Bus fixture.\n"
            "realtime: required\n"
            "items:\n"
            "  - {id: 1, kind: param, name: sclk, type: u8, flags: [reboot_required], gpio: true, function: spi_sclk, drive: 16, group: bus}\n"
            "  - {id: 2, kind: param, name: cs0, type: u8, flags: [reboot_required], gpio: true, function: spi_cs, drive: 17, group: bus}\n"
            "  - {id: 3, kind: param, name: cs1, type: u8, flags: [reboot_required], gpio: true, function: spi_cs, drive: 18, group: bus}\n"
            "  - {id: 4, kind: param, name: unit, type: u8, flags: [reboot_required], unit_of: bus}\n",
            encoding="utf-8",
            newline="\n",
        )
        (self.defs / "link.fixture.yaml").write_text(
            "type: link.fixture\n"
            "type_id: 0x19\n"
            "description: Link fixture.\n"
            "realtime: any\n"
            "items:\n"
            "  - {id: 1, kind: param, name: bus, type: u32, flags: [reboot_required], ref: bus}\n"
            "  - {id: 2, kind: param, name: node_id, type: u8, flags: [reboot_required], min: 0, max: 127}\n"
            "  - {id: 3, kind: param, name: wrong_slot, type: u16, flags: [reboot_required], min: 0, max: 10}\n"
            "  - {id: 4, kind: param, name: wrong_ref, type: u32, flags: [reboot_required], ref: fixture}\n",
            encoding="utf-8",
            newline="\n",
        )
        path = self.defs / model.PLANNING_FILE
        with self.assertRaisesRegex(model.SpecError, "planning.yaml is required"):
            gen.generate(self.defs, self.out)

        cases = [
            ("pins: {bus.fixture: {cs0: 0, cs1: 0}}\n", "unique SPI chip-select slot"),
            ("pins: {bus.fixture: {sclk: 0}}\n", "unique SPI chip-select slot"),
            ("pins: {bus.fixture: {cs0: 0}}\n", "chip-select slots require an SPI node binding"),
            ("spi_nodes: {unknown.type: {bus: bus, slot: node_id}}\n", "unknown type"),
            ("spi_nodes: {link.fixture: {bus: bus}}\n", "missing 'slot'"),
            ("spi_nodes: {link.fixture: {bus: wrong_ref, slot: node_id}}\n", "bus reference"),
            ("spi_nodes: {link.fixture: {bus: bus, slot: wrong_slot}}\n", "u8 node slot"),
            ("spi_nodes: {link.fixture: {bus: bus, slot: wrong_ref}}\n", "u8 node slot"),
        ]
        for content, error_pattern in cases:
            path.write_text(content, encoding="utf-8", newline="\n")
            with self.assertRaisesRegex(model.SpecError, error_pattern):
                gen.generate(self.defs, self.out)

        path.write_text(
            "pins:\n  bus.fixture:\n    cs0: 0\n    cs1: 1\nspi_nodes:\n  link.fixture: {bus: bus, slot: node_id}\n",
            encoding="utf-8",
            newline="\n",
        )
        self.assertEqual(self.run_gen()[0], 0)
