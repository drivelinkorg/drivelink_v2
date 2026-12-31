"""Which changed paths need no hardware test (simulation/D-24, simulation/D-91, simulation/D-93), over a small made-up tree."""
import unittest
from unittest.mock import patch

from runner_fakes import real_cases  # first: it puts tools/ on the path
from hilrun import areas, changed, free, uses
from hilrun.cmake_names import BuildFile, commands

AREAS = '''
ignored = ["*.md"]
[startup]
esp32s3 = "HIL-CORE-SMOKE"
h723 = "HIL-H723-CDC"
[[area]]
name = "Safety"
about = "s"
cases = ["HIL-SAFETY"]
safety = true
portable = ["protocol/defs/diag_codes.yaml", "protocol/include/drivelink/protocol/gen/diag_codes.hpp", "firmware/components/core/src/safety.cpp"]
platform = ["firmware/targets/stm32h723/", "firmware/platforms/stm32/core_os/src/watchdog.cpp"]
[[area]]
name = "IMU"
about = "i"
cases = ["HIL-IMU-MISSING"]
free = { since = 2026-12-30, pr = 594, proofs = ["tools/faults/catalog/imu.yaml"] }
portable = ["firmware/components/imu/", "vendor/fusion/"]
platform = ["firmware/components/imu/backend/"]
[[area]]
name = "Wire"
about = "w"
cases = ["HIL-PROTOCOL"]
free = { since = 2026-12-30, pr = 594, proofs = ["tools/faults/catalog/wire.yaml"] }
portable = ["protocol/"]
[[area]]
name = "Motor"
about = "m"
cases = ["HIL-MOTOR-MOCK"]
portable = ["firmware/components/motor/", "firmware/components/catalog/"]
[[area]]
name = "OS"
about = "o"
cases = ["HIL-CLOCK"]
platform = ["vendor/freertos_kernel/"]
'''
IMU, MOTOR = 'firmware/components/imu/', 'firmware/components/motor/'
CATALOG, H723 = 'firmware/components/catalog/CMakeLists.txt', 'firmware/targets/stm32h723/CMakeLists.txt'
CODES = '''
sources: {core: 4, motor: 16}
codes:
  - {source: core, code: 1, name: Stalled, severity: error, kind: latched, disarms: true, description: "A"}
  - {source: motor, code: 1, name: Late, severity: warning, kind: counter, description: "B"}
  - {source: actuator_mock, code: 2, name: Fault, severity: error, kind: latched, blocks_arm: true, description: "M"}
'''
HEADER = '''
enum class Source : uint8_t {
    Core = 0x04,
    Motor = 0x10,
};
enum class Severity : uint8_t {
    Error = 1,
};
enum class CodeKind : uint8_t {
    Latched = 2,
};
struct Code {
    bool blocks_arm = false;
    bool disarms = false;
};
/// A
inline constexpr Code kStalled{0, Source::Core, 0x0001, Severity::Error, CodeKind::Latched, true, "Stalled", false, true};
/// B
inline constexpr Code kLate{1, Source::Motor, 0x0001, Severity::Warning, CodeKind::Counter, false, "Late", false, false};
'''
FILES = {
    free.TABLE: AREAS,
    free.CODES: CODES,
    free.CODES_HEADER: HEADER,
    IMU + 'src/imu.cpp': '', IMU + 'src/filter.cpp': '', IMU + 'include/imu.hpp': '', IMU + 'README.md': '',
    IMU + 'CMakeLists.txt': '''
get_filename_component(_fusion "${CMAKE_CURRENT_LIST_DIR}/../../../vendor/fusion" ABSOLUTE)
set(imu_sources "src/imu.cpp" "${_fusion}/Ahrs.c")
if(ESP_PLATFORM)
    idf_component_register(SRCS ${imu_sources} INCLUDE_DIRS "include" REQUIRES core)
else()
    add_library(drivelink_imu STATIC ${imu_sources})
    add_library(drivelink::imu ALIAS drivelink_imu)
endif()
''',
    'vendor/fusion/Ahrs.c': '',
    'vendor/freertos_kernel/tasks.c': '',
    MOTOR + 'src/motor.cpp': '', MOTOR + 'CMakeLists.txt': 'add_library(drivelink_motor STATIC "src/motor.cpp")\n',
    CATALOG: '''
if(ESP_PLATFORM)
    idf_component_register(SRCS "src/types.cpp" INCLUDE_DIRS "include" REQUIRES core PRIV_REQUIRES motor imu)
else()
    add_library(drivelink_catalog STATIC "src/types.cpp")
    target_link_libraries(drivelink_catalog PUBLIC drivelink_core PRIVATE drivelink_motor drivelink_imu)
endif()
''',
    'firmware/components/core/src/safety.cpp': '',
    'firmware/platforms/stm32/core_os/src/watchdog.cpp': '',
    H723: '''
get_filename_component(ROOT_DIR "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
set(_components "${ROOT_DIR}/firmware/components")
add_compile_options(-Os)
add_subdirectory("${_components}/imu" "${CMAKE_CURRENT_BINARY_DIR}/imu")
add_library(modules STATIC
    "${_components}/imu/src/imu.cpp"   # the IMU
    "${_components}/motor/src/motor.cpp"
)
add_executable(app "${ROOT_DIR}/firmware/platforms/stm32/core_os/src/watchdog.cpp" "${_components}/core/src/safety.cpp")
target_link_libraries(app PRIVATE modules drivelink_imu)
''',
}


