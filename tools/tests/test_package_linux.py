"""Hardware-free checks of the .deb packaging helpers (no builds, no dpkg)."""
import io
import itertools
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest import mock
from xml.etree import ElementTree

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import package_linux
from package_common import Failure

CLI, AGENT, GUI = (package_linux.BY_NAME[n] for n in ('drivelink-cli', 'drivelink-agent', 'drivelink'))


def fields_of(text):
    return dict(line.split(': ', 1) for line in text.splitlines() if not line.startswith(' '))


class VersionTest(unittest.TestCase):
    def test_full_versions_are_debian_versions(self):
        for full in ('0.1.0', '0.1.0+g1da9074', '0.1.0+g1da9074.dirty'):
            self.assertEqual(package_linux.debian_version(full), full)

    def test_a_main_version_sorts_between_the_releases(self):
        main = package_linux.package_version('0.3.3-main.2982+g1234567', 'ubuntu', '24.04')
        self.assertEqual(main, '0.3.3~main.2982+g1234567~ubuntu24.04')
        if not shutil.which('dpkg'):
            self.skipTest('needs dpkg')
        ordered = ['0.3.2~ubuntu26.04', '0.3.2+gfffffff~ubuntu26.04', '0.3.3~main.999+gfffffff~ubuntu26.04', main,
                   '0.3.3~ubuntu24.04']
        for older, newer in itertools.pairwise(ordered):
            done = subprocess.run(['dpkg', '--compare-versions', older, 'lt', newer])
            self.assertEqual(done.returncode, 0, f'{older} < {newer}')

    def test_bad_versions_are_refused(self):
        for bad in ('', 'v0.1.0', '0.1.0 beta', '0.1.0_1'):
            with self.assertRaises(Failure, msg=bad):
                package_linux.debian_version(bad)

    def test_release_suffix(self):
        self.assertEqual(package_linux.package_version('0.1.0+gabc1234', 'ubuntu', '24.04'),
                         '0.1.0+gabc1234~ubuntu24.04')
        self.assertEqual(package_linux.package_version('0.1.0', 'ubuntu', '26.04'), '0.1.0~ubuntu26.04')

    def test_file_name(self):
        self.assertEqual(package_linux.deb_name('drivelink-cli', '0.1.0~ubuntu26.04', 'arm64'),
                         'drivelink-cli_0.1.0~ubuntu26.04_arm64.deb')

    def test_os_release(self):
        text = 'PRETTY_NAME="Ubuntu 26.04 LTS"\nNAME="Ubuntu"\nVERSION_ID="26.04"\nID=ubuntu\nID_LIKE=debian\n'
        self.assertEqual(package_linux.parse_os_release(text), ('ubuntu', '26.04'))
        for bad in ('ID=ubuntu\n', 'VERSION_ID="26.04"\n', 'ID=ubuntu\nVERSION_ID=rolling\n'):
            with self.assertRaises(Failure, msg=bad):
                package_linux.parse_os_release(bad)


class ReleaseTest(unittest.TestCase):
    def test_gui_only_where_qt_meets_the_floor(self):
        self.assertFalse(package_linux.gui_supported('ubuntu', '24.04'))
        self.assertFalse(package_linux.gui_supported('ubuntu', '25.10'))
        self.assertTrue(package_linux.gui_supported('ubuntu', '26.04'))
        self.assertTrue(package_linux.gui_supported('ubuntu', '28.04'))
        self.assertFalse(package_linux.gui_supported('debian', '26.04'))

    def test_packages_per_release(self):
        names = lambda release: [p.name for p in package_linux.packages_for('ubuntu', release)]
        self.assertEqual(names('24.04'), ['drivelink-cli', 'drivelink-agent'])
        self.assertEqual(names('26.04'), ['drivelink-cli', 'drivelink-agent', 'drivelink'])


