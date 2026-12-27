"""tools/size_trend.py: the sizes of small made-up builds, and the tracking issue with a fake GitHub."""
import datetime
import io
import json
from pathlib import Path
import re
import struct
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import size_trend
from github_rest import GitHub, Refused, Response
from size_trend import FLASH, FRAME, Image

ROOT = Path(__file__).resolve().parents[2]
PROGBITS, NOBITS, WRITE, ALLOC, TLS = 1, 8, 1, 2, 0x400

APP = Image('app', 'App', 'x/build', 'app')
LOADER = Image('loader', 'Loader', 'x/build', 'loader', flash_limit=0x800)
ESP = Image('esp', 'Esp', 'y/build', 'esp')


def elf(sections, load=0x08001000, functions=(), named=('_Z7droppedv', '_Z7counterv')):
    """An ELF file with (name, kind, flags, address, size) sections. Of its segments the second is the image's start.

    `functions` are linked in, `named` are other symbols: an unresolved function and a variable."""
    strings = b'\0' + b''.join(name.encode() + b'\0' for name in (*functions, *named))
    symbols = bytes(16)
    for name in functions:
        symbols += struct.pack('<3I2BH', strings.index(b'\0' + name.encode() + b'\0') + 1, load, 8, 0x12, 0, 1)
    for name, info, section in zip(named, (0x12, 0x11), (0, 1), strict=True):
        symbols += struct.pack('<3I2BH', strings.index(b'\0' + name.encode() + b'\0') + 1, load, 8, info, 0, section)
    contents = [('.symtab', 2, symbols), ('.strtab', 3, strings)]
    names = b'\0' + b''.join(name.encode() + b'\0' for name, *_ in (*sections, *contents)) + b'.shstrtab\0'
    contents.append(('.shstrtab', 3, names))
    segments = ((1, 0, 0x20000000, 0x07000000, 0, 64),     # stores nothing, as one of .bss alone
                (1, 0, load, load, 16, 16),
                (1, 0, 0x8, load + 0x4000, 16, 16),         # code that runs in RAM and is stored behind the rest
                (4, 0, 0x100, 0x100, 16, 16))               # a note, which isn't loaded
    start = 52 + len(segments) * 32
    body, headers = b'', bytes(40)
    for name, kind, flags, address, size in sections:
        headers += struct.pack('<10I', names.index(b'\0' + name.encode() + b'\0') + 1, kind, flags, address, start, size, 0, 0, 1, 0)
    for name, kind, data in contents:
        headers += struct.pack('<10I', names.index(b'\0' + name.encode() + b'\0') + 1, kind, 0, 0, start + len(body), len(data),
                               len(sections) + 2 if kind == 2 else 0, 0, 1, 0)
        body += data
    header = struct.pack('<16s2H5I6H', b'\x7fELF\x01\x01\x01', 2, 40, 1, 0, 52, start + len(body), 0, 52, 32, len(segments), 40,
                         len(sections) + 4, len(sections) + 3)
    return header + b''.join(struct.pack('<8I', *segment, 5, 4) for segment in segments) + body + headers


def link_map(regions, *objects):
    lines = ['Archive member included to satisfy reference by file (symbol)', '', *objects, '', 'Memory Configuration', '',
             'Name             Origin             Length             Attributes']
    lines += [f'{name:<16} 0x{origin:08x}         0x{length:08x}         {attributes}' for name, origin, length, attributes in regions]
    return '\n'.join([*lines, '*default*        0x00000000         0xffffffff', '', 'Linker script and memory map', '',
                      *(f' .text          0x08001000       0x10 {name}' for name in objects), ''])


STM32 = (('FLASH_BOOT', 0x08000000, 0x1000, 'xr'), ('FLASH_APP', 0x08001000, 0x4000, 'xr'),
         ('RAM', 0x20000000, 0x1000, 'xrw'), ('DMA', 0x30000000, 0x100, 'rw'))
STM32_SECTIONS = (('.text', PROGBITS, ALLOC, 0x08001000, 0x500), ('.data', PROGBITS, WRITE | ALLOC, 0x20000000, 0x20),
                  ('.tbss', NOBITS, WRITE | ALLOC | TLS, 0x20000020, 0x40), ('.bss', NOBITS, WRITE | ALLOC, 0x20000020, 0x300),
                  ('.debug_info', PROGBITS, 0, 0, 0x9999))
