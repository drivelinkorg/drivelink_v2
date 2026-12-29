"""Collect and run software tests for the DriveLink VS Code workspace extension."""

import argparse
from collections import defaultdict
import dataclasses
import inspect
import json
import os
from pathlib import Path
import sys
import tempfile
import threading
import traceback
import unittest

from faults import FaultsError, run_process
from hilrun.child import Follower
import unit_tests
from validation import config, plans, toolchains

ROOT = config.ROOT
SCRIPT = Path(__file__).resolve()
VDEV = 'host-hil-vdev-'
BUILD_VDEV = 'python tools/dev.py host build drivelink-cli drivelink-vdev async_probe link_probe'


@dataclasses.dataclass(frozen=True)
class Suite:
    key: str
    argv: list
    cwd: Path
    env: dict
    timeout: float = 420


def vdev_suites(running):
    preset = 'windows-mingw' if config.WINDOWS else 'linux'
    build = ROOT / 'host/superbuild/build' / preset
    if not (build / 'CTestTestfile.cmake').is_file():
        raise ValueError(f'Configure the host build for vdev with: {BUILD_VDEV}')
    env = toolchains.host_env()
    result = run_process(['ctest', '--test-dir', build, '-R', f'^{VDEV}', '--show-only=json-v1'],
                         ROOT, env, 30)
    if result.code != 0:
        raise ValueError(result.tail or 'CTest did not list the vdev suites')
    tests = json.loads(result.output[result.output.index('{'):])['tests']
    if not tests:
        raise ValueError(f'CTest found no vdev suites. Reconfigure with: {BUILD_VDEV}')
    for test in tests:
        name, argv = test['name'], test.get('command', [])
        if argv[1:3] != ['-m', 'pytest'] or '--target' not in argv or argv[argv.index('--target') + 1] != 'vdev':
            raise ValueError(f'{name} has no pytest command for vdev. Reconfigure with: {BUILD_VDEV}')
        if running:
            for option in ('--cli', '--vdev', '--probe-async', '--probe-link'):
                if option in argv and not Path(argv[argv.index(option) + 1]).is_file():
                    raise ValueError(f'Build the host programs for vdev with: {BUILD_VDEV}')
        properties = {item['name']: item['value'] for item in test.get('properties', [])}
        suite_env = dict(env)
        for entry in properties.get('ENVIRONMENT', []):
            key, _, value = entry.partition('=')
            suite_env[key] = value
        for entry in properties.get('ENVIRONMENT_MODIFICATION', []):
            key, _, value = entry.partition('=')
            if not value.startswith('set:'):
                raise ValueError(f'{name} uses an unsupported CTest environment modification: {entry}')
            suite_env[key] = value.removeprefix('set:')
        yield Suite(name, argv, Path(properties['WORKING_DIRECTORY']), suite_env, properties.get('TIMEOUT', 420))


def suites(source, running):
    if source == 'tools':
        env = plans.unit_test_env()
        for file in unit_tests.test_files():
            yield Suite(file.path, [sys.executable, '-m', 'unittest', *unit_tests.discovery_args(file)], ROOT, env)
    elif source == 'hil-unit':
        for step in plans.plan_hil_unit(None):
            yield Suite(step.title, step.argv, step.cwd or ROOT, step.env)
    else:
        yield from vdev_suites(running)


def location(file, line):
    if file:
        path = Path(file).resolve()
        if path.is_relative_to(ROOT):
            return {'file': path.relative_to(ROOT).as_posix(), 'line': line}
    return {}


def unittest_cases(suite):
    for entry in suite:
        if isinstance(entry, unittest.TestSuite):
            yield from unittest_cases(entry)
        else:
            yield entry