class DependsTest(unittest.TestCase):
    OUTPUT = ('dpkg-shlibdeps: warning: something\n'
              'shlibs:Depends=libc6 (>= 2.38), libqt6core6t64 (>= 6.10.1), libstdc++6 (>= 14)\n')

    def test_parse(self):
        self.assertEqual(package_linux.parse_shlibdeps(self.OUTPUT),
                         ['libc6 (>= 2.38)', 'libqt6core6t64 (>= 6.10.1)', 'libstdc++6 (>= 14)'])

    def test_no_depends_line_fails(self):
        with self.assertRaises(Failure):
            package_linux.parse_shlibdeps('dpkg-shlibdeps: error: nothing\n')

    def test_merge_keeps_order_and_skips_named_packages(self):
        shlibs = ['libc6 (>= 2.38)', 'qml6-module-qtquick (>= 6.10)']
        self.assertEqual(package_linux.merge_depends(shlibs, ['qml6-module-qtquick', 'qml6-module-qtcore']),
                         ['libc6 (>= 2.38)', 'qml6-module-qtquick (>= 6.10)', 'qml6-module-qtcore'])

    def test_the_gui_needs_the_cli_at_its_own_version(self):
        depends = package_linux.all_depends(GUI, ['libc6 (>= 2.38)'], '0.1.0~ubuntu26.04')
        self.assertEqual(depends[:2], ['libc6 (>= 2.38)', 'drivelink-cli (= 0.1.0~ubuntu26.04)'])
        self.assertTrue({*package_linux.QML_PACKAGES, 'pkexec'} <= set(depends))

    def test_the_agent_and_cli_depends(self):
        self.assertEqual(package_linux.all_depends(AGENT, ['libc6'], 'v'), ['libc6', 'passwd'])
        self.assertEqual(package_linux.all_depends(CLI, ['libc6', 'libcurl4t64'], 'v'), ['libc6', 'libcurl4t64', 'ca-certificates'])


