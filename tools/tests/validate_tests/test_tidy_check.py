"""The check clang-tidy: its plan, what selects it, the CI job and its image. tools/tests/test_tidy.py tests tools/tidy.py."""
import os
from pathlib import Path
import re
import tempfile
import unittest
from unittest import mock

import yaml

from . import _helpers  # noqa: F401  (puts tools/ on sys.path)
import lint
import tidy
from validation import checks, ci_affected, config, containers, pathspecs, plans, toolchains

CHECK = next(check for check in checks.CHECKS if check.name == 'clang-tidy')


class PlanTest(unittest.TestCase):
    def test_it_needs_both_compilers(self):
        with mock.patch.object(toolchains, 'native_env', return_value={}) as native, \
                mock.patch.object(toolchains, 'arm_toolchain_env', return_value={}) as arm:
            step, = CHECK.plan('3')
            self.assertEqual(step.argv[1:], ['tools/tidy.py', '--jobs', '3'])
            for tool in (native, arm):
                tool.side_effect = config.Unavailable('no compiler')
                with self.assertRaisesRegex(config.Unavailable, 'no compiler'):
                    CHECK.plan('3')
                tool.side_effect = None

    def test_the_builds_are_those_of_the_checks_in_folders_of_their_own(self):
        with mock.patch.object(toolchains, 'native_env', return_value=dict(os.environ)), \
                mock.patch.object(toolchains, 'arm_toolchain_env', return_value=dict(os.environ)), \
                mock.patch.object(config, 'WINDOWS', False):
            known = [step.argv for plan in (plans.plan_native, plans.plan_aux_native, plans.plan_fw_h723, plans.plan_aux_f411)
                     for step in plan('1') if step.title.startswith('configure')]
            for name, build in tidy.BUILDS.items():
                argv = build(f'build/tidy/{name}')[0].argv
                folder = argv.index('-B') + 1
                self.assertEqual(argv[folder], f'build/tidy/{name}')
                self.assertIn([*argv[:folder], *argv[folder + 1:]],
                              [[*other[:folder], *other[folder + 1:]] for other in known], name)


class SelectionTest(unittest.TestCase):
    def setUp(self):
        self.spec = checks.check_pathspec(CHECK)

    def test_every_file_it_analyses_is_an_input(self):
        files = [name for name in lint.listed_files(config.ROOT) if tidy.ours(name) and not name.startswith(tidy.ESP_IDF_ONLY)
                 and name.endswith((*tidy.SOURCES, '.h', '.hpp'))]
        self.assertGreater(len(files), 300)
        self.assertEqual(sorted(set(files) - set(pathspecs.select(files, self.spec))), [])

    def test_what_the_native_builds_need_from_other_folders_is_an_input(self):
        # CMake fails when a source or a folder it adds is missing.
        files, needed = lint.listed_files(config.ROOT), set()
        for project in ('firmware/test/native', 'aux_controller/test/native'):
            text = (config.ROOT / project / 'CMakeLists.txt').read_text(encoding='utf-8')
            folders = {name: os.path.normpath(f'{project}/{path}')
                       for name, path in re.findall(r'set\((\w+_DIR) \$\{CMAKE_CURRENT_LIST_DIR\}/([\w./]+)\)', text)}
            for name, path in re.findall(r'\$\{(\w+_DIR)\}/([\w./-]+)', text):
                if name in folders and (path.endswith(('.cpp', '.c')) or f'add_subdirectory(${{{name}}}/{path}' in text):
                    place = Path(folders[name], path).as_posix()
                    needed |= {file for file in files if file == place or file.startswith(place + '/')}
        self.assertLessEqual({'fixture/common/src/cobs.cpp', 'host/test/test_allocation_solver.cpp'}, needed)
        self.assertEqual(sorted(name for name in needed - set(pathspecs.select(sorted(needed), self.spec))
                                if not name.endswith('.md') and not name.startswith(tidy.ESP_IDF_ONLY)), [])

    def test_what_selects_it(self):
        for path in ('.clang-tidy', 'tools/tidy.py', 'tools/tidy.json', 'tools/pinned_download.py', 'tools/validation/plans.py',
                     'firmware/platforms/new/src/x.cpp', 'firmware/targets/stm32h723/CMakeLists.txt', 'vendor/tinyusb/x.h',
                     'aux_controller/targets/esp32s3/include/x.hpp', 'fixture/common/src/x.cpp', 'cmake/DriveLinkWarnings.cmake', 'protocol/include/x.hpp'):
            self.assertTrue(pathspecs.matches(path, self.spec), path)
        for path in ('host/cli/main.cpp', 'firmware/platforms/esp_idf/core/src/x.cpp', 'firmware/targets/esp32s3/main/x.cpp',
                     'aux_controller/targets/esp32s3/main/x.cpp', 'aux_controller/targets/esp32s3/sdkconfig.defaults',
                     'fixture/src/main.cpp', 'firmware/README.md', 'docs/x.md', 'plans/x.md'):
            self.assertFalse(pathspecs.matches(path, self.spec), path)

    def test_it_has_a_job_of_its_own_also_on_drafts_and_is_not_in_quick(self):
        self.assertEqual(ci_affected.CI_JOBS['clang-tidy'], config.CiJob(('clang-tidy',)))   # `draft` is on by default
        self.assertNotIn('clang-tidy', checks.QUICK)

    def test_the_ci_job_runs_it_in_the_image_of_the_arm_builds(self):
        jobs = yaml.safe_load((config.ROOT / '.github/workflows/ci.yml').read_text(encoding='utf-8'))['jobs']
        job = jobs['clang-tidy']
        self.assertEqual(job['container'], jobs['fw-h723']['container'])
        self.assertIn(containers.IMAGES['clang-tidy'], job['container'].replace('needs.changes.outputs.', ''))
        self.assertIn('python3 tools/validate.py --only clang-tidy', job['steps'][-1]['run'])
        self.assertIn('clang-tidy', jobs['ci-passed']['needs'])


class SuppressionTest(unittest.TestCase):
    def test_lint_reads_the_markers_in_every_file_it_analyses(self):
        with tempfile.TemporaryDirectory() as folder:
            for suffix in (*tidy.SOURCES, '.h', '.hpp'):
                self.assertEqual(lint.language(Path(folder), f'a{suffix}'), 'c')


if __name__ == '__main__':
    unittest.main()
