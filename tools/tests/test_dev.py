"""Hardware-free checks of tools/dev.py and of the VS Code tasks that call the tools."""
import contextlib
import io
import json
from pathlib import Path
import re
import sys
import tempfile
import types
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import bench_fw
import dev
import jtag
import release
from validation import checks, config, plans, toolchains


def quiet(call, *args):
    with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
        return call(*args)


class CommandTest(unittest.TestCase):
    def setUp(self):
        patch = mock.patch.object(dev, 'run', return_value=0)
        self.run_mock = patch.start()
        self.addCleanup(patch.stop)

    def test_monitor_action_is_retired(self):
        with self.assertRaises(SystemExit):
            quiet(dev.arguments, ['fw', 'monitor'])

    def test_no_firmware_command_flashes(self):
        for action in dev.IDF_ACTIONS:
            command = dev.idf_command(dev.arguments(['fw', action]))
            self.assertFalse([word for word in command if 'flash' in word or 'erase' in word])
        with self.assertRaises(SystemExit):
            quiet(dev.arguments, ['fw', 'flash'])

    def test_cli_arguments_are_passed_on(self):
        self.assertEqual(dev.arguments(['cli', '--endpoint', 'serial://COM3', '--help']).args,
                         ['--endpoint', 'serial://COM3', '--help'])

    def test_gui_takes_one_device(self):
        with self.assertRaises(SystemExit):
            quiet(dev.arguments, ['gui', '--vdev', '--endpoint', 'serial://COM3'])

    def test_run_all_stops_at_the_first_failure(self):
        self.run_mock.side_effect = [0, 3, 0]
        steps = [config.Step(str(n), ['x']) for n in range(3)]
        self.assertEqual(dev.run_all(steps), 3)
        self.assertEqual(self.run_mock.call_count, 2)

    def test_notices_match_the_checked_ones(self):
        self.assertEqual(dev.notices(None), 0)
        written = [' '.join(call.args[0][1:]).replace('--write', '--check') for call in self.run_mock.call_args_list]
        with mock.patch.object(toolchains, 'need_yaml'):
            checked = [' '.join(step.argv[1:]) for step in plans.plan_gen('1') if 'gen_notices' in step.argv[1]]
        self.assertEqual(written, checked)

    def test_guide_installs_npm_dependencies_and_chromium_once(self):
        setup = [['npm', '--prefix', 'guide', 'ci'], ['npx', '--prefix', 'guide', 'playwright', 'install', 'chromium']]
        with tempfile.TemporaryDirectory() as folder, \
                mock.patch.object(toolchains, 'need_yaml'), \
                mock.patch.object(toolchains, 'need') as need, \
                mock.patch.object(toolchains, 'guide_chromium', return_value=Path('chrome')) as chromium, \
                mock.patch.object(dev, 'GUIDE_NODE_MODULES', Path(folder) / 'node_modules'):
            dev.guide(dev.arguments(['guide', 'build']))
            need.assert_called_with('node', 'npm', 'npx')
            self.assertEqual([call.args[0] for call in self.run_mock.call_args_list],
                             [*setup, [dev.sys.executable, 'tools/guide.py', 'build']])
            self.run_mock.reset_mock()
            dev.GUIDE_NODE_MODULES.mkdir()
            dev.guide(dev.arguments(['guide', 'serve']))
            self.assertEqual([call.args[0] for call in self.run_mock.call_args_list],
                             [[dev.sys.executable, 'tools/guide.py', 'serve']])
            # Without the browser, build sets up first; setup always runs both and stops there.
            self.run_mock.reset_mock()
            chromium.return_value = None
            dev.guide(dev.arguments(['guide', 'build']))
            self.assertEqual([call.args[0] for call in self.run_mock.call_args_list],
                             [*setup, [dev.sys.executable, 'tools/guide.py', 'build']])
            self.run_mock.reset_mock()
            chromium.return_value = Path('chrome')
            self.assertEqual(dev.guide(dev.arguments(['guide', 'setup'])), 0)
            self.assertEqual([call.args[0] for call in self.run_mock.call_args_list], setup)
            # A failed npm ci stops before the browser.
            self.run_mock.reset_mock()
            self.run_mock.return_value = 1
            self.assertEqual(dev.guide(dev.arguments(['guide', 'setup'])), 1)
            self.assertEqual([call.args[0] for call in self.run_mock.call_args_list], setup[:1])

    def test_errors_are_messages(self):
        for error, code in ((config.Unavailable('x'), 2), (dev.ToolError('x'), 1)):
            with mock.patch.object(dev, 'Host', side_effect=error), \
                    mock.patch.object(dev.containers, 'usable', return_value=False):  # else it starts a real Docker
                self.assertEqual(quiet(dev.main, ['host', 'build']), code)
        self.run_mock.assert_not_called()