S3 = (('iram0_0_seg', 0x40374000, 0x57700, 'xr'), ('dram0_0_seg', 0x3fc88000, 0x53700, 'rw'),
      ('drom0_0_seg', 0x3c000020, 0x1ffffe0, 'r'), ('extern_ram_seg', 0x3c000020, 0x1ffffe0, 'xrw'))
S3_SECTIONS = (('.iram0.text', PROGBITS, ALLOC, 0x40374000, 0x4000), ('.dram0.dummy', NOBITS, WRITE | ALLOC, 0x3fc88000, 0x3000),
               ('.dram0.bss', NOBITS, WRITE | ALLOC, 0x3fc8b000, 0x1000), ('.flash.rodata', PROGBITS, ALLOC, 0x3c000020, 0x9000),
               ('.ext_ram.dummy', NOBITS, WRITE | ALLOC, 0x3c000020, 0x10000), ('.ext_ram.bss', NOBITS, WRITE | ALLOC, 0x3c010020, 0x80))


class MeasureTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.write('x/build/app.elf', elf(STM32_SECTIONS, functions=('main', '_ZN4core1A3runEi', '_Z3maxIiET_S0_')))
        self.write('x/build/app.bin', bytes(1300))
        self.write('x/build/app.map', link_map(STM32, 'CMakeFiles/app.dir/src/main.cpp.obj', 'libs/libcore.a(core.cpp.obj)',
                                               'libs/libcore.a(vendor.c.obj)', '/opt/gcc/lib/libc.a(printf.o)'))
        self.write('x/build/CMakeFiles/app.dir/src/main.cpp.su', '../main.cpp:3:5:int main()\t96\tstatic\n')
        self.write('x/build/libs/CMakeFiles/core.dir/src/core.cpp.su',
                   'C:/a/core.cpp:8:1:void core::A::run(int)\t200\tstatic\n../b.hpp:2:3:T max(T) [with T = int]\t24\tdynamic,bounded\n')
        self.write('x/build/CMakeFiles/loader.dir/src/main.cpp.su', '../boot.cpp:3:5:int main()\t800\tstatic\n')
        self.write('x/build/libs/CMakeFiles/other.dir/src/core.cpp.su', '../core.cpp:3:5:int other()\t900\tstatic\n')
        self.write('y/build/esp.elf', elf(S3_SECTIONS, 0x3c000020, ('app_main',)))
        self.write('y/build/esp.bin', bytes(5000))
        self.write('y/build/esp.map', link_map(S3, 'esp-idf/main/libmain.a(main.cpp.obj)'))
        self.write('y/build/esp-idf/main/CMakeFiles/__idf_main.dir/main.cpp.su', '/r/main.cpp:3:5:void app_main()\t64\tstatic\n')
        entries = [struct.pack('<2sBBII20x', b'\xaa\x50', *entry) for entry in
                   ((1, 2, 0x9000, 0x6000), (0, 0x10, 0x20000, 0x1F0000), (0, 0x11, 0x210000, 0x1E0000))]
        self.write('y/build/partition_table/partition-table.bin', b''.join(entries) + b'\xeb\xeb' + bytes(14) + b'\xff' * 64)

    def write(self, name, data):
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data.encode() if isinstance(data, str) else data)

    def test_an_stm32_image(self):
        sizes = size_trend.measure(APP, self.root)
        self.assertEqual(sizes['values'], {FLASH: [1300, 0x4000], 'RAM': [0x320, 0x1000], 'DMA': [0, 0x100], FRAME: [200, 1024]})
        self.assertEqual(sizes['frames'], [[200, 'void core::A::run(int)'], [96, 'int main()'], [24, 'T max(T) [with T = int]']])

    def test_a_folder_with_two_images_tells_their_frames_apart(self):
        self.write('x/build/loader.elf', elf(STM32_SECTIONS, 0x08000000, ('main',)))
        self.write('x/build/loader.bin', bytes(700))
        self.write('x/build/loader.map', link_map(STM32, 'CMakeFiles/loader.dir/src/main.cpp.obj'))
        sizes = size_trend.measure(LOADER, self.root)
        self.assertEqual(sizes['frames'], [[800, 'int main()']])
        self.assertEqual(sizes['values'][FLASH], [700, 0x800])   # what the linker script asserts, not the region

    def test_an_esp32_s3_image(self):
        self.assertEqual(size_trend.measure(ESP, self.root), {
            'values': {FLASH: [5000, 0x1E0000], 'internal RAM': [0x5000, 0x57700], 'PSRAM': [0x80, 0x1ffffe0], FRAME: [64, 1024]},
            'frames': [[64, 'void app_main()']]})

    def test_a_map_with_backslashes(self):
        self.write('y/build/esp.map', link_map(S3, 'esp-idf\\main\\libmain.a(main.cpp.obj)'))
        self.assertEqual(size_trend.measure(ESP, self.root)['frames'], [[64, 'void app_main()']])

    def test_only_the_five_largest_frames(self):
        self.write('x/build/CMakeFiles/app.dir/src/main.cpp.su', ''.join(f'a.cpp:{n}:1:{n}()\t{n}\tstatic\n' for n in range(8)))
        self.assertEqual([size for size, _ in size_trend.measure(APP, self.root)['frames']], [200, 24, 7, 6, 5])

    def test_a_function_that_the_linker_dropped_does_not_count(self):
        self.write('x/build/CMakeFiles/app.dir/src/main.cpp.su', '../main.cpp:3:5:int main()\t96\tstatic\n'
                   '../main.cpp:4:5:void dropped()\t700\tstatic\n../main.cpp:5:5:int counter()\t600\tstatic\n'
                   '../main.cpp:6:5:void other::A::run(int)\t500\tstatic\n')
        self.assertEqual(size_trend.measure(APP, self.root)['frames'][0], [200, 'void core::A::run(int)'])

    def test_a_function_without_a_readable_name_counts_and_shows_its_place(self):
        self.write('x/build/CMakeFiles/app.dir/src/main.cpp.su', '../main.cpp:3:5:0(uint32_t)\t300\tstatic\n')
        self.assertEqual(size_trend.measure(APP, self.root)['frames'][0], [300, 'main.cpp:3:5: 0(uint32_t)'])

    def test_a_header_function_in_two_files_counts_once_with_its_larger_frame(self):
        for sizes in ((210, 90), (90, 210)):
            for file, place, size in (('src/main.cpp.su', '../../b.hpp', sizes[0]), ('src/a.cpp.su', '/r/b.hpp', sizes[1])):
                self.write(f'x/build/CMakeFiles/app.dir/{file}', f'{place}:2:3:T max(T) [with T = int]\t{size}\tstatic\n')
            self.write('x/build/app.map', link_map(STM32, 'CMakeFiles/app.dir/src/main.cpp.obj', 'CMakeFiles/app.dir/src/a.cpp.obj'))
            self.assertEqual(size_trend.measure(APP, self.root)['frames'], [[210, 'T max(T) [with T = int]']])

    def test_a_cpp_object_without_a_frame_file_is_an_error_outside_esp_idf(self):
        for name in ('CMakeFiles/app.dir/src/main.cpp.su', 'libs/CMakeFiles/core.dir/src/core.cpp.su'):
            before = (self.root / 'x/build' / name).read_bytes()
            (self.root / 'x/build' / name).unlink()
            with self.assertRaisesRegex(size_trend.SizeError, '^1 C\\+\\+ object files have no .su file, such as .*(main|core).cpp'):
                size_trend.measure(APP, self.root)
            self.write(f'x/build/{name}', before)
        self.write('y/build/esp.map', link_map(S3, 'esp-idf/main/libmain.a(main.cpp.obj)', 'esp-idf/cxx/libcxx.a(guards.cpp.obj)'))
        size_trend.measure(ESP, self.root)

    def run_measure(self, *arguments, images=(APP, ESP)):
        with mock.patch.multiple(size_trend, IMAGES=images, ROOT=self.root), \
                mock.patch.object(size_trend.measure_all, '__defaults__', (self.root,)), \
                mock.patch.object(size_trend.chosen_images, '__defaults__', (self.root,)), \
                mock.patch('sys.stdout', io.StringIO()) as out, mock.patch('sys.stderr', out):
            return size_trend.main(['measure', *map(str, arguments)]), out.getvalue()

    def test_a_missing_file_names_the_image_and_the_others_are_measured(self):
        for name, reason in (('app.elf', 'app.elf: '), ('app.map', 'app.map: '), ('app.bin', 'app.bin: '),
                             ('**/*.su', 'no .su file belongs to app.map')):
            with self.subTest(name):
                paths = {path: path.read_bytes() for path in (self.root / 'x/build').glob(name)}
                for path in paths:
                    path.unlink()
                code, out = self.run_measure('--json', self.root / 'out/sizes.json')
                self.assertEqual(code, 1)
                self.assertIn(f'App (x/build)\n  not measured: {reason}', out)
                data = json.loads((self.root / 'out/sizes.json').read_text())
                self.assertEqual((list(data['images']), list(data['errors'])), (['esp'], ['app']))
                for path, content in paths.items():
                    path.write_bytes(content)

    def test_a_damaged_file_is_an_error_of_its_image(self):
        for name, data in (('app.elf', b'MZ' + bytes(99)), ('app.elf', elf(STM32_SECTIONS)[:300]), ('app.map', 'nothing\n'),
                           ('CMakeFiles/app.dir/src/main.cpp.su', 'no frame\n')):
            with self.subTest(name):
                before = (self.root / 'x/build' / name).read_bytes()
                self.write(f'x/build/{name}', data)
                with self.assertRaises(size_trend.SizeError):
                    size_trend.measure(APP, self.root)
                self.write(f'x/build/{name}', before)

    def test_the_folders_choose_the_images(self):
        code, out = self.run_measure(self.root / 'x/build')
        self.assertEqual((code, 'Esp' in out), (0, False))
        self.assertEqual(self.run_measure(self.root / 'x/other')[0], 2)


