"""The ESP32-S3 images: fragments on disk, the generated-config check and the names."""
import io
from pathlib import Path
import sys
import tempfile
import unittest
import unittest.mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import s3_images

TARGET = ROOT / 'firmware/targets/esp32s3'


def header(*options, name=None):
    text = ''.join(f'#define CONFIG_{option} 1\n' for option in options)
    return text + (f'#define CONFIG_DRIVELINK_IMAGE_NAME "{name}"\n' if name else '')


def settings(path):
    """{option: value} of a defaults file, `# CONFIG_X is not set` as 'n'."""
    found = {}
    for line in path.read_text(encoding='utf-8').splitlines():
        if line.startswith('CONFIG_'):
            key, value = line.split('=', 1)
            found[key[len('CONFIG_'):]] = value
        elif line.startswith('# CONFIG_') and line.endswith(' is not set'):
            found[line[len('# CONFIG_'):-len(' is not set')]] = 'n'
    return found


GOOD = {
    'generic': header('SPIRAM', 'ESPTOOLPY_FLASHSIZE_4MB', 'SPIRAM_MODE_OCT', 'SPIRAM_IGNORE_NOTFOUND',
                      'COMPILER_OPTIMIZATION_SIZE', name='esp32s3'),
    'r8-xip': header('SPIRAM', 'ESPTOOLPY_FLASHSIZE_4MB', 'SPIRAM_MODE_OCT', 'SPIRAM_XIP_FROM_PSRAM',
                     'SPIRAM_FETCH_INSTRUCTIONS', 'SPIRAM_RODATA', 'COMPILER_OPTIMIZATION_SIZE',
                     name='esp32s3-r8-xip'),
    'r2-xip': header('SPIRAM', 'ESPTOOLPY_FLASHSIZE_4MB', 'SPIRAM_MODE_QUAD', 'SPIRAM_XIP_FROM_PSRAM',
                     'SPIRAM_FETCH_INSTRUCTIONS', 'SPIRAM_RODATA', 'COMPILER_OPTIMIZATION_SIZE',
                     name='esp32s3-r2-xip'),
}


class FragmentTest(unittest.TestCase):
    def test_every_image_s_fragment_exists_and_only_the_images_use_fragments(self):
        self.assertEqual(s3_images.defaults('generic'), 'sdkconfig.defaults')
        for image, fragment in s3_images.IMAGES.items():
            if fragment:
                self.assertTrue((TARGET / fragment).is_file(), fragment)
                self.assertEqual(s3_images.defaults(image), f'sdkconfig.defaults;{fragment}')
        self.assertFalse((TARGET / 'sdkconfig.xip').exists())

    def test_the_base_is_the_generic_image_on_the_4mb_setting(self):
        base = settings(TARGET / 'sdkconfig.defaults')
        self.assertEqual(base['ESPTOOLPY_FLASHSIZE_4MB'], 'y')
        self.assertFalse([key for key in base if key.startswith('ESPTOOLPY_FLASHSIZE_') and key.endswith('MB')
                          and key != 'ESPTOOLPY_FLASHSIZE_4MB'])
        self.assertEqual((base['SPIRAM'], base['SPIRAM_MODE_OCT'], base['SPIRAM_IGNORE_NOTFOUND']), ('y', 'y', 'y'))
        self.assertEqual(base['DRIVELINK_IMAGE_NAME'], '"esp32s3"')
        self.assertNotIn('SPIRAM_XIP_FROM_PSRAM', base)

    def test_the_xip_fragments_require_psram_and_only_r2_changes_the_mode(self):
        for image, mode in (('r8-xip', None), ('r2-xip', 'SPIRAM_MODE_QUAD')):
            with self.subTest(image=image):
                found = settings(TARGET / s3_images.IMAGES[image])
                want = {'SPIRAM_XIP_FROM_PSRAM': 'y', 'SPIRAM_IGNORE_NOTFOUND': 'n',
                        'DRIVELINK_IMAGE_NAME': f'"{s3_images.NAMES[image]}"'}
                if mode:
                    want[mode] = 'y'
                self.assertEqual(found, want)

    def test_only_the_debug_overlay_leaves_os(self):
        # Set in the base alone: a fragment or the bench overlay that changed it
        # would ship or measure other code than the images run (issue 427).
        levels = {path.name: [key for key in settings(path) if key.startswith('COMPILER_OPTIMIZATION_')]
                  for path in TARGET.glob('sdkconfig.*')}
        self.assertEqual({name: found for name, found in levels.items() if found},
                         {'sdkconfig.defaults': ['COMPILER_OPTIMIZATION_SIZE'],
                          'sdkconfig.debug': ['COMPILER_OPTIMIZATION_DEBUG']})
        for project in ('aux_controller/targets/esp32s3', 'firmware/test/uart_comm'):
            with self.subTest(project=project):
                self.assertEqual(settings(ROOT / project / 'sdkconfig.defaults')['COMPILER_OPTIMIZATION_SIZE'], 'y')

    def test_the_hil_app_uses_the_same_flash_setting(self):
        found = settings(ROOT / 'firmware/test/uart_comm/sdkconfig.defaults')
        self.assertEqual([key for key in found if key.startswith('ESPTOOLPY_FLASHSIZE_')], ['ESPTOOLPY_FLASHSIZE_4MB'])


