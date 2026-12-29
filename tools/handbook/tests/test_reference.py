import contextlib
from copy import deepcopy
import io
import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from handbook import catalog, markdown, platforms, reference
from handbook.kconfig import ReferenceError, read_fragment


class ReferenceTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.data, cls.catalogs, cls.facts = reference._model(reference.ROOT)

    def test_settings_distinguish_defaults_and_board_limits(self):
        settings = self.data["settings"]
        rows = {(row["moduleType"], row["name"]): row for row in settings["parameters"]}
        tx_pin = rows["system", "link.tx_pin"]
        self.assertEqual(tx_pin["default"], 43)
        self.assertEqual(tx_pin["boardDefaults"]["weact_mini_stm32h723"]["value"], 56)
        self.assertEqual(tx_pin["storage"], "link_trial")
        self.assertEqual(rows["loop", "core"]["boardValues"]["weact_mini_stm32h723"], ["core_0", "any"])
        imu = [row for row in settings["parameters"] if row["moduleType"] == "imu.i2c"]
        self.assertTrue(imu)
        self.assertTrue(all(row["targets"] == ["esp32s3", "stm32h723", "vdev"] for row in imu))
        spi = [row for row in settings["parameters"] if row["moduleType"] == "bus.spi"]
        self.assertTrue(spi)
        self.assertTrue(all(row["targets"] == ["esp32s3", "stm32h723", "vdev"] for row in spi))
        sim = [row for row in settings["parameters"] if row["moduleType"] == "bus.sim"]
        self.assertTrue(sim)
        self.assertTrue(all(row["targets"] == ["vdev"] for row in sim))
        self.assertEqual(rows["controller.cascade_pid", "actuator"]["ref"], "actuator")
        self.assertEqual(rows["imu.i2c", "bus"]["ref"], "bus.i2c")
        self.assertIn("Reference target `bus.i2c`.", markdown.settings_doc(settings))

        build = {row["name"]: row for row in settings["kconfig"]}
        clock = build["AUX_S3_I2C_CLOCK_HZ"]
        self.assertEqual(clock["targets"], ["esp32s3-aux"])
        self.assertEqual(clock["dependsOn"], ["AUX_S3_BOARD_DEVKIT_I2C"])
        self.assertEqual(clock["unit"], "Hz")
        self.assertEqual(build["CORE_COMMAND_TASK_STACK"]["unit"], "bytes")
        self.assertEqual(build["DIAG_TASK_STACK"]["unit"], "bytes")
        self.assertEqual(build["UART_COMM_RX_TIMEOUT_SYMBOLS"]["unit"], "symbol periods")
        self.assertIsNone(build["DIAG_RECORD_QUEUE_DEPTH"]["unit"])
        image_settings = settings["imageSettings"]
        generic, octal, quad = image_settings["images"]
        self.assertEqual(generic["fragments"], octal["fragments"][:1])
        self.assertEqual(generic["fragments"], quad["fragments"][:1])
        overrides = {row["name"]: row["value"] for row in image_settings["fragments"][quad["fragments"][-1]]}
        self.assertIs(overrides["CONFIG_SPIRAM_IGNORE_NOTFOUND"], False)

    def test_platform_limits_from_their_owners(self):
        s3, h723, vdev = self.data["platforms"]["targets"]
        self.assertEqual(s3["mcu"]["flashKiB"], 16384)
        self.assertEqual([image["flashMiB"]["value"] for image in s3["images"]], [4, 4, 4])
        self.assertEqual(s3["moduleTypes"], h723["moduleTypes"])
        self.assertNotEqual(vdev["moduleTypes"], s3["moduleTypes"])
        self.assertEqual(h723["links"]["available"], ["usb_cdc", "uart"])
        self.assertTrue(h723["peripherals"]["fixedUnits"])
        self.assertEqual(h723["limits"]["captureRingBytes"], self.facts["h723Capture"])
        self.assertEqual(vdev["testedBoardProfiles"], [s3["board"]["id"], h723["board"]["id"]])

    def test_platform_limits_follow_each_image_fragment_in_order(self):
        settings = self.data["settings"]
        images = deepcopy(settings["imageSettings"])
        base, r8 = images["images"][1]["fragments"]
        images["fragments"][base].extend(read_fragment("CONFIG_UART_COMM_MAX_PAYLOAD=768", base))
        images["fragments"][r8].extend(read_fragment(
            "CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_160=y\n"
            "CONFIG_ESPTOOLPY_FLASHSIZE_8MB=y\n"
            "CONFIG_UART_COMM_MAX_PAYLOAD=512", r8
        ))
        generic, octal, quad = platforms.s3_image_limits(images, settings["kconfig"])
        self.assertEqual([image["uartPayloadBytes"]["value"] for image in (generic, octal, quad)], [768, 512, 768])
        self.assertEqual([image["cpuHz"]["value"] for image in (generic, octal, quad)],
                         [240000000, 160000000, 240000000])
        self.assertEqual([image["flashMiB"]["value"] for image in (generic, octal, quad)], [4, 8, 4])
        self.assertEqual(octal["uartPayloadBytes"]["source"]["path"], r8)

    def test_manifest_rejects_duplicates_and_nonfactories(self):
        exact = {
            "targets": {"esp32s3": "physical", "stm32h723": "physical", "vdev": "virtual"},
            "catalogs": {"physical": ["actuator.mock"], "virtual": ["actuator.mock"]},
        }
        types = {"actuator.mock": {"type_id": 112}, "loop": {"type_id": 5}}
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            path = root / catalog.MANIFEST
            path.parent.mkdir(parents=True)
            path.write_text(json.dumps(exact), encoding="utf-8")
            self.assertEqual(catalog.load(root, types)["vdev"], [{"id": 112, "name": "actuator.mock"}])
            for names, error in ((["actuator.mock", "actuator.mock"], "duplicate module"),
                                 (["loop"], "not module factories"), (["missing.type"], "not module factories")):
                with self.subTest(names=names), self.assertRaisesRegex(ReferenceError, error):
                    path.write_text(json.dumps({**exact, "catalogs": {**exact["catalogs"], "virtual": names}}),
                                    encoding="utf-8")
                    catalog.load(root, types)

    def test_refresh_checks_sections_and_preserves_existing_data(self):
        existing = {"version": "sentinel", "screenshots": {"from": "test"}, "protocol": {"sentinel": [1, 2]}}
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            path = root / reference.GUIDE_DATA
            path.parent.mkdir(parents=True)
            path.write_text(json.dumps(existing), encoding="utf-8")
            with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
                self.assertEqual(reference.run(reference.ROOT, root, check=False), 0)
                self.assertEqual(json.loads(path.read_text(encoding="utf-8")), {**existing, **self.data})
                self.assertEqual(reference.run(reference.ROOT, root, check=True), 0)

                # Compare the saved outputs with a different source value.
                changed_facts = {**self.facts, "h723CpuHz": {**self.facts["h723CpuHz"], "value": 400000000}}
                new_targets = [dict(row, cpuHz=changed_facts["h723CpuHz"]) if row["id"] == "stm32h723" else row
                               for row in self.data["platforms"]["targets"]]
                changed = {**self.data, "platforms": {**self.data["platforms"], "targets": new_targets}}
                with patch.object(reference, "_model", return_value=(changed, self.catalogs, changed_facts)):
                    before = {entry: entry.read_bytes() for entry in root.rglob("*") if entry.is_file()}
                    self.assertEqual(reference.run(reference.ROOT, root, check=True), 1)
                    self.assertEqual({entry: entry.read_bytes() for entry in before}, before)
                    self.assertEqual(reference.run(reference.ROOT, root, check=False), 0)
                    self.assertEqual(reference.run(reference.ROOT, root, check=True), 0)
                    self.assertEqual(json.loads(path.read_text(encoding="utf-8")), {**existing, **changed})