class NameTest(unittest.TestCase):
    # As GCC writes it, and its symbol.
    NAMES = {
        'int main()': 'main', 'void app::HardFault_Handler()': 'HardFault_Handler',
        'void {anonymous}::App::run()': '_ZN12_GLOBAL__N_13App3runEv', 'static int helper(int*)': '_ZL6helperPi',
        'std::optional<fw::Decision> fw::{anonymous}::Engine::program()': '_ZN2fw12_GLOBAL__N_16Engine7programEv',
        'virtual bool core::A::has(std::span<const unsigned char, 4>) const': '_ZNK4core1A3hasESt4spanIKhLj4EE',
        'core::A::A(int)': '_ZN4core1AC2Ei', 'virtual core::A::~A()': '_ZN4core1AD0Ev',
        'bool core::A::operator==(const core::A&) const': '_ZNK4core1AeqERKS0_', 'core::A::operator bool() const': '_ZNK4core1AcvbEv',
        'void core::Line<N>::text(const char*) [with unsigned int N = 160]': '_ZN4core4LineILj160EE4textEPKc',
        'core::A::start()::<lambda(int)>': '_ZZN4core1A5startEvENKUliE_clEi',
        'constexpr std::vector<_Tp, _Alloc>::~vector() [with _Tp = int]': '_ZNSt6vectorIiSaIiEED1Ev',
        'void std::vector<_Tp, _Alloc>::push_back(_Tp&&) [with _Tp = int]': '_ZNSt6vectorIiSaIiEE9push_backEOi',
    }

    def test_a_function_is_found_by_its_own_symbol_only(self):
        for function, symbol in self.NAMES.items():
            parts = size_trend.name_parts(function)
            for other in self.NAMES.values():
                mangled = other if other.startswith('_Z') else ''
                # Every destructor and operator of one class is alike.
                if other == symbol or {symbol, other} == {'_ZNK4core1AeqERKS0_', '_ZNK4core1AcvbEv'}:
                    self.assertTrue(size_trend.is_linked(parts, {other}, mangled), (function, other))
                elif 'operator' not in function:
                    self.assertFalse(size_trend.is_linked(parts, {other}, mangled), (function, other))

    def test_a_name_that_can_not_be_read(self):
        for function in ('0(uint32_t)', ') [with _Tp = int]', 'cpp)', 'void A::run<B::go()::<lambda()> >(B)', ''):
            self.assertIsNone(size_trend.name_parts(function), function)