class ControlTest(unittest.TestCase):
    def test_fields(self):
        text = package_linux.control(GUI, '0.1.0+gabc1234~ubuntu26.04', 'amd64',
                                     ['libc6 (>= 2.38)', 'qml6-module-qtquick'], 1234)
        fields = fields_of(text)
        self.assertEqual(fields['Package'], 'drivelink')
        self.assertEqual(fields['Version'], '0.1.0+gabc1234~ubuntu26.04')
        self.assertEqual(fields['Architecture'], 'amd64')
        self.assertEqual(fields['Installed-Size'], '1234')
        self.assertEqual(fields['Depends'], 'libc6 (>= 2.38), qml6-module-qtquick')
        self.assertEqual(fields['Recommends'], 'qt6-wayland')
        self.assertNotIn('Replaces', fields)
        self.assertTrue(text.endswith('\n'))

    def test_every_description_is_well_formed(self):
        # The synopsis is one line under 80 characters; the long description is indented.
        for package in package_linux.PACKAGES:
            text = package_linux.control(package, '1', 'amd64', ['libc6'], 1)
            synopsis, *rest = text.split('Description: ', 1)[1].splitlines()
            self.assertLess(len(synopsis), 80, package.name)
            self.assertTrue(rest and all(line.startswith(' ') and len(line) <= 80 for line in rest), package.name)

    def test_split_fields(self):
        cli = fields_of(package_linux.control(CLI, '1', 'amd64', ['libc6'], 1))
        self.assertEqual(cli['Replaces'], 'drivelink')  # takes over H2g's /usr/bin/drivelink-cli
        self.assertEqual(cli['Recommends'], 'pkexec')
        agent = fields_of(package_linux.control(AGENT, '1', 'amd64', ['libc6'], 1))
        self.assertEqual(agent['Recommends'], 'drivelink-cli')
        self.assertNotIn('Replaces', agent)

    def test_no_test_program_is_shipped(self):
        # drivelink-cli-test and drivelink-update-helper-test take another index and other keys (distribution/D-51).
        for package in package_linux.PACKAGES:
            self.assertFalse([path for path in package_linux.package_programs(package) if 'test' in path], package.name)

    def test_no_two_packages_ship_one_file(self):
        owned = {}
        for package in package_linux.PACKAGES:
            paths = list(package_linux.package_programs(package)) + list(package.files) + [
                f'usr/share/{package.name}/LICENSE.txt', f'usr/share/{package.name}/NOTICE.txt',
                f'usr/share/doc/{package.name}/copyright']
            for path in paths:
                self.assertNotIn(path, owned, f'{package.name} and {owned.get(path)}')
                owned[path] = package.name

    def test_gui_ships_the_icon_its_desktop_file_names(self):
        gui = package_linux.BY_NAME['drivelink']
        self.assertIn('\nIcon=drivelink\n', gui.files['usr/share/applications/drivelink.desktop'][0])
        target = 'usr/share/icons/hicolor/256x256/apps/drivelink.png'
        source, _ = gui.files[target]
        with tempfile.TemporaryDirectory() as scratch:
            package_linux.write(Path(scratch) / target, source, 0o644)
            self.assertEqual((Path(scratch) / target).read_bytes(), source.read_bytes())

    def test_cli_ships_the_planning_catalogue(self):
        source, mode = CLI.files['usr/share/drivelink-cli/planning.json']
        self.assertEqual(source, package_linux.ROOT / 'host/data/planning.json')
        self.assertTrue(source.is_file())
        self.assertEqual(mode, 0o644)

    def test_cli_gives_the_logged_in_user_the_boards_on_usb(self):
        source, _ = CLI.files['usr/lib/udev/rules.d/71-drivelink-usb.rules']
        text = source.read_text(encoding='utf-8')
        for vendor, product in (('0483', 'df11'), ('1a86', '55d3'), ('303a', '1001'), ('1209', '0010|000f')):
            self.assertRegex(text, rf'=="{vendor}".*=="{re.escape(product)}"')
        self.assertEqual(text.count('TAG+="uaccess"'), 2)
        self.assertNotRegex(text, r'\b(MODE|GROUP)\b')  # no rights for everyone, no group (distribution/D-DU7a-5)
        # systemd's 73-seat-late.rules acts on the tag.
        self.assertLess(int(source.name.split('-')[0]), 73)

    def test_the_update_helper_asks_for_the_administrator_every_time(self):
        self.assertIn('usr/libexec/drivelink-update-helper', package_linux.package_programs(CLI))
        source, mode = CLI.files['usr/share/polkit-1/actions/io.github.drivelinkorg.drivelink.policy']
        self.assertEqual(mode, 0o644)
        actions = ElementTree.fromstring(source.read_text(encoding='utf-8')).findall('action')
        commands = []
        for action in actions:
            values = {item.get('key').rsplit('.', 1)[1]: item.text for item in action.findall('annotate')}
            self.assertEqual(values['path'], '/usr/libexec/drivelink-update-helper')
            commands.append(values['argv1'])
            self.assertEqual({item.text for item in action.find('defaults')}, {'auth_admin'}, action.get('id'))
        self.assertEqual(sorted(commands), ['install', 'source'])

    def test_every_maintainer_script_is_there(self):
        for package in package_linux.PACKAGES:
            for script in package.scripts:
                text = (package.deploy / script).read_text(encoding='utf-8')
                self.assertTrue(text.startswith('#!/bin/sh\n') and '\nset -e\n' in text, f'{package.name} {script}')


