"""tools/tidy.py, with canned databases and output: neither clang-tidy, a compiler nor a download is needed."""
from contextlib import redirect_stderr, redirect_stdout
import dataclasses
import hashlib
import io
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest
from unittest import mock
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import lint
import pinned_download
import tidy

RULE = 'bugprone-use-after-move'
ESP_IDF_ONLY = tidy.AREAS['firmware'].not_built
GCC_SAYS = """ignoring nonexistent directory "/none"
#include "..." search starts here:
#include <...> search starts here:
 /usr/include/c++/13
 /usr/lib/gcc/x86_64-linux-gnu/13/include
 /usr/include
End of search list.
"""


def database(build, *names, command='g++ -mthumb -c x.cpp'):
    return tidy.Database(build, {}, {name: {'directory': '/b', 'file': name, 'command': command} for name in names})


class Folder(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name).resolve()

    def line(self, name, line=7, rule=RULE, message="'x' used after it was moved", kind='warning'):
        return f'{self.root / name}:{line}:3: {kind}: {message} [{rule}]'


class FilesTest(Folder):
    def test_product_files_are_ours_and_compiled(self):
        names = ('firmware/components/core/src/a.cpp', 'aux_controller/common/src/b.cpp', 'protocol/src/c.cpp',
                 'hwcaps/src/d.c', 'protocol/include/x.hpp', 'firmware/components/core/CMakeLists.txt',
                 'firmware/test/native/tests/t.cpp', 'protocol/test/t.cpp', 'aux_controller/test/support/src/s.cpp',
                 'firmware/test/native/third_party/doctest/d.cpp', 'fixture/src/f.cpp', 'host/cli/main.cpp', 'vendor/x/v.c')
        self.assertEqual(tidy.product_files(names, 'firmware'), list(names[:4]))

    def test_a_file_belongs_to_one_area(self):
        names = ('host/agent/src/a.cpp', 'host/ros/drivelink_hardware/src/b.cpp', 'host/ros/drivelink_hardware/test/t.cpp',
                 'host/gui/tests/t.cpp', 'protocol/src/c.cpp', 'fixture/src/f.cpp', 'host/superbuild/build/x/g.cpp')
        self.assertEqual({area: tidy.product_files(names, area) for area in tidy.AREAS},
                         {'host': [names[0]], 'ros': [names[1]], 'firmware': [names[4]]})

    def test_headers_count_but_for_generated_and_vendored_ones(self):
        self.assertTrue(tidy.ours('protocol/include/drivelink/protocol/link.hpp'))
        for name in ('protocol/include/drivelink/protocol/gen/type_x.hpp', 'vendor/littlefs/lfs.h',
                     'build/tidy/h723/target/memory_map.hpp', 'firmware/test/native/shim/sdkconfig.h'):
            self.assertFalse(tidy.ours(name), name)

    def test_the_first_target_that_compiles_a_file_counts(self):
        entries = [{'directory': str(self.root / 'build/x'), 'file': file, 'command': command} for file, command in
                   ((str(self.root / 'protocol/src/a.cpp'), 'first'), ('../../protocol/src/a.cpp', 'second'),
                    (str(self.root.parent / 'elsewhere.cpp'), 'third'))]
        commands = tidy.read_database(self.root, json.dumps(entries))
        self.assertEqual({name: entry['command'] for name, entry in commands.items()}, {'protocol/src/a.cpp': 'first'})

    def test_a_file_is_analysed_in_the_first_build_that_has_it(self):
        one, two = database('one', 'a', 'b'), database('two', 'b', 'c')
        chosen, left = tidy.assign(['a', 'b', 'c', 'd'], [one, two])
        self.assertEqual([(name, used.build) for name, used in chosen], [('a', 'one'), ('b', 'one'), ('c', 'two')])
        self.assertEqual(left, ['d'])

    def test_a_build_that_is_not_needed_is_not_configured(self):
        def builds():
            yield database('one', 'a')
            raise AssertionError('configured')
        self.assertEqual(tidy.assign(['a'], builds())[1], [])

    def test_a_file_with_a_family_s_header_is_analysed_in_every_build_that_has_it(self):
        one, two, three = database('one', 'a', 'b'), database('two', 'a', 'b'), database('three', 'a')
        chosen, left = tidy.assign(['a', 'b'], [one, two, three], {'a'})
        self.assertEqual([(name, used.build) for name, used in chosen],
                         [('a', 'one'), ('b', 'one'), ('a', 'two'), ('a', 'three')])
        self.assertEqual(left, [])

    def test_the_files_that_include_a_family_s_header(self):
        texts = {'a.cpp': '#include "x_family.hpp"\n', 'b.cpp': '  #  include "sub/x_family.hpp"\n',
                 'c.cpp': '// #include "x_family.hpp"\n#include "x.hpp"\n', 'd.cpp': '#include <vector>\n'}
        for name, text in texts.items():
            (self.root / name).write_text(text, encoding='utf-8')
        names = [*texts, 'src/family/f4/x_family.hpp', 'src/family/f4/x.cpp', 'src/x.hpp']
        self.assertEqual(tidy.family_sources(self.root, list(texts), names), {'a.cpp', 'b.cpp'})

    def test_the_stm32_families_are_found(self):
        names = lint.listed_files(tidy.ROOT)
        found = tidy.family_sources(tidy.ROOT, tidy.product_files(names, 'firmware'), names)
        self.assertIn('firmware/platforms/stm32/gpio/src/gpio.cpp', found)
        headers = {Path(name).name for name in names if '/family/' in name and name.endswith('.hpp')}
        included = {Path(path).name for name in found for path in tidy.INCLUDE.findall((tidy.ROOT / name).read_text(encoding='utf-8'))}
        self.assertEqual(headers - included, set())     # one that only a header includes would be missed

    def test_cmake_gets_the_checkout_s_real_path(self):
        # A link in PWD would give a database whose files are all outside the checkout.
        step = mock.Mock(argv=['cmake', '-S', 'x'], env={'PWD': '/a/link', 'PATH': ''})
        folder = self.root / 'build/tidy/native'
        folder.mkdir(parents=True)
        (folder / 'compile_commands.json').write_text('[]', encoding='utf-8')
        with mock.patch.dict(tidy.BUILDS, native=lambda _folder: [step]), \
                mock.patch.object(tidy.subprocess, 'run', return_value=subprocess.CompletedProcess([], 0, b'')) as run:
            tidy.configure(self.root, Path('build/tidy'), 'native')
        self.assertEqual(run.call_args.kwargs['env']['PWD'], str(self.root))

    def test_a_product_file_that_no_build_has_is_an_error(self):
        idf = [f'{folder}x.cpp' for folder in ESP_IDF_ONLY]
        self.assertEqual(tidy.coverage_problems('firmware', idf, idf), [])
        for area, left, new in (('firmware', idf, 'protocol/src/new.cpp'), ('ros', [], 'host/ros/drivelink_hardware/src/new.cpp')):
            problem, = tidy.coverage_problems(area, [*left, new], [*left, new])
            self.assertTrue(problem.startswith(f'{new}: none of the builds compiles it. Add it to'), problem)

    def test_an_entry_of_the_esp_idf_list_that_matches_nothing_is_an_error(self):
        idf = [f'{folder}x.cpp' for folder in ESP_IDF_ONLY]
        for files, reason in ((idf[1:], 'has no product file'), (idf, 'compile all of its files')):
            problem, = tidy.coverage_problems('firmware', files, idf[1:])
            self.assertTrue(problem.startswith(ESP_IDF_ONLY[0]) and reason in problem, problem)