class TableTest(unittest.TestCase):
    def test_every_target_has_an_image(self):
        folders = [path.relative_to(ROOT).as_posix() for parent in ('firmware/targets', 'aux_controller/targets')
                   for path in (ROOT / parent).iterdir() if (path / 'CMakeLists.txt').is_file()]
        self.assertGreaterEqual(len(folders), 4)
        for folder in (*folders, 'fixture'):
            self.assertTrue([image for image in size_trend.IMAGES if image.folder.startswith(f'{folder}/')],
                            f'{folder} has no image in IMAGES of tools/size_trend.py')

    def test_the_keys_and_names_are_unique(self):
        for field in ('key', 'name'):
            self.assertEqual(len({getattr(image, field) for image in size_trend.IMAGES}), 12)

    def test_the_limits_outside_the_map_are_those_of_the_build(self):
        script = (ROOT / 'firmware/targets/stm32h723/linker/loader.ld').read_text(encoding='utf-8')
        self.assertEqual({image.key: image.flash_limit for image in size_trend.IMAGES if image.flash_limit},
                         {'h723-loader': int(re.search(r'<= ORIGIN\(FLASH_LOADER\) \+ (\d+)K', script)[1]) * 1024})
        helper = (ROOT / 'cmake/DriveLinkWarnings.cmake').read_text(encoding='utf-8')
        self.assertIn(f' -Wstack-usage={size_trend.FRAME_LIMIT} ', helper)

    def test_the_reserved_regions_are_filled_by_their_linker_script(self):
        self.assertEqual(size_trend.RESERVED, ('SHARED', 'SCRATCH_Y'))
        for name in ('app', 'boot'):
            script = (ROOT / f'aux_controller/targets/stm32f411/linker/{name}.ld').read_text(encoding='utf-8')
            self.assertIn('ASSERT(SIZEOF(.shared_block) == LENGTH(SHARED)', script)
        fixture = (ROOT / 'fixture/CMakeLists.txt').read_text(encoding='utf-8')
        self.assertIn('PICO_STACK_SIZE=0x1000', fixture)   # the whole of SCRATCH_Y, by the Pico SDK's script


