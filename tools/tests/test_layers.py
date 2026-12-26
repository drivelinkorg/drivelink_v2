"""tools/layers.py on small trees: each rule passes and fails as it should."""
from pathlib import Path
import subprocess
import sys
import tempfile
import textwrap
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import layers

C, P, T = 'firmware/components', 'firmware/platforms', 'firmware/targets'

TABLE = '''\
layers: {1: pure, 2: os, 3: services, 6: platforms, 7: targets}
folders:
  protocol: {layer: 1}
  firmware/components/pure: {layer: 1}
  firmware/components/os: {layer: 2}
  firmware/components/link: {layer: 3}
  firmware/components/diag: {layer: 3}
  firmware/platforms/idf/os: {backend_of: os}
  firmware/platforms/idf/uart: {layer: 6}
  firmware/platforms/arm/tim: {layer: 6}
  firmware/platforms/arm/os:
    parts:
      - {backend_of: os, files: [include/arm_os/clock.hpp, src/clock.cpp]}
      - {backend_of: diag, files: [include/arm_os/watch.hpp]}
    sdk_headers: [include/freertos/*]
  firmware/platforms/arm/cmake: {not_a_component: functions}
  firmware/targets/s3: {layer: 7, kind: target}
  firmware/targets/h7: {layer: 7, kind: target, include: [config]}
  aux_controller/runtime: {layer: 7}
  aux_controller/runtime/arm: {layer: 7, kind: adapter}
supplied_headers:
  os_state.hpp: {owner: os, providers: [idf/os, os]}
  board.h: {owner: arm, providers: [targets/h7]}
  map.hpp: {owner: arm/os, providers: [targets/h7], generated: true}
outside_headers:
  IDF: {headers: [esp_*.h], allowed_in: []}
  FreeRTOS: {headers: [FreeRTOS.h, freertos/*.h], allowed_in: [firmware/components/*/backend/freertos/*]}
  C library: {headers: [math.h]}
exceptions:
  - {from: diag, to: link, headers: [link/link.hpp], reason: the reporter sends over it}
cmake:
  read: [firmware/platforms/arm/cmake]
  functions: {arm_os_library: arm/os}
  targets: {aux_controller/runtime: {runtime_arm: aux_controller/runtime/arm}}
  variables: {ARG_KERNEL: kernel}
  outside: [kernel, freertos, 'esp_*']
banned_calls:
  - pattern: '\\bpdMS_TO_TICKS\\b'
    where: [firmware]
    instead: use ceil
    document: rules.md
  - pattern: '\\bvTaskDelete\\s*\\('
    where: [firmware]
    instead: use a task
    document: rules.md
    allowed: {firmware/components/os/src/os.cpp: the task itself}
'''

