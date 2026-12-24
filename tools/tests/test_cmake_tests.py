"""Which programs a test needs, from the files CMake writes for Ninja and CTest."""
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import cmake_tests

NINJA = '''
build CMakeFiles/unit.dir/test_a.cpp.obj: CXX_COMPILER__unit_unscanned_ {source}/test_a.cpp || order_unit
  FLAGS = -Wall
build CMakeFiles/unit.dir/gone.cpp.obj: CXX_COMPILER__unit_unscanned_ {source}/gone.cpp || order_unit
build CMakeFiles/driver.dir/test_b.cpp.obj: CXX_COMPILER__driver_unscanned_ {source}/test_b.cpp | generated.h || order_driver
build libx.a: CXX_STATIC_LIBRARY_LINKER__x_ CMakeFiles/x.dir/x.cpp.obj
build unit.exe: CXX_EXECUTABLE_LINKER__unit_ CMakeFiles/unit.dir/test_a.cpp.obj CMakeFiles/unit.dir/gone.cpp.obj | libx.a || libx.a
build sub/driver: CXX_EXECUTABLE_LINKER__driver_ CMakeFiles/driver.dir/test_b.cpp.obj | libx.a || libx.a
'''
CASES_A = '''
TEST_CASE("Link: START switches at once, growing past "
          "the empty transfer") {}
TEST_CASE("says \\"no\\"" * doctest::timeout(1)) {}
// TEST_CASE("commented out") {}
'''
CASES_B = 'TEST_CASE_FIXTURE(Fixture, "driver: opens, then closes") {}\nTEST_CASE("Link: shared name") {}\n'


class BuildFolder(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name).resolve()
        source = self.root / 'a source'
        source.mkdir()
        (source / 'test_a.cpp').write_text(CASES_A, encoding='utf-8')
        (source / 'test_b.cpp').write_text(CASES_B, encoding='utf-8')
        escaped = source.as_posix().replace(':', '$:').replace(' ', '$ ')
        (self.root / 'build.ninja').write_text(NINJA.format(source=escaped), encoding='utf-8')


class NativeTest(BuildFolder):
    def test_programs_have_the_sources_built_into_them(self):
        found = cmake_tests.programs(self.root)
        self.assertEqual({name: [path.name for path in paths] for name, paths in found.items()},
                         {'unit.exe': ['test_a.cpp', 'gone.cpp'], 'sub/driver': ['test_b.cpp']})
        self.assertTrue(found['unit.exe'][0].is_file())  # `$:` and `$ ` are read back

    def test_case_names_are_the_ones_doctest_shows(self):
        self.assertEqual(cmake_tests.case_names(CASES_A),
                         ['Link: START switches at once, growing past the empty transfer', 'says "no"'])
        self.assertEqual(cmake_tests.case_names(CASES_B), ['driver: opens, then closes', 'Link: shared name'])

    def test_a_name_picks_its_programs(self):
        for wanted, expected in (('once, GROWING past the', ['unit.exe']), ('then closes', ['sub/driver']),
                                 ('link:', ['unit.exe', 'sub/driver']), ('Link: shared*', ['sub/driver']),
                                 ('shared*', []), ('commented out', []), ('nothing', [])):
            with self.subTest(wanted=wanted):
                self.assertEqual(cmake_tests.programs_with(self.root, wanted), expected)

    def test_the_filter_keeps_commas_in_a_name(self):
        self.assertEqual(cmake_tests.doctest_filter('a, b'), '-tc=*a\\, b*')
        self.assertEqual(cmake_tests.doctest_filter('a\\b*'), '-tc=a\\\\b*')

    def test_the_count_is_read_from_doctest(self):
        self.assertEqual(cmake_tests.case_count('[doctest] unskipped test cases passing the current filters: 12\n'), 12)
        self.assertEqual(cmake_tests.case_count('unknown output'), 0)


class CtestTest(BuildFolder):
    def setUp(self):
        super().setUp()
        root = self.root.as_posix()
        (self.root / 'sub').mkdir()
        (self.root / 'sub/CTestTestfile.cmake').write_text(
            f'add_test([=[both]=] "python" "run me.py" "--cli" "{root}/sub/driver" "--unit" "{root}/unit.exe")\n'
            f'set_tests_properties([=[both]=] PROPERTIES  TIMEOUT "9")\nadd_test(script "python" "x.py")\n',
            encoding='utf-8')
        (self.root / 'CTestTestfile.cmake').write_text(
            f'subdirs("sub")\nadd_test([=[unit]=] "{root}/unit.exe")\n', encoding='utf-8')

    def test_commands_of_every_folder(self):
        commands = cmake_tests.ctest_commands(self.root)
        self.assertEqual(set(commands), {'unit', 'both', 'script'})
        self.assertEqual(commands['both'][:3], ['python', 'run me.py', '--cli'])

    def test_programs_a_test_runs_or_is_given(self):
        for names, expected in ((['unit'], ['unit.exe']), (['both'], ['unit.exe', 'sub/driver']),
                                (['script'], [])):
            with self.subTest(names=names):
                self.assertEqual(cmake_tests.programs_of(self.root, names), expected)
        with self.assertRaisesRegex(LookupError, 'unknown'):
            cmake_tests.programs_of(self.root, ['unit', 'unknown'])

    def test_names_come_from_ctests_listing(self):
        self.assertEqual(cmake_tests.ctest_names('{"tests": [{"name": "a"}, {"name": "b", "command": []}]}'), ['a', 'b'])


if __name__ == '__main__':
    unittest.main()
