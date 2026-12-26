"""The `drive: <id>` key of a pin param (pin_drive/D-3, pin_drive/D-4)."""

import json
import re
import unittest

from test_gen import FIXTURES, GEN_DIR, TempCase  # first: it puts tools/gen on the path

import emit_planning
import model
from genlib.drive_levels import DRIVE_LEVELS

REPO = FIXTURES.parents[3]


def pin(function="gpio_out", **extra):
    return dict(id=1, kind="param", name="out", type="u8", flags=["reboot_required"], gpio=True,
                function=function, **extra)


class DriveItems(unittest.TestCase):
    def load(self, *items):
        return model.load_items("fixture.drive.yaml", "fixture.drive", list(items))

    def with_unit(self, function, **extra):
        """The items of a pin that needs a peripheral unit, or just the pin."""
        items = [pin(function, **extra)]
        if function in model.GROUP_FUNCTIONS:
            items.append(dict(id=2, kind="param", name="unit", type="u8", flags=["reboot_required"], unit_of="out"))
        return items

    def test_expansion(self):
        out, drive, after = self.load(pin(drive=0x40), dict(id=3, kind="param", name="gain", type="f32"))
        self.assertEqual(out["drive"], 0x40)
        self.assertEqual((drive["id"], drive["name"], drive["kind"], drive["type"]), (0x40, "out.drive", "param", "enum"))
        self.assertEqual([(v["name"], v["value"]) for v in drive["values"]], list(zip(DRIVE_LEVELS, range(5), strict=True)))
        self.assertEqual((drive["default"], drive["default_bits"]), ("auto", 0))
        self.assertEqual(drive["flags"], ["persist", "locked_while_armed"])
        self.assertTrue(drive["description"])
        self.assertEqual(after["name"], "gain")

    def test_an_input_pin_has_no_setting(self):
        items = self.load(pin("gpio_in"))
        self.assertEqual(len(items), 1)
        self.assertNotIn("drive", items[0])

    def test_every_output_pin_needs_the_key(self):
        aux = pin(aux_pin=True)
        del aux["gpio"]
        with self.assertRaisesRegex(model.SpecError, "an output pin needs 'drive'"):
            self.load(aux)
        for function in model.OUTPUT_FUNCTIONS:
            with self.subTest(function), self.assertRaisesRegex(model.SpecError, "an output pin needs 'drive'"):
                self.load(*self.with_unit(function))

    def test_every_output_function_and_no_input_function(self):
        for function in model.PIN_FUNCTIONS:
            with self.subTest(function):
                items = self.with_unit(function, drive=0x40)
                if function in model.OUTPUT_FUNCTIONS:
                    self.assertEqual(self.load(*items)[1]["name"], "out.drive")
                else:
                    with self.assertRaisesRegex(model.SpecError, "'drive' is only for a gpio param with an output"):
                        self.load(*items)

    def test_output_functions_match_hwcaps(self):
        text = (REPO / "hwcaps/include/drivelink/hwcaps/types.hpp").read_text(encoding="utf-8")
        body = text.split("isOutputFunction(PinFunction fn)")[1].split("return true;")[0]
        self.assertEqual(re.findall(r"case PinFunction::(\w+):", body), [model.pascal(f) for f in model.OUTPUT_FUNCTIONS])

    def test_aux_pin(self):
        aux = pin(drive=0x40, aux_pin=True)
        del aux["gpio"]
        node = dict(id=2, kind="param", name="node", type="u32", flags=["reboot_required"], ref="link")
        items = self.load(aux, node)
        self.assertEqual([i["name"] for i in items], ["out", "out.drive", "node"])

    def test_rejected(self):
        plain = dict(id=1, kind="param", name="out", type="u8", drive=0x40)
        signal = dict(id=1, kind="signal", name="out", type="u8", drive=0x40)
        other = dict(id=0x40, kind="param", name="other", type="u8")
        cases = (
            ("not a pin", [plain], "'drive' is only for a gpio param"),
            ("a signal", [signal], "unknown key 'drive'"),
            ("not an id", [pin(drive="auto")], "id must be 0x0000..0xFFFF"),
            ("true", [pin(drive=True)], "id must be 0x0000..0xFFFF"),
            ("null", [pin(drive=None)], "id must be 0x0000..0xFFFF"),
            ("id out of range", [pin(drive=0x10000)], "id must be 0x0000..0xFFFF"),
            ("the pin's own id", [pin(drive=1)], "id already used by 'out'"),
            ("a used id", [pin(drive=0x40), other], "id already used by 'out.drive'"),
            ("a retired id", [pin(drive=0x40), dict(id=0x40, name="old", retired=True)], "id already used"),
            ("a used name", [pin(drive=0x40), dict(other, id=2, name="out.drive")], "name already used"),
            ("a used constant", [pin(drive=0x40), dict(other, id=2, name="out_drive")], "kOutDrive"),
        )
        for label, items, expected in cases:
            with self.subTest(label), self.assertRaises(model.SpecError) as cm:
                self.load(*items)
            with self.subTest(label):
                self.assertIn(expected, str(cm.exception))


class DriveOutput(TempCase):
    def test_generated(self):
        code, _, err = self.run_gen()
        self.assertEqual(code, 0, err)
        header = self.read(f"{GEN_DIR}/type_fixture_drive.hpp")
        self.assertIn("{0x0001U, PinFunction::MotorPwm, 0U, 0x0002U, kNoParam, 0x0041U}, // pwm_pin", header)
        self.assertIn("{0x0003U, PinFunction::GpioOpenDrain, 0U, kNoParam, kNoParam, 0x0040U}, // reset", header)
        self.assertIn("{0x0004U, PinFunction::GpioIn, 0U, kNoParam, kNoParam}, // sense", header)
        self.assertIn("kPwmPinDrive", header)
        self.assertIn(
            "| 0x0041 | `pwm_pin.drive` | enum (auto=0, low=1, medium=2, high=3, very_high=4) |",
            self.read("docs/protocol/types/fixture.drive.md"))

    def test_planning_names_the_setting_only_where_it_exists(self):
        planning = json.loads(emit_planning.emit(model.load_defs(self.defs)))
        pins = {p["param"]: p for t in planning["types"] if t["name"] == "fixture.drive" for p in t["pins"]}
        self.assertEqual({k: p.get("drive") for k, p in pins.items()}, {1: 0x41, 3: 0x40, 4: None})
        self.assertNotIn("drive", pins[4])

    def test_the_key_changes_the_hash(self):
        before = self.hash()
        self.mutate("fixture.drive.yaml", "drive: 0x0040", "drive: 0x0042")
        self.assertNotEqual(self.hash(), before)


if __name__ == "__main__":
    unittest.main()