class FakeTree:
    def __init__(self, files):
        self.contents = {path: text for path, text in files.items() if text is not None}
        self.files = set(self.contents)

    def read(self, path):
        return self.contents.get(path)


def judge(head=(), base=(), tip=None):
    """The judge of a change: `base` and `head` hold what differs from FILES, None for no file."""
    before, after = {**FILES, **dict(base)}, {**FILES, **dict(base), **dict(head)}
    return free.Judge(FakeTree(before), FakeTree(after), tip and FakeTree({**FILES, **tip}))


def edited(path, *pairs):
    text = FILES[path]
    for old, new in pairs:
        assert text.count(old) == 1, old
        text = text.replace(old, new)
    return {path: text}


class PathTests(unittest.TestCase):
    def why(self, path, head=None, base=()):
        return judge({path: 'changed'} if head is None else head, base).why(path)

    def test_portable_code_of_a_free_area_is_free(self):
        for path in (IMU + 'src/imu.cpp', IMU + 'include/imu.hpp', IMU + 'src/new.cpp', 'vendor/fusion/Ahrs.c'):
            self.assertEqual(self.why(path), 'portable code of IMU')
        self.assertEqual(self.why('protocol/defs/imu.yaml'), 'portable code of Wire')
        self.assertEqual(self.why(IMU + 'src/imu.cpp', {IMU + 'src/imu.cpp': None}), 'portable code of IMU')

    def test_these_keep_the_run(self):
        for path in ('firmware/components/core/src/safety.cpp', IMU + 'backend/x.cpp', IMU + 'Kconfig', IMU + 'idf_component.yml',
                     IMU + 'sdkconfig.defaults', IMU + 'src/start.S', MOTOR + 'src/motor.cpp', 'vendor/freertos_kernel/tasks.c',
                     'firmware/components/new/src/x.cpp', 'firmware/new.txt', 'cmake/DriveLinkWarnings.cmake'):
            with self.subTest(path):
                self.assertIsNone(self.why(path))

    def test_a_change_cant_free_its_own_code(self):
        path, bench = IMU + 'src/imu.cpp', AREAS.replace('free = {', '# {')
        self.assertIsNone(judge({path: 'x', free.TABLE: AREAS}, {free.TABLE: bench}).why(path))
        self.assertIsNone(judge({path: 'x', free.TABLE: bench}).why(path))
        # One area goes back while another stays free.
        back = AREAS.replace('free = {', '# {', 1)
        self.assertIsNone(judge({path: 'x', free.TABLE: back}).why(path))
        self.assertIsNotNone(judge({free.TABLE: back}).why('protocol/defs/imu.yaml'))

    def test_an_area_that_went_back_on_the_base_branch_is_no_longer_free(self):
        path = IMU + 'src/imu.cpp'
        self.assertIsNotNone(judge({path: 'x'}, tip={path: 'y'}).why(path))
        self.assertIsNone(judge({path: 'x'}, tip={free.TABLE: AREAS.replace('free = {', '# {', 1)}).why(path))
        self.assertIsNone(judge({path: 'x'}, tip={free.TABLE: AREAS.replace('free = {', '# {')}).why(path))

    def test_a_table_that_cant_be_read_frees_nothing_and_says_so(self):
        found = judge(base={free.TABLE: 'suites = 1'}, head={free.TABLE: AREAS})
        self.assertIsNone(found.why(IMU + 'src/imu.cpp'))
        self.assertIn('the area table of the base can\'t be read', found.notes[0])