class CheckTest(unittest.TestCase):
    def test_each_image_s_own_settings_pass_and_the_others_fail(self):
        for image in s3_images.IMAGES:
            for built, content in GOOD.items():
                with self.subTest(image=image, built=built):
                    self.assertEqual(not s3_images.problems(image, content), image == built)

    def test_the_image_name_must_match(self):
        content = GOOD['r8-xip'].replace('esp32s3-r8-xip', 'esp32s3-r2-xip')
        self.assertEqual(s3_images.problems('r8-xip', content),
                         ['CONFIG_DRIVELINK_IMAGE_NAME must be "esp32s3-r8-xip" for r8-xip'])
        self.assertTrue(s3_images.problems('generic', header('SPIRAM', 'ESPTOOLPY_FLASHSIZE_4MB',
                                                             'SPIRAM_MODE_OCT', 'SPIRAM_IGNORE_NOTFOUND')))

    def test_a_missing_setting_is_named(self):
        content = GOOD['r2-xip'].replace('#define CONFIG_SPIRAM_MODE_QUAD 1\n', '')
        self.assertEqual(s3_images.problems('r2-xip', content), ['CONFIG_SPIRAM_MODE_QUAD must be on for r2-xip'])
        content = GOOD['generic'].replace('ESPTOOLPY_FLASHSIZE_4MB', 'ESPTOOLPY_FLASHSIZE_16MB')
        self.assertEqual(s3_images.problems('generic', content),
                         ['CONFIG_ESPTOOLPY_FLASHSIZE_4MB must be on for generic',
                          'CONFIG_ESPTOOLPY_FLASHSIZE_16MB must be off for generic'])

    def test_a_build_at_another_level_fails_and_only_debug_is_at_og(self):
        for image in s3_images.IMAGES:
            with self.subTest(image=image):
                at_og = GOOD[image].replace('OPTIMIZATION_SIZE', 'OPTIMIZATION_DEBUG')
                self.assertEqual(s3_images.problems(image, at_og),
                                 [f'CONFIG_COMPILER_OPTIMIZATION_SIZE must be on for {image}',
                                  f'CONFIG_COMPILER_OPTIMIZATION_DEBUG must be off for {image}'])
                self.assertEqual(s3_images.problems(image, at_og, debug=True), [])
                self.assertTrue(s3_images.problems(image, GOOD[image], debug=True))

    def test_the_flash_size_override_and_psram_malloc_stay_off(self):
        for image in s3_images.IMAGES:
            for option in ('SPI_FLASH_SIZE_OVERRIDE', 'SPIRAM_USE_MALLOC'):
                with self.subTest(image=image, option=option):
                    self.assertEqual(s3_images.problems(image, GOOD[image] + header(option)),
                                     [f'CONFIG_{option} must be off for {image}'])

    def test_fresh_deletes_only_an_xip_image_s_sdkconfig(self):
        with tempfile.TemporaryDirectory() as tmp:
            target = Path(tmp)
            for build in ('build', 'build_r8-xip', 'build_r2-xip'):
                (target / build).mkdir()
                (target / build / 'sdkconfig').write_text('old', encoding='utf-8')
            s3_images.fresh('generic', target)
            s3_images.fresh('r8-xip', target)
            self.assertTrue((target / 'build/sdkconfig').exists())
            self.assertFalse((target / 'build_r8-xip/sdkconfig').exists())
            self.assertTrue((target / 'build_r2-xip/sdkconfig').exists())
            s3_images.fresh('r8-xip', target)  # already gone: no error
            s3_images.fresh('r2-xip', target / 'missing')

    def test_the_cli_exits_nonzero_on_a_mismatch(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'sdkconfig.h'
            path.write_text(GOOD['generic'] + '/* #undef CONFIG_SPIRAM_RODATA */\n', encoding='utf-8')
            with unittest.mock.patch('sys.stdout'):
                self.assertEqual(s3_images.main(['check', 'generic', str(path)]), 0)
            with self.assertRaises(SystemExit) as caught:
                s3_images.main(['check', 'r8-xip', str(path)])
            self.assertIn('CONFIG_SPIRAM_XIP_FROM_PSRAM must be on for r8-xip', str(caught.exception.code))
            self.assertIn('delete firmware/targets/esp32s3/sdkconfig', str(caught.exception.code))



class BuildFolderTest(unittest.TestCase):
    """An app image that holds the checkout's path has a size that depends on the folder (issue 429)."""

    def test_only_strings_under_the_checkout_are_found(self):
        root = Path('/work/drivelink')
        content = (b'\xe9\x00./main/main.cpp\0/IDF/components/heap/heap_caps.c\0/work/drivelink2/a.cpp\0'
                   b'/work/drivelink/firmware/b.hpp\0\xff/WORK/drivelink\\firmware\\a.cpp\0'
                   b'/work/drivelink/firmware/b.hpp\0')
        self.assertEqual(s3_images.checkout_paths(content, root),
                         ['/WORK/drivelink\\firmware\\a.cpp', '/work/drivelink/firmware/b.hpp'])
        self.assertEqual(s3_images.checkout_paths(b'firmware/b.hpp\0', root), [])

    def test_the_cli_names_the_paths(self):
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / 'app.bin'
            binary.write_bytes(b'firmware/b.hpp\0')
            with unittest.mock.patch('sys.stdout'):
                self.assertEqual(s3_images.main(['paths', str(binary)]), 0)
            source = (ROOT / 'firmware/b.hpp').as_posix()
            binary.write_bytes(b'\0' + source.encode() + b'\0')
            with self.assertRaises(SystemExit) as caught:
                s3_images.main(['paths', str(binary)])
            self.assertIn(source, str(caught.exception.code))


class NamesTest(unittest.TestCase):
    def test_every_image_has_a_release_name_and_a_boards_line(self):
        self.assertEqual(list(s3_images.NAMES), list(s3_images.IMAGES))
        self.assertEqual(list(s3_images.BOARDS), list(s3_images.IMAGES))
        self.assertEqual([s3_images.name(image) for image in s3_images.IMAGES],
                         ['esp32s3', 'esp32s3-r8-xip', 'esp32s3-r2-xip'])

    def test_build_dir_is_build_for_generic_and_build_image_otherwise(self):
        target = Path('/t')
        self.assertEqual(s3_images.build_dir('generic', target), target / 'build')
        self.assertEqual(s3_images.build_dir('r8-xip', target), target / 'build_r8-xip')
        self.assertEqual(s3_images.build_dir('r2-xip', target), target / 'build_r2-xip')

    def test_names_prints_the_release_names_in_order(self):
        with unittest.mock.patch('sys.stdout', new_callable=io.StringIO) as out:
            self.assertEqual(s3_images.main(['names']), 0)
        self.assertEqual(out.getvalue().split(), ['esp32s3', 'esp32s3-r8-xip', 'esp32s3-r2-xip'])


if __name__ == '__main__':
    unittest.main()