class HostPlanTest(unittest.TestCase):
    def test_the_plan_has_the_steps_dev_uses(self):
        titles = [step.title for step in plans.plan_host('p', 'p', '1')]
        self.assertLessEqual({'configure', 'build', 'test'}, set(titles))

    def test_the_agent_check_alone_runs_the_agent_tests(self):
        # ci_gate/D-26. CTest's -LE leaves a label out, -L picks it.
        host = next(step for step in plans.plan_host('p', 'p', '1') if step.title == 'test').argv
        self.assertEqual(host[host.index('-LE') + 1], 'agent')
        with mock.patch.object(toolchains, 'linux_probe', return_value=None), \
                mock.patch.object(toolchains, 'ccache_env', return_value={}):
            agent = next(step for step in plans.plan_agent('1') if step.title == 'test').argv
        self.assertEqual(agent[agent.index('-L') + 1], 'agent')


class HostTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.build = Path(folder.name)
        steps = [config.Step(title, [title]) for title in ('configure', 'build', 'test')]
        plan = mock.Mock(return_value=steps)
        for target, name, value in ((plans, 'plan_host_win', plan), (plans, 'plan_host', plan),
                                    (toolchains, 'linux_probe', mock.Mock()), (dev, 'run', mock.Mock(return_value=0)),
                                    (dev.workspace, 'qt_root', lambda: Path('C:/Qt'))):
            patch = mock.patch.object(target, name, value)
            patch.start()
            self.addCleanup(patch.stop)
        self.tools = dev.Host()
        self.tools.build_dir = self.build

    def ran(self):
        return [call.args[0] for call in dev.run.call_args_list]

    def test_build_configures_only_a_new_directory(self):
        self.tools.build(['drivelink-gui'])
        (self.build / 'build.ninja').touch()
        self.tools.build()
        self.assertEqual(self.ran(), [['configure'], ['build', '--target', 'drivelink-gui'], ['build']])

    def test_failed_configure_stops(self):
        dev.run.return_value = 4
        self.assertEqual(self.tools.build(), 4)
        self.assertEqual(self.ran(), [['configure']])

    def test_without_a_filter_everything_is_built_and_run(self):
        (self.build / 'build.ninja').touch()
        self.tools.test('')
        self.assertEqual(self.ran(), [['build'], ['test']])

    def filtered(self, names, programs):
        (self.build / 'build.ninja').touch()
        with mock.patch.object(dev, 'output_of', return_value='{}'), \
                mock.patch.object(dev.cmake_tests, 'ctest_names', return_value=names), \
                mock.patch.object(dev.cmake_tests, 'programs_of', return_value=programs):
            return self.tools.test('^gui-')

    def test_a_filter_builds_only_the_programs_of_its_tests(self):
        refresh = ['build', '--target', 'build.ninja']
        ctest = ['ctest', '--preset', self.tools.preset, '-R', '^gui-', '--no-tests=error']
        self.assertEqual(self.filtered(['gui-quick'], ['gui/quick', 'vdev/vdev']), 0)
        self.assertEqual(self.ran(), [refresh, ['build', '--target', 'gui/quick', 'vdev/vdev'], ctest])
        dev.run.reset_mock()
        self.filtered(['a-python-test'], [])  # needs no program, so nothing is built
        self.assertEqual(self.ran(), [refresh, ctest])

    def test_a_test_with_an_unknown_command_fails(self):
        # Nothing would be built for it, and CTest would run the old program.
        (self.build / 'build.ninja').write_text('', encoding='utf-8')
        with mock.patch.object(dev, 'output_of', return_value='{"tests": [{"name": "gui-new"}]}'), \
                self.assertRaisesRegex(dev.ToolError, 'gui-new'):
            self.tools.test('^gui-')

    def test_a_filter_without_a_match_fails(self):
        with self.assertRaisesRegex(dev.ToolError, 'no host test matches'):
            self.filtered([], [])

    def test_tests_use_at_most_four_compile_jobs(self):
        self.assertLessEqual(int(dev.TEST_JOBS), 4)
        with mock.patch.object(dev, 'Host') as host:
            host.return_value.test.return_value = 0
            self.assertEqual(dev.main(['host', 'test', '^gui-']), 0)
        host.assert_called_once_with(dev.TEST_JOBS)
        host.return_value.test.assert_called_once_with('^gui-')


class NativeTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.build = Path(folder.name)
        self.plan = mock.Mock(return_value=[
            config.Step('configure', ['configure'], env={}),
            config.Step('build', ['cmake', '--build', str(self.build)], env={}),
            config.Step('test', ['ctest'], env={})])
        self.programs = ['unit', 'driver']
        self.counts = {'unit': 2, 'driver': 1}
        for target, name, value in (
                (plans, 'plan_native', self.plan), (plans, 'plan_aux_native', self.plan),
                (dev.cmake_tests, 'programs_with', lambda *_: self.programs),
                (dev, 'output_of', lambda argv, *_: f'passing the current filters: {self.counts[Path(argv[0]).name]}'),
                (dev, 'run', mock.Mock(return_value=0))):
            patch = mock.patch.object(target, name, value)
            patch.start()
            self.addCleanup(patch.stop)

    def ran(self):
        return [[Path(call.args[0][0]).name, *call.args[0][1:]] for call in dev.run.call_args_list]

    def build_command(self, *targets):
        return ['cmake', '--build', str(self.build), '--target', *targets]

    def test_all_tests_without_a_name(self):
        for command in ('native', 'aux-native'):
            dev.run.reset_mock()
            self.assertEqual(dev.main([command, 'test']), 0)
            self.assertEqual([argv[0] for argv in self.ran()], ['configure', 'cmake', 'ctest'])
        self.plan.assert_called_with(dev.TEST_JOBS)

    def test_a_name_builds_and_runs_only_its_programs(self):
        (self.build / 'build.ninja').touch()
        self.assertEqual(dev.main(['native', 'test', 'a, b']), 0)
        self.assertEqual(self.ran(), [self.build_command('build.ninja'), self.build_command('unit', 'driver'),
                                      ['unit', '-tc=*a\\, b*'], ['driver', '-tc=*a\\, b*']])

    def test_a_new_folder_is_configured_first(self):
        dev.main(['aux-native', 'test', 'a'])
        self.assertEqual(self.ran()[0], ['configure'])

    def test_no_match_fails(self):
        for programs, counts in (([], {}), (['unit'], {'unit': 0})):  # not in a source, not compiled in
            with self.subTest(programs=programs):
                self.programs, self.counts = programs, counts
                self.assertEqual(quiet(dev.main, ['native', 'test', 'a']), 1)

    def test_a_failed_program_fails_the_command_and_the_rest_still_run(self):
        (self.build / 'build.ninja').touch()
        dev.run.side_effect = [0, 0, 1, 0]
        self.assertEqual(dev.main(['native', 'test', 'a']), 1)
        self.assertEqual(dev.run.call_count, 4)


class VdevTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.state = Path(folder.name) / 'vdev-state'
        for target, name, value in ((dev, 'VDEV_STATE', self.state), (dev, 'OUT', Path(folder.name)),
                                    (dev, 'Host', mock.Mock()), (dev, 'run', mock.Mock(return_value=0)),
                                    (jtag, 'listening', mock.Mock(return_value=False))):
            patch = mock.patch.object(target, name, value)
            patch.start()
            self.addCleanup(patch.stop)
        dev.Host.return_value.build.return_value = 0
        dev.Host.return_value.program.side_effect = lambda name: name
        dev.Host.return_value.env = None

    def test_a_running_vdev_is_refused_and_its_state_kept(self):
        jtag.listening.return_value = True
        self.state.mkdir()
        for argv in (['vdev'], ['vdev', '--reset'], ['gui', '--vdev']):
            with self.subTest(argv=argv):
                self.assertEqual(quiet(dev.main, argv), 1)
        self.assertTrue(self.state.is_dir())
        dev.run.assert_not_called()

    def test_reset_removes_the_state_and_may_repeat(self):
        self.state.mkdir()
        (self.state / 'file').touch()
        for _ in range(2):
            self.assertEqual(quiet(dev.main, ['vdev', '--reset']), 0)
            self.assertFalse(self.state.exists())

    def test_gui_on_vdev_stops_the_vdev(self):
        device = types.SimpleNamespace()
        with mock.patch.object(dev, 'start_vdev', return_value=(device, 'tcp://127.0.0.1:8765')), \
                mock.patch.object(dev.package_common, 'stop') as stop:
            for outcome in (0, 5, OSError('x')):
                dev.run.side_effect = [outcome]
                quiet(dev.main, ['gui', '--vdev'])
                stop.assert_called_once_with(device)
                stop.reset_mock()
        command = dev.run.call_args.args[0]
        self.assertEqual(command[1:3], ['--endpoint', 'tcp://127.0.0.1:8765'])
        self.assertIn(str(dev.GUI_SETTINGS), command)  # never the user's settings

    def test_gui_on_a_board_starts_no_vdev(self):
        with mock.patch.object(dev, 'start_vdev') as start:
            quiet(dev.main, ['gui', '--endpoint', 'serial://COM3'])
            start.assert_not_called()
        self.assertEqual(dev.run.call_args.args[0], ['drivelink-gui', '--endpoint', 'serial://COM3'])

    def test_gui_and_cli_resolve_an_auto_endpoint(self):
        with mock.patch.object(dev.bench_port, 'resolve', return_value='COM9') as resolve:
            quiet(dev.main, ['gui', '--endpoint', 'serial://auto'])
            self.assertEqual(dev.run.call_args.args[0], ['drivelink-gui', '--endpoint', 'serial://COM9'])
            quiet(dev.main, ['cli', '--endpoint', 'serial://auto', 'info'])
            self.assertEqual(dev.run.call_args.args[0][1:], ['--endpoint', 'serial://COM9', 'info'])
        self.assertEqual(resolve.call_count, 2)

    def test_an_auto_endpoint_without_a_board_stops_before_building(self):
        error = dev.bench_port.PortError('auto needs bench.local.toml')
        with mock.patch.object(dev.bench_port, 'resolve', side_effect=error), \
                mock.patch.object(dev, 'Host') as host:
            self.assertEqual(quiet(dev.main, ['cli', '--endpoint', 'serial://auto', 'info']), 2)
            self.assertEqual(quiet(dev.main, ['gui', '--endpoint', 'auto']), 2)
        host.assert_not_called()

    def test_start_vdev_needs_ready(self):
        for output, endpoint in (('x\nREADY tcp://127.0.0.1:8765\n', 'tcp://127.0.0.1:8765'), ('bind failed\n', None)):
            process = types.SimpleNamespace(stdout=io.StringIO(output))
            with mock.patch.object(dev.subprocess, 'Popen', return_value=process), \
                    mock.patch.object(dev.package_common, 'stop') as stop:
                if endpoint:
                    self.assertEqual(quiet(dev.start_vdev, dev.Host()), (process, endpoint))
                    stop.assert_not_called()
                else:
                    with self.assertRaises(dev.ToolError):
                        quiet(dev.start_vdev, dev.Host())
                    stop.assert_called_once_with(process)


