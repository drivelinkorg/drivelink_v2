"""Tests for tools/hwcaps/ generator."""

from __future__ import annotations

import re
import shutil
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "tools" / "hwcaps"))
import gen  # noqa: E402
import model  # noqa: E402
import stm32_xml  # noqa: E402


class RealDefsAndXmlTest(unittest.TestCase):
    def test_real_defs_load_and_check_cleanly(self):
        self.assertEqual(gen.run(gen.DEFAULT_DEFS, gen.DEFAULT_VENDOR, ROOT, check=True), 0)

    def test_real_mcu_tables_match_expected_pins_and_afs(self):
        defs = model.load_hwcaps_defs(gen.DEFAULT_DEFS, gen.DEFAULT_VENDOR)
        by_name = {m["name"]: m for m in defs["mcus"]}
        self.assertEqual(set(by_name), {"esp32s3", "stm32f411ceux", "stm32h723vgtx"})

        s3 = by_name["esp32s3"]
        self.assertTrue(s3["gpio_matrix"])
        self.assertEqual(len(s3["pins"]), 45)
        s3_codes = {p["code"] for p in s3["pins"]}
        for missing in (22, 23, 24, 25):
            self.assertNotIn(missing, s3_codes)
        pools = {p["peripheral"]: p for p in s3["pools"]}
        self.assertEqual(pools["mcpwm"]["unit_count"], 6)
        self.assertEqual(pools["pcnt"]["unit_count"], 4)
        self.assertEqual(pools["ledc"]["unit_count"], 8)
        self.assertEqual(pools["ledc"]["freq_unit_count"], 4)
        self.assertEqual(pools["spi"]["first_unit"], 2)
        self.assertEqual(pools["spi"]["unit_cs_limits"], [6, 3])
        mcu_src = (ROOT / "hwcaps" / "mcus" / "mcu_esp32s3.cpp").read_text(encoding="utf-8")
        self.assertIn("kPoolCs_spi{6U, 3U}", mcu_src)

        h7 = by_name["stm32h723vgtx"]
        self.assertFalse(h7["gpio_matrix"])
        self.assertEqual(len(h7["pins"]), 82)
        h7_pins = {p["name"]: p for p in h7["pins"]}
        self.assertEqual(h7_pins["PA8"]["code"], 0x08)
        self.assertEqual(h7_pins["PC2"]["code"], 0x22)
        self.assertEqual(h7_pins["PH1"]["code"], 0x71)
        pa8_afs = {(a["fn"], a["peripheral"], a["unit"], a["channel"], a["alt_func"]) for a in h7_pins["PA8"]["alt_funcs"]}
        self.assertIn(("motor_pwm", "timer", 1, 1, 1), pa8_afs)
        self.assertIn(("servo_pwm", "timer", 1, 1, 1), pa8_afs)
        self.assertIn(("encoder_a", "timer", 1, 1, 1), pa8_afs)
        self.assertIn(("encoder_b", "timer", 1, 1, 1), pa8_afs)
        # CH3 (PA10 TIM1_CH3) must not emit encoder functions.
        pa10_fns = {a["fn"] for a in h7_pins["PA10"]["alt_funcs"]}
        self.assertNotIn("encoder_a", pa10_fns)
        # TIM15 (PA2) is PWM-only, not an encoder timer.
        pa2_tim15 = [a for a in h7_pins["PA2"]["alt_funcs"] if a["peripheral"] == "timer" and a["unit"] == 15]
        self.assertTrue(pa2_tim15)
        self.assertEqual({a["fn"] for a in pa2_tim15}, {"motor_pwm", "servo_pwm"})
        # TIM23/TIM24 are encoder-capable on H723 (PF0/PF1 on ZG, or check PA/PB/PF if present; let's check any TIM23/24 on VGTx).
        tim23_afs = [a for p in h7["pins"] for a in p["alt_funcs"] if a["peripheral"] == "timer" and a["unit"] in (23, 24)]
        if tim23_afs:
            self.assertIn("encoder_a", {a["fn"] for a in tim23_afs})
        # I2C1 on PB8/PB9 AF4, SPI1 on PB3/PB4/PD7 AF5.
        self.assertIn({"fn": "i2c_scl", "peripheral": "i2c", "unit": 1, "channel": 0, "alt_func": 4}, h7_pins["PB8"]["alt_funcs"])
        self.assertIn({"fn": "i2c_sda", "peripheral": "i2c", "unit": 1, "channel": 0, "alt_func": 4}, h7_pins["PB9"]["alt_funcs"])
        self.assertIn({"fn": "spi_sclk", "peripheral": "spi", "unit": 1, "channel": 0, "alt_func": 5}, h7_pins["PB3"]["alt_funcs"])
        self.assertIn({"fn": "spi_miso", "peripheral": "spi", "unit": 1, "channel": 0, "alt_func": 5}, h7_pins["PB4"]["alt_funcs"])
        self.assertIn({"fn": "spi_mosi", "peripheral": "spi", "unit": 1, "channel": 0, "alt_func": 5}, h7_pins["PD7"]["alt_funcs"])

        f4 = by_name["stm32f411ceux"]
        self.assertEqual(len(f4["pins"]), 36)
        f4_pins = {p["name"]: p for p in f4["pins"]}
        pb8_tim10 = [a for a in f4_pins["PB8"]["alt_funcs"] if a["peripheral"] == "timer" and a["unit"] == 10]
        self.assertEqual({a["fn"] for a in pb8_tim10}, {"motor_pwm", "servo_pwm"})