class AgentPackageTest(unittest.TestCase):
    def test_conffile_is_shipped_and_lists_no_devices(self):
        import json
        self.assertEqual(AGENT.conffiles, ['/etc/drivelink/agent.json', '/etc/needrestart/conf.d/drivelink-agent.conf'])
        source, mode = AGENT.files['etc/drivelink/agent.json']
        config = json.loads(source.read_text(encoding='utf-8'))
        self.assertEqual(config, {'bind': '127.0.0.1', 'port': 47620, 'token_file': 'token', 'devices': []})

    def test_scripts_take_the_version(self):
        text = package_linux.maintainer_script("V='@VERSION@'\r\n", '0.1.0+gabc~ubuntu26.04')
        self.assertEqual(text, "V='0.1.0+gabc~ubuntu26.04'\n")
        with self.assertRaises(Failure):
            package_linux.maintainer_script("V='@VERSION@'", "1'; rm -rf /")

    def test_upgrade_never_stops_or_restarts_the_agent(self):
        # The safety rule (user decision 2026-11-20): only remove stops it.
        deploy = package_linux.DEPLOY
        prerm = (deploy / 'prerm').read_text(encoding='utf-8')
        upgrade = re.search(r'\n(upgrade\|failed-upgrade)\)\n(.*?);;', prerm, re.S)
        self.assertIsNotNone(upgrade)
        self.assertNotIn('systemctl', upgrade.group(2))
        for script in ('postinst', 'prerm', 'postrm'):
            text = (deploy / script).read_text(encoding='utf-8')
            # Commands only: the notices tell the user to restart.
            commands = '\n'.join(line for line in text.splitlines()
                                 if not line.strip().startswith(('#', 'echo')))
            self.assertNotRegex(commands, r'systemctl\s+(restart|try-restart|reload-or-restart|condrestart)', script)
            self.assertTrue(text.startswith('#!/bin/sh\n'), script)
            self.assertIn('\nset -e\n', text, script)
        postinst = (deploy / 'postinst').read_text(encoding='utf-8')
        self.assertNotIn('systemctl stop', postinst)
        self.assertEqual(postinst.count('systemctl start'), 1)

    def test_needrestart_leaves_the_agent_alone(self):
        source, _ = AGENT.files['etc/needrestart/conf.d/drivelink-agent.conf']
        self.assertIn('\n$nrconf{override_rc}->{qr(^drivelink-agent\\.service$)} = 0;\n', source.read_text(encoding='utf-8').replace('\r\n', '\n'))

    def test_unit_runs_the_installed_config_as_drivelink(self):
        unit = (package_linux.DEPLOY / 'drivelink-agent.service').read_text(encoding='utf-8')
        for line in ('User=drivelink', 'SupplementaryGroups=dialout', 'KillSignal=SIGTERM', 'Restart=on-failure',
                     'ExecStart=/usr/bin/drivelink-agent --config /etc/drivelink/agent.json',
                     'RestartPreventExitStatus=2', 'WantedBy=multi-user.target'):
            self.assertIn(f'\n{line}\n', unit)


class BundledTest(unittest.TestCase):
    def test_shared_libraries_at_any_depth(self):
        with tempfile.TemporaryDirectory() as scratch:
            root = Path(scratch)
            for name in ('usr/bin/drivelink-gui', 'usr/lib/libQt6Core.so.6', 'usr/lib/x/libfoo.so',
                         'usr/share/doc/drivelink/copyright', 'usr/lib/notalib.so.txt'):
                (root / name).parent.mkdir(parents=True, exist_ok=True)
                (root / name).write_bytes(b'')
            self.assertEqual(package_linux.shared_libraries(root),
                             ['usr/lib/libQt6Core.so.6', 'usr/lib/x/libfoo.so'])

    def test_lf(self):
        self.assertEqual(package_linux.lf('a\r\nb\n'), 'a\nb\n')