class UnitResults(unittest.TextTestResult):
    def __init__(self, *args, emit):
        super().__init__(*args)
        self.emit = emit
        self.outcomes = {}

    def startTest(self, test):
        super().startTest(test)
        self.emit(event='start', node=test.id())

    def stopTest(self, test):
        identifier = test.id()
        state, details = self.outcomes.get(identifier, ('passed', {}))
        self.emit(event='result', node=identifier, state=state, **details)
        super().stopTest(test)

    def record(self, test, state, error):
        frames = reversed(traceback.extract_tb(error[2]))
        place = next((found for frame in frames if (found := location(frame.filename, frame.lineno))), {})
        self.outcomes[test.id()] = (state, {'message': self._exc_info_to_string(error, test), **place})

    def addFailure(self, test, err):
        super().addFailure(test, err)
        self.record(test, 'failed', err)

    def addError(self, test, err):
        super().addError(test, err)
        self.record(test, 'errored', err)

    def addSkip(self, test, reason):
        super().addSkip(test, reason)
        parent = getattr(test, 'test_case', None)
        case = parent if isinstance(parent, unittest.TestCase) else test
        self.outcomes.setdefault(case.id(), ('skipped', {'message': reason}))

    def addExpectedFailure(self, test, err):
        super().addExpectedFailure(test, err)
        self.outcomes[test.id()] = ('skipped', {'message': 'Expected failure'})

    def addUnexpectedSuccess(self, test):
        super().addUnexpectedSuccess(test)
        self.outcomes[test.id()] = ('failed', {'message': 'Unexpected success'})

    def addSubTest(self, test, subtest, err):
        super().addSubTest(test, subtest, err)
        if err is not None:
            self.record(test, 'failed' if issubclass(err[0], test.failureException) else 'errored', err)

    def report(self, cases):
        """Assign unittest's class and module fixture outcomes to their selected cases."""
        for test in cases:
            module = type(test).__module__
            cls = f'{module}.{type(test).__qualname__}'
            keys = (f'tearDownModule ({module})', f'tearDownClass ({cls})', f'setUpModule ({module})',
                    f'setUpClass ({cls})')
            outcome = next((self.outcomes[key] for key in keys if key in self.outcomes), None)
            if outcome is not None:
                state, details = outcome
                self.emit(event='result', node=test.id(), state=state, **details)


def run_unittest(args, selected, emit):
    parser = argparse.ArgumentParser()
    parser.add_argument('discover')
    parser.add_argument('-s', default='.')
    parser.add_argument('-t')
    parser.add_argument('-p', default='test*.py')
    options = parser.parse_args(args)
    loader = unittest.TestLoader()
    tests = list(unittest_cases(loader.discover(options.s, options.p, options.t)))
    if loader.errors:
        raise ValueError('\n'.join(loader.errors))
    if selected is None:
        for test in tests:
            method = getattr(test, test._testMethodName)
            source = inspect.getsourcefile(method)
            try:
                line = inspect.getsourcelines(method)[1]
            except (OSError, TypeError):
                line = 1
            emit(event='case', node=test.id(), label=test._testMethodName, **location(source, line))
        return 0

    cases = [test for test in tests if test.id() in selected]
    runner = unittest.TextTestRunner(resultclass=lambda *args: UnitResults(*args, emit=emit))
    result = runner.run(unittest.TestSuite(cases))
    result.report(cases)
    return 0 if result.wasSuccessful() else 1


class PytestResults:
    def __init__(self, collecting, emit):
        self.collecting = collecting
        self.emit = emit
        self.results = {}

    def pytest_collection_finish(self, session):
        if self.collecting:
            for item in session.items:
                self.emit(event='case', node=item.nodeid, label=item.name,
                          **location(str(item.path), (item.location[1] or 0) + 1))

    def pytest_runtest_logstart(self, nodeid):
        self.emit(event='start', node=nodeid)

    def pytest_runtest_logreport(self, report):
        state = {'failed': 'failed' if report.when == 'call' else 'errored', 'skipped': 'skipped'}.get(report.outcome)
        previous = self.results.get(report.nodeid)
        if not state or (previous and (previous['state'] == 'errored' or state == 'skipped')):
            return
        crash = getattr(report.longrepr, 'reprcrash', None)
        place = location(crash.path, crash.lineno) if crash else {}
        sections = [f'{title}\n{content}' for title, content in report.sections if content.strip()]
        message = '\n\n'.join([report.longreprtext, *sections])
        self.results[report.nodeid] = {'state': state, 'message': message, **place}

    def pytest_runtest_logfinish(self, nodeid):
        result = self.results.pop(nodeid, {'state': 'passed'})
        self.emit(event='result', node=nodeid, **result)


