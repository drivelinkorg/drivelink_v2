"""Tests for bench.inventory."""
import json
from pathlib import Path
import re
import tempfile
import unittest
from unittest import mock

from bench import h723_pins
from bench.documented import with_bare_roles
from bench.inventory import FIXTURE_ROLE_PINS, RESERVED_GPIOS, S3_AUX, PortSpec, list_boards, load_inventory, read_bench
from bench.tests.fakes import EXAMPLE, bench_text

ROOT = Path(__file__).resolve().parents[4]


ROLES = 'pwm = 6\ndir = 7\nservo = 47\n'  # of the S3 in the example


def h723_pins_text(pins, roles='', text=None):
    """The example, or `text`, with these loose pins and bare roles of the H723."""
    text = bench_text('fixture') if text is None else text
    roles = f'\n[boards.h723.harness.roles]\n{roles}' if roles else ''
    assert text.count('unconnected = []\n') == 1
    return text.replace('unconnected = []\n', f'unconnected = {json.dumps(pins)}\n{roles}')


class InventoryTest(unittest.TestCase):
    def write_toml(self, text: str) -> Path:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        path = Path(folder.name) / 'bench.local.toml'
        path.write_text(text, encoding='utf-8')
        return path

    def load(self, text, board=None):
        return load_inventory(self.write_toml(text), board)

    def refused(self, text, message, board=None):
        with self.subTest(message), self.assertRaisesRegex(ValueError, message):
            self.load(text, board)

    def test_example_toml_parses_and_validates(self):
        inv = load_inventory(EXAMPLE)
        self.assertEqual(inv.name, 'desk-1')
        self.assertEqual(inv.main.device_id, '02444c010203')
        self.assertEqual(inv.main.protocol.usb_serial, '5A7B000001')
        self.assertEqual(set(inv.auxes), {'f411', 's3-aux'})
        self.assertEqual(inv.wired_auxes(), [])
        self.assertEqual(inv.harness.name, 'fixture')
        self.assertEqual((inv.pin_for('pwm'), inv.pin_for('servo'), inv.fixture_pin_for('servo')), (6, 47, 16))
        self.assertEqual(inv.fixture.board_id, '4bda4c051b115dbb')
        self.assertEqual(inv.fixture.picoboot_serial, '4BDA4C051B115DBB')
        self.assertEqual(inv.fixture.reset_targets, {'main': 0})
        self.assertEqual(inv.equipment.tags, ('bare', 'fixture'))
        self.assertEqual(inv.missing_tags(('bare', 'aux-pair', 'fixture')), ['aux-pair'])
        self.assertEqual(inv.missing_drive_roles(('pwm', 'dir', 'enc_a')), ['enc_a'])
        self.assertEqual(inv.fixture_qualification_reasons(), [])
        self.assertFalse(inv.is_powered())
        self.assertEqual(len(inv.sha256), 64)
        bench = read_bench(EXAMPLE)
        self.assertEqual({name: harness.wired for name, harness in bench.harnesses.items()}, {'fixture': True, 'a': False, 'b': False})
        self.assertEqual([(harness.holds(), harness.uses_fixture) for harness in bench.harnesses.values()],
                         [({'main', 'h723'}, True), ({'main', 'h723', 'f411', 's3-aux'}, True), ({'h723', 's3-aux'}, False)])

    def test_the_example_with_each_harness_wired(self):
        for wired, s3, h723 in (((), None, None), (('fixture',), 'fixture', 'fixture'), (('a',), 'a', 'a'), (('b',), None, 'b')):
            with self.subTest(wired):
                path = self.write_toml(bench_text(*wired))
                found = {board: load_inventory(path, board) for board in ('main', 'h723')}
                self.assertEqual([inv.harness.name for inv in found.values()], [s3, h723])
                self.assertEqual([inv.has_tag('fixture') for inv in found.values()], [bool(s3), h723 in ('fixture', 'a')])
                self.assertEqual([inv.has_tag('aux-pair') for inv in found.values()], [False, h723 in ('a', 'b')])
                self.assertEqual(found['main'].fixture.reset_targets, {'main': 0} if s3 else {})
                self.assertEqual(found['h723'].fixture and found['h723'].fixture.reset_targets, {'h723': 2} if h723 in ('fixture', 'a') else None)
                self.assertEqual([aux.name for aux in found['h723'].wired_auxes()],
                                 {'a': ['f411', 's3-aux'], 'b': ['s3-aux']}.get(h723, []))

    def test_the_digest_of_a_run_with_an_aux_covers_the_aux(self):
        for wired in ('a', 'b'):
            text = bench_text(wired)
            for old, new, changed in (('node = 0x28', 'node = 0x29', True),
                                      ('"0123456789AB"', '"0123456789AC"', wired == 'a'),  # of the F411's own entry
                                      ('kind = "s3-aux"', 'kind = "s3-aux"\nnote = "left"', False)):
                with self.subTest(wired=wired, new=new):
                    self.assertEqual(text.count(old), 1)
                    self.assertEqual(self.load(text, 'h723').sha256 != self.load(text.replace(old, new), 'h723').sha256, changed)

    def test_the_pins_of_the_wired_harness_are_not_unconnected(self):
        """The list of loose pins stays; `wired` moves pins in and out of the roles and pools (hw_tests/D-87)."""
        text = bench_text(text=EXAMPLE.read_text(encoding='utf-8').replace(ROLES, 'pwm = 39\ndir = 40\nservo = 47\n'))
        bare, wired = self.load(text), self.load(bench_text('fixture', text=text))
        self.assertEqual(bare.harness.unconnected, (1, 2, 6, 7, 16, 39, 40, 41, 42, 47))
        self.assertEqual(wired.harness.unconnected, (1, 2, 6, 7, 41, 42, 47))
        self.assertEqual((bare.pool_pins((16, 1, 39)), wired.pool_pins((16, 1, 39))), ((16, 1, 39), (1,)))
        self.assertEqual(bare.unattended_pin_reasons(('pwm', 'servo')), [])
        self.assertEqual(wired.unattended_pin_reasons(('pwm', 'dir', 'servo')),
                         ["wired-pin: GPIO39, GPIO40 of main on the wired harness 'fixture'"])
        self.assertEqual(bare.pool_reasons((16, 1, 39), 3), [])
        self.assertEqual(wired.pool_reasons((16, 1, 39), 3), [
            'needs 3 eligible unconnected GPIOs for pool check',
            "wired-pin: GPIO16, GPIO39 of main on the wired harness 'fixture'"])

        text = h723_pins_text(['PB12', 'PD14', 'PA0', 'PD0'], 'pwm = "PD14"\nenc_a = "PA0"\nenc_b = "PB12"\ndir = "PD0"\n')
        loose = {name: self.load(bench_text(*name, text=text), 'h723') for name in ((), ('fixture',), ('a',))}
        self.assertEqual({name: inv.harness.stm32_unconnected for name, inv in loose.items()},
                         {(): ('PB12', 'PD14', 'PA0', 'PD0'), ('fixture',): ('PB12', 'PA0', 'PD0'), ('a',): ('PA0',)})
        self.assertEqual({name: inv.pool_pins((0x1C, 0x3E, 0x00)) for name, inv in loose.items()},
                         {(): (0x1C, 0x3E, 0x00), ('fixture',): (0x1C, 0x00), ('a',): (0x00,)})
        self.assertEqual(loose['a',].unattended_pin_reasons(('pwm', 'enc_a', 'enc_b', 'dir')),
                         ["wired-pin: PB12, PD0, PD14 of h723 on the wired harness 'a'"])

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

    def test_select_two_boards_and_keep_the_s3_default(self):
        renamed = bench_text(text=h723_pins_text(['PA0'])).replace('boards.h723', 'boards.weact').replace(
            '.h723]', '.weact]').replace('.h723.', '.weact.')
        path = self.write_toml(renamed)
        s3 = load_inventory(path)
        h723 = load_inventory(path, 'weact')
        self.assertEqual((s3.main.kind, s3.main.flash), ('esp32s3', 'esptool'))
        self.assertEqual((h723.main.name, h723.main.kind, h723.main.flash), ('weact', 'h723', 'dfu'))
        self.assertEqual(h723.harness.stm32_unconnected, ('PA0',))
        self.assertIsNone(h723.fixture)
        self.assertEqual(h723.wired_auxes(), [])
        self.assertEqual(h723.equipment.tags, ('bare',))
        self.assertEqual(self.load(bench_text('fixture', text=renamed), 'weact').fixture.reset_target_for('h723'), 2)
        with self.assertRaisesRegex(ValueError, 'choose from'):
            load_inventory(path, 'missing')
        text = EXAMPLE.read_text(encoding='utf-8')
        alone = text[:text.index('[boards.h723]')] + text[text.index('[boards.s3-aux]\n'):text.index('[harness.fixture]\n')]
        self.assertEqual(self.load(alone).main, s3.main)

    def test_f411_entry(self):
        base = EXAMPLE.read_text(encoding='utf-8')
        f411 = load_inventory(EXAMPLE, 'f411')
        self.assertEqual((f411.main.kind, f411.main.flash, f411.main.dfu_serial), ('f411', 'dfu', '0123456789AB'))
        self.assertEqual(f411.main.protocol.usb_id, (0x1209, 0x000F))
        self.assertNotEqual(f411.main.protocol.usb_id, load_inventory(EXAMPLE, 'h723').main.protocol.usb_id)
        self.assertEqual((f411.equipment.tags, f411.is_powered()), (('bare',), False))
        self.assertIsNone(f411.fixture)
        self.assertEqual(f411.wired_auxes(), [])
        # Its digest covers [bench] and its own entry only.
        edited = base.replace('dfu_serial = "0123456789AB"', 'dfu_serial = "0123456789AC"')
        self.assertNotEqual(load_inventory(self.write_toml(edited), 'f411').sha256, f411.sha256)
        self.assertEqual(load_inventory(self.write_toml(edited), 'h723').sha256,
                         load_inventory(EXAMPLE, 'h723').sha256)
        no_dfu = base.replace('dfu_serial = "0123456789AB"\n', '')
        self.assertIsNone(load_inventory(self.write_toml(no_dfu), 'f411').main.dfu_serial)
        f411_uid = '0123456789ABCDEF89ABCDEF'
        for bad in (base.replace('dfu_serial = "0123456789AB"', 'dfu_serial = "0123"'),
                    base.replace(f'protocol = {{ usb_serial = "{f411_uid}" }}', 'protocol = { usb_serial = "other" }'),
                    base.replace(f'protocol = {{ usb_serial = "{f411_uid}" }}',
                                 'protocol = { usb_serial = "0123456789ABCDEF01234567" }'),
                    base.replace('kind = "f411"\nflash = "dfu"', 'kind = "f411"\nflash = "esptool"'),
                    base.replace('[boards.s3-aux]', '[boards.f411.equipment]\ntags = ["bare", "motor"]\n'
                                 'driver_supply = false\nmotor = true\n\n[boards.s3-aux]'),
                    base.replace('[boards.h723.harness]', 'dfu_serial = "0123456789AB"\n\n[boards.h723.harness]')):
            with self.subTest(inventory=bad), self.assertRaises(ValueError):
                load_inventory(self.write_toml(bad), 'f411')

    def test_h723_roles_are_declared_unconnected_pin_names(self):
        inv = self.load(h723_pins_text(['PB0', 'PC0', 'PA0'], 'pwm = "PB0"\ndir = "PC0"\n'), 'h723')
        self.assertEqual(inv.harness.stm32_unconnected, ('PB0', 'PC0', 'PA0'))
        self.assertEqual(inv.pin_for('pwm'), 0x10)
        self.assertEqual(inv.pin_for('dir'), 0x20)
        self.assertEqual(inv.harness.unconnected, (0x10, 0x20, 0x00))
        self.assertEqual(inv.unattended_pin_reasons(('pwm', 'dir')), [])
        self.assertEqual(inv.unattended_pin_reasons(('pwm', 'servo')), ['missing-harness-role: servo'])
        for pins, roles, message in ((['PB0'], 'pwm = "PB1"\n', "'PB1' is not declared in unconnected"),
                                     (['PB0'], 'pwm = "PB0"\ndir = "PB0"\n', 'PB0 assigned to both'),
                                     (['PB0', 'PB0'], '', 'listed twice'), (['PF1'], '', 'invalid STM32 pin'),
                                     # The board's own pins: SWD, the LED, a flash pin, header pins, the camera's. Of the
                                     # TFT header only SPI4 may be loose.
                                     *((['PB0', pin], '', 'wired on the WeAct board')
                                       for pin in ('PA13', 'PE3', 'PD11', 'PC8', 'PB8', 'PE11'))):
            self.refused(h723_pins_text(pins, roles), message, 'h723')
        self.refused(h723_pins_text(['PB0']).replace('unconnected = ["PB0"]', 'unconnected = ["PB0"]\nextra = {}'),
                     'expected only unconnected and roles', 'h723')

    def test_the_pins_of_the_uart_link_are_never_unconnected(self):
        """Only its script reads that table, and a pool case takes any pin of the list."""
        link = '\n[boards.h723.uart_link]\nport = "COM9"\ntx = "PD8"\nrx = "PD9"\n'
        self.refused(h723_pins_text(['PB0', 'PD8']) + link, r'PD8 are wired, see \[boards.h723.uart_link\]', 'h723')
        self.assertEqual(self.load(h723_pins_text(['PB0']) + link, 'h723').harness.stm32_unconnected, ('PB0',))

    def test_the_bus_roles_of_the_h723_stay_clear_of_both_harnesses(self):
        """The bare bus roles use SPI4 on the empty TFT header (hw_tests/D-80), never a harness pin. On one, the case that
        needs the role is refused while that harness is wired, and runs otherwise."""
        for wired in ((), ('fixture',), ('a',)):
            text = with_bare_roles(bench_text(*wired))
            with self.subTest(wired=wired):
                inv = self.load(text, 'h723')
                self.assertEqual([h723_pins.name(inv.pin_for(role)) for role in ('aux_sclk', 'aux_miso', 'aux_mosi')],
                                 ['PE12', 'PE13', 'PE14'])
                self.assertEqual(inv.unattended_pin_reasons(inv.harness.roles), [])
                moved = self.load(text.replace('"PC5"', '"PD10"', 2), 'h723')
                self.assertEqual(moved.unattended_pin_reasons(('aux_nrst',)),
                                 ["wired-pin: PD10 of h723 on the wired harness 'a'"] if wired == ('a',) else [])
        self.assertEqual(h723_pins.name(inv.harness.aux['f411'].roles['aux_sclk']), 'PB13')

    def test_the_lines_to_each_aux(self):
        inv = self.load(bench_text('a'), 'h723')
        f411, s3 = inv.harness.aux['f411'], inv.harness.aux['s3-aux']
        self.assertEqual(f411.roles, dict(aux_sclk=0x1D, aux_mosi=0x1F, aux_miso=0x1E, aux_cs0=0x1C, aux_sda=0x19,
                                          aux_scl=0x18, aux_nrst=0x3A))
        self.assertEqual(f411.motor_roles, dict(motor_pwm=0x30, motor_dir=0x31, encoder_a=0x47, encoder_b=0x48))
        self.assertEqual((s3.roles, s3.motor_roles), (dict(aux_sda=0x19, aux_scl=0x18), {}))
        alone = self.load(bench_text('b'), 'h723').harness.aux
        self.assertEqual((list(alone), alone['s3-aux'].roles), (['s3-aux'], f411.roles))
        self.assertEqual(self.load(bench_text(), 'h723').harness.aux, {})

    def test_the_lines_to_an_aux_are_checked_wired_or_not(self):
        text = bench_text('a')
        spi, i2c = ('aux_sclk = "PB13"       # SPI2', 'aux_sda = "PB9"         # I2C1 SDA <-> GPIO4')
        motor = '[harness.a.h723.aux.f411.motor_roles]'
        for old, new, message in (
                (spi, 'aux_sclk = "PB15"  # SPI2', 'PB15 assigned to both'),
                (spi, 'aux_led = "PB13"  # SPI2', 'unknown role'),
                (spi, 'aux_sclk = "PZ1"  # SPI2', 'invalid STM32 pin'),
                (spi, '# SPI2', 'f411.roles: missing aux_sclk'),
                # The board's own pins are refused, except the camera header's PB8/PB9.
                ('aux_nrst = "PD10"       # open-drain -> NRST', 'aux_nrst = "PE3"', 'wired on the WeAct board'),
                ('aux_nrst = "PD10"       # open-drain -> NRST', '', 'f411.roles: missing aux_nrst'),
                ('aux_cs0 = "PB12"        # GPIO', 'aux_cs0 = "PD14"  # GPIO', 'PD14 is on more than one line'),
                ('motor_pwm = "PD0"       # <- PA6', 'motor_pwm = "PB13"  # <- PA6', 'PB13 is on more than one line'),
                ('motor_pwm = "PD0"       # <- PA6', 'motor_pwm = "PE10"  # <- PA6', 'wired on the WeAct board'),
                ('motor_pwm = "PD0"       # <- PA6', 'motor_pwm = "P9"  # <- PA6', 'invalid STM32 pin'),
                ('encoder_b = "PE8"       # <- PB7', '# <- PB7', 'motor_roles needs motor_pwm'),
                # The auxes share the I2C lines and nothing else.
                (i2c, 'aux_sda = "PD5"', 'the auxes share one I2C bus'),
                (i2c, '# no SDA', 's3-aux.roles: missing aux_sda'),
                ('# aux_nrst = "PE15" ', 'aux_nrst = "PD10" ', 'PD10 is on more than one line'),
                ('# aux_nrst = "PE15" ', 'aux_boot0 = "PE15" ', 'aux_boot0: unknown role'),
                (motor, '[harness.a.h723.aux.f411.wires]', 'expected roles and'),
                ('[harness.a.h723.aux.s3-aux.roles]', '[harness.a.h723.aux.s3.roles]', "the file has no aux 's3'"),
                ('[harness.a.h723.aux.s3-aux.roles]', '[harness.a.h723.aux.s3-aux.motor_roles]\nmotor_pwm = "PE15"\n'
                 'motor_dir = "PD5"\nencoder_a = "PC0"\nencoder_b = "PC1"\n[harness.a.h723.aux.s3-aux.roles]',
                 'only one has motor_roles')):
            self.assertEqual(text.count(old), 1, old)
            for wired in ((), ('a',)):
                self.refused(bench_text(*wired, text=text.replace(old, new)), message)
        no_bus = re.sub(r'(?m)^aux_(?!nrst).*\n', '', text)
        self.refused(no_bus, 'missing a bus')

    def test_an_aux_is_an_entry(self):
        """The F411's entry, with its CDC port as the console (9c), and one of the kind `s3-aux` (hw_tests/D-96)."""
        text = bench_text('a')
        inv = self.load(text, 'h723')
        f411, s3 = inv.aux_of('f411'), inv.aux_of(S3_AUX)
        self.assertEqual((f411.name, f411.node, f411.console), ('f411', None, PortSpec(
            role='f411', usb_serial='0123456789ABCDEF89ABCDEF', usb_id=(0x1209, 0x000F))))
        self.assertEqual((s3.name, s3.node, s3.device_id, s3.console),
                         ('s3-aux', 0x28, None, PortSpec(role='s3-aux', usb_serial='5A7B000002')))
        declared = self.load(text.replace('# device_id = "02444c010204"', 'device_id = "02444C010204"'), 'h723')
        self.assertEqual(declared.aux_of(S3_AUX).device_id, '02444c010204')
        self.assertEqual(inv.wired_auxes(), [f411, s3])
        # A harness holds the F411's entry too, and the entry says so.
        self.assertEqual(self.load(text, 'f411').harness.name, 'a')
        renamed = self.load(text.replace('s3-aux]', 'devkit]').replace('s3-aux.', 'devkit.'), 'h723')
        self.assertEqual(renamed.aux_of(S3_AUX).name, 'devkit')
        for old, new, message in (
                ('node = 0x28', 'node = 0x30', '0x28 or 0x29'), ('node = 0x28', 'node = "0x28"', '0x28 or 0x29'),
                ('node = 0x28', '', '0x28 or 0x29'),
                ('node = 0x28', 'node = 0x28\nimages = []', 's3-aux: unknown images'),
                ('# device_id = "02444c010204"', 'device_id = "no"', 's3-aux.device_id'),
                ('console = { usb_serial = "5A7B000002" }', 'console = "COM5"', 's3-aux.console'),
                ('console = { usb_serial = "5A7B000002" }', '', 's3-aux.console'),
                ('kind = "s3-aux"', 'kind = "s3"', 's3-aux.kind: expected'),
                ('[boards.s3-aux]', '[boards.other]\nkind = "s3-aux"\nnode = 0x29\nconsole = { port = "COM9" }\n[boards.s3-aux]',
                 'multiple s3-aux boards')):
            self.assertEqual(text.count(old), 1, old)
            self.refused(text.replace(old, new), message)

    def digests(self, text):
        path = self.write_toml(text)
        return {board: load_inventory(path, board).sha256 for board in ('main', 'h723', 'f411')}

    def changed(self, text, old, new):
        """The boards whose digest an edit changes."""
        self.assertEqual(text.count(old), 1, old)
        before, after = self.digests(text), self.digests(text.replace(old, new))
        return {board for board in before if before[board] != after[board]}

    def test_the_digest_covers_the_board_its_wired_harness_and_what_is_on_it(self):
        s3, h723, f411 = (('servo = 47', 'servo = 1'), ('unconnected = []', 'unconnected = ["PA0"]'),
                          ('"0123456789AB"', '"0123456789AC"'))
        fixture, unwired = ('board_id = "4bda4c051b115dbb"', 'board_id = "4BDA4C051B115DBB"'), ('"PD10"       # open-drain -> NRST', '"PD9"')
        aux = ('5A7B000002', '5A7B000003')  # the S3 aux's console
        shared = {'main', 'h723'}
        for wired, expected in (
                ((), {s3: {'main'}, h723: {'h723'}, f411: {'f411'}, fixture: set(), unwired: set(), aux: set()}),
                (('fixture',), {s3: shared, h723: shared, f411: {'f411'}, fixture: shared, unwired: set(), aux: set()}),
                (('a',), dict.fromkeys((s3, h723, f411, fixture, unwired, aux), {'main', 'h723', 'f411'}))):
            text = bench_text(*wired)
            for edit, boards in expected.items():
                with self.subTest(wired=wired, edit=edit):
                    self.assertEqual(self.changed(text, *edit), boards)
            self.assertEqual(self.changed(text, 'name = "desk-1"', 'name = "desk-2"'), {'main', 'h723', 'f411'})
            self.assertEqual(self.changed(text, 'kind = "h723"', 'kind  =  "h723"  # reviewed'), set())
        for before, after, boards in (((), ('fixture',), shared), (('fixture',), ('a',), {*shared, 'f411'})):
            one, other = self.digests(bench_text(*before)), self.digests(bench_text(*after))
            self.assertEqual({board for board in one if one[board] != other[board]}, boards)

    def test_notes_describe_every_board_and_stay_out_of_the_digest(self):
        base = EXAMPLE.read_text(encoding='utf-8')
        noted = base
        for table in ('[boards.main]', '[boards.h723]', '[boards.s3-aux]', '[fixture]', '[harness.fixture]'):
            noted = noted.replace(f'\n{table}\n', f'\n{table}\nnote = "on {table[1:-1]}"\n')
        path = self.write_toml(noted)
        self.assertEqual({entry.name: (entry.kind, entry.note, entry.port.role) for entry in list_boards(path)}, {
            'main': ('esp32s3', 'on boards.main', 'main'), 'h723': ('h723', 'on boards.h723', 'h723'),
            'f411': ('f411', None, 'f411'), 's3-aux': ('s3-aux', 'on boards.s3-aux', 's3-aux'),
            'fixture': ('fixture', 'on fixture', 'fixture')})
        self.assertEqual(read_bench(path).harnesses['fixture'].note, 'on harness.fixture')
        self.assertEqual(self.digests(noted), self.digests(base))
        with self.assertRaisesRegex(ValueError, 'main.note'):
            list_boards(self.write_toml(noted.replace('"on boards.main"', '""')))
        with self.assertRaisesRegex(ValueError, 'expected .extra. table'):
            list_boards(self.write_toml(base.replace('[boards.main]', '[boards]\nextra = 1\n[boards.main]', 1)))

    def test_refuses_h723_mismatched_identity_and_flash(self):
        base = EXAMPLE.read_text(encoding='utf-8')
        for bad in (base.replace('flash = "dfu"', 'flash = "esptool"'),
                    base.replace('device_id = "0123456789ABCDEF01234567"', 'device_id = "ABCDEF"'),
                    base.replace('usb_serial = "0123456789ABCDEF01234567"', 'usb_serial = "fake"')):
            with self.subTest(inventory=bad), self.assertRaises(ValueError):
                self.load(bad, 'h723')

    def test_each_main_has_the_fixture_lines_of_the_wired_harness(self):
        path = self.write_toml(h723_pins_text(['PC1'], 'dir_b = "PC1"\n'))
        s3, h723 = load_inventory(path), load_inventory(path, 'h723')
        self.assertEqual((h723.fixture.reset_target_for('h723'), h723.fixture.led_pin), (2, 26))
        self.assertEqual((s3.fixture.reset_target_for('main'), s3.fixture.led_pin), (0, None))
        for inv, other in ((h723, 'main'), (s3, 'h723')):
            with self.assertRaisesRegex(ValueError, 'no supported reset binding'):
                inv.fixture.reset_target_for(other)
        self.assertEqual((h723.fixture_pin_for('servo'), h723.fixture_pin_for('enc_a')), (0x03, 0x49))
        self.assertEqual((s3.harness.fixture_roles, s3.fixture_pin_for('enc_a')), (FIXTURE_ROLE_PINS['esp32s3'], 17))
        self.assertEqual((s3.fixture_qualification_reasons(), h723.fixture_qualification_reasons()), ([], []))

    def test_what_a_case_with_the_fixture_needs(self):
        text = bench_text('fixture')
        signals = text[text.index('[harness.fixture.h723.fixture_roles]'):text.index('# Harness A')]
        lines = '[harness.fixture.h723]\nreset_target = 2        # GP22 -> NRST\nled = 26                # GP26 <- PE3\n'
        self.assertIn(lines, text)

        def reasons(text, *, signals=True):
            return self.load(text, 'h723').fixture_qualification_reasons(signals=signals)

        self.assertEqual(reasons(text), ['missing-harness-role: dir_b'])
        self.assertEqual(reasons(text, signals=False), [])
        # NRST and the LED are enough for recovery. The signals alone are for neither.
        only_reset = text.replace(signals, '')
        self.assertEqual(reasons(only_reset, signals=False), [])
        self.assertIn('missing fixture_roles of h723 in the wired harness', reasons(only_reset))
        for bad in (text.replace(lines, ''), text.replace(lines, lines.replace('led = 26 ', '# '))):
            for needed in (True, False):
                self.assertIn('missing reset_target and led of h723 in the wired harness', reasons(bad, signals=needed))
        self.assertIn('missing [fixture] board identity in inventory',
                      self.load(bench_text(), 'h723').fixture_qualification_reasons())

    def test_lines_other_than_the_present_wiring_are_refused(self):
        text = bench_text('fixture')
        for old, new, message in (
                ('reset_target = 0 ', 'reset_target = 2 ', 'main.reset_target: the esp32s3 has reset_target = 0'),
                ('reset_target = 0 ', 'reset_target = 256 ', 'main.reset_target'),
                ('reset_target = 0 ', 'reset_target = false ', 'main.reset_target'),
                ('reset_target = 0 ', 'led = 26 ', 'the esp32s3 has no led'),
                ('reset_target = 2 ', 'reset_target = 0 ', 'the h723 has reset_target = 2'),
                ('led = 26 ', 'led = 25 ', 'the h723 has led = 26'),
                ('led = 26 ', 'led = 26\nboot = 21 ', 'unknown boot'),
                ('enc_b = 18 }', 'enc_b = 8 }', 'main.fixture_roles: the measured cases know only'),
                (', enc_b = 18 }', ' }', 'know only'),
                ('enc_b = "PA9" ', '', 'h723.fixture_roles: the measured cases know only'),
                ('pwm_b = "PD15" ', 'pwm_b = "PB14" ', 'know only'),
                ('servo = "PA3" ', 'servo = "PC2" ', 'know only')):
            self.assertGreaterEqual(text.count(old), 1, old)
            for wired in ((), ('fixture',)):
                self.refused(bench_text(*wired, text=text.replace(old, new, 1)), message)
        identity = text.index('[fixture]\n'), text.index('# The harnesses.')
        self.refused(text[:identity[0]] + text[identity[1]:], 'need the .fixture. Pico')
        self.refused(text[:identity[0]] + '[fixture]\nport = "COM9"\n' + text[identity[1]:], 'need the .fixture. Pico')

    def test_a_harness_names_its_boards_and_whether_it_is_wired(self):
        text = bench_text('fixture')
        aux = 'aux = { f411 = { roles = {} } }'
        for old, new, message in (
                ('[harness.a]\nwired = false', '[harness.a]', 'harness.a.wired: expected boolean'),
                ('[harness.a]\nwired = false', '[harness.a]\nwired = "no"', 'harness.a.wired: expected boolean'),
                ('[harness.a]\nwired = false', '[harness.a]\nwired = false\nnote = ""', 'harness.a.note'),
                ('[harness.a]\nwired = false', '[harness.a]\nwired = false\nc = 3', "no main board 'c'"),
                ('[harness.a]\nwired = false', '[harness.a]\nwired = false\nf411 = { reset_target = 2 }', 'as an aux'),
                ('[harness.a]\nwired = false', '[harness.a]\nwired = false\ns3-aux = { reset_target = 2 }', 'as an aux'),
                ('[harness.a]\nwired = false', f'[harness.a]\nwired = false\n[harness.c]\nwired = false\nmain = {{ {aux} }}', 'hw_tests T12'),
                ('[harness.a]\nwired = false', '[harness.a]\nwired = false\n[harness.c]\nwired = false\nmain = {}', 'expected a table with lines'),
                ('[harness.a]\nwired = false', '[harness.a]\nwired = false\n[harness.c]\nwired = false', 'harness.c: names no board'),
                ('[harness.a]\nwired = false', '[harness.B_1]\nwired = false\n[harness.a]\nwired = false', 'lower case letters'),
                ('[harness.a]\nwired = false', '[harness]\nc = 3\n[harness.a]\nwired = false', 'harness.c: expected a table')):
            self.assertEqual(text.count(old), 1, old)
            self.refused(text.replace(old, new), message)
        for board, name in ((board, name) for board in ('f411', 's3-aux') for name in ('wired', 'note')):
            self.refused(text.replace(f'[boards.{board}]', f'[boards.{name}]'), 'no board can have this name')

    def test_two_wired_harnesses_share_nothing(self):
        text = bench_text('fixture', 'a')
        self.refused(text, 'harness.fixture and harness.a are both wired and share h723, main, the fixture')
        self.refused(bench_text('a', 'b'), 'harness.a and harness.b .* share h723, s3-aux')
        self.refused(bench_text('fixture', 'b'), 'harness.fixture and harness.b .* share h723')
        only_s3 = text[:text.index('[harness.fixture.h723]')] + text[text.index('# Harness A'):]
        self.refused(re.sub(r'\[harness\.a\.main\]\n(.+\n)+', '', only_s3), 'share the fixture')
        self.assertEqual({board: self.load(bench_text('fixture', 'b', text=only_s3), board).harness.name for board in ('main', 'h723')},
                         {'main': 'fixture', 'h723': 'b'})

    def test_the_old_layout_is_refused_with_the_new_places(self):
        text = bench_text('fixture')
        for old, message in (
                ('[harness]\nrevision = "v1"\n', r'\[harness\] revision -> gone'),
                ('[harness]\nunconnected = [1]\n', r'\[boards.main.harness\] unconnected'),
                ('[harness.roles]\npwm = 1\n', r'\[boards.main.harness.roles\]'),
                ('[harness.fixture_roles]\npwm = 39\n', r'\[harness.<name>.main\] fixture_roles'),
                ('[equipment]\ntags = ["bare"]\n', r'\[boards.main.equipment\]'),
                ('[fixture.reset_targets]\nmain = 0\n', r'\[harness.<name>.main\] reset_target'),
                ('[boards.h723.fixture]\nled = 26\n', r'\[harness.<name>.h723\] reset_target and led'),
                ('[boards.h723.harness.aux_roles]\naux_sclk = "PB13"\n', r'\[harness.<name>.h723.aux.<aux>\] roles'),
                ('[boards.h723.harness.fixture_roles]\npwm = "PD14"\n', r'\[harness.<name>.h723\] fixture_roles'),
                ('[boards.aux]\nboard = "f411"\n', r'\[boards.aux\] -> \[boards.s3-aux\], and for an F411'),
                ('[harness.old.h723.aux_roles]\naux_sclk = "PB13"\n', r'\[harness.old.h723\] aux_roles -> \[harness.old.h723.aux.<aux>\] roles'),
                ('[harness.old.h723.motor_roles]\nmotor_pwm = "PD0"\n', r'\[harness.old.h723.aux.<aux>\] motor_roles')):
            for board in ('main', 'h723', 'f411'):
                self.refused(f'{text}\n{old}', f'the old layout of the bench file.*{message}', board)
        with self.assertRaisesRegex(ValueError, 'revision.*equipment'):  # all of them at once
            self.load(f'{text}\n[harness]\nrevision = "none"\n[equipment]\ntags = []\n')

    def test_the_tags_of_a_harness_are_not_given_by_hand(self):
        text = bench_text('fixture')
        for tag in ('fixture', 'aux-pair'):
            for board in ('main', 'h723'):
                head, tail = text.split(f'[boards.{board}.equipment]\n')
                self.refused(f'{head}[boards.{board}.equipment]\n' + tail.replace('tags = ["bare"]', f'tags = ["bare", "{tag}"]', 1),
                             f'{board}.equipment.tags: {tag} follows from the wired', board)
        head, tail = text.split('[boards.h723.equipment]\n')
        self.refused(f'{head}[boards.h723.equipment]\n' + tail.replace('tags = ["bare"]', 'tags = ["bare", "imu"]', 1),
                     'takes only', 'h723')

    def test_invalid_schemas_raise_value_error(self):
        base = EXAMPLE.read_text(encoding='utf-8')
        cases = (
            ('bad device_id', base.replace('device_id = "02444c010203"', 'device_id = "bad"')),
            ('non-bool driver_supply', base.replace('driver_supply = false', 'driver_supply = "false"')),
            ('unknown tag', base.replace('tags = ["bare"]', 'tags = ["bare", "laser"]')),
            ('duplicate role pin', base.replace('servo = 47', 'servo = 6')),
            ('missing protocol source', base.replace('{ usb_serial = "5A7B000001", role = "main" }', '{ role = "main" }')),
            ('invalid gpio', base.replace('pwm = 6', 'pwm = 99')),
            ('reserved role gpio', base.replace('pwm = 6', 'pwm = 43')),
            ('reserved unconnected gpio', base.replace('unconnected = [1, 2,', 'unconnected = [19, 2,')),
            ('no unconnected list', base.replace('unconnected = [1, 2,', 'loose = [1, 2,')),
            ('no loose pins', base.replace('[boards.main.harness]', '[boards.main.pins]')),
            ('no equipment', base.replace('[boards.main.equipment]', '[boards.main.tools]')),
            ('bad fixture board_id', base.replace('board_id = "4bda4c051b115dbb"', 'board_id = "bad"')),
            ('different flash board', base.replace('picoboot_serial = "4BDA4C051B115DBB"',
                                                  'picoboot_serial = "0000000000000000"')),
        )
        for label, text in cases:
            self.assertNotEqual(text, base, label)
            with self.subTest(label), self.assertRaises(ValueError):
                self.load(text)

    def test_reserved_gpios_match_the_board_table(self):
        # The generated pin table of the S3 devkit (tools/hwcaps/gen.py): every
        # GPIO 0..48 that is absent or not a module pin with every pin group
        # closed (the N16R8 bench board's octal PSRAM closes both).
        doc = (ROOT / 'docs/boards/esp32s3_devkit.md').read_text(encoding='utf-8')
        rows = dict(re.findall(r'^\| GPIO(\d+) \| 0x[0-9A-F]{2} \| ([^|]+?) \|', doc, re.MULTILINE))
        self.assertEqual(len(rows), 45)
        pins = {pin for pin in range(49) if rows.get(str(pin), 'no') != 'yes'}
        self.assertEqual(RESERVED_GPIOS, pins)


if __name__ == '__main__':
    unittest.main()
