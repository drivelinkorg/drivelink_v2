"""Tests for bench.inventory."""
from pathlib import Path
import re
import tempfile
import unittest
from unittest import mock

from bench import h723_pins
from bench.inventory import HARNESS_V1_SIGNAL_PINS, RESERVED_GPIOS, PortSpec, list_boards, load_inventory
from bench.tests.fakes import with_bare_roles

ROOT = Path(__file__).resolve().parents[4]
EXAMPLE_TOML = ROOT / 'docs' / 'bench.example.toml'


def aux_harness(template):
    """The example's commented H723 aux harness and the same lines declared."""
    commented = template[template.index('# [boards.h723.harness.aux_roles]'):template.index('[boards.h723.equipment]')]
    return commented, '\n'.join(line[2:] for line in commented.splitlines()) + '\n'


class InventoryTest(unittest.TestCase):
    def write_toml(self, text: str) -> Path:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        path = Path(folder.name) / 'bench.local.toml'
        path.write_text(text, encoding='utf-8')
        return path

    def test_example_toml_parses_and_validates(self):
        inv = load_inventory(EXAMPLE_TOML)
        self.assertEqual(inv.name, 'desk-1')
        self.assertEqual(inv.main.device_id, '02444c010203')
        self.assertEqual(inv.main.protocol.usb_serial, '5A7B000001')
        self.assertEqual(inv.aux.console.role, 'aux-console')
        self.assertEqual(inv.aux.images, ('aux-spi', 'aux-i2c'))
        self.assertEqual(inv.harness.revision, 'v1')
        self.assertEqual(inv.pin_for('pwm'), 39)
        self.assertEqual(inv.pin_for('servo'), 16)
        self.assertIsNotNone(inv.fixture)
        self.assertEqual(inv.fixture.board_id, '4bda4c051b115dbb')
        self.assertEqual(inv.fixture.picoboot_serial, '4BDA4C051B115DBB')
        self.assertEqual(inv.fixture.reset_targets, {'main': 0})
        self.assertEqual(inv.missing_tags(('bare', 'aux-pair', 'fixture')), ['fixture'])
        self.assertEqual(inv.missing_drive_roles(('pwm', 'dir', 'enc_a')), ['enc_a'])
        self.assertFalse(inv.is_powered())
        self.assertEqual(len(inv.sha256), 64)

    def test_port_resolution_via_usb_serial_and_fallback(self):
        spec = PortSpec(role='main', usb_serial='5A7B')
        with mock.patch('bench.inventory.find_port', return_value='COM3') as mocked:
            self.assertEqual(spec.resolve(), 'COM3')
        mocked.assert_called_once_with('5A7B')

        with mock.patch('bench.inventory.find_port', return_value=None):
            with self.assertRaisesRegex(RuntimeError, 'not found'):
                spec.resolve()

        explicit = PortSpec(role='main', port='COM9')
        self.assertEqual(explicit.resolve(), 'COM9')

    def test_select_two_boards_and_keep_legacy_s3_default(self):
        template = EXAMPLE_TOML.read_text(encoding='utf-8')
        renamed = template.replace('boards.h723', 'boards.weact').replace('unconnected = []', 'unconnected = ["PA0"]')
        path = self.write_toml(renamed)
        s3 = load_inventory(path)
        h723 = load_inventory(path, 'weact')
        self.assertEqual((s3.main.kind, s3.main.flash), ('esp32s3', 'esptool'))
        self.assertEqual((h723.main.name, h723.main.kind, h723.main.flash), ('weact', 'h723', 'dfu'))
        self.assertEqual(h723.harness.stm32_unconnected, ('PA0',))
        self.assertIsNone(h723.fixture)
        self.assertIsNone(h723.aux)
        self.assertEqual(h723.equipment.tags, ('bare',))
        with self.assertRaisesRegex(ValueError, 'choose from'):
            load_inventory(path, 'missing')
        legacy = self.write_toml(template[:template.index('[boards.h723]')]
                                 + template[template.index('[boards.aux]'):])
        self.assertEqual(load_inventory(legacy).main, s3.main)

    def test_f411_entry(self):
        base = EXAMPLE_TOML.read_text(encoding='utf-8')
        f411 = load_inventory(EXAMPLE_TOML, 'f411')
        self.assertEqual((f411.main.kind, f411.main.flash, f411.main.dfu_serial), ('f411', 'dfu', '0123456789AB'))
        self.assertEqual(f411.main.protocol.usb_id, (0x1209, 0x000F))
        self.assertNotEqual(f411.main.protocol.usb_id, load_inventory(EXAMPLE_TOML, 'h723').main.protocol.usb_id)
        self.assertEqual((f411.equipment.tags, f411.is_powered()), (('bare',), False))
        self.assertIsNone(f411.fixture)
        self.assertIsNone(f411.aux)
        # Its digest covers [bench] and its own entry only.
        edited = base.replace('dfu_serial = "0123456789AB"', 'dfu_serial = "0123456789AC"')
        self.assertNotEqual(load_inventory(self.write_toml(edited), 'f411').sha256, f411.sha256)
        self.assertEqual(load_inventory(self.write_toml(edited), 'h723').sha256,
                         load_inventory(EXAMPLE_TOML, 'h723').sha256)
        no_dfu = base.replace('dfu_serial = "0123456789AB"\n', '')
        self.assertIsNone(load_inventory(self.write_toml(no_dfu), 'f411').main.dfu_serial)
        f411_uid = '0123456789ABCDEF89ABCDEF'
        for bad in (base.replace('dfu_serial = "0123456789AB"', 'dfu_serial = "0123"'),
                    base.replace(f'protocol = {{ usb_serial = "{f411_uid}" }}', 'protocol = { usb_serial = "other" }'),
                    base.replace(f'protocol = {{ usb_serial = "{f411_uid}" }}',
                                 'protocol = { usb_serial = "0123456789ABCDEF01234567" }'),
                    base.replace('kind = "f411"\nflash = "dfu"', 'kind = "f411"\nflash = "esptool"'),
                    base.replace('[boards.aux]', '[boards.f411.equipment]\ntags = ["bare", "motor"]\n'
                                 'driver_supply = false\nmotor = true\n\n[boards.aux]'),
                    base.replace('[boards.h723.harness]', 'dfu_serial = "0123456789AB"\n\n[boards.h723.harness]')):
            with self.subTest(inventory=bad), self.assertRaises(ValueError):
                load_inventory(self.write_toml(bad), 'f411')

    def test_h723_roles_are_declared_unconnected_pin_names(self):
        template = EXAMPLE_TOML.read_text(encoding='utf-8')

        def h723(harness):
            return self.write_toml(template.replace('[boards.h723.harness]\n', '[boards.h723.harness]\n' + harness, 1)
                                   .replace('unconnected = []\n', '', 1))

        inv = load_inventory(h723('unconnected = ["PB0", "PC0", "PA0"]\n'
                                  '[boards.h723.harness.roles]\npwm = "PB0"\ndir = "PC0"\n'), 'h723')
        self.assertEqual(inv.harness.stm32_unconnected, ('PB0', 'PC0', 'PA0'))
        self.assertEqual(inv.pin_for('pwm'), 0x10)
        self.assertEqual(inv.pin_for('dir'), 0x20)
        self.assertEqual(inv.harness.unconnected, (0x10, 0x20, 0x00))
        self.assertEqual(inv.unattended_pin_reasons(('pwm', 'dir')), [])
        self.assertEqual(inv.unattended_pin_reasons(('pwm', 'servo')), ['missing-harness-role: servo'])
        with self.assertRaisesRegex(ValueError, 'not declared in unconnected'):
            load_inventory(h723('unconnected = ["PB0"]\n[boards.h723.harness.roles]\npwm = "PB1"\n'), 'h723')
        with self.assertRaisesRegex(ValueError, 'assigned twice'):
            load_inventory(h723('unconnected = ["PB0"]\n[boards.h723.harness.roles]\npwm = "PB0"\n'
                                'dir = "PB0"\n'), 'h723')
        with self.assertRaisesRegex(ValueError, 'expected unique STM32 unconnected pin names'):
            load_inventory(h723('unconnected = ["PB0"]\nextra = {}\n'), 'h723')
        with self.assertRaisesRegex(ValueError, 'fixture_roles must declare'):
            load_inventory(h723('unconnected = ["PB0"]\nfixture_roles = {}\n'), 'h723')
        # The board's own pins (SWD, the LED, a flash pin, a header pin) are never unconnected.
        for wired in ('PA13', 'PE3', 'PD11', 'PC8', 'PE11'):
            with self.subTest(pin=wired), self.assertRaisesRegex(ValueError, 'wired on the WeAct board'):
                load_inventory(h723(f'unconnected = ["PB0", "{wired}"]\n'), 'h723')
        # Neither are the wired pins that only a script's own table names: a pool case takes any of the list.
        for table, pin in (('[boards.h723.uart_link]\nport = "COM9"\ntx = "PD8"\nrx = "PD9"\n', 'PD8'),
                           ('[boards.aux.motor_roles]\nmotor_pwm = "PD0"\n', 'PD0')):
            text = self.write_toml(template.replace('unconnected = []\n', f'unconnected = ["PB0", "{pin}"]\n', 1) + table)
            with self.subTest(pin=pin), self.assertRaisesRegex(ValueError, f'{pin} are wired, see the table'):
                load_inventory(text, 'h723')
            self.assertEqual(load_inventory(self.write_toml(text.read_text(encoding='utf-8').replace(f', "{pin}"', '')),
                                            'h723').harness.stm32_unconnected, ('PB0',))

    def test_h723_bus_roles_stay_clear_of_the_harnesses(self):
        """The bare bus roles use SPI4 on the empty TFT header (hw_tests/D-80), never a harness pin."""
        template = with_bare_roles(EXAMPLE_TOML.read_text(encoding='utf-8'))
        commented, declared = aux_harness(template)
        both = template.replace(commented, declared)
        inv = load_inventory(self.write_toml(both), 'h723')
        self.assertEqual([h723_pins.name(inv.pin_for(role)) for role in ('aux_sclk', 'aux_miso', 'aux_mosi')],
                         ['PE12', 'PE13', 'PE14'])
        self.assertEqual(h723_pins.name(inv.aux_pin_for('aux_sclk')), 'PB13')
        self.assertEqual(inv.unattended_pin_reasons(inv.harness.roles), [])
        for role, pin, harness_pin in (('aux_scl', 'PB10', 'PB8'), ('aux_nrst', 'PC5', 'PD10')):
            with self.subTest(role=role), self.assertRaisesRegex(ValueError, 'wired on the WeAct|cannot overlap'):
                load_inventory(self.write_toml(both.replace(f'"{pin}"', f'"{harness_pin}"')), 'h723')

    def test_h723_aux_harness(self):
        template = EXAMPLE_TOML.read_text(encoding='utf-8')
        commented, declared = aux_harness(template)

        def h723(harness=declared, text=template):
            return self.write_toml(text.replace(commented, harness))

        inv = load_inventory(h723(), 'h723')
        self.assertEqual(inv.aux_pin_for('aux_sclk'), 0x1D)
        self.assertEqual(inv.aux_pin_for('aux_scl'), 0x18)
        self.assertEqual(inv.aux_pin_for('aux_nrst'), 0x3A)
        self.assertEqual(inv.aux.console.role, 'aux-console')
        with self.assertRaisesRegex(KeyError, 'pwm'):
            inv.aux_pin_for('pwm')
        # Without aux_roles the H723 has no aux, and its digest ignores [boards.aux].
        plain = load_inventory(h723(''), 'h723')
        self.assertIsNone(plain.aux)
        console_edit = template.replace('5A7B000002', '5A7B000003')
        self.assertEqual(load_inventory(self.write_toml(console_edit.replace(commented, '')), 'h723').sha256,
                         plain.sha256)
        self.assertNotEqual(load_inventory(h723(text=console_edit), 'h723').sha256, inv.sha256)

        def refused(harness, message, text=template):
            with self.subTest(harness=harness), self.assertRaisesRegex(ValueError, message):
                load_inventory(h723(harness, text), 'h723')

        refused('[boards.h723.harness.aux_roles]\naux_sclk = "PB13"\naux_mosi = "PB13"\n', 'assigned twice')
        refused('[boards.h723.harness.aux_roles]\naux_led = "PB13"\n', 'unknown role')
        refused('[boards.h723.harness.aux_roles]\naux_sclk = "PZ1"\n', 'invalid STM32 pin')
        # The board's own pins are refused, except the camera header's PB8/PB9.
        refused('[boards.h723.harness.aux_roles]\naux_nrst = "PE3"\n', 'wired on the WeAct board')
        refused('[boards.h723.harness.aux_roles]\naux_cs0 = "PB0"\n', 'cannot overlap',
                template.replace('unconnected = []', 'unconnected = ["PB0"]'))
        refused('[boards.h723.harness.aux_roles]\naux_cs0 = "PD14"\n'
                '[boards.h723.harness.fixture_roles]\npwm = "PD14"\ndir = "PC2"\npwm_b = "PD15"\n'
                'servo = "PA3"\nenc_a = "PE9"\nenc_b = "PA9"\n', 'cannot overlap')
        refused(''.join(line + '\n' for line in declared.splitlines() if not line.startswith('aux_nrst')),
                'missing aux_nrst')
        refused('[boards.h723.harness.aux_roles]\naux_boot0 = "PD5"\n', 'missing aux_sclk')
        no_aux = template[:template.index('[boards.aux]')] + template[template.index('\n[harness]') + 1:]
        refused(declared, r'requires a \[boards.aux\] table', no_aux)

    def test_f411_aux(self):
        """`[boards.aux] board` names the F411 entry: the H723's aux, with its CDC port as the console (9c)."""
        template = EXAMPLE_TOML.read_text(encoding='utf-8')
        commented, declared = aux_harness(template)
        s3_console = 'console = { usb_serial = "5A7B000002", role = "aux-console" }\n# board = "f411"\n'
        harnessed = template.replace(commented, declared)

        def aux(table, text=harnessed):
            return self.write_toml(text.replace(s3_console, table))

        inv = load_inventory(aux('board = "f411"\n'), 'h723')
        self.assertEqual((inv.aux.kind, inv.aux.board, inv.aux.images), ('f411', 'f411', ('aux-spi', 'aux-i2c')))
        self.assertEqual(inv.aux.console, PortSpec(role='aux-console', usb_serial='0123456789ABCDEF89ABCDEF',
                                                   usb_id=(0x1209, 0x000F)))
        # The S3 aux stays the default, and the S3 main keeps it: an F411 aux is the H723's only.
        self.assertEqual(load_inventory(self.write_toml(harnessed), 'h723').aux.kind, 'esp32s3')
        self.assertIsNone(load_inventory(aux('board = "f411"\n'), 'main').aux)
        # The H723's digest covers the F411 entry it names.
        reflashed = aux('board = "f411"\n', harnessed.replace('dfu_serial = "0123456789AB"',
                                                              'dfu_serial = "0123456789AC"'))
        self.assertNotEqual(load_inventory(reflashed, 'h723').sha256, inv.sha256)
        for table, message in (('board = "h723"\n', 'not an F411 entry'), ('board = "f412"\n', 'not an F411 entry'),
                               ('board = ""\n', 'non-empty string'),
                               (s3_console.replace('# board', 'board'), 'remove console')):
            with self.subTest(table=table), self.assertRaisesRegex(ValueError, message):
                load_inventory(aux(table), 'h723')

    def test_f411_aux_peer(self):
        """`peer_console` and `peer_node`: the S3 aux beside the F411 on one I2C bus (aux_controller 9d, aux_controller/D-22)."""
        template = EXAMPLE_TOML.read_text(encoding='utf-8')
        commented, declared = aux_harness(template)
        s3_console = 'console = { usb_serial = "5A7B000002", role = "aux-console" }\n# board = "f411"\n'
        peer = ('# peer_console = { usb_serial = "5A7B000002", role = "aux-peer-console" }\n'
                '# peer_node = 0x28\n')
        harnessed = template.replace(commented, declared)
        self.assertIn(peer, harnessed)
        declared_peer = peer.replace('# ', '')

        def aux(table, keys=declared_peer):
            return self.write_toml(harnessed.replace(s3_console, table).replace(peer, keys))

        inv = load_inventory(aux('board = "f411"\n'), 'h723')
        self.assertEqual((inv.aux.peer_console, inv.aux.peer_node),
                         (PortSpec(role='aux-peer-console', usb_serial='5A7B000002'), 0x28))
        self.assertEqual(load_inventory(aux('board = "f411"\n', peer), 'h723').aux.peer_node, None)
        self.assertEqual(load_inventory(aux('board = "f411"\n', 'peer_console = { usb_serial = "X" }\n'
                                                                  'peer_node = 0x29\n'), 'h723').aux.peer_node, 0x29)
        for table, keys, message in (
                (s3_console, peer.replace('# ', ''), 'go with an F411 aux'),
                ('board = "f411"\n', 'peer_node = 0x28\n', 'go together'),
                ('board = "f411"\n', 'peer_console = { usb_serial = "X" }\n', 'go together'),
                ('board = "f411"\n', 'peer_console = { usb_serial = "X" }\npeer_node = 0x30\n', '0x28 or 0x29'),
                ('board = "f411"\n', 'peer_console = { usb_serial = "X" }\npeer_node = "0x28"\n', '0x28 or 0x29'),
                ('board = "f411"\n', 'peer_console = "COM5"\npeer_node = 0x28\n', 'peer_console')):
            with self.subTest(table=table, keys=keys), self.assertRaisesRegex(ValueError, message):
                load_inventory(aux(table, keys), 'h723')

    def test_digest_covers_only_the_selected_board(self):
        base = EXAMPLE_TOML.read_text(encoding='utf-8')
        s3_edit = base.replace('pwm = 39\ndir = 40\nservo = 16\n', 'pwm = 39\ndir = 40\n')
        h723_edit = base.replace('unconnected = []', 'unconnected = ["PA0"]')
        self.assertNotEqual(s3_edit, base)
        self.assertNotEqual(h723_edit, base)
        original = {board: load_inventory(self.write_toml(base), board).sha256 for board in ('main', 'h723')}
        # An S3 harness edit leaves a pending H723 recovery valid, and the reverse.
        self.assertEqual(load_inventory(self.write_toml(s3_edit), 'h723').sha256, original['h723'])
        self.assertNotEqual(load_inventory(self.write_toml(s3_edit), 'main').sha256, original['main'])
        self.assertEqual(load_inventory(self.write_toml(h723_edit), 'main').sha256, original['main'])
        self.assertNotEqual(load_inventory(self.write_toml(h723_edit), 'h723').sha256, original['h723'])
        # Shared bench identity and formatting: identity changes both, whitespace changes neither.
        renamed = base.replace('name = "desk-1"', 'name = "desk-2"')
        self.assertTrue(all(load_inventory(self.write_toml(renamed), board).sha256 != original[board]
                            for board in original))
        reformatted = '# reviewed\n' + base.replace('kind = "h723"', 'kind  =  "h723"')
        self.assertEqual({board: load_inventory(self.write_toml(reformatted), board).sha256
                          for board in original}, original)

    def test_notes_describe_every_board_and_stay_out_of_the_digest(self):
        base = EXAMPLE_TOML.read_text(encoding='utf-8')
        noted = base
        for table in ('[boards.main]', '[boards.h723]', '[boards.aux]', '[fixture]'):
            noted = noted.replace(f'\n{table}\n', f'\n{table}\nnote = "on {table[1:-1]}"\n')
        path = self.write_toml(noted)
        self.assertEqual({entry.name: (entry.kind, entry.note, entry.port.role) for entry in list_boards(path)}, {
            'main': ('esp32s3', 'on boards.main', 'main'), 'h723': ('h723', 'on boards.h723', 'h723'),
            'f411': ('f411', None, 'f411'), 'aux': ('s3-aux', 'on boards.aux', 'aux-console'),
            'fixture': ('fixture', 'on fixture', 'fixture')})
        for board in ('main', 'h723', 'f411'):
            self.assertEqual(load_inventory(path, board).sha256, load_inventory(EXAMPLE_TOML, board).sha256)
        with self.assertRaisesRegex(ValueError, 'main.note'):
            list_boards(self.write_toml(noted.replace('"on boards.main"', '""')))
        with self.assertRaisesRegex(ValueError, 'expected .extra. table'):
            list_boards(self.write_toml(base.replace('[boards.main]', '[boards]\nextra = 1\n[boards.main]', 1)))

    def test_an_f411_aux_is_its_own_entry_with_the_s3_aux_beside_it(self):
        text = EXAMPLE_TOML.read_text(encoding='utf-8').replace(
            'console = { usb_serial = "5A7B000002", role = "aux-console" }\n# board = "f411"\n',
            'board = "f411"\npeer_console = { usb_serial = "5A7B000002", role = "aux-peer-console" }\npeer_node = 0x28\n')
        entries = {entry.name: entry for entry in list_boards(self.write_toml(text))}
        self.assertEqual((entries['aux'].kind, entries['aux'].port), ('f411', None))
        self.assertEqual(entries['aux peer'].port.usb_serial, '5A7B000002')

    def test_refuses_h723_mismatched_identity_flash_and_wiring(self):
        base = EXAMPLE_TOML.read_text(encoding='utf-8')
        for bad in (base.replace('flash = "dfu"', 'flash = "esptool"'),
                    base.replace('device_id = "0123456789ABCDEF01234567"', 'device_id = "ABCDEF"'),
                    base.replace('usb_serial = "0123456789ABCDEF01234567"', 'usb_serial = "fake"'),
                    base.replace('unconnected = []', 'unconnected = ["PA0", "PA0"]'),
                    base.replace('tags = ["bare"]', 'tags = ["bare", "fixture"]')):
            with self.subTest(inventory=bad), self.assertRaises(ValueError):
                load_inventory(self.write_toml(bad), 'h723')

    def test_h723_fixture_binding(self):
        base = EXAMPLE_TOML.read_text(encoding='utf-8')
        wired = (base.replace('tags = ["bare"]', 'tags = ["bare", "fixture"]')
                 .replace('# [boards.h723.fixture]\n# reset_target = 2\n# led = 26\n',
                          '[boards.h723.fixture]\nreset_target = 2\nled = 26\n'))
        self.assertNotEqual(wired, base)
        h723 = load_inventory(self.write_toml(wired), 'h723')
        self.assertEqual(h723.equipment.tags, ('bare', 'fixture'))
        self.assertEqual(h723.fixture.board_id, '4bda4c051b115dbb')
        self.assertEqual((h723.fixture.reset_target_for('h723'), h723.fixture.led_pin), (2, 26))
        # The S3 EN binding in the shared [fixture] table does not carry over to the H723.
        with self.assertRaisesRegex(ValueError, 'no supported reset binding'):
            h723.fixture.reset_target_for('main')
        s3 = load_inventory(self.write_toml(wired))
        self.assertEqual(s3.fixture.reset_target_for('main'), 0)
        with self.assertRaisesRegex(ValueError, 'no supported reset binding'):
            s3.fixture.reset_target_for('h723')
        # The binding is part of the H723 digest, and the fixture identity with it.
        plain = load_inventory(self.write_toml(base), 'h723').sha256
        self.assertNotEqual(h723.sha256, plain)
        moved = wired.replace('board_id = "4bda4c051b115dbb"', 'board_id = "4BDA4C051B115DBB"')
        self.assertNotEqual(load_inventory(self.write_toml(moved), 'h723').sha256, h723.sha256)
        bad = (wired.replace('reset_target = 2', 'reset_target = 0'),
               wired.replace('led = 26', 'led = 25'),
               wired.replace('led = 26\n', 'led = 26\nboot = 21\n'),
               wired.replace('tags = ["bare", "fixture"]', 'tags = ["bare"]'),
               wired[:wired.index('\n[fixture]\n') + 1])
        for text in bad:
            with self.subTest(text=text[-120:]), self.assertRaises(ValueError):
                load_inventory(self.write_toml(text), 'h723')

    def test_h723_fixture_roles_keep_fixture_pins_out_of_bare_roles(self):
        base = EXAMPLE_TOML.read_text(encoding='utf-8')
        bare_h723 = (
            base.replace('tags = ["bare"]', 'tags = ["bare", "fixture"]')
                .replace('unconnected = []', 'unconnected = ["PB0", "PC0", "PB1", "PC1", "PA0", "PA1", "PB5", "PB10", "PA10", "PA2"]')
                .replace('# [boards.h723.fixture]\n# reset_target = 2\n# led = 26\n',
                         '[boards.h723.fixture]\nreset_target = 2\nled = 26\n')
        )
        # Recovery-only H723 fixture inventory is accepted for recovery but fails closed on signal qualification.
        rec_only = load_inventory(self.write_toml(bare_h723), 'h723')
        self.assertEqual(rec_only.fixture_qualification_reasons(signals=False), [])
        self.assertTrue(any('fixture_roles' in r for r in rec_only.fixture_qualification_reasons()))

        signal_block = (
            '\n[boards.h723.harness.fixture_roles]\n'
            'pwm = "PD14"\n'
            'dir = "PC2"\n'
            'pwm_b = "PD15"\n'
            'servo = "PA3"\n'
            'enc_a = "PE9"\n'
            'enc_b = "PA9"\n'
        )
        qualified_text = bare_h723.replace('[boards.h723.equipment]', signal_block + '\n[boards.h723.equipment]')
        without_dir_b = load_inventory(self.write_toml(qualified_text), 'h723')
        self.assertEqual(without_dir_b.fixture_qualification_reasons(), ['missing-harness-role: dir_b'])
        self.assertEqual(without_dir_b.fixture_qualification_reasons(signals=False), [])
        qualified_text = qualified_text.replace(signal_block,
                                                '\n[boards.h723.harness.roles]\ndir_b = "PC1"\n' + signal_block)
        qualified = load_inventory(self.write_toml(qualified_text), 'h723')
        self.assertEqual(qualified.fixture_qualification_reasons(), [])
        self.assertEqual(qualified.fixture_pin_for('servo'), 0x03)
        self.assertEqual(qualified.fixture_pin_for('enc_a'), 0x49)
        for bad in (
            qualified_text.replace('enc_b = "PA9"', ''),  # missing role
            qualified_text.replace('pwm_b = "PD15"', 'pwm_b = "PB0"'),  # overlaps unconnected
            qualified_text.replace('pwm_b = "PD15"', 'pwm_b = "PB14"'),  # wrong TIM4 channel
            qualified_text.replace('enc_b = "PA9"', 'enc_b = "PD14"'),  # wrong encoder timer
            qualified_text.replace('servo = "PA3"', 'servo = "PC2"'),  # duplicate pin
            qualified_text.replace('servo = "PA3"', 'servo = "PB14"'),  # TIM12 cannot test MOE
            qualified_text.replace('dir = "PC2"', 'dir = "PE10"'),  # board-used LCD pin
            qualified_text.replace('"PA0", "PA1", ', '').replace('enc_a = "PE9"', 'enc_a = "PA0"')
                          .replace('enc_b = "PA9"', 'enc_b = "PA1"'),  # 32-bit TIM2
        ):
            with self.subTest(bad=bad[-160:]), self.assertRaises(ValueError):
                load_inventory(self.write_toml(bad), 'h723')

    def test_invalid_schemas_raise_value_error(self):
        base = EXAMPLE_TOML.read_text(encoding='utf-8')
        cases = (
            ('bad device_id', base.replace('device_id = "02444c010203"', 'device_id = "bad"')),
            ('non-bool driver_supply', base.replace('driver_supply = false', 'driver_supply = "false"')),
            ('unknown tag', base.replace('tags = ["bare", "aux-pair"]', 'tags = ["bare", "laser"]')),
            ('duplicate role pin', base.replace('servo = 16', 'servo = 39')),
            ('missing protocol source', base.replace('{ usb_serial = "5A7B000001", role = "main" }', '{ role = "main" }')),
            ('invalid gpio', base.replace('pwm = 39', 'pwm = 99')),
            ('reserved role gpio', base.replace('pwm = 39', 'pwm = 43')),
            ('reserved unconnected gpio', base.replace('unconnected = [1, 2,', 'unconnected = [19, 2,')),
            ('bad fixture board_id', base.replace('board_id = "4bda4c051b115dbb"', 'board_id = "bad"')),
            ('duplicate reset target id', base + 'aux = 0\n'),
            ('out of range reset target id', base.replace('main = 0', 'main = 256')),
            ('swapped reset target', base.replace('main = 0', 'main = 1')),
            ('different flash board', base.replace('picoboot_serial = "4BDA4C051B115DBB"',
                                                  'picoboot_serial = "0000000000000000"')),
        )
        for label, text in cases:
            with self.subTest(label):
                path = self.write_toml(text)
                with self.assertRaises(ValueError):
                    load_inventory(path)

    def test_reserved_gpios_match_the_board_table(self):
        # The generated pin table of the S3 devkit (tools/hwcaps/gen.py): every
        # GPIO 0..48 that is absent or not a module pin with every pin group
        # closed (the N16R8 bench board's octal PSRAM closes both).
        doc = (ROOT / 'docs/boards/esp32s3_devkit.md').read_text(encoding='utf-8')
        rows = dict(re.findall(r'^\| GPIO(\d+) \| 0x[0-9A-F]{2} \| ([^|]+?) \|', doc, re.MULTILINE))
        self.assertEqual(len(rows), 45)
        pins = {pin for pin in range(49) if rows.get(str(pin), 'no') != 'yes'}
        self.assertEqual(RESERVED_GPIOS, pins)

    def test_harness_v1_keeps_fixture_pins_out_of_bare_roles_and_pools(self):
        template = EXAMPLE_TOML.read_text(encoding='utf-8')
        template = template.replace('unconnected = [1, 2, 16, 39, 40, 41, 42, 47]',
                                    'unconnected = [1, 2, 6, 7, 41, 42, 47]')
        template = template.replace('pwm = 39\ndir = 40\nservo = 16', 'pwm = 1\ndir = 6\nservo = 7')
        roles = '\n[harness.fixture_roles]\npwm = 39\ndir = 40\nservo = 16\nenc_a = 17\nenc_b = 18\n'
        valid = template + roles
        inv = load_inventory(self.write_toml(valid))
        self.assertEqual(inv.harness.fixture_roles, HARNESS_V1_SIGNAL_PINS)
        self.assertEqual(inv.pin_for('pwm'), 1)
        self.assertEqual(inv.fixture_pin_for('pwm'), 39)
        self.assertEqual(inv.fixture_pin_for('enc_a'), 17)
        self.assertEqual(inv.fixture_qualification_reasons(), [])
        self.assertEqual(inv.unattended_pin_reasons(('pwm', 'dir', 'servo')), [])
        self.assertEqual(inv.pool_pins((16, 39, 40, 17, 18)), ())
        unqualified = load_inventory(EXAMPLE_TOML)
        self.assertTrue(any('fixture_roles' in r for r in unqualified.fixture_qualification_reasons()))
        for bad in (valid.replace('pwm = 1\n', 'pwm = 39\n'),
                    valid.replace('7, 41', '7, 16, 41'),
                    valid.replace('enc_b = 18', 'enc_b = 8'),
                    valid.replace('revision = "v1"', 'revision = "none"')):
            with self.subTest(inventory=bad), self.assertRaises(ValueError):
                load_inventory(self.write_toml(bad))


if __name__ == '__main__':
    unittest.main()
