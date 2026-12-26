"""qmllint in the check host-linux: the step, and the setting that makes a warning fail it."""
import configparser
import unittest
from unittest import mock

from . import _helpers  # noqa: F401  (puts tools/ on sys.path)
from validation import config, plans, toolchains


class QmllintTest(unittest.TestCase):
    def steps(self, probe):
        with mock.patch.object(toolchains, 'linux_probe', return_value=probe), \
                mock.patch.object(toolchains, 'ccache_env', return_value={}):
            return plans.plan_host_linux('4')

    def test_it_follows_the_build_on_linux_and_in_wsl(self):
        wsl = (['wsl.exe'], {}, '/home/u', '/home/u/.cache/drivelink/wt', '/usr/bin/ccache')
        for probe in (None, wsl):
            steps = self.steps(probe)
            self.assertEqual([step.title for step in steps],
                             ['configure', 'build', 'qmllint', 'test', 'installed packages'])
            self.assertEqual(steps[2].argv[-2:], ['--target', 'drivelink_gui_style_qmllint'])
            self.assertEqual(steps[2].kind, 'test')  # it compiles nothing, so it takes no build slot

    def test_the_target_is_that_of_the_style_module(self):
        build = (config.ROOT / 'host/gui/style/CMakeLists.txt').read_text(encoding='utf-8')
        module = plans.QMLLINT_TARGET.removesuffix('_qmllint')
        self.assertIn(f'qt_add_qml_module({module}\n', build)

    def test_one_warning_fails_it(self):
        # Beside style/ and theme/: qmllint takes a file's settings from the folders above it.
        settings = configparser.ConfigParser()
        settings.read(config.ROOT / 'host/gui/.qmllint.ini', encoding='utf-8')
        self.assertEqual(settings['General']['MaxWarnings'], '0')
        self.assertEqual([path.parent.name for path in (config.ROOT / 'host/gui').glob('*/.qmllint.ini')], [])


if __name__ == '__main__':
    unittest.main()