class CodeTests(unittest.TestCase):
    def why(self, *pairs, path=free.CODES, **more):
        return judge({**edited(free.CODES, *pairs), **more}).why(path)

    def test_a_code_that_stops_nothing_is_wire_code(self):
        for pairs in ((('"A"', '"C"'),), (('"B"', '"C"'),), (('kind: counter', 'kind: latched'),),
                      (('codes:', 'codes:\n  - {source: core, code: 2, name: New, severity: error, kind: record, description: x}'),)):
            self.assertIn('Wire, and no code that disarms', self.why(*pairs))
            self.assertIn('Wire, and no code that disarms', self.why(*pairs, path=free.CODES_HEADER))

    def test_a_changed_flag_keeps_the_run(self):
        for pairs in ((('disarms: true, ', ''),), (('disarms: true', 'blocks_arm: true'),),
                      (('kind: counter', 'kind: latched, disarms: true'),), (('kind: latched, disarms', 'kind: record, disarms'),),
                      (('core: 4', 'core: 5'),), (('name: Stalled', 'retired: true, name: Stalled'),),
                      (('code: 1, name: Stalled', 'code: 3, name: Stalled'),), (('codes:', 'codes'),)):
            with self.subTest(pairs):
                self.assertIsNone(self.why(*pairs))
                self.assertIsNone(self.why(*pairs, path=free.CODES_HEADER))

    def test_the_header_counts_too(self):
        """It is what the firmware gets, so a changed generator can't hide anything."""
        late = 'inline constexpr Code kLate{1, Source::Motor'
        for old, new in (('/// B', '/// C'), (late, late.replace('1', '7')), ('kStalled{0', 'kStalled{4'),
                         ('Motor = 0x10', 'Motor = 0x11'),
                         (late, late.replace('kLate{1', 'kNew{2') + ', 0x0002, Severity::Error, CodeKind::Record, false, "New", '
                          'false, false};\n' + late)):
            with self.subTest(new):
                self.assertIsNotNone(judge(edited(free.CODES_HEADER, (old, new))).why(free.CODES_HEADER))
        for old, new in (('"Stalled", false, true', '"Stalled", true, false'), ('"Late", false, false', '"Late", false, true'),
                         ('    bool blocks_arm = false;\n    bool disarms = false;', '    bool disarms = false;\n    bool blocks_arm = false;'),
                         ('Core = 0x04', 'Core = 0x05'), ('Error = 1', 'Error = 2'), ('kLate{1, ', 'kLate{'),
                         ('0x0001, Severity::Error', '0x0009, Severity::Error')):
            with self.subTest(new):
                for path in (free.CODES, free.CODES_HEADER):
                    self.assertIsNone(judge(edited(free.CODES_HEADER, (old, new))).why(path))
        self.assertIsNone(judge({free.CODES_HEADER: None}).why(free.CODES_HEADER))


