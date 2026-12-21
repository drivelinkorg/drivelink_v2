import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from handbook import kconfig  # noqa: E402


class KconfigTests(unittest.TestCase):
    def test_choice_dependency_and_typed_declarations(self):
        source = """menu "Controller"
    choice LINK
        prompt "Link"
        default I2C
        config I2C
            bool "I2C slave"
        config SPI
            bool "SPI slave"
    endchoice
    config CLOCK
        int "Clock (Hz)"
        default 100000
        range 100000 400000
        depends on I2C && SDK_DRIVER
        select DIAGNOSTICS
        help
            Bus clock.

            Measured in Hz.
    config NAME
        string "Image name"
        default "generic"
endmenu
"""
        choice, i2c, spi, clock, name = kconfig.parse(source, "Kconfig")
        self.assertEqual(choice["options"], ["I2C", "SPI"])
        self.assertEqual(choice["default"], "I2C")
        self.assertEqual(i2c["choice"], "LINK")
        self.assertEqual(spi["choice"], "LINK")
        self.assertEqual(clock["default"], 100000)
        self.assertEqual(clock["range"], [100000, 400000])
        self.assertEqual(clock["dependsOn"], ["I2C && SDK_DRIVER"])
        self.assertEqual(clock["selects"], ["DIAGNOSTICS"])
        self.assertEqual(clock["help"], "Bus clock.\n\nMeasured in Hz.")
        self.assertEqual(clock["source"], {"path": "Kconfig", "line": 10})
        self.assertEqual(name["default"], "generic")

    def test_invalid_syntax_has_a_source_location(self):
        for source, error in (
            ('config FLAG\n    tristate "Flag"', 'Kconfig:2: unsupported directive'),
            ('config SIZE\n    int "Size"\n    range 10 2', 'Kconfig:1: invalid range'),
            ('config FLAG\n    bool\n    default y if FOO', 'Kconfig:3: unsupported value'),
            ('menu "Open"\n', 'Kconfig: unclosed menu'),
            ('choice LINK\n    default SPI\n    config I2C\n        bool\nendchoice',
             'Kconfig:1: choice has no options or its default is not an option'),
        ):
            with self.subTest(source=source), self.assertRaisesRegex(kconfig.ReferenceError, error):
                kconfig.parse(source, "Kconfig")

    def test_fragment_keeps_explicit_false(self):
        rows = kconfig.read_fragment(
            '# plain comment\r\nCONFIG_MODE="quad"\r\n'
            '# CONFIG_OPTIONAL is not set\r\nCONFIG_NUMBER=-32768\r\n', "sdkconfig"
        )
        self.assertEqual([r["value"] for r in rows], ["quad", False, -32768])
        self.assertEqual(rows[1]["source"], {"path": "sdkconfig", "line": 3})
        with self.assertRaisesRegex(kconfig.ReferenceError, "sdkconfig:2: duplicate"):
            kconfig.read_fragment("CONFIG_X=y\n# CONFIG_X is not set", "sdkconfig")
