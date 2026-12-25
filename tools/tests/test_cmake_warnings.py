"""The compiler policy holds in every first-party CMake file and firmware header (static_analysis/D-35).

- Every target that compiles sources calls drivelink_warnings() (cmake/DriveLinkWarnings.cmake).
- No other CMake file sets a warning flag.
- A function in a firmware header that returns core_os::Err or esp_err_t is [[nodiscard]]
  (static_analysis/D-32): both are plain integers, so a mark on the type can't cover them.
"""
from pathlib import Path
import re
import subprocess
import unittest

ROOT = Path(__file__).resolve().parents[2]
HELPER = 'cmake/DriveLinkWarnings.cmake'
HEADER_FOLDERS = ('firmware/', 'aux_controller/')

# Functions that call drivelink_warnings() for the target they are given.
WRAPPERS = ('drivelink_stm32_finalize_elf', 'drivelink_h723_finalize_elf')

# Targets with vendored sources only, by (CMake file, target).
VENDORED = {
    ('firmware/platforms/stm32/cmake/drivelink_stm32.cmake', '${name}'): 'the FreeRTOS kernel and TinyUSB',
    ('firmware/targets/stm32h723/CMakeLists.txt', 'stm32h723_ll'): "ST's LL driver",
    ('firmware/targets/stm32h723/CMakeLists.txt', 'stm32h723_sys_loader'): "ST's CMSIS system file",
    ('firmware/targets/stm32h723/CMakeLists.txt', 'stm32h723_sys_app'): "ST's CMSIS system file",
    ('aux_controller/targets/stm32f411/CMakeLists.txt', 'stm32f411_ll'): "ST's LL driver",
    ('aux_controller/targets/stm32f411/CMakeLists.txt', 'stm32f411_sys'): "ST's CMSIS system file",
    ('aux_controller/targets/stm32f411/CMakeLists.txt', 'stm32f411_boot_sys'): "ST's CMSIS system file",
    ('fixture/CMakeLists.txt', 'fixture_tinyusb'): 'TinyUSB',
}

# Warning flags outside the helper, by (CMake file, flag).
C_ONLY = 'for the C files of others, which the helper leaves alone'
EXTRAS = {
    ('aux_controller/targets/stm32f411/CMakeLists.txt', '-Wstack-usage'): 'the bootloaders run on a small stack',
    ('aux_controller/test/native/CMakeLists.txt', '-pedantic-errors'): 'hwcaps is strict C++20',
    ('host/ros/drivelink_hardware/CMakeLists.txt', '-Wpedantic'): "ROS 2's usual set",
    ('host/ros/drivelink_bringup/CMakeLists.txt', '-Wpedantic'): "ROS 2's usual set",
    ('host/test/CMakeLists.txt', '-Wno-tsan'): 'ThreadSanitizer does not know atomic_thread_fence (its own build)',
    ('fixture/CMakeLists.txt', '-w'): 'TinyUSB',
    **{(file, flag): C_ONLY for file in ('firmware/components/imu_fusion/CMakeLists.txt', 'fixture/CMakeLists.txt')
       for flag in ('-Wall', '-Wextra', '-Werror')},
}

COMMAND = re.compile(r'^[ \t]*(\w+)[ \t]*\(', re.MULTILINE)
NEW_TARGET = ('add_library', 'add_executable', 'qt_add_library', 'qt_add_executable', 'ament_add_gtest')
NO_SOURCES = {'INTERFACE', 'ALIAS', 'IMPORTED'}
# Not -Wl, -Wa and -Wp, which hand an option to the linker, assembler or preprocessor.
FLAG = re.compile(r'(?<![\w-])(-W(?![lap],)[a-z][\w+-]*|-pedantic[\w-]*|-w(?![\w-]))')
ERR = r'(?:(?:core_os::|::)?Err|esp_err_t)'
ERR_FUNCTION = re.compile(rf'^[ \t]*(?:(?:virtual|static|inline|constexpr) )*{ERR} +(\w+)\(|'
                          rf'^[ \t]*(?:\w+ )*auto (\w+)\([^;{{]*\)[^;{{]*-> *{ERR}\b', re.MULTILINE)


