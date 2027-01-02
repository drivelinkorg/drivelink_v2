"""The compiler policy holds in every first-party CMake file and firmware header (static_analysis/D-35).

- Every target that compiles sources calls drivelink_warnings() (cmake/DriveLinkWarnings.cmake).
- No other CMake file sets a warning flag.
- Every build that isn't for a desktop operating system has the stack-frame limit
  (static_analysis/D-47) and writes the frames that tools/size_trend.py reads.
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

# What the helper sets, in design §3 of static_analysis.
SHARED_FLAGS = ['-Wall', '-Wextra', '-Werror', '-Wconversion', '-Wshadow', '-Wdouble-promotion', '-Wsign-compare',
                '-Wunused-parameter']
# What it adds for a microcontroller: a system it doesn't know counts as one.
FRAME_LIMIT = ('if(NOT CMAKE_SYSTEM_NAME MATCHES "^(Linux|Windows|Darwin)$") '
               'list(APPEND _flags -Wstack-usage=1024 -fstack-usage) endif()')
# The one exception: a sanitizer build has no -Werror (static_analysis/D-42).
SANITIZER_EXCEPTION = 'if(DRIVELINK_SANITIZE) list(REMOVE_ITEM _flags -Werror) endif()'

# Functions that call drivelink_warnings() for the target they are given: wrapper_problems() checks it.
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
    ('host/cmake/Libusb.cmake', 'drivelink_libusb'): 'libusb, on Windows',
    ('host/update/CMakeLists.txt', 'drivelink_ed25519'): 'Monocypher',
    ('host/update/CMakeLists.txt', 'drivelink_unzip'): 'miniz',
    ('host/update/CMakeLists.txt', 'drivelink_esp_serial_flasher'): 'esp-serial-flasher',
}

# Warning flags outside the helper, by (CMake file, flag).
C_ONLY = 'for the C files of others, which the helper leaves alone'
EXTRAS = {
    ('aux_controller/test/native/CMakeLists.txt', '-pedantic-errors'): 'hwcaps is strict C++20',
    ('host/ros/drivelink_hardware/CMakeLists.txt', '-Wpedantic'): "ROS 2's usual set",
    ('host/ros/drivelink_bringup/CMakeLists.txt', '-Wpedantic'): "ROS 2's usual set",
    ('cmake/DriveLinkSanitize.cmake', '-Wno-tsan'): 'ThreadSanitizer does not know atomic_thread_fence (its own build)',
    ('fixture/CMakeLists.txt', '-w'): 'TinyUSB',
    **{(file, flag): C_ONLY for file in ('firmware/components/imu_fusion/CMakeLists.txt', 'fixture/CMakeLists.txt')
       for flag in ('-Wall', '-Wextra', '-Werror')},
}

COMMAND = re.compile(r'^[ \t]*(\w+)[ \t]*\(', re.MULTILINE)
NEW_TARGET = ('add_library', 'add_executable', 'qt_add_library', 'qt_add_executable', 'qt_add_plugin', 'qt_add_qml_module',
              'ament_add_gtest', 'ament_add_gtest_executable', 'ament_add_gmock', 'ament_add_gmock_executable')
NO_SOURCES = {'INTERFACE', 'ALIAS', 'IMPORTED'}
# Not -Wl, -Wa and -Wp, which hand an option to the linker, assembler or preprocessor.
FLAG = re.compile(r'(?<![\w-])(-W(?![lap],)[a-z][\w+-]*|-pedantic[\w-]*|-w(?![\w-]))')
ERR = r'(?:::)?(?:\w+::)*(?:Err|esp_err_t)'
ERR_FUNCTION = re.compile(rf'(?<![\w:]){ERR}\s+(\w+)\s*\(|\bauto\s+(\w+)\s*\([^;{{]*\)[^;{{]*->\s*{ERR}\b')
# What ends the text before a declaration: a statement, a block, an access specifier or a preprocessor line.
BEFORE = re.compile(r'[;{}]|\b(?:public|private|protected)\s*:|^[ \t]*#[^\n]*$', re.MULTILINE)
NODISCARD = re.compile(r'\[\[[^\]]*\bnodiscard\b')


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
        yield (text.count('\n', 0, match.start()) + 1, re.sub(r'^qt6_', 'qt_', match[1].lower()),
               re.findall(r'"[^"]*"|[^\s"]+', text[match.end():end - 1]))


def placed(text):
    """(line, name, arguments, branch, loops) of each command.

    `branch` names the if() branches around it, and `loops` holds {variable: its values}
    of the foreach() loops around it."""
    branch, loops, count = (), [], 0
    for line, name, arguments in commands(text):
        if name in ('elseif', 'else', 'endif'):
            branch = branch[:-1]
        elif name == 'endforeach':
            loops = loops[:-1]
        yield line, name, arguments, branch, dict(loops)
        if name in ('if', 'elseif', 'else'):
            count += 1
            branch = (*branch, count)
        elif name == 'foreach' and arguments:
            items = arguments[3:] if arguments[1:3] == ['IN', 'ITEMS'] else arguments[1:]
            loops = [*loops, (f'${{{arguments[0]}}}', set() if items[:1] in (['IN'], ['RANGE']) else set(items))]


def target_problems(path, text):
    """Targets with sources that don't call the helper whenever they are built."""
    found = list(placed(text))
    values = {}  # {variable: every value it is set to}
    for _, name, arguments, *_ in found:
        if name == 'set' and len(arguments) == 2:
            values.setdefault(f'${{{arguments[0]}}}', set()).add(arguments[1])
    calls = []  # (branch, targets)
    for _, name, arguments, branch, loops in found:
        if arguments and name in ('drivelink_warnings', *WRAPPERS):
            calls.append((branch, {arguments[0], *loops.get(arguments[0], values.get(arguments[0], ()))}))

    def covered(target, branch):
        return any(target in targets and branch[:len(of_call)] == of_call for of_call, targets in calls)

    for line, name, arguments, branch, _ in found:
        if name == 'idf_component_register':
            if {'SRCS', 'SRC_DIRS'} & set(arguments) and not covered('${COMPONENT_LIB}', branch):
                yield f'{path}:{line}: the component compiles sources: call drivelink_warnings(${{COMPONENT_LIB}}) after it'
        elif name in NEW_TARGET and arguments and not NO_SOURCES & set(arguments[1:]):
            if not covered(arguments[0], branch) and (path, arguments[0]) not in VENDORED:
                yield (f'{path}:{line}: {arguments[0]} compiles sources: call drivelink_warnings({arguments[0]}) in this file, '
                       'not only in an if() of its own')