class OutputTest(Folder):
    def test_a_finding(self):
        finding, = tidy.parse(self.root, self.line('protocol/src/a.cpp'))
        self.assertEqual(str(finding), f"protocol/src/a.cpp:7: {RULE}: 'x' used after it was moved\n"
                         '    https://clang.llvm.org/extra/clang-tidy/checks/bugprone/use-after-move.html; '
                         'to suppress it: docs/development.md#suppressing-a-finding')

    def test_the_document_of_an_analyzer_rule(self):
        self.assertIn('/checks/clang-analyzer/security.PointerSub.html',
                      tidy.rule_document('clang-analyzer-security.PointerSub'))

    def test_a_finding_in_a_header_is_reported_once(self):
        header = 'firmware/components/x/src/../include/x.hpp'
        text = '\n'.join([self.line(header), '    7 |     f(x); // a: warning: b', '      |     ^',
                          f'{self.root / header}:5:1: note: move occurred here', self.line(header)])
        finding, = tidy.parse(self.root, text)
        self.assertEqual((finding.file, finding.line), ('firmware/components/x/include/x.hpp', 7))

    def test_vendored_and_system_headers_are_left_out(self):
        text = '\n'.join([self.line('vendor/x/a.h'), self.line('../outside.h'),
                          self.line('protocol/include/drivelink/protocol/gen/a.hpp')])
        self.assertEqual(tidy.parse(self.root, text), set())

    def test_a_line_that_cannot_be_read_is_an_error(self):
        for line in ('a.cpp: warning: something new', 'warning: no place [clang-diagnostic-x]', 'error: no place'):
            with self.subTest(line), self.assertRaisesRegex(tidy.TidyError, 'cannot read this line'):
                tidy.parse(self.root, line)

    def analyse(self, code, out='', err=''):
        done = subprocess.CompletedProcess([], code, out.encode(), err.encode())
        compilers = mock.Mock(**{'of.return_value': ('--extra-arg=-Wno-everything',)})
        with mock.patch.object(tidy.subprocess, 'run', return_value=done):
            return tidy.analyse(self.root, Path('clang-tidy'), compilers, self.root, 'protocol/src/a.cpp', database('native'))

    def test_a_file_that_does_not_compile_or_a_crash_is_an_error(self):
        broken = self.line('protocol/src/a.cpp', message="no member named 'y'", rule='clang-diagnostic-error', kind='error')
        for code, out, err, said in ((1, broken, '', "no member named 'y'"), (-11, '', 'Stack dump:', 'Stack dump')):
            with self.assertRaisesRegex(tidy.TidyError, r'protocol/src/a\.cpp \(native build\)') as raised:
                self.analyse(code, out, err)
            self.assertIn(said, str(raised.exception))
        self.assertEqual(len(self.analyse(0, self.line('protocol/src/a.cpp'))), 1)