FILES = {
    'protocol/include/protocol/wire.hpp': '#include <cstdint>\n',
    'protocol/CMakeLists.txt': 'idf_component_register(INCLUDE_DIRS "include")\n',
    f'{C}/pure/include/pure/math.hpp': '#include <math.h>\n#include <cstdint>\n',
    f'{C}/pure/CMakeLists.txt': 'add_library(pure STATIC src/a.cpp)\n',
    f'{C}/os/include/os/os.hpp': '#include "os_state.hpp"\n#include "protocol/wire.hpp"\n',
    f'{C}/os/backend/native/include/os_state.hpp': '',
    f'{C}/os/backend/freertos/src/sync.cpp': '#include "freertos/FreeRTOS.h"\n#include "os/os.hpp"\n',
    f'{C}/os/src/os.cpp': 'void f() { vTaskDelete(nullptr); }\n',
    f'{C}/os/CMakeLists.txt': '''\
        if(ESP_PLATFORM)
            set(backend "../../platforms/idf/os")
            idf_component_register(SRCS "${backend}/src/os.cpp" INCLUDE_DIRS "include" "${backend}/include"
                                   REQUIRES protocol freertos)
            return()
        endif()
        add_library(os STATIC src/os.cpp)
        target_link_libraries(os PUBLIC pure)
        ''',
    f'{C}/link/include/link/link.hpp': '#include "os/os.hpp"\n',
    f'{C}/link/CMakeLists.txt': 'idf_component_register(REQUIRES os)\nadd_library(link STATIC src/link.cpp)\n'
                                'target_link_libraries(link PRIVATE os)\n',
    f'{C}/diag/include/diag.hpp': '#include "link/link.hpp"\n',
    f'{C}/diag/CMakeLists.txt': 'add_library(diag STATIC src/diag.cpp)\n',
    f'{P}/idf/os/include/os_state.hpp': '#include "esp_timer.h"\n',
    f'{P}/idf/os/src/os.cpp': '#include "os/os.hpp"\n',
    f'{P}/idf/uart/include/uart.hpp': '#include "link/link.hpp"\n#include "esp_err.h"\n',
    f'{P}/idf/uart/CMakeLists.txt': 'idf_component_register(SRCS "src/uart.cpp" REQUIRES link esp_timer)\n',
    f'{P}/arm/tim/include/tim.hpp': '#include "board.h"\n',
    f'{P}/arm/tim/CMakeLists.txt': 'add_library(arm_tim STATIC src/tim.cpp)\n',
    f'{P}/arm/os/include/arm_os/clock.hpp': '#include "freertos/FreeRTOS.h"\n#include "map.hpp"\n',
    f'{P}/arm/os/include/arm_os/watch.hpp': '#include "diag.hpp"\n',
    f'{P}/arm/os/include/freertos/FreeRTOS.h': '#include <FreeRTOS.h>\n',
    f'{P}/arm/os/src/clock.cpp': '#include "arm_os/clock.hpp"\n',
    f'{P}/arm/cmake/functions.cmake': '''\
        function(arm_os_library)
            cmake_parse_arguments(ARG "" "KERNEL" "" ${ARGN})
            set(_os "${DRIVELINK_ROOT}/firmware/components/os")
            add_library(arm_os STATIC "${_os}/backend/freertos/src/sync.cpp"
                "${DRIVELINK_ROOT}/firmware/platforms/arm/os/src/clock.cpp")
            target_link_libraries(arm_os PUBLIC pure ${ARG_KERNEL})
        endfunction()
        ''',
    f'{T}/s3/main.cpp': '#include "uart.hpp"\n#include "diag.hpp"\n',
    f'{T}/h7/config/board.h': '',
    f'{T}/h7/main.cpp': '#include "tim.hpp"\n#include "arm_os/clock.hpp"\n',
    f'{T}/h7/CMakeLists.txt': '''\
        set(_c "${DRIVELINK_ROOT}/firmware/components")
        add_subdirectory("${_c}/link" "${CMAKE_CURRENT_BINARY_DIR}/link")
        target_include_directories(link PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/config")
        add_executable(h7 main.cpp)
        target_link_libraries(h7 PRIVATE arm_tim arm_os link -Wl,--gc-sections)
        ''',
    'aux_controller/runtime/include/runtime.hpp': '#include "os/os.hpp"\n',
    'aux_controller/runtime/arm/include/arm_adapter.hpp': '#include "tim.hpp"\n',
    'aux_controller/runtime/CMakeLists.txt':
        'add_library(runtime STATIC src/r.cpp)\nadd_library(runtime_arm STATIC arm/src/adapter.cpp)\n',
}