# --- The issue ---------------------------------------------------------------

TODAY = datetime.date(2027, 3, 20)
LIMITS = {FLASH: 100_000, 'RAM': 50_000, FRAME: 1024}


def sizes(flash=40_000, ram=20_000, frame=500, function='void f()'):
    return {'values': {name: [used, LIMITS[name]] for name, used in ((FLASH, flash), ('RAM', ram), (FRAME, frame))},
            'frames': [[frame, function], [90, 'int main()']]}


def sha(number):
    return f'{number:08x}' + '0' * 32


def link(before, now, text=None):
    text = text or f'`{number_text(before)}...{number_text(now)}`'
    return f'[{text}](https://github.com/o/r/compare/{sha(before)}...{sha(now)})'


def number_text(number):
    return sha(number)[:8]


class FakeGitHub:
    repo = 'o/r'
    open_issue = GitHub.open_issue  # over the pages() below

    def __init__(self, body=None):
        self.body = body
        self.comments = []
        self.writes = []

    def pages(self, path, params):
        assert (path, params) == ('issues', {'labels': 'size-trend', 'state': 'open'})
        return [] if self.body is None else [{'number': 7, 'body': self.body}]

    def post(self, path, body):
        self.writes.append(('POST', path))
        if path == 'issues':
            assert body['labels'] == ['size-trend']
            self.body = body['body']
        else:
            self.comments.append(body['body'])
        return Response(201, {}, {'number': 7})

    def patch(self, path, body):
        self.writes.append(('PATCH', path))
        self.body = body['body']