class CompilerTest(unittest.TestCase):
    def test_the_flags_that_choose_the_headers(self):
        command = '/opt/arm/bin/arm-none-eabi-g++ -DA=\\"b\\" -mcpu=cortex-m7 -mthumb --specs=nano.specs -Os -o x.o -c x.cpp'
        self.assertEqual(tidy.compiler_flags(command),
                         ('/opt/arm/bin/arm-none-eabi-g++', ('-mcpu=cortex-m7', '-mthumb', '--specs=nano.specs')))
        with mock.patch.object(tidy.config, 'WINDOWS', True):
            self.assertEqual(tidy.compiler_flags(r'"C:\Arm GNU\g++.exe" -mthumb -c C:\x.cpp'),
                             (r'C:\Arm GNU\g++.exe', ('-mthumb',)))

    def arguments(self, says, triple):
        with mock.patch.object(tidy, 'ask', side_effect=[says, triple + '\n']):
            return tidy.Compilers(Path('/clang/include')).of('a.cpp', database('native', 'a.cpp'))

    def test_clang_reads_the_headers_of_the_build_s_gcc_but_its_own_built_in_ones(self):
        found = self.arguments(GCC_SAYS, 'x86_64-linux-gnu')
        self.assertEqual(found, ('--extra-arg-before=--target=x86_64-linux-gnu', '--extra-arg-before=-nostdinc',
                                 '--extra-arg-before=-nostdinc++', '--extra-arg=-isystem/usr/include/c++/13',
                                 '--extra-arg=-isystem/clang/include', '--extra-arg=-isystem/usr/include',
                                 '--extra-arg=-Wno-everything'))

    def test_the_folders_as_windows_prints_them(self):
        says = GCC_SAYS.replace('/usr/lib/gcc/x86_64-linux-gnu', 'C:/ucrt64/bin/../lib/gcc/x86_64-w64-mingw32')
        self.assertIn('--extra-arg=-isystem/clang/include', self.arguments(says.replace('\n', '\r\n'), 'x86_64-w64-mingw32'))

    def test_a_compiler_without_folders_is_an_error(self):
        with self.assertRaisesRegex(tidy.TidyError, 'did not print its include folders'):
            self.arguments('', 'arm-none-eabi')