class TasksTest(unittest.TestCase):
    def setUp(self):
        text = (config.ROOT / '.vscode/tasks.json').read_text(encoding='utf-8')
        data = json.loads(re.sub(r'^\s*//.*$', '', text, flags=re.MULTILINE))
        self.tasks = {task['label']: task for task in data['tasks']}
        self.assertEqual(len(self.tasks), len(data['tasks']))
        self.inputs = {entry['id']: entry for entry in data['inputs']}

    def script(self, task):
        prefix = '${workspaceFolder}/'
        self.assertTrue(task['args'][0].startswith(prefix), task['label'])
        return task['args'][0][len(prefix):]

    def test_every_task_runs_a_script_on_both_systems(self):
        for task in self.tasks.values():
            linux = {key: value for key, value in task['linux'].items() if key != 'problemMatcher'}
            self.assertEqual((task['type'], task['command'], linux), ('process', 'python', {'command': 'python3'}))
            self.assertTrue((config.ROOT / self.script(task)).is_file(), task['label'])
            self.assertIn('problemMatcher', task)  # without one VS Code asks at each run
            if 'dependsOn' in task:
                self.assertIn(task['dependsOn'], self.tasks)

    def test_inputs_exist_and_are_used(self):
        used = set(re.findall(r'\$\{input:(\w+)\}', json.dumps(self.tasks)))
        self.assertEqual(used, set(self.inputs))

    def test_arguments_are_valid(self):
        parsers = {'tools/dev.py': dev.arguments, 'tools/jtag.py': jtag.arguments}
        for task in self.tasks.values():
            parse = parsers.get(self.script(task))
            if parse:
                with self.subTest(task=task['label']):
                    parse(task['args'][1:])

    def test_bench_flash_tasks_ask_for_the_port(self):
        flashing = [task for task in self.tasks.values() if self.script(task) == 'tools/bench_fw.py']
        self.assertEqual(len(flashing), 2)
        for task in flashing:
            self.assertEqual(task['args'][2:], ['--port', '${input:flashPort}'])
            argv = [arg.replace('${input:flashPort}', self.inputs['flashPort']['default']) for arg in task['args'][1:]]
            with mock.patch.object(bench_fw.bench_port, 'resolve', return_value='COM3') as resolve:
                self.assertEqual(quiet(bench_fw.main, [*argv, '--dry-run']), 0)
            resolve.assert_called_once_with('auto', esp32s3=True)

    def test_ports_default_to_auto(self):
        self.assertEqual(self.inputs['flashPort']['default'], 'auto')
        self.assertEqual(self.inputs['boardPort']['default'], 'auto')
        on_board = [task for task in self.tasks.values() if '${input:boardPort}' in json.dumps(task['args'])]
        self.assertEqual(len(on_board), 3)
        for task in on_board:  # serial://auto, which dev.py resolves
            self.assertIn('serial://${input:boardPort}', task['args'])

    def test_host_problem_matchers_follow_the_build_folder_on_each_system(self):
        host = {label: task for label, task in self.tasks.items()
                if task['problemMatcher'] and task['problemMatcher'].get('owner') == 'host'}
        self.assertEqual(len(host), 6)
        for label, task in host.items():
            with self.subTest(task=label):
                self.assertTrue(task['problemMatcher']['fileLocation'][1].endswith('/build/windows-mingw'))
                linux = task['linux']['problemMatcher']
                self.assertTrue(linux['fileLocation'][1].endswith('/build/linux'))
                self.assertEqual({**linux, 'fileLocation': None}, {**task['problemMatcher'], 'fileLocation': None})

    def test_check_names_match_validate(self):
        names = [check.name for check in checks.CHECKS]
        self.assertEqual(self.inputs['check']['options'], names)
        for task in self.tasks.values():
            if '--only' in task['args']:
                self.assertIn(task['args'][task['args'].index('--only') + 1], [*names, '${input:check}'])

    def test_release_task_arguments_and_options_are_valid(self):
        options = self.inputs['releaseValidation']['options']
        self.assertLessEqual(set(options), set(release.VALIDATE_MODES))
        task = self.tasks['Release version']
        self.assertEqual(self.script(task), 'tools/release.py')
        for mode in options:
            argv = [arg.replace('${input:releaseVersion}', '0.2.2').replace('${input:releaseValidation}', mode)
                    for arg in task['args'][1:]]
            parsed = release.arguments(argv)
            self.assertEqual((parsed.version, parsed.validate), ('0.2.2', mode))

    def test_the_shortcuts_offer_a_list(self):
        groups = {label: task['group'] for label, task in self.tasks.items() if 'group' in task}
        self.assertEqual(groups, {'Firmware build': 'build', 'Host build': 'build', 'Host tests': 'test',
                                  'Host tests (filter)': 'test', 'Native tests': 'test', 'Validate affected': 'test'})

    def test_compiler_messages_are_found(self):
        pattern = re.compile(self.tasks['Host build']['problemMatcher']['pattern']['regexp'])
        self.assertEqual(pattern.match("E:/a b/x.cpp:12:3: error: 'y' was not declared").groups(),
                         ('E:/a b/x.cpp', '12', '3', 'error', "'y' was not declared"))
        self.assertEqual(pattern.match('../main/x.cpp:1:10: fatal error: z.h: No such file').group(4), 'error')
        self.assertIsNone(pattern.match('[12/40] Building CXX object x.cpp.obj'))

    def test_the_documentation_lists_every_task(self):
        text = (config.ROOT / 'docs/development.md').read_text(encoding='utf-8')
        section = text.split('## VS Code tasks', 1)[1].split('\n## ', 1)[0]
        for label in self.tasks:
            self.assertIn(f'`{label}`', section)


if __name__ == '__main__':
    unittest.main()