class BuildFileTests(unittest.TestCase):
    def why(self, path, *pairs, head=(), base=()):
        return judge({**edited(path, *pairs), **dict(head)}, base).why(path)

    def assert_names(self, *args, **more):
        self.assertEqual(self.why(*args, **more), 'only names of free code changed')

    def test_names_of_free_code(self):
        self.assert_names(CATALOG, (' motor imu)', ' motor)'), (' drivelink_motor drivelink_imu)', ' drivelink_motor)'))
        self.assert_names(CATALOG, ('drivelink_imu)', 'drivelink::imu)'))
        self.assert_names(H723, ('    "${_components}/imu/src/imu.cpp"   # the IMU\n', ''))
        self.assert_names(H723, ('imu/src/imu.cpp"', 'imu/src/imu.cpp" "${_components}/imu/src/filter.cpp"'))
        self.assert_names(H723, ('add_subdirectory("${_components}/imu" "${CMAKE_CURRENT_BINARY_DIR}/imu")\n', ''),
                          (' drivelink_imu)', ')'))
        self.assert_names(IMU + 'CMakeLists.txt', ('"src/imu.cpp"', '"src/imu.cpp" "src/filter.cpp"'))
        self.assert_names(H723, ('# the IMU', '# the other'))

    def test_a_removed_file_and_its_name(self):
        self.assert_names(IMU + 'CMakeLists.txt', ('"src/imu.cpp" ', ''), head={IMU + 'src/imu.cpp': None})

    def test_everything_else_keeps_the_run(self):
        imu = IMU + 'CMakeLists.txt'
        for path, *pairs in (
                (H723, ('"${ROOT_DIR}/firmware/platforms/stm32/core_os/src/watchdog.cpp" ', '')),
                (H723, (' "${_components}/core/src/safety.cpp"', '')),
                (H723, ('    "${_components}/motor/src/motor.cpp"\n', '')),
                (H723, ('-Os', '-O2')),
                (H723, ('modules drivelink_imu', 'drivelink_imu -Wl,--gc-sections modules')),
                (H723, ('modules drivelink_imu', 'modules drivelink_imu m')),
                (H723, ('"${CMAKE_CURRENT_BINARY_DIR}/imu")', '"${CMAKE_CURRENT_BINARY_DIR}/imu" EXCLUDE_FROM_ALL)')),
                (H723, ('imu/src/imu.cpp"', 'imu/src/missing.cpp"')),
                (H723, ('imu/src/imu.cpp"', 'imu/src/imu.cpp" "${UNKNOWN}/imu.cpp"')),
                (H723, ('firmware/components"', 'firmware/other"')),
                (H723, ('add_compile_options(-Os)', 'add_compile_options(-Os)\nadd_compile_definitions(X=1)')),
                # A safety name that moves past another one.
                (H723, ('"${ROOT_DIR}/firmware/platforms/stm32/core_os/src/watchdog.cpp" "${_components}/core/src/safety.cpp"',
                        '"${_components}/core/src/safety.cpp" "${ROOT_DIR}/firmware/platforms/stm32/core_os/src/watchdog.cpp"')),
                (CATALOG, (' motor imu)', ' imu)')),
                (CATALOG, ('PRIVATE drivelink_motor', 'PUBLIC drivelink_motor')),
                (CATALOG, ('INCLUDE_DIRS "include"', 'INCLUDE_DIRS "include" "src/imu.hpp"')),
                (CATALOG, ('endif()', '')),
                (CATALOG, ('endif()', 'endif() "')),
                (imu, ('"src/imu.cpp"', '"src/imu.cpp" "$<$<CONFIG:Debug>:src/filter.cpp>"')),
                (imu, ('"src/imu.cpp"', '"src/imu.cpp;src/filter.cpp"')),
                (imu, ('set(imu_sources', 'set(IMU_FAST 1)\nset(imu_sources'))):
            with self.subTest(path=path, pairs=pairs):
                self.assertIsNone(self.why(path, *pairs))

    def test_a_name_that_moved_keeps_the_run(self):
        folder = 'add_subdirectory("${_components}/imu" "${CMAKE_CURRENT_BINARY_DIR}/imu")\n'
        for path, *pairs in (
                (H723, ('add_compile_options(-Os)\n' + folder, folder + 'add_compile_options(-Os)\n')),
                (CATALOG, ('PUBLIC drivelink_core PRIVATE drivelink_motor drivelink_imu)', 'PUBLIC drivelink_core drivelink_imu PRIVATE drivelink_motor)')),
                (CATALOG, ('PUBLIC drivelink_core PRIVATE drivelink_motor drivelink_imu)', 'PUBLIC drivelink_core drivelink::imu PRIVATE drivelink_motor)')),
                (IMU + 'CMakeLists.txt', ('"src/imu.cpp" "${_fusion}/Ahrs.c"', '"${_fusion}/Ahrs.c" "src/imu.cpp"'))):
            with self.subTest(pairs=pairs):
                self.assertIsNone(self.why(path, *pairs))

    def test_nothing_is_added_to_a_loader_or_to_a_safety_component(self):
        loader = {'firmware/targets/stm32h723/bootloader/main.cpp': ''}
        text = FILES[H723] + 'set(more bootloader/main.cpp)\nadd_executable(loader ${more})\ntarget_link_libraries(loader PRIVATE x)\n'
        base = {**loader, H723: text.replace('${more}', 'bootloader/main.cpp ${more}').replace('set(more bootloader/main.cpp', 'set(more a.cpp')}
        for old, new in (('PRIVATE x', 'PRIVATE x drivelink_imu'), ('add_executable(loader', 'add_executable(loader "${_components}/imu/src/imu.cpp"'),
                         ('set(more', 'set(more "${_components}/imu/src/imu.cpp"')):
            with self.subTest(new):
                self.assertIsNone(judge({H723: base[H723].replace(old, new)}, base).why(H723))
        path = 'firmware/platforms/stm32/iwdg/CMakeLists.txt'
        table = AREAS.replace('platform = ["firmware/targets', 'platform = ["firmware/platforms/stm32/iwdg/", "firmware/targets')
        base = {free.TABLE: table, path: 'add_library(iwdg STATIC iwdg.cpp)\ntarget_link_libraries(iwdg PUBLIC y)\n'}
        self.assertIsNone(judge({path: base[path].replace('PUBLIC y', 'PUBLIC y drivelink_imu')}, base).why(path))

    def test_a_new_or_deleted_build_file_keeps_the_run(self):
        path = IMU + 'CMakeLists.txt'
        self.assertIsNone(judge({path: FILES[path]}, {path: None}).why(path))
        self.assertIsNone(judge({path: None}).why(path))
        self.assertIsNone(judge({'fixture/CMakeLists.txt': ''}, {'fixture/CMakeLists.txt': '# x'}).why('fixture/CMakeLists.txt'))

    def test_a_component_is_free_only_with_all_its_code(self):
        gone = ((' motor imu)', ' motor)'), (' drivelink_motor drivelink_imu)', ' drivelink_motor)'))
        for extra in ({IMU + 'backend/x.cpp': ''}, {IMU + 'Kconfig': ''},
                      edited(IMU + 'CMakeLists.txt', ('"src/imu.cpp"', '"src/imu.cpp" "../motor/src/motor.cpp"')),
                      edited(IMU + 'CMakeLists.txt', ('"src/imu.cpp"', '"src/imu.cpp" "${WHERE}/x.cpp"')),
                      # Sources that the reader can't see.
                      edited(IMU + 'CMakeLists.txt', ('if(ESP', 'list(APPEND imu_sources "../motor/src/motor.cpp")\nif(ESP')),
                      edited(IMU + 'CMakeLists.txt', ('SRCS ${imu_sources}', 'SRCS ${imu_sources} ${more}')),
                      edited(IMU + 'CMakeLists.txt', ('SRCS ${imu_sources}', 'SRC_DIRS ../motor SRCS ${imu_sources}')),
                      {'firmware/platforms/esp_idf/imu/CMakeLists.txt': 'add_library(drivelink_imu STATIC "x.cpp")'}):
            with self.subTest(extra):
                self.assertIsNone(self.why(CATALOG, *gone, base=extra))
        self.assert_names(CATALOG, *gone)

    def test_a_list_that_has_another_use_holds_no_names(self):
        path = IMU + 'CMakeLists.txt'
        base = {path: FILES[path] + 'target_compile_definitions(drivelink_imu PRIVATE ${imu_sources})\n'}
        head = {path: base[path].replace('"src/imu.cpp"', '"src/imu.cpp" "src/filter.cpp"')}
        self.assertIsNone(judge(head, base).why(path))