class SplitModeCliTest(unittest.TestCase):
    def test_stage_only_smoke_only_and_pack_only(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            build_dir = root / 'build'
            out = root / 'debs'
            pkgs = [CLI, AGENT]

            def fake_run(argv, **kwargs):
                return subprocess.CompletedProcess(argv, 0, stdout='amd64\n', stderr='')

            with mock.patch.object(package_linux.sys, 'platform', 'linux'), \
                    mock.patch.object(package_linux, 'os_release', return_value=('ubuntu', '24.04')), \
                    mock.patch.object(package_linux, 'check_tools'), \
                    mock.patch.object(package_linux, 'run', side_effect=fake_run), \
                    mock.patch.object(package_linux.version, 'full', return_value='0.3.2'):
                # Missing stage directories fail cleanly in --smoke-only and --pack-only.
                self.assertEqual(
                    package_linux.main(['--build-dir', str(build_dir), '--out', str(out), '--smoke-only']), 1)
                self.assertEqual(
                    package_linux.main(['--build-dir', str(build_dir), '--out', str(out), '--pack-only']), 1)

                def fake_deb(package, root, out, pkg_version, arch):
                    path = out / package_linux.deb_name(package.name, pkg_version, arch)
                    path.write_bytes(package.name.encode())
                    return path

                def split(mode):
                    """main() in one split mode, with the smoke tests and the packing faked."""
                    with mock.patch.object(package_linux, 'smoke') as smoke, \
                            mock.patch.object(package_linux, 'smoke_agent') as smoke_agent, \
                            mock.patch.object(package_linux.package_record.version, 'commit', return_value=40 * 'a'), \
                            mock.patch.object(package_linux, 'make_deb', side_effect=fake_deb) as make_deb:
                        self.assertEqual(
                            package_linux.main(['--build-dir', str(build_dir), '--out', str(out), mode]), 0)
                    return smoke, smoke_agent, make_deb

                with mock.patch.object(package_linux, 'build') as build_m, \
                        mock.patch.object(package_linux, 'stage', side_effect=lambda p, bd, v: bd / 'deb' / p.name) as stage_m, \
                        mock.patch.object(package_linux, 'check_bundled') as bundled_m:
                    smoke_m, smoke_agent_m, deb_m = split('--stage-only')
                build_m.assert_called_once()
                self.assertEqual(stage_m.call_count, len(pkgs))
                bundled_m.assert_called_once()
                smoke_m.assert_not_called()
                smoke_agent_m.assert_not_called()
                deb_m.assert_not_called()

                for p in pkgs:
                    (build_dir / 'deb' / p.name / 'usr/bin').mkdir(parents=True)
                    for prog in p.programs:
                        (build_dir / 'deb' / p.name / 'usr/bin' / prog).write_bytes(b'')
                smoke_m, smoke_agent_m, deb_m = split('--smoke-only')
                smoke_m.assert_called_once()
                smoke_agent_m.assert_called_once()
                deb_m.assert_not_called()

                out.mkdir(parents=True, exist_ok=True)
                stale = out / 'stale.deb'
                stale.write_bytes(b'old')
                smoke_m, smoke_agent_m, deb_m = split('--pack-only')
                self.assertFalse(stale.exists())
                smoke_m.assert_not_called()
                smoke_agent_m.assert_not_called()
                self.assertEqual(deb_m.call_count, len(pkgs))
                record = json.loads((out / 'drivelink-app-0.3.2-ubuntu24.04-amd64.json').read_text(encoding='utf-8'))
                self.assertEqual(package_linux.package_record.problems(record, out), [])
                self.assertEqual([file['name'] for file in record['files']],
                                 [f'{package.name}_0.3.2~ubuntu24.04_amd64.deb' for package in pkgs])
                self.assertEqual(record['target'], {'os': 'ubuntu', 'release': '24.04', 'arch': 'amd64'})

    def test_mutually_exclusive_split_flags_rejected(self):
        for bad in (['--stage-only', '--smoke-only'], ['--smoke-only', '--pack-only']):
            with self.subTest(bad=bad), mock.patch('sys.stderr', new=io.StringIO()):
                with self.assertRaises(SystemExit):
                    package_linux.main(bad)


class SmokeStagedTest(unittest.TestCase):
    def test_programs_are_linked_side_by_side_then_the_agent_runs(self):
        with tempfile.TemporaryDirectory() as tmp:
            roots = {}
            for name, programs in (('drivelink-cli', ('drivelink-cli',)), ('drivelink-agent', ('drivelink-agent',)),
                                   ('drivelink', ('drivelink-gui',))):
                root = Path(tmp) / name
                (root / 'usr/bin').mkdir(parents=True)
                for program in programs:
                    (root / 'usr/bin' / program).write_text('', encoding='utf-8')
                roots[name] = root
            seen = {}

            def smoke(scratch, env, gui):
                seen['links'] = sorted(
                    (p.name, p.is_symlink(), p.resolve()) for p in Path(scratch).iterdir())
                seen['smoke'] = (env, gui)

            def smoke_agent(agent_root, cli_root, env):
                seen['agent'] = (agent_root, cli_root, env)

            with mock.patch.object(package_linux, 'smoke', smoke), \
                    mock.patch.object(package_linux, 'smoke_agent', smoke_agent):
                package_linux.smoke_staged(roots, {'PATH': '/bin'}, True)
            self.assertEqual(seen['links'], sorted(
                (program.name, True, program.resolve())
                for root in roots.values() for program in (root / 'usr/bin').iterdir()))
            self.assertEqual(seen['smoke'], ({'PATH': '/bin', 'QT_QPA_PLATFORM': 'offscreen'}, True))
            self.assertEqual(seen['agent'], (roots['drivelink-agent'], roots['drivelink-cli'], {'PATH': '/bin'}))


if __name__ == '__main__':
    unittest.main()