def wrapper_problems(files, wrappers=WRAPPERS):
    """Functions listed in WRAPPERS that don't call the helper for their target every time."""
    good = set()
    for path, text in files.items():
        if path.endswith(('.hpp', '.h')):
            continue
        inside, target = None, None
        for _, name, arguments, branch, _ in placed(blank(text, r'#[^\n]*')):
            if name == 'function' and len(arguments) > 1:
                inside, target, around = arguments[0], f'${{{arguments[1]}}}', branch
            elif name == 'endfunction':
                inside = None
            elif inside and arguments[:1] == [target] and branch == around and name != inside:
                if name in ('drivelink_warnings', *wrappers):
                    good.add(inside)
    return [f'{name}: does not call drivelink_warnings() for its target' for name in wrappers if name not in good]


def helper_problems(text):
    """A helper that sets something else than the shared flags, the frame limit and the sanitizer's exception."""
    text = ' '.join(blank(text, r'#[^\n]*').split())
    if FRAME_LIMIT not in text:
        return [f'{HELPER}: does not set the frame limit as {FRAME_LIMIT}']
    flags = FLAG.findall(text.replace(FRAME_LIMIT, '').replace(SANITIZER_EXCEPTION, ''))
    return [] if flags == SHARED_FLAGS else [f'{HELPER}: sets {flags}, not {SHARED_FLAGS}']