def run_pytest(args, selected, emit):
    import pytest

    results = PytestResults(selected is None, emit)
    if selected is None:
        return pytest.main([*args, '--collect-only', '-q'], plugins=[results])

    class Select:
        @pytest.hookimpl(trylast=True)
        def pytest_collection_modifyitems(self, config, items):
            dropped = [item for item in items if item.nodeid not in selected]
            config.hook.pytest_deselected(items=dropped)
            items[:] = [item for item in items if item.nodeid in selected]

    # The collection hook filters by exact node ID, keeping the CTest paths, working directory and options.
    return pytest.main(args, plugins=[results, Select()])


def worker(protocol, exchange, args):
    selected = json.loads((exchange / 'selected.json').read_text(encoding='utf-8'))
    # Emulate python -m for imports, particularly host/test/hil vs tools/hil.py.
    sys.path[0] = str(Path.cwd())
    with (exchange / 'events.jsonl').open('w', encoding='utf-8') as stream:
        def emit(**event):
            print(json.dumps(event), file=stream, flush=True)
        run = {'unittest': run_unittest, 'pytest': run_pytest}[protocol]
        return run(args, None if selected is None else set(selected), emit)


def forward_suite(suite, selected, stopped):
    with tempfile.TemporaryDirectory(prefix='drivelink-test-panel-') as temp:
        exchange = Path(temp)
        (exchange / 'selected.json').write_text(json.dumps(selected), encoding='utf-8')
        follower = Follower(exchange / 'events.jsonl')
        results = {}
        collected = False

        def forward():
            nonlocal collected
            for event in follower.read():
                node = event.pop('node')
                event.update(id=f'{suite.key}|{node}', suite=suite.key)
                if event['event'] == 'result':
                    results[node] = event
                else:
                    collected |= event['event'] == 'case'
                    print(json.dumps(event), flush=True)

        python, _, protocol, *args = suite.argv
        process = run_process([python, SCRIPT, '_worker', protocol, exchange, *args], suite.cwd, suite.env,
                              suite.timeout, stopped=stopped.is_set, on_wait=forward)
        forward()
        if selected is None:
            if process.code != 0 or not collected:
                raise ValueError(f'{suite.key}: {process.tail or "no test cases collected"}')
            return
        if not stopped.is_set():
            abnormal = process.code not in (0, 1)
            message = process.tail or 'No test result. Refresh the test list or check for a timeout.'
            for node in selected:
                if node not in results or (abnormal and results[node]['state'] == 'passed'):
                    results[node] = dict(event='result', id=f'{suite.key}|{node}', state='errored', message=message)
        for event in results.values():
            print(json.dumps(event), flush=True)
        if process.output.strip():
            print(json.dumps(dict(event='output', text=process.output[-16000:])), flush=True)


def main():
    if sys.argv[1:2] == ['_worker']:
        _, _, protocol, exchange, *args = sys.argv
        return worker(protocol, Path(exchange), args)

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action', choices=('list', 'run'))
    parser.add_argument('source', choices=('tools', 'hil-unit', 'vdev'))
    parser.add_argument('--ids', type=Path, help='newline-delimited IDs from list, required for run')
    options = parser.parse_args()
    running = options.action == 'run'
    if running != bool(options.ids):
        parser.error('run requires --ids, and list does not accept it')

    stopped = threading.Event()
    selected = defaultdict(list)
    if running:
        for identifier in options.ids.read_text(encoding='utf-8').splitlines():
            key, _, node = identifier.partition('|')
            selected[key].append(node)

        def watch_stop():
            os.read(sys.stdin.fileno(), 1)  # stop message or VS Code closing the pipe
            stopped.set()

        threading.Thread(target=watch_stop, daemon=True).start()

    for suite in suites(options.source, running):
        if stopped.is_set():
            break
        if not running or suite.key in selected:
            forward_suite(suite, selected.pop(suite.key) if running else None, stopped)
    if selected and not stopped.is_set():
        raise ValueError('Selected suites are no longer available. Refresh the test list.')
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except (FaultsError, config.Unavailable, OSError, ValueError) as error:
        sys.exit(str(error))