@mock.patch.object(size_trend, 'IMAGES', (APP, ESP))
class IssueTest(unittest.TestCase):
    def setUp(self):
        self.github = FakeGitHub()
        self.number = 0

    def night(self, day, app=None, esp=None, errors=None, commit=None, run=None, post=True):
        """A run `day` days before TODAY; {} for an image that wasn't measured."""
        self.number += 1
        self.commit = commit or sha(self.number)
        measured = {key: entry for key, entry in (('app', sizes() if app is None else app), ('esp', sizes() if esp is None else esp))
                    if entry}
        self.github.writes.clear()
        with mock.patch('sys.stdout', io.StringIO()) as self.out:
            return size_trend.issue(self.github, (measured, errors or {}), run or self.number, self.commit,
                                    TODAY - datetime.timedelta(days=day), post)

    def row(self, image, value):
        [line] = re.findall(rf'^\| {image} \| {value} \|.*', self.github.body, re.MULTILINE)
        return [cell.strip() for cell in line.split('|')[3:-1]]

    def grew(self, value, *ranges):
        """App's cells since the last run, in 30 days and the mark, whose links are `ranges`."""
        cells = self.row('App', value)[3:]
        self.assertEqual(cells[2], '**grew:** ' + ', '.join(link(*found) for found in ranges) if ranges else '')
        return cells[:2]

    def state(self):
        return size_trend.read_state(self.github.body, TODAY)

    def test_the_first_run_opens_the_issue(self):
        self.assertEqual(self.night(0), 'opened issue 7')
        self.assertEqual(self.github.writes, [('POST', 'issues')])
        self.assertEqual(self.row('App', FLASH), ['40,000', '100,000', '40.0 %', '', '', ''])
        self.assertIn('| App | 500 | `void f()` |', self.github.body)
        self.assertIn('/actions/runs/1)', self.github.body)
        self.assertNotIn('/compare/', self.github.body)
        self.assertEqual(len(self.state().points), 1)

    def test_a_quiet_run_edits_it_without_a_comment(self):
        self.night(1)
        self.assertEqual(self.night(0, sizes(flash=40_100, ram=19_000)), 'updated issue 7')
        self.assertEqual(self.github.writes, [('PATCH', 'issues/7')])
        self.assertEqual(self.row('App', FLASH), ['40,100', '100,000', '40.1 %', '+100', '+100', ''])
        self.assertEqual(self.row('App', 'RAM')[3:], ['-1,000', '-1,000', ''])
        self.assertEqual(self.row('Esp', FLASH)[3:], ['0', '0', ''])
        self.assertIn(f'Changes since the run before: {link(1, 2)}.', self.github.body)

    def test_a_growth_over_the_step_gives_one_mark_and_one_comment(self):
        for value, over, below in ((FLASH, {'flash': 41_001}, {'flash': 41_000}), ('RAM', {'ram': 20_501}, {'ram': 20_500}),
                                   (FRAME, {'frame': 565}, {'frame': 564})):
            with self.subTest(value):
                self.github = FakeGitHub()
                self.night(2)
                self.night(1, sizes(**below))
                self.assertEqual((self.row('App', value)[-1], self.github.comments), ('', []))
                self.github = FakeGitHub()
                self.night(2)
                self.assertEqual(self.night(1, sizes(**over)), 'updated issue 7 with a comment')
                self.assertTrue(self.row('App', value)[-1].startswith(f'**grew:** {link(self.number - 1, self.number, "last run")}'))
                [comment] = self.github.comments
                self.assertIn('1 value grew by more than the step ([run](https://github.com/o/r/actions/runs/', comment)
                self.assertIn(f'- App, {value}: ', comment)
                self.assertNotIn('Esp', comment)

    def test_slow_growth_is_marked_after_30_days(self):
        for step in range(5):
            self.night(40 - 10 * step, sizes(flash=40_000 + 900 * step))
        # 30 days ago it was 40,900: the point before that doesn't count.
        self.assertEqual(self.row('App', FLASH)[3:], ['+900', '+2,700', ''])
        self.assertEqual(self.github.comments, [])
        self.night(0, sizes(flash=44_000))
        self.assertEqual(self.grew(FLASH, (2, 6, '30 days')), ['+400', '+3,100'])
        self.assertTrue(self.github.comments[0].endswith(
            f'- App, flash: 44,000 of 100,000 (44.0 %), +3,100 in 30 days ({link(2, 6)})\n'))
        self.assertEqual(len(self.github.comments), 1)

    def test_a_mark_that_stays_gets_no_second_comment(self):
        self.night(3)
        self.night(2, sizes(flash=45_000))
        self.night(1, sizes(flash=45_000))
        self.assertEqual(self.grew(FLASH, (1, 3, '30 days')), ['0', '+5,000'])
        self.night(0, sizes(flash=45_000), sizes(ram=30_000))
        self.assertEqual(len(self.github.comments), 2)
        self.assertIn('- Esp, RAM: 30,000 of 50,000 (60.0 %), +10,000 since the last run (', self.github.comments[1])
        self.assertNotIn('App', self.github.comments[1])

    def test_a_new_growth_of_a_marked_value_gets_its_own_comment(self):
        self.night(20)
        self.night(19, sizes(flash=45_000))
        self.night(10, sizes(flash=60_000, frame=600))
        self.night(9, sizes(flash=62_000, frame=600))   # grew on two nights in a row
        self.assertEqual(self.grew(FLASH, (3, 4, 'last run'), (1, 4, '30 days')), ['+2,000', '+22,000'])
        self.assertEqual(len(self.github.comments), 3)
        self.assertIn('2 values grew', self.github.comments[1])
        self.assertIn(f'- App, flash: 60,000 of 100,000 (60.0 %), +15,000 since the last run ({link(2, 3)})\n', self.github.comments[1])
        self.assertIn(f'- App, flash: 62,000 of 100,000 (62.0 %), +2,000 since the last run ({link(3, 4)})\n', self.github.comments[2])

    def test_the_links_have_the_commits_between_which_the_value_grew(self):
        self.night(4)
        self.night(3, esp={})
        self.night(2, esp={})
        self.night(1, esp=sizes(flash=45_000))
        self.assertIn(f'- Esp, flash: 45,000 of 100,000 (45.0 %), +5,000 since the last run ({link(1, 4)})', self.github.comments[0])
        self.assertIn(f'Changes since the run before: {link(3, 4)}.', self.github.body)
        self.night(0, {}, {})   # nothing was measured, so this commit has no point
        self.assertNotIn('Changes since the run before', self.github.body)

    def test_a_run_on_the_same_commit_adds_no_point_and_no_comment(self):
        self.night(2)
        self.night(1, sizes(flash=45_000), {})
        self.night(0, {}, sizes(ram=20_001), commit=self.commit)
        self.assertEqual(self.grew(FLASH, (1, 2, 'last run'), (1, 2, '30 days')), ['+5,000', '+5,000'])
        self.assertEqual(self.state().points[-1].date, TODAY - datetime.timedelta(days=1))
        self.assertEqual(self.row('Esp', 'RAM')[3], '+1')   # the image that the first run lacked
        self.assertEqual((len(self.state().points), len(self.github.comments)), (2, 1))

    def test_an_older_run_that_is_run_again_changes_nothing(self):
        self.night(1, run=50)
        self.assertEqual(self.night(0, run=49), 'a newer run has reported: nothing to do')
        self.assertEqual(self.github.writes, [])
        self.night(0, run=50, commit='a' * 40)
        self.assertEqual(self.github.writes, [('PATCH', 'issues/7')])

    def test_an_image_that_was_not_measured_keeps_its_values(self):
        self.night(2)
        self.night(1, sizes(flash=45_000))
        self.night(0, {}, errors={'app': 'app.elf: No such file'})
        self.assertIn('- App: app.elf: No such file (last measured on 2027-03-19)', self.github.body)
        self.assertEqual(self.row('App', FLASH)[:3], ['45,000', '100,000', '45.0 %'])
        self.assertEqual(self.grew(FLASH, (1, 2, 'last run'), (1, 2, '30 days')), ['+5,000', '+5,000'])
        self.assertEqual(len(self.github.comments), 1)
        self.night(0, {}, {})   # no job gave a result
        self.assertIn('- Esp: its job gave no result (last measured on 2027-03-20)', self.github.body)
        self.assertEqual(len(self.state().points), 3)

    def test_an_image_that_was_never_measured_is_named(self):
        self.night(0, {})
        self.assertIn('- App: its job gave no result (never measured)', self.github.body)
        self.assertNotIn('| App |', self.github.body)

    def test_a_broken_block_starts_a_new_history_and_says_so(self):
        self.night(1)
        good = self.github.body
        for body in ('', 'text', good.replace('"points":', '"dots":'), good.replace('"limits":', '"limit":'),
                     good.replace('2027-03-19",', '2027-03-99",'), good.replace('"RAM":50000', '"RAM":0'),
                     re.sub(r'(size-trend:state ).*( -->)', r'\1{"points":7}\2', good)):
            with self.subTest(body[-200:]):
                self.assertNotEqual(body, good)
                self.github = FakeGitHub(body)
                self.night(0, sizes(flash=90_000))
                self.assertIn('The history starts on 2027-03-20: the one before could not be read.', self.github.body)
                self.assertEqual((len(self.state().points), self.github.comments), (1, []))
        self.night(0)
        self.assertIn('The history starts on 2027-03-20', self.github.body)

    def test_the_history_keeps_35_days_and_then_one_point_per_month(self):
        for day in range(500, -1, -1):
            self.night(day, sizes(flash=40_000 + day))
        dates = [point.date for point in self.state().points]
        recent = [date for date in dates if (TODAY - date).days <= 35]
        self.assertEqual(len(recent), 36)
        self.assertEqual(recent, dates[-36:])
        older = dates[:-36]
        self.assertEqual(len({(date.year, date.month) for date in older}), len(older))
        self.assertEqual((older[0], older[-2], older[-1]), (datetime.date(2026, 3, 31), datetime.date(2027, 1, 31),
                                                            datetime.date(2027, 2, 12)))
        self.assertLess(len(self.github.body), 30_000)

    def test_the_last_two_values_stay_however_old(self):
        self.night(100)
        self.night(99, sizes(flash=40_500))
        self.night(0, sizes(flash=40_500), commit=self.commit)
        self.assertEqual(self.row('App', FLASH)[3], '+500')

    def test_the_oldest_points_go_when_the_text_is_too_long(self):
        for day in range(30, 0, -1):
            self.night(day)
        with mock.patch.object(size_trend, 'MAX_BODY', len(self.github.body) - 500):
            self.night(0)
            self.assertLessEqual(len(self.github.body), size_trend.MAX_BODY)
        dates = [point.date for point in self.state().points]
        self.assertLess(len(dates), 30)
        self.assertEqual(dates, [TODAY - datetime.timedelta(days=day) for day in range(len(dates) - 1, -1, -1)])

    def test_twelve_images_with_long_names_fit(self):
        images = [Image(f'image-{n}', f'Image {n}', f'{n}', 'x') for n in range(12)]
        entry = {'values': {name: [123_456, 9_999_999] for name in (FLASH, *(f'REGION_{n}' for n in range(6)), FRAME)},
                 'frames': [[1000 + n, 'f' * 500] for n in range(5)]}
        with mock.patch.object(size_trend, 'IMAGES', images):
            for day in [*range(400, 35, -30), *range(35, -1, -1)]:
                self.number += 1
                size_trend.issue(self.github, ({image.key: entry for image in images}, {}), self.number, f'{self.number:040x}',
                                 TODAY - datetime.timedelta(days=day), True)
            self.assertGreater(len(self.state().points), 45)
        self.assertLessEqual(len(self.github.body), 65_536)

    def test_a_function_name_can_not_break_the_table_or_the_block(self):
        name = 'T operator|(A) [with A = `x`; B = "--> {}"] --'
        self.night(1, sizes(function=name))
        self.assertIn("| App | 500 | `T operator\\|(A) [with A = 'x'; B = \"--> {}\"] --` |", self.github.body)
        self.assertEqual(self.github.body.count('-->'), 2)   # in the table and at the end of the block
        self.assertEqual(self.state().images['app']['frames'][0][1], name)

    def test_a_region_that_is_empty_is_left_out_until_it_is_used(self):
        self.night(1, sizes(ram=0))
        self.assertNotIn('| App | RAM |', self.github.body)
        self.night(0, sizes(ram=5_000))
        self.assertEqual(self.grew('RAM', (1, 2, 'last run'), (1, 2, '30 days')), ['+5,000', '+5,000'])

    def test_values_near_their_limit_are_listed(self):
        self.night(0, sizes(flash=90_001), sizes(flash=90_000))
        self.assertIn('Above 90 % of the limit: App flash (90.0 %).\n', self.github.body)
        full = sizes()
        full['values']['SHARED'] = [64, 64]
        self.night(0, full)
        self.assertIn('| App | SHARED | 64 | 64 | 100.0 % |', self.github.body)
        self.assertIn('Above 90 % of the limit: none.\n', self.github.body)   # its linker script reserves it whole

    def test_an_image_and_a_region_that_are_gone_leave_the_text(self):
        self.night(1)
        other = sizes()
        other['values']['NEW'] = other['values'].pop('RAM')
        with mock.patch.object(size_trend, 'IMAGES', (APP,)):
            self.night(0, other, {})
        self.assertEqual({column for point in self.state().points for column in point.values},
                         {('app', FLASH), ('app', FRAME), ('app', 'NEW')})
        self.assertNotIn('Esp', self.github.body)

    def test_without_post_it_only_prints(self):
        self.night(1)
        self.assertEqual(self.night(0, sizes(flash=45_000), post=False), 'not posted')
        self.assertEqual(self.github.writes, [])
        self.assertIn('| App | flash | 45,000 |', self.out.getvalue())
        self.assertIn('- App, flash: 45,000 of 100,000', self.out.getvalue())

    def test_the_command_reads_every_job_and_posts_only_when_told(self):
        with tempfile.TemporaryDirectory() as folder:
            for key in ('app', 'esp'):
                (Path(folder) / key).mkdir()
                (Path(folder) / key / 'sizes.json').write_text(json.dumps({'images': {key: sizes()}, 'errors': {}}))
            for arguments, writes in (([], 0), (['--post'], 1)):
                with mock.patch('sys.stdout', io.StringIO()), mock.patch('sys.stderr', io.StringIO()):
                    self.assertEqual(size_trend.main(['issue', folder, '--run', '5', '--commit', 'a' * 40, *arguments], self.github), 0)
                self.assertEqual(len(self.github.writes), writes)
        self.assertNotIn('Not measured', self.github.body)

    def test_a_refusal_fails_the_job(self):
        self.github.pages = mock.Mock(side_effect=Refused('not allowed', 403))
        with mock.patch('sys.stdout', io.StringIO()) as out:
            code = size_trend.main(['issue', 'none', '--run', '5', '--commit', 'a' * 40, '--post'], self.github)
        self.assertEqual((code, out.getvalue()), (1, '::error::not allowed\n'))


if __name__ == '__main__':
    unittest.main()
