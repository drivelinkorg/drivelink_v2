"""The one-version rules of tools/version.py, with a fake git and a fake tree."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import version
from validation import config, workspace

ROOT = Path(__file__).resolve().parents[2]


# What DRIVELINK_VERSION_FULL may and may not say at VERSION 0.1.9, for both readers.
TAKEN = ['0.1.9', '0.1.9+gabc1234', '0.1.9+gabc1234.dirty', '0.1.10-main.2982+g1234567']
REFUSED = ['0.2.0', '0.1.9-rc', '0.1.9+g abc', '0.1.91', '0.1.9-main.2982+g1234567', '0.1.11-main.2982+g1234567',
           '0.1.10', '0.1.10-main.0+g1234567', '0.1.10-main.2982', '0.1.10-main.2982+g123456',
           '0.1.10-main.2982+g12345678', '0.1.10-main.2982+g1234567.dirty', '0.1.10-main.2982+gABCDEF1']


def fake_git(sha='abc1234', dirty='', tags='', count='2982', shallow='false'):
    answers = {'rev-parse': sha, 'status': dirty, 'tag': tags, 'rev-list': count}
    return lambda root, *args: shallow if '--is-shallow-repository' in args else answers[args[0]]


def cmake():
    """CMake from the PATH or the Qt tools, or None."""
    try:
        return shutil.which('cmake') or str(workspace.qt_cmake())
    except config.Unavailable:
        return None


class VersionTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        files = ['VERSION', *version.PACKAGE_XML, *version.CMAKE_PROJECTS, *version.CMAKE_PROJECT_VER]
        for name in files:
            (self.root / name).parent.mkdir(parents=True, exist_ok=True)
            shutil.copy(ROOT / name, self.root / name)

    def write(self, name, text):
        (self.root / name).write_text(text, encoding='utf-8')

    def test_the_repository_agrees(self):
        self.assertEqual(version.check(ROOT), [])

    def test_base_must_be_semver(self):
        for text in ['0.1', 'v0.1.0', '01.2.3', '0.1.0-rc1', '']:
            self.write('VERSION', text + '\n')
            with self.assertRaises(ValueError):
                version.base(self.root)
        self.write('VERSION', ' 2.10.0 \n')
        self.assertEqual(version.base(self.root), '2.10.0')

    def test_full_version_suffix(self):
        self.write('VERSION', '0.1.0\n')
        cases = [
            (dict(), '0.1.0+gabc1234'),
            (dict(dirty=' M file'), '0.1.0+gabc1234.dirty'),
            (dict(tags='v0.1.0'), '0.1.0'),
            (dict(tags='other\nv0.1.0'), '0.1.0'),
            (dict(tags='v0.1.0', dirty=' M file'), '0.1.0+gabc1234.dirty'),
            (dict(tags='v0.1.1'), '0.1.0+gabc1234'),
            (dict(tags='v0.1.0-rc'), '0.1.0+gabc1234'),
        ]
        for answers, expected in cases:
            self.assertEqual(version.full(self.root, git=fake_git(**answers), environ={}), expected, answers)
        self.assertEqual(version.full(self.root, git=lambda root, *args: None, environ={}), '0.1.0')
        # The longest form fits esp_app_desc_t.version (31 characters).
        self.assertLessEqual(len(version.full(self.root, git=fake_git(dirty='x'), environ={})), 31)

    def test_environment_override(self):
        # validate.py passes the Windows checkout's version into WSL builds, and CI the Main version.
        self.write('VERSION', '0.1.9\n')
        for given in TAKEN:
            self.assertEqual(version.full(self.root, git=fake_git(), environ={'DRIVELINK_VERSION_FULL': given}),
                             given)
        for wrong in REFUSED:
            with self.assertRaises(ValueError, msg=wrong):
                version.full(self.root, git=fake_git(), environ={'DRIVELINK_VERSION_FULL': wrong})
        self.assertEqual(version.full(self.root, git=fake_git(), environ={'DRIVELINK_VERSION_FULL': ''}),
                         '0.1.9+gabc1234')

    @unittest.skipUnless(cmake() or config.CI, 'needs CMake')
    def test_cmake_takes_the_same_versions(self):
        self.write('VERSION', '0.1.9\n')
        (self.root / 'cmake').mkdir(exist_ok=True)
        shutil.copy(ROOT / 'cmake/DriveLinkVersion.cmake', self.root / 'cmake')
        self.write('print.cmake', 'include(${CMAKE_CURRENT_LIST_DIR}/cmake/DriveLinkVersion.cmake)\n'
                                  'message(STATUS "full=${DRIVELINK_VERSION_FULL} base=${DRIVELINK_VERSION}")\n')

        def read(given):
            return subprocess.run([cmake(), '-P', str(self.root / 'print.cmake')], capture_output=True, text=True,
                                  env=dict(os.environ, DRIVELINK_VERSION_FULL=given))
        for given in TAKEN:
            self.assertIn(f'full={given} base=0.1.9\n', read(given).stdout)
        for wrong in REFUSED:
            done = read(wrong)
            self.assertNotEqual(done.returncode, 0, wrong)
            self.assertIn('does not extend VERSION', ' '.join(done.stderr.split()), wrong)

    def test_main_version(self):
        self.write('VERSION', '0.1.9\n')
        sha = '1234567' + 33 * 'f'
        self.assertEqual(version.main_version(self.root, git=fake_git(sha=sha)), '0.1.10-main.2982+g1234567')
        for wrong, answers in [('needs git', dict(sha=None)), ('shallow', dict(shallow='true')),
                               ('have changes', dict(dirty=' M file')), ('have changes', dict(dirty=None)),
                               ('is not a Main version', dict(count=''))]:
            with self.assertRaisesRegex(ValueError, wrong):
                version.main_version(self.root, git=fake_git(**dict(dict(sha=sha), **answers)))
        # It must fit the 31 characters of the app descriptors.
        self.write('VERSION', '100.100.100\n')
        with self.assertRaisesRegex(ValueError, 'at most 31'):
            version.main_version(self.root, git=fake_git(sha=sha, count='1000000'))

    def test_channels(self):
        for text, expected in [('0.3.3', 'release'), ('0.3.3-main.2982+g1234567', 'main'), ('0.3.3+gabc1234', 'dev'),
                               ('0.3.3+gabc1234.dirty', 'dev'), ('0.3.3-main.2982+g1234567.dirty', 'dev')]:
            self.assertEqual(version.channel(text), expected, text)

    def test_check_reports_each_mismatch(self):
        self.assertEqual(version.check(self.root), [])
        major, minor, patch = (int(part) for part in version.base(self.root).split('.'))
        self.write('VERSION', f'{major}.{minor}.{patch + 1}\n')
        problems = version.check(self.root)
        self.assertEqual(len(problems), len(version.PACKAGE_XML))
        self.assertTrue(all('<version>' in line for line in problems))

    def test_check_refuses_literal_cmake_versions(self):
        path = version.CMAKE_PROJECTS[1]
        text = (self.root / path).read_text(encoding='utf-8')
        self.write(path, text.replace('VERSION ${DRIVELINK_VERSION} LANGUAGES', 'VERSION 0.1.0 LANGUAGES'))
        self.assertEqual(len(version.check(self.root)), 1)
        path = version.CMAKE_PROJECT_VER[0]
        text = (self.root / path).read_text(encoding='utf-8')
        self.write(path, text.replace('set(PROJECT_VER "${DRIVELINK_VERSION_FULL}")', 'set(PROJECT_VER "1.0")'))
        self.assertEqual(len(version.check(self.root)), 2)

    def test_check_covers_the_f411_bootloader_version(self):
        # The bootloaders put the build's version in the handoff (boot_main.cpp).
        path = 'aux_controller/targets/stm32f411/CMakeLists.txt'
        text = (self.root / path).read_text(encoding='utf-8')
        self.write(path, text.replace(' src/boot_main.cpp', ''))
        self.assertEqual(version.check(self.root), [f'{path}: src/boot_main.cpp must get DRIVELINK_F411_VERSION'])
        self.write(path, text.replace('=\\"${DRIVELINK_VERSION_FULL}\\"', '=\\"0.0.1\\"'))
        self.assertEqual(version.check(self.root), [f'{path}: DRIVELINK_F411_VERSION must be set to DRIVELINK_VERSION_FULL'])

    def test_check_covers_the_h723_version(self):
        path = 'firmware/targets/stm32h723/CMakeLists.txt'
        text = (self.root / path).read_text(encoding='utf-8')
        unset = f'{path}: DRIVELINK_H723_VERSION must be set to DRIVELINK_VERSION_FULL'
        through = 'set(_h723_app_version "${DRIVELINK_VERSION_FULL}")'
        cases = [
            ('    VERSION ${DRIVELINK_VERSION}\n', '    VERSION 0.0.1\n',
             f'{path}: project() must take VERSION ${{DRIVELINK_VERSION}} from DriveLinkVersion.cmake'),
            (' src/platform_hooks.cpp\n    PROPERTIES', '\n    PROPERTIES',
             f'{path}: src/platform_hooks.cpp must get DRIVELINK_H723_VERSION'),
            ('=\\"${_h723_app_version}\\"', '=\\"0.0.1\\"', unset),
            # The version goes through a variable: it must start as, and only be set to, the full version.
            (through, 'set(_h723_app_version "0.0.1")', unset),
            (through, through + '\nset(_h723_app_version "0.0.1")', unset),
            (through, '', unset),
        ]
        for old, new, problem in cases:
            with self.subTest(new=new):
                self.assertEqual(text.count(old), 1)
                self.write(path, text.replace(old, new))
                self.assertEqual(version.check(self.root), [problem])

    def test_bad_version_file_is_one_problem(self):
        self.write('VERSION', 'one\n')
        self.assertEqual(len(version.check(self.root)), 1)


if __name__ == '__main__':
    unittest.main()