def blank(text, pattern):
    """The text without what the pattern matches, on the same lines."""
    return re.sub(pattern, lambda match: re.sub(r'[^\n]', ' ', match[0]), text)


def commands(text):
    """(line, name, arguments) of each command of a CMake file without comments."""
    for match in COMMAND.finditer(text):
        depth, end, quoted = 1, match.end(), False
        while depth and end < len(text):
            if text[end] == '"' and text[end - 1] != '\\':
                quoted = not quoted
            elif not quoted:
                depth += {'(': 1, ')': -1}.get(text[end], 0)
            end += 1
        yield (text.count('\n', 0, match.start()) + 1, match[1],
               re.findall(r'"[^"]*"|[^\s"]+', text[match.end():end - 1]))


def target_problems(path, text):
    """Targets with sources that don't call the helper."""
    found = list(commands(text))
    values = {}  # {variable: every value it is set to}
    for _, name, arguments in found:
        if name == 'set' and len(arguments) == 2:
            values.setdefault(f'${{{arguments[0]}}}', set()).add(arguments[1])
        elif name == 'foreach' and arguments[1:3] == ['IN', 'ITEMS']:
            values.setdefault(f'${{{arguments[0]}}}', set()).update(arguments[3:])
    covered = set()
    for _, name, arguments in found:
        if arguments and name in ('drivelink_warnings', *WRAPPERS):
            covered |= {arguments[0], *values.get(arguments[0], ())}
    for line, name, arguments in found:
        if name == 'idf_component_register':
            if 'SRCS' in arguments and '${COMPONENT_LIB}' not in covered:
                yield f'{path}:{line}: the component compiles sources: call drivelink_warnings(${{COMPONENT_LIB}}) after it'
        elif name in NEW_TARGET and arguments and not NO_SOURCES & set(arguments[1:]):
            if arguments[0] not in covered and (path, arguments[0]) not in VENDORED:
                yield f'{path}:{line}: {arguments[0]} compiles sources: call drivelink_warnings({arguments[0]}) in this file'


def flag_problems(path, text):
    """Warning flags that belong in the helper."""
    for match in FLAG.finditer(text):
        if (path, match[1]) not in EXTRAS:
            line = text.count('\n', 0, match.start()) + 1
            yield (f'{path}:{line}: {match[1]}: warning flags are set in {HELPER}; what one target needs beyond them '
                   'is an extra flag of its call, listed with its reason in EXTRAS here')


def header_problems(path, text):
    """Functions whose error can be dropped without a warning."""
    for match in ERR_FUNCTION.finditer(blank(text, r'//[^\n]*|(?s:/\*.*?\*/)')):
        before = text[:match.start()].rstrip()
        if not before.endswith(']]'):  # the attribute may stand on the line above
            start = match.start() + len(match[0]) - len(match[0].lstrip())
            line = text.count('\n', 0, start) + 1
            yield f'{path}:{line}: {match[1] or match[2]}() returns an error code: mark it [[nodiscard]]'


def problems(files):
    """Every problem in {path: text}."""
    for path, text in files.items():
        if path.endswith(('.hpp', '.h')):
            yield from header_problems(path, text)
        elif path != HELPER:
            text = blank(text, r'#[^\n]*')
            yield from target_problems(path, text)
            yield from flag_problems(path, text)


def repository_files():
    """{path: text} of the tracked first-party CMake files and firmware headers."""
    listed = subprocess.run(['git', 'ls-files', '-z', '*CMakeLists.txt', '*.cmake', '*.hpp', '*.h'], cwd=ROOT,
                            capture_output=True, text=True, encoding='utf-8', check=True).stdout.split('\0')
    return {path: (ROOT / path).read_text(encoding='utf-8') for path in listed
            if path and not path.startswith('vendor/') and (ROOT / path).is_file()
            and (path.endswith(('CMakeLists.txt', '.cmake')) or path.startswith(HEADER_FOLDERS))}


class CMakeWarningsTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.files = repository_files()

    def found(self, path, text):
        return [problem.split(': ')[0] for problem in problems({path: text})]

    def test_the_repository_follows_the_policy(self):
        self.assertGreater(len(self.files), 100)
        self.assertEqual(list(problems(self.files)), [])

    def test_the_lists_name_nothing_that_is_gone(self):
        text = {path: blank(text, r'#[^\n]*') for path, text in self.files.items()}
        for path, target in VENDORED:
            self.assertIn(target, [arguments[0] for _, name, arguments in commands(text[path]) if name in NEW_TARGET])
        for path, flag in EXTRAS:
            self.assertIn(flag, FLAG.findall(text[path]), path)

    def test_a_target_without_the_helper_fails(self):
        self.assertEqual(self.found('x/CMakeLists.txt', '# a comment (\nadd_library(core STATIC\n  a.cpp)\n'),
                         ['x/CMakeLists.txt:2'])
        for command in ('add_library(t a.cpp)', 'add_executable(t a.cpp)', 'qt_add_library(t STATIC)',
                        'qt_add_executable(t main.cpp)', 'ament_add_gtest(t a.cpp)', 'add_library(${t} STATIC a.cpp)'):
            with self.subTest(command):
                name = command[command.index('(') + 1:].split(' ')[0]
                self.assertEqual(len(self.found('x/CMakeLists.txt', command)), 1)
                self.assertEqual(self.found('x/CMakeLists.txt', f'{command}\ndrivelink_warnings({name})'), [])
                self.assertEqual(len(self.found('x/CMakeLists.txt', f'{command}\n# drivelink_warnings({name})')), 1)

    def test_a_loop_over_named_targets_covers_them(self):
        targets = 'add_library(a a.cpp)\nadd_library(b b.cpp)\nadd_library(c c.cpp)\n'
        loop = 'foreach(_lib IN ITEMS a b)\n    drivelink_warnings(${_lib})\nendforeach()\n'
        self.assertEqual(self.found('x/CMakeLists.txt', targets + loop), ['x/CMakeLists.txt:3'])

    def test_a_target_without_sources_needs_no_call(self):
        self.assertEqual(self.found('x/CMakeLists.txt', 'add_library(a INTERFACE)\nadd_library(d::a ALIAS a)\n'), [])

    def test_a_component_without_the_helper_fails(self):
        component = 'idf_component_register(SRCS "src/(a).cpp"\n  INCLUDE_DIRS "include")\n'
        self.assertEqual(self.found('x/CMakeLists.txt', component), ['x/CMakeLists.txt:1'])
        self.assertEqual(self.found('x/CMakeLists.txt', component + 'drivelink_warnings(${COMPONENT_LIB})'), [])
        self.assertEqual(self.found('x/CMakeLists.txt', component + 'set(_l ${COMPONENT_LIB})\ndrivelink_warnings(${_l})'), [])
        self.assertEqual(self.found('x/CMakeLists.txt', 'idf_component_register(INCLUDE_DIRS "include")'), [])

    def test_a_warning_flag_outside_the_helper_fails(self):
        for flag in ('-Wall', '-Wno-sign-compare', '-Werror=format', '-pedantic', '-w', '$<$<CXX_COMPILER_ID:GNU>:-Wshadow>'):
            with self.subTest(flag):
                self.assertEqual(self.found('x/CMakeLists.txt', f'project(x)\nadd_compile_options({flag})\n'), ['x/CMakeLists.txt:2'])
        self.assertEqual(self.found('x/a.cmake', 'add_link_options(-Wl,--gc-sections -Wa,-mbig-obj) # -Wall\n'), [])

    def test_an_error_code_that_can_be_dropped_fails(self):
        for function in ('core_os::Err start();', 'virtual Err stop() = 0;', 'static esp_err_t open(int port);',
                         'inline core_os::Err close()\n{', 'auto run() -> core_os::Err;'):
            with self.subTest(function):
                self.assertEqual(self.found('firmware/x.hpp', f'#pragma once\n\n    {function}\n'), ['firmware/x.hpp:3'])
                self.assertEqual(self.found('firmware/x.hpp', f'#pragma once\n    [[nodiscard]] {function}\n'), [])
                self.assertEqual(self.found('firmware/x.hpp', f'#pragma once\n[[nodiscard]]\n{function}\n'), [])
        for other in ('// core_os::Err start();', 'void fail(core_os::Err err);', 'core_os::Err m_error = 0;'):
            with self.subTest(other):
                self.assertEqual(self.found('firmware/x.hpp', f'{other}\n'), [])


if __name__ == '__main__':
    unittest.main()