class LayersTest(unittest.TestCase):
    def run_check(self, files=None, table=TABLE, remove=()):
        """The findings of the passing tree with these files changed and these removed."""
        tree = {path: textwrap.dedent(text) for path, text in {**FILES, **(files or {})}.items() if path not in remove}
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            for path, text in {**tree, layers.TABLE: table}.items():
                (root / path).parent.mkdir(parents=True, exist_ok=True)
                (root / path).write_text(text, encoding='utf-8', newline='\n')
            subprocess.run(['git', 'init', '-q'], cwd=root, check=True)
            findings, _ = layers.check(root)
        return [str(finding) for finding in findings]

    def one(self, expected, **changes):
        """The change gives a finding that has every one of these texts."""
        findings = self.run_check(**changes)
        self.assertTrue(any(all(text in line for text in expected) for line in findings),
                        f'{expected} not in:\n' + '\n'.join(findings))
        return findings

    def only(self, expected, **changes):
        findings = self.one(expected, **changes)
        self.assertEqual(len(findings), 1, '\n'.join(findings))

    @staticmethod
    def table(old, new):
        if old not in TABLE:
            raise AssertionError(old)
        return TABLE.replace(old, new)

    def with_exception(self, entry):
        return self.table('exceptions:\n', f'exceptions:\n  - {entry}\n')

    def test_the_tree_passes(self):
        self.assertEqual(self.run_check(), [])

    def test_the_repository_passes(self):
        findings, checker = layers.check()
        self.assertEqual([str(finding) for finding in findings], [])
        self.assertGreater(len(checker.dependencies), 500)

    # Assignment.

    def test_a_folder_without_a_row(self):
        for folder in (f'{C}/new', f'{P}/arm/new', f'{P}/third/tim', f'{T}/f4', 'aux_controller/new',
                       'aux_controller/targets/f4', 'firmware/extra'):
            with self.subTest(folder):
                self.only([f'{folder}/a.cpp:1: assignment: {folder} has no row'], files={f'{folder}/a.cpp': ''})

    def test_a_row_without_a_folder(self):
        self.only(['assignment: firmware/components/gone has a row and no files'],
                  table=self.table('  firmware/components/os:', '  firmware/components/gone: {layer: 1}\n'
                                                                '  firmware/components/os:'))

    def test_a_source_beside_the_folders(self):
        self.only([f'{C}/stray.cpp:1: assignment'], files={f'{C}/stray.cpp': ''})

    def test_a_folder_split_by_files(self):
        self.only([f'{P}/arm/os/src/new.cpp:1: assignment: no part of'], files={f'{P}/arm/os/src/new.cpp': ''})
        self.only(['assignment: firmware/platforms/arm/os/src/clock.cpp (os) is no file'],
                  remove=[f'{P}/arm/os/src/clock.cpp'])

    def test_a_header_counts_with_its_part_of_a_split_folder(self):
        # watch.hpp is diag's: link may not go sideways to it by way of the folder that os shares.
        self.one([f'{C}/link/src/link.cpp:1: direction: link (layer 3)', 'arm/diag, layer 6'],
                 files={f'{C}/link/src/link.cpp': '#include "arm_os/watch.hpp"\n'})

    # Direction.

    def test_an_upward_include(self):
        self.one([f'{C}/os/src/up.cpp:2: direction: os (layer 2) includes link/link.hpp (link, layer 3)'],
                 files={f'{C}/os/src/up.cpp': '\n#include "link/link.hpp"\n'})

    def test_a_cmake_dependency_without_an_include(self):
        self.one([f'{C}/pure/CMakeLists.txt:2: direction: pure (layer 1) links link (link, layer 3)'],
                 files={f'{C}/pure/CMakeLists.txt': 'add_library(pure a.cpp)\ntarget_link_libraries(pure PUBLIC link)\n'})
        self.one([f'{C}/pure/CMakeLists.txt:1: direction: pure (layer 1) requires link'],
                 files={f'{C}/pure/CMakeLists.txt': 'idf_component_register(REQUIRES\n  link)\nadd_library(pure a.cpp)\n'})
        self.one([f'{C}/pure/CMakeLists.txt:3: direction: pure (layer 1) uses {C}/link/include'],
                 files={f'{C}/pure/CMakeLists.txt': 'set(dir ../link)\nadd_library(pure a.cpp)\n'
                                                    'target_include_directories(pure PUBLIC ${dir}/include)\n'})

    def test_a_backend_uses_no_component_above_its_own(self):
        # Nothing below uart.hpp's layer uses diag, so there is no cycle that would show it.
        top = {f'{C}/top/include/top.hpp': ''}
        table = self.table('  firmware/platforms/idf/os:', '  firmware/components/top: {layer: 3}\n'
                                                           '  firmware/platforms/idf/os:')
        self.assertEqual(self.run_check(files=top, table=table), [])
        self.only([f'{P}/idf/os/src/os.cpp:1: direction: idf/os is the backend of os (layer 2) and includes top.hpp'],
                  files={**top, f'{P}/idf/os/src/os.cpp': '#include "top.hpp"\n'}, table=table)
        # The layer of its own component is fine.
        self.assertEqual(self.run_check(files={**top, f'{P}/idf/os/src/os.cpp': '#include "top.hpp"\n'},
                                        table=table.replace('/top: {layer: 3}', '/top: {layer: 2}')), [])

    # Exceptions.

    def test_a_same_layer_dependency_without_an_exception(self):
        self.one(['same layer: link includes diag.hpp (diag), both in layer 3, without an exception'],
                 files={f'{C}/link/src/link.cpp': '#include "diag.hpp"\n'})

    def test_a_reversed_exception(self):
        findings = self.run_check(table=self.table('from: diag, to: link', 'from: link, to: diag'))
        self.assertTrue(any('same layer: diag includes link/link.hpp' in line for line in findings))
        self.assertTrue(any('exception link -> diag lists link/link.hpp, which no include uses' in line
                            for line in findings))

    def test_an_unused_exception(self):
        self.only(['exception: the exception link -> diag lists diag.hpp, which no include uses'],
                  table=self.with_exception('{from: link, to: diag, headers: [diag.hpp], reason: none}'))

    def test_an_exception_without_a_reason(self):
        self.only(['tools/layers.yaml:', 'the exception diag -> link has no reason'],
                  table=self.table(', reason: the reporter sends over it', ''))

    def test_a_header_outside_the_exception(self):
        self.only([f'{C}/diag/src/more.cpp:1: same layer: diag includes link/more.hpp, which the exception'],
                  files={f'{C}/diag/src/more.cpp': '#include "link/more.hpp"\n', f'{C}/link/include/link/more.hpp': ''})

    def test_an_exception_for_the_build_files_alone(self):
        files = {f'{P}/idf/bus/CMakeLists.txt': 'idf_component_register(REQUIRES uart)\n'}
        rows = self.table('  firmware/platforms/idf/uart:', '  firmware/platforms/idf/bus: {layer: 6}\n'
                                                            '  firmware/platforms/idf/uart:')
        entry = 'exceptions:\n  - {from: idf/bus, to: idf/uart, build_only: true, reason: its folder}\n'
        self.only(['same layer: idf/bus requires uart (idf/uart)'], files=files, table=rows)
        self.assertEqual(self.run_check(files=files, table=rows.replace('exceptions:\n', entry)), [])
        self.only(['the exception idf/bus -> idf/uart lists no header'], files=files,
                  table=rows.replace('exceptions:\n', entry.replace('build_only: true, ', '')))

    def test_an_exception_cannot_join_two_layers(self):
        self.one(['the exception os -> link joins two layers'],
                 table=self.with_exception('{from: os, to: link, headers: [link/link.hpp], reason: wanted}'))

    # Cycles.

    def test_a_cycle_made_only_of_exceptions(self):
        self.only([': cycle: diag -> link -> diag'], files={f'{C}/link/src/link.cpp': '#include "diag.hpp"\n'},
                  table=self.with_exception('{from: link, to: diag, headers: [diag.hpp], reason: wanted}'))

    def test_a_cycle_through_a_platform_backend(self):
        # link is above os, and os's backend, which ranks above link, uses link.
        self.one([': cycle: link -> os -> link'], files={f'{P}/idf/os/src/os.cpp': '#include "link/link.hpp"\n'})

    # Platforms.

    def test_a_third_platform_that_includes_another(self):
        files = {f'{P}/third/spi/spi.cpp': '#include "tim.hpp"\n'}
        row = '  firmware/platforms/third/spi: {layer: 6}\n  firmware/targets/s3:'
        self.only([f'{P}/third/spi/spi.cpp:1: platform: third/spi includes tim.hpp', 'in two platforms'],
                  files=files, table=self.table('  firmware/targets/s3:', row))

    def test_an_exception_between_platforms_is_refused(self):
        findings = self.one(
            ['the exception idf/uart -> arm/tim', 'in two platforms, and no exception can allow it'],
            files={f'{P}/idf/uart/src/uart.cpp': '#include "tim.hpp"\n'},
            table=self.with_exception('{from: idf/uart, to: arm/tim, headers: [tim.hpp], reason: wanted}'))
        self.assertTrue(any(f'{P}/idf/uart/src/uart.cpp:1: platform' in line for line in findings))

    def test_a_platform_header_and_folder_of_another_platform(self):
        self.only(['platform: idf/uart includes board.h of arm, another platform'],
                  files={f'{P}/idf/uart/src/uart.cpp': '#include "board.h"\n'})
        self.only(['platform: idf/uart links arm_tim'],
                  files={f'{P}/idf/uart/CMakeLists.txt':
                         'idf_component_register(REQUIRES link esp_timer)\n'
                         'add_library(uart uart.cpp)\ntarget_link_libraries(uart arm_tim)\n'})

    def test_targets_and_adapters_are_separate(self):
        self.only([f'{T}/s3/more.cpp:1: separate: targets/s3 includes h7.hpp', 'are two targets'],
                  files={f'{T}/s3/more.cpp': '#include "h7.hpp"\n', f'{T}/h7/config/h7.hpp': ''})
        self.only(['aux_controller/runtime/idf includes arm_adapter.hpp', 'two adapters'],
                  files={'aux_controller/runtime/idf/a.cpp': '#include "arm_adapter.hpp"\n'},
                  table=self.table('  aux_controller/runtime/arm:', '  aux_controller/runtime/idf: '
                                   '{layer: 7, kind: adapter}\n  aux_controller/runtime/arm:'))

    def test_a_target_has_one_platform(self):
        self.only(['platform: targets/s3 includes tim.hpp (arm) and also uses idf'],
                  files={f'{T}/s3/z.cpp': '#include "tim.hpp"\n'})

    # Headers.

    def test_an_ambiguous_header(self):
        self.only([f'{T}/s3/a.cpp:1: include: same.hpp is in link and pure'],
                  files={f'{C}/pure/include/same.hpp': '', f'{C}/link/include/same.hpp': '',
                         f'{T}/s3/a.cpp': '#include "same.hpp"\n'})

    def test_two_components_with_a_header_of_the_same_name(self):
        # As the compiler does: the file's own folder first, then its own component.
        self.assertEqual(self.run_check(files={
            f'{C}/pure/include/same.hpp': '', f'{C}/link/include/same.hpp': '', f'{T}/s3/same.hpp': '',
            f'{C}/pure/src/a.cpp': '#include "same.hpp"\n', f'{T}/s3/a.cpp': '#include "same.hpp"\n'}), [])

    def test_an_unknown_header(self):
        self.only([f'{C}/pure/src/a.cpp:1: include: nowhere.hpp is no header of the table'],
                  files={f'{C}/pure/src/a.cpp': '#include "nowhere.hpp"\n'})
        self.only(["can't tell which header a macro names"], files={f'{C}/pure/src/a.cpp': '#include HEADER\n'})

    def test_a_freertos_wrapper_is_no_dependency_on_its_platform(self):
        # idf/os includes freertos/FreeRTOS.h, which lies in the other platform's folder.
        self.assertEqual(self.run_check(files={f'{P}/idf/os/src/os.cpp': '#include "freertos/FreeRTOS.h"\n'}), [])

    def test_a_header_with_the_name_of_an_sdk_header(self):
        self.only([f'{C}/pure/include/esp_mine.h:1: include: esp_mine.h has the name of a header of IDF'],
                  files={f'{C}/pure/include/esp_mine.h': ''})

    def test_supplied_headers(self):
        self.only(['supplied: idf/os does not provide os_state.hpp'], remove=[f'{P}/idf/os/include/os_state.hpp'])
        self.only(['supplied: pure has os_state.hpp too'], files={f'{C}/pure/include/os_state.hpp': ''})
        self.one(['direction: pure (layer 1) includes os_state.hpp (os, layer 2)'],
                 files={f'{C}/pure/src/a.cpp': '#include "os_state.hpp"\n'})

    # Platform headers in shared code.

    def test_a_platform_header_in_shared_code(self):
        self.only([f'{C}/link/src/a.cpp:1: platform header: link (layer 3) includes esp_err.h of IDF'],
                  files={f'{C}/link/src/a.cpp': '#include "esp_err.h"\n'})
        self.only(['platform header: link (layer 3) includes freertos/task.h of FreeRTOS'],
                  files={f'{C}/link/src/a.cpp': '#include "freertos/task.h"\n'})
        self.only(['platform header: link (layer 3) includes board.h of arm'],
                  files={f'{C}/link/src/a.cpp': '#include "board.h"\n'})
        self.only(['platform header: aux_controller/runtime includes tim.hpp (arm/tim)'],
                  files={'aux_controller/runtime/src/a.cpp': '#include "tim.hpp"\n'})

    # Comments, strings and the banned calls.

    def test_each_banned_call(self):
        code = '#include <cstdint>\n\nvoid f() { vTaskDelete(nullptr); wait(pdMS_TO_TICKS(5)); }\n'
        findings = self.run_check(files={f'{C}/link/src/a.cpp': code})
        self.assertEqual(findings, [
            f'{C}/link/src/a.cpp:3: banned call: pdMS_TO_TICKS: use ceil (rules.md)',
            f'{C}/link/src/a.cpp:3: banned call: vTaskDelete: use a task (rules.md)'])

    def test_the_repository_bans_what_the_rules_say(self):
        table = layers.Table(layers.ROOT / layers.TABLE)
        calls = {'xTaskCreate(f)': 'firmware', 'xTaskCreatePinnedToCore(f)': 'aux_controller', 'vTaskDelete(t)': 'firmware',
                 'ESP_ERROR_CHECK(e)': 'aux_controller', 'ESP_LOGI(t)': 'firmware', 'LINK_LOGE(t)': 'firmware',
                 'std::atomic<int>::is_always_lock_free': 'firmware', 'pdMS_TO_TICKS(1)': 'aux_controller'}
        for call, area in calls.items():
            with self.subTest(call):
                self.assertTrue(any(layers.re.search(ban['pattern'], call) and area in ban['where']
                                    for ban in table.banned))

    def test_comments_and_strings_do_not_count(self):
        self.assertEqual(self.run_check(files={f'{C}/link/src/a.cpp': '''\
            // pdMS_TO_TICKS(1), and #include "nowhere.hpp"
            /* vTaskDelete(x);
            #include "nowhere.hpp"
            */
            const char *s = "pdMS_TO_TICKS \\" // ";
            const char *r = R"x(
            #include "nowhere.hpp"
            vTaskDelete(x) )" )x";
            const int n = 1'000'000; const char c = '"';
            '''}), [])

    def test_code_after_a_quote_or_a_digit_separator_counts(self):
        for start in ("const int n = 1'000;", "const char c = '\"';", "const char c = '\\'';", 'f("//");'):
            with self.subTest(start):
                self.only(['a.cpp:1: banned call: pdMS_TO_TICKS'],
                          files={f'{C}/link/src/a.cpp': f'{start} pdMS_TO_TICKS(1);\n'})

    def test_a_place_that_no_longer_needs_the_call(self):
        self.only(['banned call: firmware/components/os/src/os.cpp no longer needs its place'],
                  files={f'{C}/os/src/os.cpp': ''})

    def test_the_tests_of_a_component_are_not_read(self):
        self.assertEqual(self.run_check(files={'protocol/test/a.cpp': '#include "doctest.h"\n'}), [])
        self.only([f'{C}/link/src/test/a.cpp:1: banned call'],
                  files={f'{C}/link/src/test/a.cpp': 'pdMS_TO_TICKS(1);\n'})

    def test_every_way_to_name_a_banned_call(self):
        table = layers.Table(layers.ROOT / layers.TABLE)
        for code in ('vTaskDeleteWithCaps(t)', 'xTaskCreateStatic(f)', 'auto make = xTaskCreate;', '(vTaskDelete)(t)',
                     '&vTaskDelete', '#define MAKE xTaskCreate'):
            with self.subTest(code):
                self.assertTrue(any(layers.re.search(ban['pattern'], code) for ban in table.banned))
        self.assertFalse(any(layers.re.search(ban['pattern'], '#define INCLUDE_vTaskDelete 1')
                             for ban in table.banned))

    def test_every_source_is_read(self):
        for name in ('a.cxx', 'a.inc', 'a.ipp', 'a.S'):
            with self.subTest(name):
                self.only([f'{C}/link/src/{name}:1: banned call'],
                          files={f'{C}/link/src/{name}': 'pdMS_TO_TICKS(1);\n'})
        self.only([f'{C}/link/src/a.cpp:1: include: codes.def has an unknown extension'],
                  files={f'{C}/link/src/a.cpp': '#include "codes.def"\n', f'{C}/link/src/codes.def': ''})

    def test_every_form_of_an_include(self):
        for line in ('#include_next "link/link.hpp"', '#import "link/link.hpp"', '%:include "link/link.hpp"',
                     '# \\\n include \\\n "link/link.hpp"'):
            with self.subTest(line):
                self.one(['direction: os (layer 2) includes link/link.hpp'], files={f'{C}/os/src/a.cpp': f'{line}\n'})

    def test_an_sdk_wrapper_is_checked_too(self):
        path = f'{P}/arm/os/include/freertos/FreeRTOS.h'
        self.only([f'{path}:2: include: link/link.hpp is no SDK header'],
                  files={path: '#include <FreeRTOS.h>\n#include "link/link.hpp"\n'})
        self.only([f'{path}:2: banned call: pdMS_TO_TICKS'],
                  files={path: '#include <FreeRTOS.h>\n#define WAIT pdMS_TO_TICKS(1)\n'})

    # CMake.

    def test_a_platform_function_compiles_its_component_only(self):
        text = FILES[f'{P}/arm/cmake/functions.cmake'].replace(
            '"${_os}/backend', '"${DRIVELINK_ROOT}/protocol/src/w.cpp" "${_os}/backend')
        self.only(["functions.cmake:4: cmake: arm_os_library() builds os and compiles protocol/src/w.cpp, which is "
                   "protocol's"], files={f'{P}/arm/cmake/functions.cmake': text})
        self.one(['cmake: arm_os_library() uses firmware/components/os/backend/freertos/src/sync.cpp; name the '
                  'component'], table=self.table('  functions: {arm_os_library: arm/os}\n', ''))
        self.only(['cmake: no CMake file defines gone()'],
                  table=self.table('arm_os_library: arm/os', 'arm_os_library: arm/os, gone: arm/os'))

    def test_a_cmake_file_that_it_cannot_read(self):
        path = f'{C}/pure/CMakeLists.txt'
        for text, message in (
                ('add_library(pure ${WHERE}/a.cpp)\n', "1: cmake: can't tell what ${WHERE} holds"),
                ('add_library(pure a.cpp)\ntarget_link_libraries(pure other)\n', '2: cmake: links other, which no'),
                ('idf_component_register(REQUIRES other)\nadd_library(pure a.cpp)\n', '1: cmake: requires other'),
                ('add_library(pure a.cpp)\ntarget_include_directories(pure PUBLIC ../../../docs)\n',
                 '2: cmake: docs is in no folder'),
                ('add_library(pure a.cpp\n', "2: cmake: can't read a command without its end")):
            with self.subTest(text):
                self.one([f'{path}:{message}'], files={path: text})

    def test_cmake_variables_loops_and_branches(self):
        path = f'{C}/pure/CMakeLists.txt'
        for text in ('set(dirs a)\nif(X)\n  set(dirs ../link)\nendif()\nadd_library(pure ${dirs}/a.cpp)\n',
                     'add_library(pure a.cpp)\n#[[ target_link_libraries(pure none) ]]\n\n'
                     'foreach(lib IN ITEMS protocol_no link)\nendforeach()\n'
                     'foreach(part IN ITEMS src ../link)\n  target_sources(pure PRIVATE "${part}/a.cpp")\nendforeach()\n',
                     'set(parts src)\nlist(APPEND parts ../link)\nadd_library(pure ${parts})\n'):
            with self.subTest(text):
                self.one(['direction: pure (layer 1) uses firmware/components/link'], files={path: text})

    def test_a_file_that_gives_a_dependency_to_another_file_s_target(self):
        self.one([f'{C}/diag/CMakeLists.txt:2: direction: os (layer 2) links diag (diag, layer 3)'],
                 files={f'{C}/diag/CMakeLists.txt': 'add_library(diag src/diag.cpp)\n'
                                                    'target_link_libraries(os PUBLIC diag)\n'})

    def test_a_target_that_stands_in_for_a_component(self):
        lists = FILES[f'{T}/h7/CMakeLists.txt'].rstrip(' ')
        files = {f'{T}/h7/CMakeLists.txt': lists + '        add_library(os INTERFACE)\n'
                                                   '        target_link_libraries(os INTERFACE link)\n'}
        self.assertEqual(self.run_check(files=files), [])
        table = self.table('  targets: {', '  targets: {firmware/targets/h7: {os: os}, ')
        self.one([f'{T}/h7/CMakeLists.txt:7: direction: os (layer 2) links link'], files=files, table=table)
        self.only(['unused: no CMake file needs', "'os'", 'under cmake.targets'], table=table)

    def test_the_shared_runtime_links_no_platform(self):
        path = 'aux_controller/runtime/CMakeLists.txt'
        both = FILES[path] + 'target_link_libraries({} PUBLIC arm_tim)\n'
        self.assertEqual(self.run_check(files={path: both.format('runtime_arm')}), [])
        self.only([f'{path}:3: platform header: aux_controller/runtime links arm_tim (arm/tim)'],
                  files={path: both.format('runtime')})
        self.only([f'{path}:3: same layer: aux_controller/runtime uses aux_controller/runtime/arm/include'],
                  files={path: FILES[path] + 'target_include_directories(runtime PUBLIC arm/include)\n'})

    def test_a_cmake_command_that_it_does_not_know(self):
        path = f'{C}/pure/CMakeLists.txt'
        for text, message in (
                ('idf_component_optional_requires(PRIVATE link)', "can't read idf_component_optional_requires()"),
                ('link_libraries(link)', "can't read link_libraries()"),
                ('target_precompile_headers(pure PRIVATE ../link/link.hpp)', "can't read target_precompile_headers()"),
                ('cmake_language(CALL target_link_libraries pure link)', "can't read cmake_language()"),
                ('set_property(TARGET pure PROPERTY LINK_LIBRARIES link)', "can't read the property LINK_LIBRARIES"),
                ('set_target_properties(pure PROPERTIES SUFFIX .a INTERFACE_INCLUDE_DIRECTORIES ../link/include)',
                 "can't read the property INTERFACE_INCLUDE_DIRECTORIES"),
                ('target_compile_options(pure PRIVATE -I../link/include)', 'the option -I../link/include adds'),
                ('add_compile_options("SHELL:-include ../link/include/link/link.hpp")', 'the option SHELL:-include'),
                ('target_link_options(pure PRIVATE -Wl,-llink)', 'the option -Wl,-llink adds'),
                ('target_link_libraries(pure -llink)', 'the option -llink adds'),
                ('set(CMAKE_CXX_FLAGS "-Os -I../link/include")', 'the option -Os -I../link/include adds'),
                ('set(COMPONENT_REQUIRES link)', "can't read a dependency from COMPONENT_REQUIRES"),
                ('list(APPEND COMPONENT_REQUIRES link)', "can't read a dependency from COMPONENT_REQUIRES"),
                ('include(../link/link.cmake)', 'includes ../link/link.cmake, which is not read'),
                ('file(GLOB found ../link/src/*.cpp)\ntarget_sources(pure PRIVATE ${found})',
                 "can't tell what ${found} holds"),
                ('set(lib os)\nstring(REPLACE os link lib ${lib})\n', "can't read string(REPLACE)"),
                ('set(lib os)\nlist(TRANSFORM lib REPLACE os link)\ntarget_link_libraries(pure ${lib})',
                 "can't tell what ${lib} links"),
                ('target_include_directories(pure PUBLIC $ENV{LINK}/include)',
                 "can't tell which path $ENV{LINK}/include"),
                ('target_include_directories(pure PUBLIC $<$<BOOL:1>:../link/include>)', "can't tell which path"),
                ('function(join one)\ntarget_link_libraries(${one} PUBLIC link)\nendfunction()\njoin(pure)',
                 'join() links link; name the component it builds')):
            with self.subTest(text):
                self.one([path, f'cmake: {message}'],
                         files={path: f'add_library(pure a.cpp)\n{text}\n'})

    def test_a_cmake_file_that_another_one_includes(self):
        path = f'{C}/pure/CMakeLists.txt'
        self.one([f'{path}:2: direction: pure (layer 1) uses firmware/components/link/parts.cmake'],
                 files={path: 'add_library(pure a.cpp)\ninclude(../link/parts.cmake)\n', f'{C}/link/parts.cmake': ''})
        shared = {f'{C}/native.cmake': 'add_subdirectory(pure)\ntarget_link_libraries(pure PUBLIC link)\n'}
        self.only([f'{C}/native.cmake:1: cmake: no folder of tools/layers.yaml holds it'], files=shared)
        self.one([f'{C}/native.cmake:2: direction: pure (layer 1) links link'], files=shared,
                 table=self.table('read: [', f'read: [{C}/native.cmake, '))

    def test_a_function_of_ours_counts_what_it_is_given(self):
        lists = FILES[f'{T}/h7/CMakeLists.txt'].rstrip(' ')
        self.only([f'{T}/h7/CMakeLists.txt:6: same layer: arm/os gives arm_os_library() arm_tim'],
                  files={f'{T}/h7/CMakeLists.txt': lists + '        arm_os_library(KERNEL arm_tim)\n'})

    def test_an_idf_requirement_is_no_folder_of_another_platform(self):
        # ESP-IDF has a component named like arm's folder.
        lists = {f'{P}/idf/uart/CMakeLists.txt': 'idf_component_register(REQUIRES link tim esp_timer)\n'}
        self.only(['1: cmake: requires tim, which is no component here'], files=lists)
        self.assertEqual(self.run_check(files=lists, table=self.table('outside: [', 'outside: [tim, ')), [])

    # The table and the command.

    def test_a_table_entry_that_nothing_needs(self):
        for old, new, name in (('headers: [math.h]', 'headers: [math.h, gone.h]', 'needs gone.h of C library'),
                               ('outside: [', 'outside: [gone, ', 'gone under cmake.outside'),
                               ('{ARG_KERNEL: kernel}', '{ARG_KERNEL: kernel, GONE: 1}', 'GONE under cmake.variables'),
                               ('read: [', 'read: [firmware/gone, ', 'firmware/gone under cmake.read')):
            with self.subTest(name):
                self.only(['unused: ', name], table=self.table(old, new))

    def test_an_unknown_key_in_the_table(self):
        for old, new in (('allowed: {firmware', 'alowed: {firmware'), ('  functions: {', '  function: {'),
                         ('allowed_in: [firmware', 'alowed_in: [firmware'), ('exceptions:', 'exception:')):
            with self.subTest(new):
                self.one(['table: ', f'has an unknown key: {new.split(":")[0].strip()}'], table=self.table(old, new))
        with self.assertRaisesRegex(layers.TableError, 'needs where'):
            self.run_check(table=self.table('    where: [firmware]\n    instead: use ceil\n', '    instead: ceil\n'))
        for wide in ("'*'", "['*']"):
            self.one(['table: cmake.outside is no list of names'],
                     table=self.table("outside: [kernel, freertos, 'esp_*']", f'outside: {wide}'))

    def test_a_table_that_makes_no_sense(self):
        self.one(['table: firmware/components/pure names layer 9'],
                 table=self.table('firmware/components/pure: {layer: 1}', 'firmware/components/pure: {layer: 9}'))
        self.only(['table: firmware/platforms/arm/cmake needs the reason'],
                  table=self.table('{not_a_component: functions}', "{not_a_component: ''}"))
        with self.assertRaisesRegex(layers.TableError, 'is there twice'):
            self.run_check(table=self.table('  protocol: {layer: 1}\n', '  protocol: {layer: 1}\n' * 2))

    def test_a_new_file_that_git_ignores_is_left_out(self):
        self.assertEqual(self.run_check(files={'.gitignore': 'build/\n',
                                               f'{C}/pure/build/a.cpp': '#include "nowhere.hpp"\n'}), [])


if __name__ == '__main__':
    unittest.main()
