import argparse
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest
from unittest import mock
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
import guide
import release as dl_release
from validation import toolchains


def png_bytes(width, height):
    """Minimal PNG header sufficient for png_size() validation."""
    return (b'\x89PNG\r\n\x1a\n'
            + struct.pack('>I', 13) + b'IHDR'
            + struct.pack('>IIBBBBB', width, height, 8, 2, 0, 0, 0)
            + b'\x00\x00\x00\x00')


class GuideTest(unittest.TestCase):
    def setUp(self):
        self.temporary = TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.site = self.root / 'site'

    def page(self, slug, body=''):
        guide.write(self.site / slug / 'index.html', '<!doctype html><main>' + body + '</main>')

    def minimal_site(self):
        for slug in guide.doc_slugs():
            self.page(slug)
        self.page('third-party', '<h1>Third-party notices</h1>')
        guide.write(self.site / '404.html', '<!doctype html><main><h1>404</h1></main>')
        guide.write(self.site / 'pagefind/pagefind-entry.json', '{}')
        guide.write(self.site / '.nojekyll', '')

    def make_firmware(self, version_str='1.0.0', offset='0x0', flash_size='4MB', image='esp32s3'):
        firmware = self.root / 'firmware'
        settings = {'flash_mode': 'dio', 'flash_freq': '80m', 'flash_size': flash_size}
        package = {
            'version': version_str,
            'image': image,
            'chip': 'esp32s3',
            'flash_settings': settings,
            'merged': {'offset': offset, 'file': guide.MERGED},
        }
        guide.write(firmware / 'flash_args.json', json.dumps(package))
        (firmware / guide.MERGED).write_bytes(b'firmware fixture')
        return firmware

    def make_screenshots(self, width=1920, height=1080):
        shots = self.root / 'screenshots'
        scenarios = json.loads(guide.read(guide.GUIDE / 'screenshots.json'))
        payload = png_bytes(width, height)
        for scenario in scenarios:
            folder = shots / scenario
            folder.mkdir(parents=True, exist_ok=True)
            (folder / f'{scenario}-light.png').write_bytes(payload)
            (folder / f'{scenario}-dark.png').write_bytes(payload)
        return shots

    def prepare_args(self, **overrides):
        defaults = dict(
            firmware=None,
            screenshots=None,
            release=False,
            apt_url=guide.PAGES_URL,
            fingerprint=None,
        )
        defaults.update(overrides)
        return argparse.Namespace(**defaults)

    def test_doc_slugs_include_home_and_all_new_pages(self):
        slugs = guide.doc_slugs()
        self.assertIn('', slugs)
        self.assertEqual(len(slugs), 154)
        for slug in ('start', 'apt', 'flash', 'firmware-images', 'pc/config', 'pc/settings', 'pc/servo',
                     'concepts/protocol', 'reference/cli', 'reference/vdev',
                     'concepts/pins', 'concepts/aux-controller', 'reference/boards',
                     'reference/h723', 'reference/diagnostics',
                     'handbook', 'handbook/how-to-read', 'handbook/decisions'):
            self.assertIn(slug, slugs)

    def test_agent_rules_files_beside_the_pages_are_no_pages(self):
        docs = self.root / 'docs'
        guide.write(docs / 'index.mdx', '---\ntitle: Home\n---\n')
        self.handbook_page(docs, 'index.mdx', 'title: Handbook\nkind: overview\n')
        guide.write(docs / 'handbook/CLAUDE.md', '# Rules\n')
        guide.write(docs / 'handbook/AGENTS.md', '# Rules\n')
        self.assertEqual(guide.doc_slugs(docs), ['', 'handbook'])
        guide.check_handbook_pages(docs, tracked=set())
        # Starlight's loader leaves out the same names (handbook/D-45).
        config = guide.read(guide.GUIDE / 'src/content.config.ts')
        self.assertEqual(guide.RULES_FILES, {'CLAUDE.md', 'AGENTS.md'})
        self.assertIn("'!**/{CLAUDE,AGENTS}.md'", config)

    def test_page_kinds_match_the_site_schema(self):
        source = guide.read(guide.GUIDE / 'src/scripts/handbook.ts')
        listed = re.search(r'HANDBOOK_KINDS = \[([^\]]*)\]', source).group(1)
        self.assertEqual(tuple(re.findall(r"'(\w+)'", listed)), guide.HANDBOOK_KINDS)
        # Every kind has an example page.
        pages = guide.page_files(guide.GUIDE / 'src/content/docs/handbook')
        self.assertEqual({guide.front_matter(page)['kind'] for page in pages}, set(guide.HANDBOOK_KINDS))

    def test_section_switch_and_sidebar_are_checked(self):
        self.minimal_site()
        switch = ('<ul class="dl-sections"><li><a href="/drivelink_v2/start/"{}>Guide</a></li>'
                  '<li><a href="/drivelink_v2/handbook/"{}>Handbook</a></li></ul>')
        current = ' aria-current="true"'
        handbook_link = '<nav class="sidebar"><a href="/drivelink_v2/handbook/glossary/">Glossary</a>{}</nav>'
        self.page('handbook', handbook_link.format(switch.format('', current)))
        guide.check_site(self.site)
        bad = {
            'the wrong section is current': handbook_link.format(switch.format(current, '')),
            'no section is current': handbook_link.format(switch.format('', '')),
            'a Guide page in the Handbook sidebar': '<nav class="sidebar">' + switch.format('', current)
                                                    + '<a href="/drivelink_v2/apt/">Apt</a></nav>',
        }
        for name, body in bad.items():
            with self.subTest(name):
                self.page('handbook', body)
                with self.assertRaisesRegex(guide.GuideError, 'handbook/index.html: (section switch|sidebar)'):
                    guide.check_site(self.site)

    def test_protocol_data_emits_modules_enums_and_diagnostics(self):
        data = guide.protocol_data()
        self.assertRegex(data['descriptorHash'], r'^0x[0-9A-F]{8}$')
        types_by_name = {t['type']: t for t in data['types']}
        self.assertIn('actuator.pwm_dir', types_by_name)
        self.assertIn('actuator.servo_pwm', types_by_name)
        pwm = types_by_name['actuator.pwm_dir']
        self.assertTrue(pwm['params'])
        self.assertTrue(pwm['signals'])
        pid = types_by_name['controller.cascade_pid']
        self.assertTrue(pid['inputs'])
        self.assertTrue(pid['actions'])

        results = {r['name']: r['code'] for r in data['results']}
        self.assertEqual(results['Fault'], 9)
        details = {d['name']: d['code'] for d in data['details']}
        self.assertEqual(details['FaultLatched'], 38)

        diag_by_name = {d['name']: d for d in data['diagnostics']}
        self.assertIn('CrcError', diag_by_name)
        self.assertIn('ConfigInvalid', diag_by_name)
        self.assertIn('severity', diag_by_name['CrcError'])
        self.assertIn('blocksArm', diag_by_name['CrcError'])

    def test_prepare_writes_generated_json_and_syncs_vendor_and_notices(self):
        public_dir = self.root / 'public'
        out_json = self.root / 'generated.json'
        written = guide.prepare_astro(self.prepare_args(), public_dir=public_dir, output=out_json)
        self.assertEqual(written, out_json)

        data = json.loads(guide.read(out_json))
        self.assertEqual(data['basePath'], '/drivelink_v2')
        self.assertFalse(data['releaseMode'])
        self.assertTrue(data['fingerprintIsOfficial'])
        self.assertFalse(data['flasher']['available'])
        self.assertEqual(data['firmware'], guide.firmware_entries(guide.version.base()))
        self.assertNotIn('firmware', data['assets'])
        self.assertEqual(len(data['screenshots']), 19)
        self.assertTrue(all(not s['available'] for s in data['screenshots'].values()))
        self.assertIn('protocol', data)
        self.assertTrue((public_dir / 'esp-web-tools/install-button.js').is_file())
        self.assertTrue((public_dir / 'third-party/index.html').is_file())
        self.assertTrue((public_dir / 'third-party/NOTICES.md').is_file())
        self.assertFalse((public_dir / 'flash').exists())

    def test_prepare_writes_the_decisions_and_initiatives_sections(self):
        out_json = self.root / 'generated.json'
        guide.prepare_astro(self.prepare_args(), public_dir=self.root / 'public', output=out_json)
        data = json.loads(guide.read(out_json))

        logs = {log['initiative']: log for log in data['decisions']}
        self.assertTrue(logs['multi_controller']['frozen'])
        self.assertEqual(logs['multi_controller']['path'], 'docs/decisions/multi_controller.md')
        for log in logs.values():
            self.assertEqual(log['frozen'], log['path'].startswith('docs/decisions/'), log['path'])
        self.assertEqual(logs['hil_automation']['rows'], [])
        rows = {row['id']: row for log in data['decisions'] for row in log['rows']}
        # An ID built at run time: the docs check refuses bare and unresolved ones in this file's text.
        first = 'handbook/' + 'D' + '-1'
        self.assertEqual(set(rows[first]), {'id', 'date', 'area', 'text', 'status', 'superseded_by', 'cited_by'})
        self.assertTrue(all(row['status'] in ('active', 'superseded', 'partly superseded') for row in rows.values()))
        superseded = [row for row in rows.values() if row['superseded_by']]
        self.assertTrue(superseded)
        self.assertTrue(all(s['id'] in rows for row in superseded for s in row['superseded_by']))
        self.assertTrue(any(row['cited_by'] for row in rows.values()))

        # Any initiative may finish and leave plans/, so no test value names one.
        self.assertTrue(data['initiatives'])
        for initiative in data['initiatives']:
            with self.subTest(initiative=initiative['name']):
                self.assertEqual(set(initiative), {'name', 'title', 'state', 'base', 'phases'})
                self.assertTrue(initiative['phases'])
                ids = {phase['id'] for phase in initiative['phases']}
                self.assertEqual(len(ids), len(initiative['phases']))
                for phase in initiative['phases']:
                    self.assertEqual(set(phase), {'id', 'scope', 'depends', 'difficulty', 'importance', 'state', 'prs'})
        phases = [phase for initiative in data['initiatives'] for phase in initiative['phases']]
        self.assertTrue(any(phase['state'] == 'merged' and phase['prs'] for phase in phases))
        self.assertTrue(any(phase['depends'] for phase in phases))

    def test_asset_links_normalize_tilde_for_github_releases(self):
        self.assertEqual(
            guide.asset_url('drivelink_1.0.0~ubuntu26.04_amd64.deb', '1.0.0'),
            guide.PROJECT + '/releases/download/v1.0.0/drivelink_1.0.0.ubuntu26.04_amd64.deb',
        )
        entries = guide.asset_entries('1.0.0')
        self.assertEqual(entries['gui_amd64']['filename'], 'drivelink_1.0.0~ubuntu26.04_amd64.deb')
        self.assertTrue(entries['gui_amd64']['url'].endswith('/drivelink_1.0.0.ubuntu26.04_amd64.deb'))

    def test_firmware_links_name_a_zip_per_image_after_the_single_image_releases(self):
        # Up to v0.3.2: one zip for the 16 MB table, and the pages say the images aren't out.
        single = guide.firmware_entries('0.3.2')
        self.assertFalse(single['images'])
        self.assertEqual(single['flashSize'], '16 MB')
        self.assertEqual([p['filename'] for p in single['packages']], ['drivelink-firmware-0.3.2.zip'])
        self.assertIsNone(single['packages'][0]['image'])
        self.assertEqual(single['packages'][0]['url'],
                         guide.PROJECT + '/releases/download/v0.3.2/drivelink-firmware-0.3.2.zip')

        # Every later release: one zip per image, generic first, as the release job publishes them.
        for release in ('0.3.3', '0.4.0', '1.0.0'):
            entries = guide.firmware_entries(release)
            self.assertTrue(entries['images'])
            self.assertEqual(entries['flashSize'], '4 MB')
            self.assertEqual([p['image'] for p in entries['packages']],
                             ['esp32s3', 'esp32s3-r8-xip', 'esp32s3-r2-xip'])
            self.assertEqual([p['filename'] for p in entries['packages']],
                             dl_release.firmware_assets(release))
            for package in entries['packages']:
                self.assertEqual(package['url'], guide.asset_url(package['filename'], release))
                self.assertTrue(entries['imageDescriptions'][package['image']].strip())

    def test_esptool_flags_follow_the_linked_release(self):
        package = {'flash_settings': {'flash_mode': 'dio', 'flash_size': '4MB', 'flash_freq': '40m'}}
        # The single-image release keeps its 16 MB flags, even beside a newer local package.
        self.assertEqual(guide.esptool_settings('0.3.2', None)['flash_size'], '16MB')
        self.assertEqual(guide.esptool_settings('0.3.2', package)['flash_size'], '16MB')
        # Later releases: the package's flags, or the images' 4 MB flags without one.
        self.assertEqual(guide.esptool_settings('0.4.0', package), package['flash_settings'])
        self.assertEqual(guide.esptool_settings('0.4.0', None), guide.IMAGE_SETTINGS)
        self.assertEqual(guide.esptool_settings('0.4.0', {'flash_settings': None}), guide.IMAGE_SETTINGS)
        self.assertEqual(
            guide.esptool_command(guide.IMAGE_SETTINGS),
            '-m esptool --chip esp32s3 -p PORT -b 921600 write_flash '
            '--flash_mode dio --flash_size 4MB --flash_freq 80m 0x0 drivelink-merged.bin')

    def test_firmware_manifest_staging_and_esptool_share_input(self):
        firmware = self.make_firmware('1.0.0')
        info = guide.firmware_info(firmware, '1.0.0', strict=True)
        public_dir = self.root / 'public'
        flasher = guide.stage_public_firmware(public_dir, firmware, info)
        self.assertTrue(flasher['available'])
        self.assertEqual(flasher['version'], '1.0.0')
        self.assertEqual(flasher['image'], 'esp32s3')
        self.assertEqual(flasher['manifestUrl'], '/drivelink_v2/flash/manifest.json')
        self.assertEqual(flasher['scriptUrl'], '/drivelink_v2/esp-web-tools/install-button.js')

        manifest = json.loads(guide.read(public_dir / 'flash/manifest.json'))
        self.assertEqual(manifest['version'], '1.0.0')
        self.assertEqual(manifest['builds'], [
            {'chipFamily': 'ESP32-S3', 'parts': [{'path': guide.MERGED, 'offset': 0}]},
        ])
        self.assertEqual((public_dir / 'flash' / guide.MERGED).read_bytes(), b'firmware fixture')
        self.assertIn('--flash_size 4MB', guide.esptool_command(guide.esptool_settings('1.0.0', info)))

        # Clearing firmware removes previously staged flash/ directory.
        cleared = guide.stage_public_firmware(public_dir, None, None)
        self.assertFalse(cleared['available'])
        self.assertFalse((public_dir / 'flash').exists())

        with self.assertRaisesRegex(guide.GuideError, 'does not match'):
            guide.firmware_info(firmware, '2.0.0', strict=True)
        # A preview takes the firmware of any build after the release, a release build only its own.
        for built in ('1.0.0+gabc1234', '1.0.1-main.2982+gabc1234'):
            package = self.make_firmware(built)
            self.assertEqual(guide.firmware_info(package, '1.0.0', strict=False)['version'], built)
            with self.assertRaisesRegex(guide.GuideError, 'does not match'):
                guide.firmware_info(package, '1.0.0', strict=True)

        bad_fw = self.make_firmware('1.0.0', offset='0x20000')
        with self.assertRaisesRegex(guide.GuideError, 'offset 0'):
            guide.firmware_info(bad_fw, '1.0.0', strict=True)

        # Every image is built for the 4 MB table; a 16 MB package is not one of ours.
        old_size = self.make_firmware('1.0.0', flash_size='16MB')
        with self.assertRaisesRegex(guide.GuideError, 'flash_size: 16MB'):
            guide.firmware_info(old_size, '1.0.0', strict=True)

        # The web flasher installs the generic image, which runs on any board.
        for image in ('esp32s3-r8-xip', 'esp32s3-r2-xip', None):
            xip = self.make_firmware('1.0.0', image=image)
            for strict in (True, False):
                with self.assertRaisesRegex(guide.GuideError, 'needs the esp32s3 image'):
                    guide.firmware_info(xip, '1.0.0', strict=strict)

    def test_strict_release_validation_and_screenshot_staging(self):
        public_dir = self.root / 'public'
        out_json = self.root / 'generated.json'

        with self.assertRaisesRegex(guide.GuideError, 'firmware package'):
            guide.firmware_info(None, '1.0.0', strict=True)
        with self.assertRaisesRegex(guide.GuideError, 'guide screenshots'):
            guide.stage_public_screenshots(public_dir, None, strict=True)
        with self.assertRaisesRegex(guide.GuideError, 'public apt URL'):
            guide.prepare_astro(
                self.prepare_args(release=True, apt_url='http://localhost:8000/drivelink_v2'),
                public_dir=public_dir, output=out_json,
            )
        with self.assertRaisesRegex(guide.GuideError, 'committed apt fingerprint'):
            guide.prepare_astro(
                self.prepare_args(release=True, fingerprint='0' * 40),
                public_dir=public_dir, output=out_json,
            )

        bad_shots = self.make_screenshots(width=800, height=600)
        with self.assertRaisesRegex(guide.GuideError, '1920×1080'):
            guide.stage_public_screenshots(public_dir, bad_shots, strict=True)

        release_ver = guide.version.base()
        firmware = self.make_firmware(release_ver)
        shots = self.make_screenshots(1920, 1080)
        guide.prepare_astro(
            self.prepare_args(release=True, firmware=firmware, screenshots=shots),
            public_dir=public_dir, output=out_json,
        )
        data = json.loads(guide.read(out_json))
        self.assertTrue(data['releaseMode'])
        self.assertTrue(data['flasher']['available'])
        self.assertTrue(all(s['available'] for s in data['screenshots'].values()))
        self.assertTrue((public_dir / 'images/screenshots/connect-light.png').is_file())
        self.assertTrue((public_dir / 'images/screenshots/connect-dark.png').is_file())

    def test_unknown_page_missing_search_and_nojekyll_fail(self):
        self.minimal_site()
        guide.check_site(self.site)

        self.page('unlisted')
        with self.assertRaisesRegex(guide.GuideError, 'disagree'):
            guide.check_site(self.site)
        (self.site / 'unlisted/index.html').unlink()
        (self.site / 'unlisted').rmdir()

        (self.site / 'pagefind/pagefind-entry.json').unlink()
        with self.assertRaisesRegex(guide.GuideError, 'search index'):
            guide.check_site(self.site)
        guide.write(self.site / 'pagefind/pagefind-entry.json', '{}')

        (self.site / '.nojekyll').unlink()
        with self.assertRaisesRegex(guide.GuideError, r'\.nojekyll'):
            guide.check_site(self.site)

    def test_checks_links_anchors_alt_assets_and_duplicate_svg_defs_ids(self):
        self.minimal_site()
        self.page('downloads', '<h1 id="files">Files</h1>')
        guide.write(
            self.site / '_astro/app.css',
            '.ok{background:url("data:image/svg+xml;base64,AAAA");}',
        )
        self.page(
            '',
            '<link rel="canonical" href="https://drivelinkorg.github.io/drivelink_v2/">'
            '<link rel="stylesheet" href="/drivelink_v2/_astro/app.css">'
            '<a href="/drivelink_v2/downloads/#files">Valid</a>'
            '<a href="https://example.com/">External link</a>'
            '<svg><defs><marker id="paths-arrow"></marker><pattern id="paths-dots"></pattern></defs></svg>',
        )
        guide.check_site(self.site)

        # Colliding SVG <defs> IDs across two inline diagrams on the same page must fail.
        self.page(
            'pc/wire',
            '<svg><defs><marker id="shared-arrow"></marker></defs></svg>'
            '<svg><defs><marker id="shared-arrow"></marker></defs></svg>',
        )
        with self.assertRaisesRegex(guide.GuideError, 'duplicate id shared-arrow'):
            guide.check_site(self.site)
        self.page('pc/wire', '')

        # Broken anchor, missing target, out-of-mount link, missing alt, external assets, bad CSS url.
        self.page(
            '',
            '<a href="/drivelink_v2/downloads/#typo">Wrong anchor</a>'
            '<a href="/drivelink_v2/invalid/">Wrong path</a>'
            '<a href="/downloads/">Outside mount</a>'
            '<script src="//example.com/code.js"></script>'
            '<img src="https://example.com/photo.png">'
            '<iframe src="/drivelink_v2/downloads/"></iframe>',
        )
        guide.write(self.site / '_astro/bad.css', '@import "https://cdn.example.com/font.css";')
        with self.assertRaises(guide.GuideError) as problem:
            guide.check_site(self.site)
        for message in ('missing anchor', 'missing target', 'leaves the site mount',
                        'missing alt', 'external or unsupported asset', 'unsupported tag <iframe>'):
            self.assertIn(message, str(problem.exception))

    def handbook_page(self, docs, name, front):
        guide.write(docs / 'handbook' / name, f'---\n{front}---\n\nText.\n')

    def test_handbook_front_matter_needs_a_kind_and_tracked_sources(self):
        docs = self.root / 'docs'
        tracked = {'tools/guide.py', 'tools/handbook/reference.py', 'docs/development.md'}
        # No handbook folder: nothing to check.
        guide.write(docs / 'index.mdx', '---\ntitle: Home\n---\n')
        guide.check_handbook_pages(docs, tracked=set())

        # The landing page may omit sources:; files and directories (with or without a
        # trailing slash) count when git tracks them.
        self.handbook_page(docs, 'index.mdx', 'title: Handbook\nkind: overview\n')
        self.handbook_page(docs, 'firmware/boot.mdx',
                           'title: Boot\nkind: subsystem\nsources:\n  - tools/guide.py\n  - tools/handbook/\n')
        self.handbook_page(docs, 'tooling.md', 'title: T\nkind: reference\nsources: [docs]\n')
        guide.check_handbook_pages(docs, tracked=tracked)

        bad = {
            'kind.mdx': ('title: K\nkind: tutorial\nsources: [tools/guide.py]\n', "kind: must be one of"),
            'nokind.mdx': ('title: K\nsources: [tools/guide.py]\n', "not None"),
            'missing.mdx': ('title: M\nkind: explanation\n', 'sources: is missing'),
            'empty.mdx': ('title: E\nkind: explanation\nsources: []\n', 'non-empty list'),
            'string.mdx': ('title: S\nkind: explanation\nsources: tools/guide.py\n', 'non-empty list'),
            'dead.mdx': ('title: D\nkind: decision\nsources: [tools/gone.py]\n',
                         'tools/gone.py is not a tracked file or directory'),
            'prefix.mdx': ('title: P\nkind: decision\nsources: [tools/gui]\n',
                           'tools/gui is not a tracked file or directory'),
            'escape.mdx': ('title: X\nkind: decision\nsources: [../secrets]\n', 'not a repository-relative path'),
            'absolute.mdx': ('title: A\nkind: decision\nsources: [/etc/passwd]\n', 'not a repository-relative path'),
        }
        for name, (front, message) in bad.items():
            with self.subTest(name):
                self.handbook_page(docs, name, front)
                with self.assertRaises(guide.GuideError) as problem:
                    guide.check_handbook_pages(docs, tracked=tracked)
                self.assertIn(f'handbook/{name}: ', str(problem.exception))
                self.assertIn(message, str(problem.exception))
                (docs / 'handbook' / name).unlink()

        # A landing page below handbook/ is not the section's, and pages without front matter fail.
        self.handbook_page(docs, 'firmware/index.mdx', 'title: F\nkind: overview\n')
        guide.write(docs / 'handbook/plain.md', '# No front matter\n')
        with self.assertRaises(guide.GuideError) as problem:
            guide.check_handbook_pages(docs, tracked=tracked)
        self.assertIn('handbook/firmware/index.mdx: sources: is missing', str(problem.exception))
        self.assertIn('handbook/plain.md: no front matter', str(problem.exception))

    def test_handbook_sources_are_checked_against_git(self):
        tracked = guide.tracked_paths()
        self.assertIn('tools/guide.py', tracked)
        self.assertIsNone(guide.source_problem('tools/handbook', tracked))
        self.assertIsNotNone(guide.source_problem('tools/handboo', tracked))

    def test_handbook_diagrams_need_role_title_and_description(self):
        slugs = [*guide.doc_slugs(), 'handbook', 'handbook/firmware']
        self.minimal_site()
        compliant = ('<svg role="img" aria-labelledby="t1" aria-describedby="d1">'
                     '<title id="t1">Boot</title><desc id="d1">The boot stages.</desc><g><path d="M0 0"/></g></svg>')
        mermaid = ('<svg id="m-0" role="img" aria-roledescription="flowchart-v2" aria-labelledby="chart-title-m-0" '
                   'aria-describedby="chart-desc-m-0"><title id="chart-title-m-0">Path</title>'
                   '<desc id="chart-desc-m-0">A command path.</desc><svg><rect/></svg></svg>')
        chrome = ('<header><svg><path d="M0 0"/></svg></header>'
                  '<main><button><svg aria-hidden="true"><path/></svg></button>'
                  '<div aria-hidden="true"><svg><path/></svg></div>')
        guide.write(self.site / 'handbook/index.html', '<!doctype html>' + chrome + compliant + '</main>')
        self.page('handbook/firmware', '<main>' + mermaid + '</main>')
        # An SVG outside handbook/ isn't checked.
        self.page('concepts/firmware', '<main><svg><path d="M0 0"/></svg></main>')
        guide.check_site(self.site, expected_slugs=slugs)

        cases = {
            'no role': (compliant.replace(' role="img"', ''), 'needs role="img"'),
            'another role': (compliant.replace('role="img"', 'role="graphics-document document"'), 'needs role="img"'),
            'no title': (compliant.replace('<title id="t1">Boot</title>', ''), 'needs a title (accTitle:)'),
            'empty title': (compliant.replace('aria-labelledby="t1" ', '').replace('>Boot<', '> <'),
                            'needs a title (accTitle:)'),
            'no description': (compliant.replace(' aria-describedby="d1"', '').replace(
                '<desc id="d1">The boot stages.</desc>', ''), 'needs a description (accDescr:)'),
            'dangling description': (compliant.replace('<desc id="d1">The boot stages.</desc>', ''),
                                     'needs a description (accDescr:)'),
        }
        for name, (svg, message) in cases.items():
            with self.subTest(name):
                self.page('handbook/firmware', '<main><p>Text</p>' + svg + '</main>')
                with self.assertRaises(guide.GuideError) as problem:
                    guide.check_site(self.site, expected_slugs=slugs)
                self.assertIn('handbook/firmware/index.html: diagram 1', str(problem.exception))
                self.assertIn(message, str(problem.exception))
                self.assertIn('accTitle: and accDescr:', str(problem.exception))
        # aria-label is a title too.
        self.page('handbook/firmware', '<main>' + compliant.replace('aria-labelledby="t1"', 'aria-label="Boot"')
                  .replace('<title id="t1">Boot</title>', '') + '</main>')
        guide.check_site(self.site, expected_slugs=slugs)

    def test_offline_zip_serves_under_the_mount_and_rebuilds_byte_for_byte(self):
        self.minimal_site()
        self.page('downloads', '<h1 id="files">Files</h1>')
        with mock.patch.dict(guide.os.environ, {'SOURCE_DATE_EPOCH': '1766300000'}):
            first = guide.zip_site(self.site, self.root / 'one/docs.zip', release='1.2.3')
            second = guide.zip_site(self.site, self.root / 'two/docs.zip', release='1.2.3')
        self.assertEqual(first.read_bytes(), second.read_bytes())

        with zipfile.ZipFile(first) as archive:
            names = archive.namelist()
            self.assertEqual(names, sorted(names))
            self.assertTrue(all(name.startswith('drivelink-docs-1.2.3/') for name in names))
            self.assertEqual({info.date_time for info in archive.infolist()}, {(2025, 12, 21, 6, 53, 20)})
            archive.extractall(self.root / 'unzipped')
        top = self.root / 'unzipped/drivelink-docs-1.2.3'
        self.assertEqual(sorted(path.name for path in top.iterdir()), ['README.txt', 'drivelink_v2', 'index.html'])
        guide.check_site(top / 'drivelink_v2')
        self.assertIn('url=drivelink_v2/', guide.read(top / 'index.html'))
        self.assertIn('href="drivelink_v2/"', guide.read(top / 'index.html'))
        readme = guide.read(top / 'README.txt')
        self.assertIn('python -m http.server 8000', readme)
        self.assertIn('http://localhost:8000/drivelink_v2/', readme)
        self.assertIn('1.2.3', readme)

        # Without SOURCE_DATE_EPOCH the entries carry 1980-01-01, so the bytes still repeat.
        with mock.patch.dict(guide.os.environ, {}, clear=True):
            third = guide.zip_site(self.site, self.root / 'three.zip', release='1.2.3')
            self.assertEqual(third.read_bytes(), guide.zip_site(self.site, self.root / 'four.zip',
                                                                 release='1.2.3').read_bytes())
        with zipfile.ZipFile(third) as archive:
            self.assertEqual({info.date_time for info in archive.infolist()}, {(1980, 1, 1, 0, 0, 0)})

    def test_offline_zip_refuses_a_bad_site_or_an_apt_tree(self):
        self.minimal_site()
        with self.assertRaisesRegex(guide.GuideError, 'inside the site'):
            guide.zip_site(self.site, self.site / 'docs.zip', release='1.2.3')
        guide.write(self.site / 'dists/stable/InRelease', 'signed')
        with self.assertRaisesRegex(guide.GuideError, 'protected apt path'):
            guide.zip_site(self.site, self.root / 'docs.zip', release='1.2.3')
        (self.site / 'dists/stable/InRelease').unlink()
        (self.site / 'dists/stable').rmdir()
        (self.site / 'dists').rmdir()
        (self.site / 'pagefind/pagefind-entry.json').unlink()
        with self.assertRaisesRegex(guide.GuideError, 'search index'):
            guide.zip_site(self.site, self.root / 'docs.zip', release='1.2.3')
        self.assertFalse((self.root / 'docs.zip').exists())

    def test_combining_preserves_every_apt_file_sha256(self):
        self.minimal_site()
        apt = self.root / 'apt'
        guide.write(apt / 'dists/noble/InRelease', 'signed index')
        guide.write(apt / 'pool/main/d/drive/drive.deb', 'example package')
        guide.write(apt / guide.KEY, 'key')
        guide.write(apt / 'index.html', 'old landing page')
        out = self.root / 'combined'

        guide.combine(self.site, apt, out)
        self.assertEqual(guide.apt_snapshot(apt), guide.apt_snapshot(out))
        self.assertEqual(guide.read(out / 'index.html'), guide.read(self.site / 'index.html'))
        self.assertTrue((out / '.nojekyll').is_file())

        # Standalone check rejects protected apt paths; allow_apt permits combined output.
        with self.assertRaisesRegex(guide.GuideError, 'protected apt path'):
            guide.check_site(out, allow_apt=False)
        guide.check_site(out, allow_apt=True)

        # Colliding apt path in guide site is refused.
        guide.write(self.site / guide.KEY, 'collision')
        with self.assertRaisesRegex(guide.GuideError, 'protected apt path'):
            guide.combine(self.site, apt, self.root / 'another')

    def test_from_published_reuses_screenshots_and_flasher(self):
        published = self.root / 'gh-pages'
        payload = png_bytes(1920, 1080)
        # Legacy assets/screenshots layout (partial: only two scenarios present)
        for scenario in ('connect', 'device'):
            guide.write(published / f'assets/screenshots/{scenario}-light.png', '')
            (published / f'assets/screenshots/{scenario}-light.png').write_bytes(payload)
            (published / f'assets/screenshots/{scenario}-dark.png').write_bytes(payload)
        manifest = {
            'name': 'DriveLink',
            'version': '0.3.1',
            'new_install_prompt_erase': False,
            'builds': [{'chipFamily': 'ESP32-S3', 'parts': [{'path': guide.MERGED, 'offset': 0}]}],
        }
        guide.write(published / 'flash/manifest.json', json.dumps(manifest))
        (published / 'flash' / guide.MERGED).write_bytes(b'published merged bin')

        public_dir = self.root / 'public-legacy'
        out_json = self.root / 'generated-legacy.json'
        guide.prepare_astro(
            self.prepare_args(from_published=published),
            public_dir=public_dir, output=out_json,
        )
        data = json.loads(guide.read(out_json))
        self.assertTrue(data['flasher']['available'])
        self.assertEqual(data['flasher']['version'], '0.3.1')
        self.assertIsNone(data['flasher']['image'])
        self.assertEqual((public_dir / 'flash' / guide.MERGED).read_bytes(), b'published merged bin')
        self.assertTrue(data['screenshots']['connect']['available'])
        self.assertTrue(data['screenshots']['device']['available'])
        self.assertFalse(data['screenshots']['device-settings']['available'])
        self.assertTrue((public_dir / 'images/screenshots/connect-light.png').is_file())
        self.assertTrue((public_dir / 'images/screenshots/connect-dark.png').is_file())

        # Astro images/screenshots takes precedence over legacy assets/screenshots.
        (published / 'images/screenshots').mkdir(parents=True, exist_ok=True)
        (published / 'images/screenshots/device-settings-light.png').write_bytes(payload)
        (published / 'images/screenshots/device-settings-dark.png').write_bytes(payload)
        public_astro = self.root / 'public-astro'
        out_astro = self.root / 'generated-astro.json'
        guide.prepare_astro(
            self.prepare_args(from_published=published),
            public_dir=public_astro, output=out_astro,
        )
        data_astro = json.loads(guide.read(out_astro))
        self.assertTrue(data_astro['screenshots']['device-settings']['available'])
        self.assertFalse(data_astro['screenshots']['connect']['available'])

        # A published release with a zip per image put the generic image in the web flasher.
        manifest['version'] = '0.4.0'
        guide.write(published / 'flash/manifest.json', json.dumps(manifest))
        guide.prepare_astro(
            self.prepare_args(from_published=published),
            public_dir=self.root / 'public-images', output=self.root / 'generated-images.json',
        )
        data_images = json.loads(guide.read(self.root / 'generated-images.json'))
        self.assertEqual(data_images['flasher']['image'], 'esp32s3')

        # Release builds must not reuse published assets.
        with self.assertRaisesRegex(guide.GuideError, 'cannot reuse published assets'):
            guide.prepare_astro(
                self.prepare_args(release=True, from_published=published),
                public_dir=self.root / 'public-rel', output=self.root / 'generated-rel.json',
            )

    def test_lightbox_dialog_shell_passes_site_check(self):
        self.minimal_site()
        self.page(
            'pc/wire',
            '<figure class="dl-diagram not-content">'
            '<svg viewBox="0 0 780 380"><defs><marker id="bw-arr"></marker></defs></svg>'
            '<figcaption class="dl-diagram__caption"><strong>Wiring.</strong></figcaption>'
            '</figure>'
            '<dialog class="dl-lightbox not-content" aria-modal="true" aria-label="Enlarged figure">'
            '<button type="button" class="dl-lightbox__close" aria-label="Close enlarged figure">'
            '<svg viewBox="0 0 20 20" aria-hidden="true"><path d="M5 5l10 10M15 5L5 15"></path></svg>'
            '</button>'
            '<div class="dl-lightbox__stage"><div class="dl-lightbox__media"></div></div>'
            '<div class="dl-lightbox__caption" hidden></div>'
            '</dialog>',
        )
        guide.check_site(self.site)

    def run_node_test(self, name):
        node = shutil.which('node')
        if not node:
            self.skipTest('node is not installed on PATH')
        result = subprocess.run(
            [node, '--experimental-strip-types', '--test', str(guide.GUIDE / 'tests' / name)],
            cwd=guide.GUIDE,
            capture_output=True,
            text=True,
            encoding='utf-8',
            check=False,
        )
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_figure_lightbox_core_unit_tests(self):
        self.run_node_test('figure-lightbox.test.mjs')

    def test_handbook_unit_tests(self):
        self.run_node_test('handbook.test.mjs')

    def test_mermaid_renderer(self):
        # Renders Mermaid fixtures in Playwright's Chromium (guide/tests/mermaid.test.mjs).
        # The guide check needs the browser; DRIVELINK_REQUIRE_CHROMIUM makes a missing one
        # fail here too, as docs.yml sets it.
        node = shutil.which('node')
        required = os.environ.get('DRIVELINK_REQUIRE_CHROMIUM') == '1'
        if not node or toolchains.guide_chromium() is None:
            message = f"the guide's Chromium is not installed: {toolchains.guide_chromium_fix()}"
            if required:
                self.fail(message)
            self.skipTest(message)
        result = subprocess.run(
            [node, '--test', str(guide.GUIDE / 'tests/mermaid.test.mjs')],
            cwd=guide.GUIDE,
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        # The render times, fonts and colour lists, for the log.
        for line in result.stdout.splitlines():
            if 'mermaid:' in line:
                print(line.lstrip('# '))


if __name__ == '__main__':
    unittest.main()