class ProgramTest(Folder):
    def setUp(self):
        super().setUp()
        with zipfile.ZipFile(self.root / 'wheel', 'w') as wheel:
            wheel.writestr('clang_tidy/data/bin/clang-tidy', 'tool')
            wheel.writestr('clang_tidy/data/lib/clang/22/include/stddef.h', '')
        self.data = (self.root / 'wheel').read_bytes()

    def program(self, sha256, system='Linux', machine='x86_64'):
        pin = {'linux-x86_64': {'url': 'https://example.test/x.whl', 'sha256': sha256}}
        with mock.patch.object(tidy, 'pins', return_value=('1.2.3', pin)), \
                mock.patch.object(tidy.platform, 'system', return_value=system), \
                mock.patch.object(tidy.platform, 'machine', return_value=machine), redirect_stdout(io.StringIO()), \
                mock.patch.object(pinned_download, 'download',
                                  side_effect=lambda _url, target: target.write_bytes(self.data)) as download:
            return tidy.program(self.root), download.call_count

    def test_a_wrong_hash_unpacks_nothing(self):
        with self.assertRaisesRegex(pinned_download.DownloadError, r'not the one in tools/tidy\.json'):
            self.program('0' * 64)
        self.assertEqual(list((self.root / '.cache/drivelink/clang-tidy').iterdir()), [])

    def test_the_second_run_downloads_nothing(self):
        digest = hashlib.sha256(self.data).hexdigest()
        path, downloads = self.program(digest)
        self.assertEqual((path.read_bytes(), downloads), (b'tool', 1))
        self.assertEqual(tidy.own_headers(path), self.root / '.cache/drivelink/clang-tidy/1.2.3/clang_tidy/data/lib/clang/22/include')
        self.assertEqual(self.program(digest), (path, 0))

    def test_an_incomplete_folder_is_replaced(self):
        digest = hashlib.sha256(self.data).hexdigest()
        path, _ = self.program(digest)
        path.unlink()
        self.assertEqual(self.program(digest), (path, 1))
        self.assertEqual(path.read_bytes(), b'tool')
        self.assertEqual([item.name for item in (self.root / '.cache/drivelink/clang-tidy').iterdir()], ['1.2.3'])

    def test_a_platform_without_a_wheel_is_an_error(self):
        with self.assertRaisesRegex(tidy.TidyError, 'no clang-tidy for darwin-arm64, only for linux-x86_64'):
            self.program('', 'Darwin', 'arm64')

    def test_each_platform_has_a_pin(self):
        version, wheels = tidy.pins()
        self.assertEqual(sorted(wheels), ['linux-aarch64', 'linux-x86_64', 'windows-amd64'])
        for pin in wheels.values():
            self.assertRegex(pin['url'], rf'\Ahttps://files\.pythonhosted\.org/.*/clang_tidy-{re.escape(version)}-.*\.whl\Z')
            self.assertRegex(pin['sha256'], r'\A[0-9a-f]{64}\Z')