def flag_problems(path, text):
    """Warning flags that belong in the helper."""
    for match in FLAG.finditer(text):
        if (path, match[1]) not in EXTRAS:
            line = text.count('\n', 0, match.start()) + 1
            yield (f'{path}:{line}: {match[1]}: warning flags are set in {HELPER}; what one target needs beyond them '
                   'is an extra flag of its call, listed with its reason in EXTRAS here')


def header_problems(path, text):
    """Functions whose error can be dropped without a warning."""
    text = blank(text, r'//[^\n]*|(?s:/\*.*?\*/)')
    ends = [match.end() for match in BEFORE.finditer(text)]
    for match in ERR_FUNCTION.finditer(text):
        begin = max((end for end in ends if end <= match.start()), default=0)
        before = text[begin:match.start()]
        # A friend declaration can't take the attribute; the function's own one has it.
        if not NODISCARD.search(before) and not re.search(r'\b(?:friend|return|typedef|using)\b', before):
            line = text.count('\n', 0, match.start()) + 1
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
        self.assertEqual(wrapper_problems(self.files), [])
        self.assertEqual(helper_problems(self.files[HELPER]), [])

    def test_a_weaker_helper_fails(self):
        helper = self.files[HELPER]
        for old, new in ((' -Wshadow', ''), ('-Wsign-compare', '-Wno-sign-compare'), ('-Wextra -Werror', '-Wextra'),
                         ('-Wstack-usage=1024', '-Wstack-usage=4096'), (' -fstack-usage', ''), ('(Linux|', '(Generic|Linux|'),
                         ('${ARGN})\n', '${ARGN} -Wno-stack-usage)\n'),
                         ('if(DRIVELINK_SANITIZE)', 'if(TRUE)'), ('_flags -Werror)', '_flags -Werror -Wshadow)')):
            with self.subTest(old):
                self.assertIn(old, helper)
                self.assertEqual(len(helper_problems(helper.replace(old, new))), 1)

    def test_a_wrapper_that_does_not_call_the_helper_fails(self):
        outer = 'function(outer name script)\n    inner(${name})\nendfunction()\n'
        inner = 'function(inner name)\n    %s\nendfunction()\n'
        def found(body):
            return [problem.split(':')[0] for problem in wrapper_problems({'x.cmake': outer + inner % body}, ('outer', 'inner'))]
        self.assertEqual(found('drivelink_warnings(${name})'), [])
        for body in ('# drivelink_warnings(${name})', 'drivelink_warnings(other)',
                     'if(X)\n drivelink_warnings(${name})\n endif()'):
            with self.subTest(body):
                self.assertEqual(found(body), ['inner'])
        self.assertEqual(wrapper_problems({}, ('gone',)), ['gone: does not call drivelink_warnings() for its target'])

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
                        'qt_add_executable(t main.cpp)', 'ament_add_gtest(t a.cpp)', 'ament_add_gmock(t a.cpp)', 'qt_add_plugin(t a.cpp)',
                        'qt6_add_executable(t a.cpp)', 'ADD_LIBRARY(t a.cpp)', 'add_library(${t} STATIC a.cpp)'):
            with self.subTest(command):
                name = command[command.index('(') + 1:].split(' ')[0]
                self.assertEqual(len(self.found('x/CMakeLists.txt', command)), 1)
                self.assertEqual(self.found('x/CMakeLists.txt', f'{command}\ndrivelink_warnings({name})'), [])
                self.assertEqual(len(self.found('x/CMakeLists.txt', f'{command}\n# drivelink_warnings({name})')), 1)

    def test_a_loop_over_named_targets_covers_them(self):
        targets = 'add_library(a a.cpp)\nadd_library(b b.cpp)\nadd_library(c c.cpp)\n'
        loop = 'foreach(_lib IN ITEMS a b)\n    drivelink_warnings(${_lib})\nendforeach()\n'
        self.assertEqual(self.found('x/CMakeLists.txt', targets + loop), ['x/CMakeLists.txt:3'])
        other = 'foreach(_lib IN ITEMS c)\n    set_target_properties(${_lib} PROPERTIES X 1)\nendforeach()\n'
        self.assertEqual(self.found('x/CMakeLists.txt', targets + loop + other), ['x/CMakeLists.txt:3'])
        self.assertEqual(self.found('x/CMakeLists.txt', targets + loop.replace('IN ITEMS a b', 'a b c')), [])

    def test_a_call_in_another_branch_does_not_cover(self):
        target, call = 'add_library(t a.cpp)\n', 'drivelink_warnings(t)\n'
        for text, count in ((f'{target}if(X)\n{call}endif()\n', 1), (f'if(X)\n{target}else()\n{call}endif()\n', 1),
                            (f'if(X)\n{target}{call}endif()\n', 0), (f'if(X)\n{target}endif()\n{call}', 0)):
            with self.subTest(text):
                self.assertEqual(len(self.found('x/CMakeLists.txt', text)), count)

    def test_a_target_without_sources_needs_no_call(self):
        self.assertEqual(self.found('x/CMakeLists.txt', 'add_library(a INTERFACE)\nadd_library(d::a ALIAS a)\n'), [])

    def test_a_component_without_the_helper_fails(self):
        component = 'idf_component_register(SRCS "src/(a).cpp"\n  INCLUDE_DIRS "include")\n'
        self.assertEqual(self.found('x/CMakeLists.txt', component), ['x/CMakeLists.txt:1'])
        self.assertEqual(self.found('x/CMakeLists.txt', component + 'drivelink_warnings(${COMPONENT_LIB})'), [])
        self.assertEqual(self.found('x/CMakeLists.txt', component + 'set(_l ${COMPONENT_LIB})\ndrivelink_warnings(${_l})'), [])
        self.assertEqual(self.found('x/CMakeLists.txt', 'idf_component_register(INCLUDE_DIRS "include")'), [])
        self.assertEqual(len(self.found('x/CMakeLists.txt', 'idf_component_register(SRC_DIRS "src")')), 1)

    def test_a_warning_flag_outside_the_helper_fails(self):
        for flag in ('-Wall', '-Wno-sign-compare', '-Werror=format', '-pedantic', '-w', '-Wstack-usage=2048', '$<$<CXX_COMPILER_ID:GNU>:-Wshadow>'):
            with self.subTest(flag):
                self.assertEqual(self.found('x/CMakeLists.txt', f'project(x)\nadd_compile_options({flag})\n'), ['x/CMakeLists.txt:2'])
        self.assertEqual(self.found('x/a.cmake', 'add_link_options(-Wl,--gc-sections -Wa,-mbig-obj) # -Wall\n'), [])

    def test_an_error_code_that_can_be_dropped_fails(self):
        for function in ('core_os::Err start();', 'virtual Err stop() = 0;', 'static esp_err_t open(int port);',
                         'inline core_os::Err close()\n{', 'auto run() -> core_os::Err;', 'template <class T> Err get(T);',
                         'IRAM_ATTR esp_err_t isr();', 'const drivelink::core_os::Err last();', 'core_os::Err\n    next();'):
            with self.subTest(function):
                self.assertEqual(self.found('firmware/x.hpp', f'#pragma once\n\n    {function}\n'), ['firmware/x.hpp:3'])
                self.assertEqual(self.found('firmware/x.hpp', f'#pragma once\n    [[nodiscard]] {function}\n'), [])
                self.assertEqual(self.found('firmware/x.hpp', f'#pragma once\n[[nodiscard]]\n{function}\n'), [])
                self.assertEqual(self.found('firmware/x.hpp', f'[[deprecated]] {function}\n'), ['firmware/x.hpp:1'])
        self.assertEqual(self.found('firmware/x.hpp', 'struct A { [[nodiscard]] Err f(); Err g(); };\n'), ['firmware/x.hpp:1'])
        for other in ('friend core_os::Err start();', 'using Start = core_os::Err(int);', '// core_os::Err start();', 'void fail(core_os::Err err);', 'core_os::Err m_error = 0;'):
            with self.subTest(other):
                self.assertEqual(self.found('firmware/x.hpp', f'{other}\n'), [])


if __name__ == '__main__':
    unittest.main()