class ReaderTests(unittest.TestCase):
    def test_commands_and_words(self):
        found = commands('#[[ a ( ]]\nSet(x "a b;c" [=[d ]] ]=] $<A:b> (y)) # z\n')
        self.assertEqual([(command.name, [word.text for word in command.words]) for command in found],
                         [('set', ['x', 'a b;c', 'd ]] ', '$<A:b>', '(', 'y', ')'])])
        for text in ('set(x', 'set', 'x y()', ')', 'set(x "a)', '(x)'):
            with self.subTest(text), self.assertRaises(ValueError):
                commands(text)

    def test_a_variable_with_two_values_is_unknown(self):
        found = BuildFile('a/b/CMakeLists.txt', 'set(X "c")\nset(Y "d")\nset(Y "e")\nadd_library(z "${X}/f.cpp" "${Y}/f.cpp" /g.cpp)')
        self.assertEqual(found.sources(), ['a/b/c/f.cpp', None, None])
        self.assertEqual(found.path('../../../x.cpp'), None)


class SelectionTests(unittest.TestCase):
    USES = uses.Uses()

    def select(self, head, kind='esp32s3'):
        with patch.object(areas, 'load', return_value=areas.parse(AREAS)):
            return changed.select_changed('origin/main', real_cases(), files=sorted(head), kind=kind, uses=self.USES,
                                          judge=judge(head))

    def test_a_free_path_selects_nothing_and_is_named(self):
        for kind in ('esp32s3', 'h723'):
            found = self.select({IMU + 'src/imu.cpp': 'x', IMU + 'include/imu.hpp': 'x'}, kind)
            self.assertEqual((found.selection, found.areas, found.uncovered), (None, {}, []))
            self.assertIn(f'  free (portable code of IMU): {IMU}include/imu.hpp, {IMU}src/imu.cpp', found.lines())
            self.assertEqual(found.to_dict()['free'][IMU + 'src/imu.cpp'], 'portable code of IMU')

    def test_the_other_paths_keep_their_cases(self):
        found = self.select({IMU + 'src/imu.cpp': 'x', MOTOR + 'src/motor.cpp': 'x'})
        self.assertEqual((list(found.areas), list(found.free)), (['Motor'], [IMU + 'src/imu.cpp']))


if __name__ == '__main__':
    unittest.main()