class RunTest(Folder):
    FILES = ('protocol/src/a.cpp', 'protocol/src/b.cpp', *(f'{folder}x.cpp' for folder in ESP_IDF_ONLY))
    HOST = ('host/cli/src/c.cpp', 'host/ros/drivelink_hardware/src/d.cpp')

    def main(self, *argv, answers=None, built=('protocol/src/a.cpp', 'protocol/src/b.cpp')):
        """(exit code, stdout, stderr, the files analysed); `answers` is {file: its findings or an exception}."""
        for name in (*self.FILES, *self.HOST):
            (self.root / name).parent.mkdir(parents=True, exist_ok=True)
            (self.root / name).touch()
        analysed, self.entries, self.folders = [], {}, set()

        def analyse(_root, _program, _compilers, folder, name, used):
            analysed.append(name)
            self.folders.add(folder)
            text = (folder / used.build / 'compile_commands.json').read_text(encoding='utf-8')
            self.entries[used.build] = [entry['file'] for entry in json.loads(text)]
            answer = (answers or {}).get(name, set())
            if isinstance(answer, Exception):
                raise answer
            return answer
        out, err = io.StringIO(), io.StringIO()
        with mock.patch.multiple(tidy, listed_files=mock.Mock(return_value=[*self.FILES, *self.HOST]), analyse=analyse,
                                 configure=lambda _root, _out, build: database(build, *built), program=mock.DEFAULT,
                                 own_headers=mock.DEFAULT, check_rules=mock.DEFAULT), \
                redirect_stdout(out), redirect_stderr(err):
            code = tidy.main([str(self.root / arg) if '/' in arg and not Path(arg).is_absolute() else arg for arg in argv], self.root)
        return code, out.getvalue(), err.getvalue(), sorted(analysed)

    def findings(self, name, rule=RULE, message='bad'):
        return {tidy.Finding(name, 3, rule, message)}

    def test_every_product_file_is_analysed_once(self):
        code, out, err, analysed = self.main()
        self.assertEqual((code, err, analysed), (0, '', list(self.FILES[:2])))
        self.assertIn('clang-tidy: no findings in 2 files', out)
        self.assertEqual(self.entries, {'native': list(self.FILES[:2])})

    def test_each_run_has_databases_of_its_own(self):
        # Another run would else replace them, and clang-tidy guesses the flags of a file without an entry.
        self.main()
        first, = self.folders
        self.main('protocol/src/b.cpp')
        second, = self.folders
        self.assertNotEqual(first, second)
        self.assertFalse(first.exists() or second.exists())

    def test_a_finding_of_a_shared_header_is_printed_once_and_fails(self):
        shared = self.findings('protocol/include/x.hpp')
        code, out, _, _ = self.main(answers={'protocol/src/a.cpp': shared, 'protocol/src/b.cpp': shared})
        self.assertEqual((code, out.count(f'protocol/include/x.hpp:3: {RULE}: bad')), (1, 1))

    def complexity(self, name):
        answers = {name: self.findings(name, tidy.COMPLEXITY, "function 'f' has 80")}
        return self.main(name, answers=answers, built=(name,))[:2]

    def test_complexity_is_only_reported_where_it_is_not_split_yet(self):
        with mock.patch.object(tidy, 'NOT_SPLIT_YET', ('protocol/',)):
            code, out = self.complexity('protocol/src/a.cpp')
        self.assertEqual(code, 0)
        self.assertIn("    protocol/src/a.cpp:3: function 'f' has 80", out)
        self.assertIn('no findings', out)

    def test_complexity_fails_everywhere_else(self):
        self.assertEqual(tidy.NOT_SPLIT_YET, ())
        for name in ('protocol/src/a.cpp', 'host/cli/src/c.cpp'):
            code, out = self.complexity(name)
            self.assertEqual(code, 1)
            self.assertIn(f"{name}:3: {tidy.COMPLEXITY}: function 'f' has 80", out)
            self.assertNotIn('fail nothing yet', out)

    def test_the_folders_not_split_yet_are_folders_that_are_analysed(self):
        for folder in tidy.NOT_SPLIT_YET:
            self.assertTrue((tidy.ROOT / folder).is_dir() and tidy.ours(folder + 'x.cpp'), folder)

    def test_a_file_that_fails_does_not_hide_the_others(self):
        answers = {'protocol/src/a.cpp': tidy.TidyError('a.cpp does not compile'),
                   'protocol/src/b.cpp': self.findings('protocol/src/b.cpp')}
        code, out, err, _ = self.main(answers=answers)
        self.assertEqual(code, 2)
        self.assertIn('a.cpp does not compile', err)
        self.assertIn('protocol/src/b.cpp:3', out)

    def test_a_file_that_no_build_has_fails_the_run(self):
        code, _, err, _ = self.main(built=('protocol/src/a.cpp',))
        self.assertEqual((code, 'protocol/src/b.cpp: none of the builds' in err), (2, True))

    def test_only_the_files_named(self):
        self.assertEqual(self.main('protocol/src/b.cpp')[3], ['protocol/src/b.cpp'])
        for name, said in ((self.FILES[-1], 'only ESP-IDF builds'), ('protocol/src', 'not a product source file'),
                           ('protocol/src/none.cpp', 'does not exist')):
            code, _, err, analysed = self.main(name)
            self.assertEqual((code, said in err, analysed), (2, True, []), err)

    def test_an_area_is_analysed_alone(self):
        for area, name in zip(('host', 'ros'), self.HOST, strict=True):
            areas = {**tidy.AREAS, area: dataclasses.replace(tidy.AREAS[area], not_built=())}   # Windows has no agent
            with mock.patch.object(tidy, 'AREAS', areas):
                self.assertEqual(self.main('--area', area, built=(name,)), (0, mock.ANY, '', [name]))

    def test_the_files_named_choose_their_areas(self):
        code, _, err, analysed = self.main('protocol/src/a.cpp', *self.HOST, built=('protocol/src/a.cpp', *self.HOST))
        self.assertEqual((code, err, analysed), (0, '', sorted(('protocol/src/a.cpp', *self.HOST))))

    def test_a_list_of_files_takes_the_place_of_git(self):
        listing = self.root / 'files.txt'
        listing.write_text('protocol/src/b.cpp\n' + ''.join(f'{folder}x.cpp\n' for folder in ESP_IDF_ONLY), encoding='utf-8')
        self.assertEqual(self.main('--list', str(listing))[3], ['protocol/src/b.cpp'])

    def test_the_largest_files_go_first(self):
        # The last files then end together, and none keeps one processor busy at the end.
        self.main()
        (self.root / 'protocol/src/b.cpp').write_text('// large', encoding='utf-8')
        self.main()
        self.assertEqual(self.entries['native'], ['protocol/src/b.cpp', 'protocol/src/a.cpp'])

    def test_an_unknown_rule_is_an_error(self):
        said = b"command-line option '-config': warning: unknown check 'bugprone-x' [-verify-config]"
        with mock.patch.object(tidy.subprocess, 'run', return_value=subprocess.CompletedProcess([], 1, said)), \
                self.assertRaisesRegex(tidy.TidyError, 'unknown check'):
            tidy.check_rules(self.root, Path('clang-tidy'))


if __name__ == '__main__':
    unittest.main()