class SyntheticXmlAndGenTest(unittest.TestCase):
    def test_synthetic_xml_and_check_orphan_cleanup(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            defs = root / "hwcaps" / "defs"
            (defs / "mcus").mkdir(parents=True)
            (defs / "boards").mkdir()
            vdir = root / "vendor"
            (vdir / "stm32_open_pin_data" / "mcu" / "IP").mkdir(parents=True)

            (defs / "registry.yaml").write_text(
                "mcu_kinds:\n  unknown: 0\n  stm32h723: 3\n"
                "board_ids:\n  unknown: 0\n"
                "link_transports:\n  none: 0\n",
                encoding="utf-8",
            )
            (defs / "mcus" / "demo_stm32.yaml").write_text(
                "name: demo_stm32\nkind: stm32h723\npart: DEMO1\n"
                "source: stm32_open_pin_data\nmcu_xml: mcu/DEMO1.xml\n"
                "cores: 1\nflash_kb: 512\nram_kb: 128\ngpio_matrix: false\n"
                "encoder_timers: [1]\n"
                "drive: {default: low, levels: {low: {register: 0}}}\n",
                encoding="utf-8",
            )
            (vdir / "stm32_open_pin_data" / "mcu" / "DEMO1.xml").write_text(
                '<Mcu xmlns="http://dummy.com">'
                '<IP Name="GPIO" Version="DEMO_gpio_v1_0"/>'
                '<Pin Name="VDD" Type="Power"/>'
                '<Pin Name="PA8" Type="I/O"><Signal Name="TIM1_CH1"/><Signal Name="TIM1_CH1N"/><Signal Name="LPUART1_TX"/></Pin>'
                '<Pin Name="PC14-OSC32_IN" Type="I/O"><Signal Name="GPIO"/></Pin>'
                "</Mcu>",
                encoding="utf-8",
            )
            (vdir / "stm32_open_pin_data" / "mcu" / "IP" / "GPIO-DEMO_gpio_v1_0_Modes.xml").write_text(
                '<IP xmlns="http://dummy.com">'
                '<GPIO_Pin Name="PA8">'
                '<PinSignal Name="TIM1_CH1"><SpecificParameter Name="GPIO_AF"><PossibleValue>GPIO_AF1_TIM1</PossibleValue></SpecificParameter></PinSignal>'
                '<PinSignal Name="TIM1_CH1N"><SpecificParameter Name="GPIO_AF"><PossibleValue>GPIO_AF1_TIM1</PossibleValue></SpecificParameter></PinSignal>'
                '<PinSignal Name="LPUART1_TX"><SpecificParameter Name="GPIO_AF"><PossibleValue>GPIO_AF3_LPUART1</PossibleValue></SpecificParameter></PinSignal>'
                "</GPIO_Pin>"
                '<GPIO_Pin Name="PC14-OSC32_IN"/>'
                "</IP>",
                encoding="utf-8",
            )

            out = root / "out"
            self.assertEqual(gen.run(defs, vdir, out, check=False), 0)
            self.assertEqual(gen.run(defs, vdir, out, check=True), 0)

            # Complementary CH1N and LPUART1 must be skipped; TIM1_CH1 produces 4 functions.
            pins = stm32_xml.parse_stm32_mcu(vdir, "mcu/DEMO1.xml", {1})
            self.assertEqual([p["name"] for p in pins], ["PA8", "PC14"])
            self.assertEqual(len(pins[0]["alt_funcs"]), 4)

            # Stale generated file fails --check.
            reg_hdr = out / "hwcaps/include/drivelink/hwcaps/gen/registry.hpp"
            reg_hdr.write_text("// stale\n", encoding="utf-8")
            self.assertEqual(gen.run(defs, vdir, out, check=True), 1)
            self.assertEqual(gen.run(defs, vdir, out, check=False), 0)

            # Orphan mcu_*.cpp fails --check and is removed on regenerate.
            orphan = out / "hwcaps/mcus/mcu_orphan.cpp"
            orphan.write_text("// orphan\n", encoding="utf-8")
            self.assertEqual(gen.run(defs, vdir, out, check=True), 1)
            self.assertEqual(gen.run(defs, vdir, out, check=False), 0)
            self.assertFalse(orphan.exists())

            # Orphan board sources and docs are owned too.
            for rel in ("hwcaps/boards/board_orphan.cpp", "docs/boards/orphan.md"):
                orphan = out / rel
                orphan.parent.mkdir(parents=True, exist_ok=True)
                orphan.write_text("// orphan\n", encoding="utf-8")
                self.assertEqual(gen.run(defs, vdir, out, check=True), 1)
                self.assertEqual(gen.run(defs, vdir, out, check=False), 0)
                self.assertFalse(orphan.exists())

    def test_validation_rejects_bad_defs(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            defs = root / "defs"
            shutil.copytree(gen.DEFAULT_DEFS, defs)
            # Duplicate value in registry fails.
            (defs / "registry.yaml").write_text(
                "mcu_kinds:\n  unknown: 0\n  a: 1\n  b: 1\n"
                "board_ids:\n  unknown: 0\nlink_transports:\n  none: 0\n",
                encoding="utf-8",
            )
            with self.assertRaises(model.SpecError):
                model.load_hwcaps_defs(defs, gen.DEFAULT_VENDOR)


class DriveTableTest(unittest.TestCase):
    """The MCUs' `drive` tables (pin_drive/D-1)."""

    F411 = "stm32f411ceux.yaml"
    S3 = "esp32s3.yaml"

    def text(self, file):
        return (gen.DEFAULT_DEFS / "mcus" / file).read_text(encoding="utf-8")

    def load(self, file, old="", new=""):
        """The MCU of `file`, with `old` replaced by `new`."""
        text = self.text(file)
        self.assertIn(old, text)
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / file
            path.write_text(text.replace(old, new, 1), encoding="utf-8")
            return model.load_mcu(path, gen.DEFAULT_VENDOR, {"esp32s3", "stm32f411"})

    def test_normalized(self):
        f4 = self.load(self.F411)["drive"]
        self.assertEqual((f4["default"], f4["open_drain"]), ("medium", "low"))
        self.assertEqual([lv["name"] for lv in f4["levels"]], ["low", "medium", "high", "very_high"])
        self.assertEqual(f4["levels"][2], {"name": "high", "register": 2, "rated_mhz": 50, "load_pf": 40,
                                           "current_ma": 0, "compensation": True})
        # A limited pin starts at its limit without saying so.
        self.assertEqual(f4["pins"][0], {"code": 0x2D, "name": "PC13", "default": "low", "max": "low"})
        s3 = self.load(self.S3)["drive"]
        self.assertEqual((s3["default"], s3["open_drain"]), ("high", "auto"))
        self.assertEqual([(p["code"], p["default"], p["max"]) for p in s3["pins"]],
                         [(17, "medium", "very_high"), (18, "medium", "very_high"),
                          (19, "very_high", "very_high"), (20, "very_high", "very_high")])

    def test_levels_come_out_ascending_and_one_may_be_missing(self):
        low = "    low: {register: 0, current_ma: 5}\n"
        medium = "    medium: {register: 1, current_ma: 10}\n"
        self.assertEqual(self.load(self.S3, low + medium, medium + low)["drive"], self.load(self.S3)["drive"])
        self.assertEqual([lv["name"] for lv in self.load(self.S3, low)["drive"]["levels"]],
                         ["medium", "high", "very_high"])

    def test_a_drive_value_changes_the_hash(self):
        real = self.load(self.F411)["hash"]
        for old, new in (("rated_mhz: 25,", "rated_mhz: 26,"), ("register: 3,", "register: 4,"),
                         ("open_drain: low", "open_drain: medium"), ("    PC13: {max: low}\n", "")):
            with self.subTest(new=new):
                self.assertNotEqual(self.load(self.F411, old, new)["hash"], real)

    def test_rejected(self):
        medium = "medium: {register: 1, rated_mhz: 25, load_pf: 50}"
        s3_drive = "drive:\n" + self.text(self.S3).split("\ndrive:\n")[1]
        f411_pins = "  pins:\n" + self.text(self.F411).split("\n  pins:\n")[1]
        cases = (
            ("no drive", self.S3, s3_drive, "", "missing keys: ['drive']"),
            ("drive not a mapping", self.S3, s3_drive, "drive: low\n", "must have 'default' and 'levels'"),
            ("pins not a mapping", self.F411, f411_pins, "  pins: [PC13]\n", "'pins' must be a mapping"),
            ("currents that don't rise", self.S3, "current_ma: 40", "current_ma: 20", "'current_ma' must be"),
            ("a level without a current", self.S3, ", current_ma: 40", "", "'current_ma' must be"),
            ("no levels", self.F411, "  levels:", "  pins2:", "must have 'default' and 'levels'"),
            ("unknown level", self.F411, medium, medium.replace("medium", "middle", 1), "'levels' must be"),
            ("auto is no fixed level", self.F411, medium, medium.replace("medium", "auto", 1), "'levels' must be"),
            ("level without a register", self.F411, "{register: 1, ", "{", "must have 'register'"),
            ("unknown level key", self.F411, "register: 1,", "register: 1, slew: 1,", "must have 'register'"),
            ("register too large", self.F411, "register: 1,", "register: 256,", "'register' must be 0..255"),
            ("rating of 0", self.F411, "rated_mhz: 25,", "rated_mhz: 0,", "'rated_mhz' must be 1..255"),
            ("current not a number", self.S3, "current_ma: 5}", "current_ma: true}", "'current_ma' must be 1..255"),
            ("rating without a load", self.F411, "rated_mhz: 25, load_pf: 50}", "rated_mhz: 25}", "go together"),
            ("compensation not a bool", self.F411, "compensation: true", "compensation: 1", "'compensation' must be"),
            ("same register twice", self.F411, "register: 1,", "register: 0,", "same 'register'"),
            ("a level without a rating", self.F411, "rated_mhz: 25, load_pf: 50}", "current_ma: 5}", "on every level"),
            ("ratings that don't rise", self.F411, "rated_mhz: 25,", "rated_mhz: 50,", "rise with the level"),
            ("unknown default", self.F411, "default: medium", "default: auto", "'auto' is not a level of this chip"),
            ("unknown open drain level", self.F411, "open_drain: low", "open_drain: slow", "not a level of this chip"),
            ("unknown pin", self.F411, "PC13: {max", "PC12: {max", "unknown pin"),
            ("unknown pin key", self.F411, "PC13: {max", "PC13: {min", "must have 'default', 'max' or both"),
            ("unknown pin level", self.F411, "PC13: {max: low}", "PC13: {max: none}", "not a level of this chip"),
            ("default above the limit", self.F411, "PC13: {max: low}", "PC13: {max: low, default: high}", "above 'max'"),
        )
        for label, file, old, new, expected in cases:
            with self.subTest(label), self.assertRaises(model.SpecError) as cm:
                self.load(file, old, new)
            with self.subTest(label):
                self.assertIn(expected, str(cm.exception))


S3_MODULE_PINS = set(range(0, 49)) - {19, 20, 22, 23, 24, 25, 43, 44} - set(range(26, 38))
AUX_MODULE_PINS = {0, 1, 2, 3, 6, 7, 8, 9, 17, 18, 21, 39, 40, 41, 42, 45, 46, 47}
# The F411 aux boards (aux_controller/D-14): PA1-PA9, PA15, PB4-PB9. PA15 and PB4 stay module
# pins, flagged unsafe at reset.
F411_AUX_MODULE_PINS = set(range(0x01, 0x0A)) | {0x0F} | set(range(0x14, 0x1A))


def _module_pins(board, mcu, *, groups_open=False):
    blocked = {o["code"] for o in board["overlays"]
               if o["flags"] & (model.PIN_FLAGS["reserved"] | model.PIN_FLAGS["link_only"])
               or ("group" in o and not groups_open)}
    return {p["code"] for p in mcu["pins"]} - blocked


class BoardsTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.types = model.load_protocol_types(model.DEFAULT_PROTOCOL_DEFS)

    def setUp(self):
        self.defs = model.load_hwcaps_defs(gen.DEFAULT_DEFS, gen.DEFAULT_VENDOR)
        self.mcus = {m["name"]: m for m in self.defs["mcus"]}
        self.boards = {b["name"]: b for b in self.defs["boards"]}

    def test_real_boards(self):
        self.assertEqual(
            list(self.boards),
            ["esp32s3_devkit", "esp32s3_aux_devkit_spi", "esp32s3_aux_devkit_i2c", "weact_mini_stm32h723",
             "weact_blackpill_f411_aux_spi", "weact_blackpill_f411_aux_i2c"],
        )
        s3 = self.boards["esp32s3_devkit"]
        self.assertEqual(_module_pins(s3, self.mcus["esp32s3"]), S3_MODULE_PINS)
        self.assertEqual((s3["link_transport"], s3["link_tx"], s3["link_rx"]), ("uart", 43, 44))
        for name in ("esp32s3_aux_devkit_spi", "esp32s3_aux_devkit_i2c"):
            self.assertEqual(_module_pins(self.boards[name], self.mcus["esp32s3"]), AUX_MODULE_PINS)
        weact = self.boards["weact_mini_stm32h723"]
        self.assertEqual(len(_module_pins(weact, self.mcus["stm32h723vgtx"])), 62)
        self.assertEqual(weact["led_pin"], 0x43)
        # The UART option (USART3 on PD8/PD9) leaves its pins module pins.
        self.assertEqual((weact["link_transport"], weact["link_tx"], weact["link_rx"]), ("usb_cdc", 0x38, 0x39))
        self.assertIn(0x38, _module_pins(weact, self.mcus["stm32h723vgtx"]))
        self.assertEqual(weact["reserved_units"], [{"peripheral": "spi", "unit": 6, "label": "spi6_bdma"},
                                                   {"peripheral": "timer", "unit": 5, "label": "system_timer"}])
        self.assertEqual(s3["reserved_units"], [])
        f411 = self.mcus["stm32f411ceux"]
        for name, transport, link, unit in (
                ("weact_blackpill_f411_aux_spi", "spi_slave", {0x1C, 0x1D, 0x1E, 0x1F}, "spi"),
                ("weact_blackpill_f411_aux_i2c", "i2c_slave", {0x1A, 0x13}, "i2c")):
            board = self.boards[name]
            self.assertEqual(board["link_transport"], transport, name)
            self.assertEqual(_module_pins(board, f411), F411_AUX_MODULE_PINS, name)
            linked = {o["code"] for o in board["overlays"] if o["flags"] & model.PIN_FLAGS["link_only"]}
            self.assertEqual(linked, link, name)
            unsafe = {o["code"] for o in board["overlays"] if o["flags"] & model.PIN_FLAGS["unsafe_at_reset"]}
            self.assertEqual(unsafe, {0x0F, 0x14}, name)
            self.assertEqual(board["reserved_units"], [{"peripheral": unit, "unit": 2, "label": "aux_link"},
                                                       {"peripheral": "timer", "unit": 5, "label": "system_timer"}])
        self.assertEqual(len({b["hash"] for b in self.boards.values()}), 6)
        roles = {name: {p["fn"]: p["pin"] for p in board["link_pins"]} for name, board in self.boards.items()}
        self.assertEqual(roles["weact_blackpill_f411_aux_spi"],
                         {"spi_nss": "PB12", "spi_sclk": "PB13", "spi_mosi": "PB15", "spi_miso": "PB14"})
        self.assertEqual(roles["esp32s3_aux_devkit_i2c"], {"i2c_sda": "GPIO4", "i2c_scl": "GPIO5"})
        self.assertEqual(roles["esp32s3_devkit"], {})

    def test_link_pins_are_in_the_board_hash(self):
        # pin_drive/D-28. On the S3 any pin can take any role, so a swap is a valid board.
        source = (gen.DEFAULT_DEFS / "boards" / "esp32s3_aux_devkit_i2c.yaml").read_text(encoding="utf-8")
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "esp32s3_aux_devkit_i2c.yaml"
            path.write_text(source.replace("{sda: GPIO4, scl: GPIO5}", "{sda: GPIO5, scl: GPIO4}"), encoding="utf-8")
            swapped = model.load_board(path, self.defs["registry"], self.mcus, self.types)
        self.assertNotEqual(swapped["hash"], self.boards["esp32s3_aux_devkit_i2c"]["hash"])

    def test_pin_groups(self):
        s3 = self.boards["esp32s3_devkit"]
        groups = {o["code"]: o["group"] for o in s3["overlays"] if "group" in o}
        self.assertEqual(groups, {26: "psram", 33: "octal", 34: "octal", 35: "octal", 36: "octal", 37: "octal"})
        self.assertEqual(_module_pins(s3, self.mcus["esp32s3"], groups_open=True), S3_MODULE_PINS | {26, 33, 34, 35, 36, 37})
        for name in ("esp32s3_aux_devkit_spi", "esp32s3_aux_devkit_i2c", "weact_mini_stm32h723",
                     "weact_blackpill_f411_aux_spi", "weact_blackpill_f411_aux_i2c"):
            self.assertFalse(any("group" in o for o in self.boards[name]["overlays"]), name)

    def test_pin_groups_keep_the_board_hash(self):
        # Design §7: the board id and hwcaps_hash stay. A grouped pin hashes as
        # the reserved pin it was, so the board with every group closed matches.
        source = (gen.DEFAULT_DEFS / "boards" / "esp32s3_devkit.yaml").read_text(encoding="utf-8")
        flat = re.sub(r"\{group: \w+,", "{flags: [reserved],", source)
        self.assertNotEqual(flat, source)
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "esp32s3_devkit.yaml"
            path.write_text(flat, encoding="utf-8")
            board = model.load_board(path, self.defs["registry"], self.mcus, self.types)
        self.assertFalse(any("group" in o for o in board["overlays"]))
        self.assertEqual(board["hash"], self.boards["esp32s3_devkit"]["hash"])
        # The hash can't see which group a pin is in; test_pin_groups pins that.
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "esp32s3_devkit.yaml"
            path.write_text(source.replace("GPIO26: {group: psram,", "GPIO26: {group: octal,"), encoding="utf-8")
            moved = model.load_board(path, self.defs["registry"], self.mcus, self.types)
        self.assertEqual(moved["hash"], self.boards["esp32s3_devkit"]["hash"])

    def test_pin_group_bits_match_the_cpp_constants(self):
        types = (ROOT / "hwcaps" / "include" / "drivelink" / "hwcaps" / "types.hpp").read_text(encoding="utf-8")
        for name, bit in model.PIN_GROUPS.items():
            self.assertIn(f"inline constexpr uint8_t k{name.capitalize()} = 0x{bit:02X}U;", types)

    def test_reserved_units_are_canonical_and_must_exist(self):
        source = (gen.DEFAULT_DEFS / "boards/weact_mini_stm32h723.yaml").read_text(encoding="utf-8")
        original = "  - {peripheral: timer, unit: 5, label: system_timer}"
        second = "  - {peripheral: timer, unit: 2, label: other}"
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "weact_mini_stm32h723.yaml"

            def load(lines):
                path.write_text(source.replace(original, lines), encoding="utf-8")
                return model.load_board(path, self.defs["registry"], self.mcus, self.types)

            self.assertEqual(load(original + "\n" + second)["hash"],
                             load(second + "\n" + original)["hash"])
            with self.assertRaisesRegex(model.SpecError, "absent"):
                load(original.replace("unit: 5", "unit: 254"))
            with self.assertRaisesRegex(model.SpecError, "duplicate"):
                load(original + "\n" + original)

    def test_board_hash_follows_the_mcu(self):
        s3 = self.boards["esp32s3_devkit"]
        mcu = dict(self.mcus["esp32s3"], hash=self.mcus["esp32s3"]["hash"] ^ 1)
        reg = self.defs["registry"]
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "esp32s3_devkit.yaml"
            shutil.copy(gen.DEFAULT_DEFS / "boards" / "esp32s3_devkit.yaml", path)
            self.assertEqual(model.load_board(path, reg, self.mcus, self.types)["hash"], s3["hash"])
            self.assertNotEqual(model.load_board(path, reg, {**self.mcus, "esp32s3": mcu}, self.types)["hash"], s3["hash"])

    def test_default_layouts(self):
        loop_id = self.types["loop"]["type_id"]
        for name, control_core in (("esp32s3_devkit", 1), ("weact_mini_stm32h723", 0)):
            layout = self.boards[name]["default_layout"]
            self.assertEqual([(e["type_id"], e["instance"], e["loop"], e["label"]) for e in layout],
                             [(loop_id, 0, model.NO_LOOP, "control"), (loop_id, 1, model.NO_LOOP, "sensor")])
            control = {p["name"]: p["value"] for p in layout[0]["params"]}
            self.assertEqual(control, {"rate_hz": 1000, "realtime": 1, "core": control_core, "priority": 20})
            sensor = {p["name"]: p["value"] for p in layout[1]["params"]}
            self.assertEqual(sensor, {"rate_hz": 100, "realtime": 0, "core": 0, "priority": 10})
        for name in ("esp32s3_aux_devkit_spi", "esp32s3_aux_devkit_i2c"):
            self.assertEqual(self.boards[name]["default_layout"], [])
        doc = (ROOT / "docs" / "boards" / "esp32s3_devkit.md").read_text(encoding="utf-8")
        self.assertIn("| `loop` | 0 |  | control | `rate_hz` 1000, `realtime` true, `core` core_1, `priority` 20 |", doc)
        src = (ROOT / "hwcaps" / "boards" / "board_esp32s3_devkit.cpp").read_text(encoding="utf-8")
        self.assertIn(f'{{0x{loop_id:02X}U, 0U, kNoLoop, "control", kDefaultParams0}}, // loop', src)

    def test_default_layout_module_instances(self):
        good = (gen.DEFAULT_DEFS / "boards" / "esp32s3_devkit.yaml").read_text(encoding="utf-8")
        motor = ("  - {type: actuator.pwm_dir, instance: 0, loop: 0, label: left,"
                 " params: {pwm_pin: GPIO4, dir_pin: GPIO5, unit: 0, pwm_freq_hz: 20000}}\n")
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "esp32s3_devkit.yaml"
            path.write_text(good + motor, encoding="utf-8")
            board = model.load_board(path, self.defs["registry"], self.mcus, self.types)
        entry = board["default_layout"][2]
        pwm = self.types["actuator.pwm_dir"]
        self.assertEqual((entry["type_id"], entry["instance"], entry["loop"]), (pwm["type_id"], 0, 0))
        ids = {i["name"]: i["id"] for i in pwm["items"]}
        self.assertEqual([(p["id"], p["value"]) for p in entry["params"]],
                         sorted([(ids["pwm_pin"], 4), (ids["dir_pin"], 5), (ids["unit"], 0), (ids["pwm_freq_hz"], 20000)]))
        self.assertNotEqual(board["hash"], self.boards["esp32s3_devkit"]["hash"])

    def test_default_layout_rejected(self):
        good = (gen.DEFAULT_DEFS / "boards" / "esp32s3_devkit.yaml").read_text(encoding="utf-8")
        f = "esp32s3_devkit.yaml"
        bare = good[: good.index("\n# The factory layout")] + "\n"
        self._expect_error(f, bare, "needs a 'default_layout'")
        self._expect_error(f, bare + "default_layout: []\n", "non-empty list")

        def entry(text):
            return good + "  - " + text + "\n"

        self._expect_error(f, entry("{type: nope, instance: 0, loop: 0, label: x}"), "unknown module type 'nope'")
        self._expect_error(f, entry("{type: system, instance: 0, label: x}"), "unknown module type 'system'")
        self._expect_error(f, entry("{type: loop, instance: 0, label: again}"), "listed twice")
        self._expect_error(f, entry("{type: loop, instance: 2, label: control}"), "used twice")
        self._expect_error(f, entry("{type: loop, instance: 2, label: x, loop: 0}"), "runs in no loop")
        self._expect_error(f, entry("{type: loop, instance: 2, label: x, params: {rate_hz: 5000}}"), "outside 1..2000")
        self._expect_error(f, entry("{type: loop, instance: 2, label: x, params: {core: core_9}}"), "not one of")
        self._expect_error(f, entry("{type: loop, instance: 2, label: x, params: {speed: 1}}"), "no settable param 'speed'")
        self._expect_error(f, entry("{type: loop, instance: 2, label: a label that is too long}"), "'label'")
        self._expect_error(f, entry("{type: actuator.pwm_dir, instance: 0, label: m}"), "'loop' must name a loop")
        self._expect_error(f, entry("{type: actuator.pwm_dir, instance: 0, loop: 7, label: m}"), "'loop' must name a loop")
        self._expect_error(f, entry("{type: actuator.pwm_dir, instance: 0, loop: 1, label: m}"), "can't run in loop 1")
        self._expect_error(f, entry("{type: actuator.pwm_dir, instance: 0, loop: 0, label: m, params: {pwm_pin: GPIO19}}"),
                           "GPIO19 is not a module pin")
        self._expect_error(f, entry("{type: actuator.pwm_dir, instance: 0, loop: 0, label: m, params: {unit: 255}}"),
                           "a unit is 0..254")
        weact = (gen.DEFAULT_DEFS / "boards" / "weact_mini_stm32h723.yaml").read_text(encoding="utf-8")
        self._expect_error("weact_mini_stm32h723.yaml", weact.replace("core: core_0, priority: 20", "core: core_1, priority: 20"),
                           "core 1 is not on")
        i2c = (gen.DEFAULT_DEFS / "boards" / "esp32s3_aux_devkit_i2c.yaml").read_text(encoding="utf-8")
        self._expect_error("esp32s3_aux_devkit_i2c.yaml", i2c + "default_layout: []\n", "takes no 'default_layout'")

    def test_docs_list_every_pin(self):
        doc = (ROOT / "docs" / "boards" / "esp32s3_devkit.md").read_text(encoding="utf-8")
        self.assertIn("| GPIO19 | 0x13 | no | `reserved` | USB_D- |", doc)
        self.assertIn("| GPIO43 | 0x2B | link only | `link_only` | U0TXD |", doc)
        self.assertIn("| Module pins | 29 of 45 (35 with every group open) |", doc)
        self.assertIn("| GPIO33 | 0x21 | while `octal` is open |  | SPIIO4 |", doc)
        self.assertIn("| GPIO26 | 0x1A | while `psram` is open |  | SPICS1 |", doc)
        index = (ROOT / "docs" / "boards" / "README.md").read_text(encoding="utf-8")
        for name in self.boards:
            self.assertIn(f"]({name}.md)", index)

    def _expect_error(self, board_file, text, fragment, *, remove=None):
        with tempfile.TemporaryDirectory() as tmp:
            defs = Path(tmp) / "defs"
            shutil.copytree(gen.DEFAULT_DEFS, defs)
            if remove:
                (defs / "boards" / remove).unlink()
            if board_file:
                (defs / "boards" / board_file).write_text(text, encoding="utf-8")
            with self.assertRaises(model.SpecError) as ctx:
                model.load_hwcaps_defs(defs, gen.DEFAULT_VENDOR)
            self.assertIn(fragment, str(ctx.exception))

    def test_validation_rejects_bad_boards(self):
        good = (gen.DEFAULT_DEFS / "boards" / "esp32s3_devkit.yaml").read_text(encoding="utf-8")
        f = "esp32s3_devkit.yaml"
        self._expect_error(f, good.replace("GPIO48:", "GPIO49:"), "unknown pin 'GPIO49'")
        self._expect_error(f, good.replace("[board_used], label: RGB_LED (v1.0)", "[shiny], label: X"), "unknown flag")
        self._expect_error(f, good.replace("GPIO19: {flags: [reserved]", "GPIO19: {flags: [reserved, strap]"), "can't be combined")
        self._expect_error(f, good.replace("label: USB_D-", 'label: "USB\\"'), "label")
        self._expect_error(f, good.replace("GPIO44: {flags: [link_only]", "GPIO44: {flags: [board_used]"), "link_only")
        self._expect_error(f, good.replace("rx: GPIO44", "rx: GPIO43"), "tx and rx must differ")
        self._expect_error(f, good.replace("transport: uart", "transport: usb_cdc"), "no pin may be 'link_only'")
        self._expect_error(f, good.replace("  uart: {tx: GPIO43, rx: GPIO44}\n", ""), "needs 'uart: {tx, rx}'")
        self._expect_error(f, good.replace("uart: {tx: GPIO43, rx: GPIO44}", "uart: {tx: GPIO43}"), "exactly 'tx' and 'rx'")
        self._expect_error(f, good.replace("  uart: {tx: GPIO43", "  speed: 1\n  uart: {tx: GPIO43"), "unknown keys")
        weact = (gen.DEFAULT_DEFS / "boards" / "weact_mini_stm32h723.yaml").read_text(encoding="utf-8")
        w = "weact_mini_stm32h723.yaml"
        self._expect_error(w, weact.replace("uart: {tx: PD8, rx: PD9}", "uart: {tx: PD8, rx: PA10}"),
                           "on no common UART")
        self._expect_error(w, weact.replace("uart: {tx: PD8, rx: PD9}", "uart: {tx: PA12, rx: PA11}"), "PA12 is reserved")
        self._expect_error(f, good + "led: {pin: GPIO1, active: high}\n", "LED pin")
        self._expect_error(f, good + "extra: 1\n", "unknown keys")
        self._expect_error(f, good.replace("GPIO33: {group: octal", "GPIO33: {group: hex"), "unknown group")
        self._expect_error(f, good.replace("GPIO33: {group: octal", "GPIO33: {flags: [reserved], group: octal"),
                           "can't be 'reserved' or 'link_only'")
        self._expect_error(f, good.replace("GPIO33: {group: octal, label: SPIIO4}", "GPIO33: {label: SPIIO4}"),
                           "'flags', 'group' or both")
        self._expect_error(f, good.replace("GPIO33: {group: octal", "GPIO33: {flags: [], group: octal"),
                           "non-empty list")
        self._expect_error(
            f,
            good.replace("  GPIO19: {flags: [reserved], label: USB_D-}\n",
                         "  GPIO19: {flags: [reserved], label: USB_D-}\n  GPIO19: {flags: [board_used], label: X}\n"),
            "duplicate key 'GPIO19'",
        )
        self._expect_error(f, good.replace("name: esp32s3_devkit", "name: esp32s3_aux_devkit_spi"), "file must be named")
        self._expect_error(None, "", "board files must match registry", remove="weact_mini_stm32h723.yaml")
        i2c = (gen.DEFAULT_DEFS / "boards" / "esp32s3_aux_devkit_i2c.yaml").read_text(encoding="utf-8")
        self._expect_error(
            "esp32s3_aux_devkit_i2c.yaml",
            i2c.replace("GPIO5: {flags: [link_only], label: I2C_SCL}", "GPIO5: {flags: [board_used], label: I2C_SCL}"),
            "must be exactly the 'link_only' pins",
        )
        i = "esp32s3_aux_devkit_i2c.yaml"
        self._expect_error(i, i2c.replace("  pins: {sda: GPIO4, scl: GPIO5}\n", ""), "'pins' is for a slave link")
        self._expect_error(i, i2c.replace("scl: GPIO5}", "miso: GPIO5}"), "exactly sda, scl")
        self._expect_error(i, i2c.replace("scl: GPIO5}", "scl: GPIO4}"), "its own pin")
        self._expect_error(f, good.replace("  uart: {tx: GPIO43", "  pins: {sda: GPIO4, scl: GPIO5}\n  uart: {tx: GPIO43"),
                           "'pins' is for a slave link")
        f411 = (gen.DEFAULT_DEFS / "boards" / "weact_blackpill_f411_aux_spi.yaml").read_text(encoding="utf-8")
        self._expect_error("weact_blackpill_f411_aux_spi.yaml", f411.replace("mosi: PB15, miso: PB14", "mosi: PB14, miso: PB15"),
                           "PB14 can't be spi_mosi")
        weact = (gen.DEFAULT_DEFS / "boards" / "weact_mini_stm32h723.yaml").read_text(encoding="utf-8")
        self._expect_error(
            "weact_mini_stm32h723.yaml",
            weact.replace("PB2: {flags: [reserved]", "PB2: {flags: [board_used]"),
            "flash pin PB2 must be 'reserved'",
        )

    def test_validation_rejects_bad_unit_cs_limits(self):
        s3 = (gen.DEFAULT_DEFS / "mcus" / "esp32s3.yaml").read_text(encoding="utf-8")
        for old, bad, fragment in (
            ("unit_cs_limits: [6, 3]", "unit_cs_limits: [6]", "must be a list of length 2"),
            ("unit_cs_limits: [6, 3]", "unit_cs_limits: [6, 255]", "must be 0..254"),
            ("unit_cs_limits: [6, 3]", "unit_cs_limits: [6, true]", "must be 0..254"),
        ):
            with tempfile.TemporaryDirectory() as tmp:
                defs = Path(tmp) / "defs"
                shutil.copytree(gen.DEFAULT_DEFS, defs)
                (defs / "mcus" / "esp32s3.yaml").write_text(s3.replace(old, bad), encoding="utf-8")
                with self.assertRaises(model.SpecError) as ctx:
                    model.load_hwcaps_defs(defs, gen.DEFAULT_VENDOR)
                self.assertIn(fragment, str(ctx.exception))


if __name__ == "__main__":
    unittest.main()
