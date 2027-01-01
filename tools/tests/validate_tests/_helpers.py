"""Shared helpers for tools/tests/validate_tests/."""
import io
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
from unittest import mock

TOOLS_DIR = Path(__file__).resolve().parents[2]
TESTS_DIR = Path(__file__).resolve().parents[1]
for _path in (str(TESTS_DIR), str(TOOLS_DIR)):
    if _path not in sys.path:
        sys.path.insert(0, _path)

from validation import checks, cli, config, runner, slots, state, workspace

# The fake build steps here never wait for this PC's real build slots
# (test_slots.py tests them in temporary folders).
os.environ[slots.VARIABLE] = '0'

# Where the fake Windows toolchains are (the paths the presets name).
QT_ROOT = Path('C:/Qt/6.12.0/mingw_64')
QT_TOOLS = Path('C:/Qt/Tools')
QT_DIRS = [QT_TOOLS / name for name in workspace.QT_TOOL_DIRS]
UCRT_BIN = Path('C:/msys64/ucrt64/bin')


def windows_toolchains(**paths):
    """Patch workspace.resolve: Qt and MSYS2 at the presets' paths, or `paths`
    (keys with `_` for `.`, e.g. qt_root=...; None for not found)."""
    found = {'qt.root': QT_ROOT, 'qt.tools': QT_TOOLS, 'msys2.ucrt_bin': UCRT_BIN}
    found.update({key.replace('_', '.', 1): value for key, value in paths.items()})

    def resolve(key, env=None, settings=None, **_kwargs):
        path = found.get(key)
        return workspace.Found(workspace.ITEMS[key], path, 'detected' if path else '', (QT_ROOT,))
    return mock.patch.object(workspace, 'resolve', side_effect=resolve)

# Runs a script up to its argument parser and prints the repo's files it has loaded. It doesn't see an import inside a
# function: today those are only for a virtual device or for `--uid`, which the tests in QEMU don't use.
LOADS = '''
import json, os, runpy, sys, types
sys.modules.setdefault('serial', types.ModuleType('serial'))
sys.path.insert(0, os.path.dirname(sys.argv[1]))
sys.argv = [sys.argv[1], '--help']
try:
    runpy.run_path(sys.argv[0], run_name='__main__')
except SystemExit:
    pass
files = [getattr(module, '__file__', None) for module in list(sys.modules.values())]
print('LOADED' + json.dumps([file for file in files if file]))
'''


def loaded_files(script):
    """The repo's files that this script loads, as paths from the root."""
    done = subprocess.run([sys.executable, '-c', LOADS, str(config.ROOT / script)], capture_output=True, text=True,
                          encoding='utf-8', cwd=config.ROOT, env=dict(os.environ, PYTHONDONTWRITEBYTECODE='1'))
    if 'LOADED' not in done.stdout:
        raise AssertionError(done.stderr)
    loaded = {Path(file).resolve() for file in json.loads(done.stdout.rpartition('LOADED')[2])}
    return {file.relative_to(config.ROOT).as_posix() for file in loaded if file.is_relative_to(config.ROOT)}


def files_without_effect(check, files):
    """Those of `files`, below the check's folder of artifacts, that don't change the digest of its artifacts."""
    ignored = []
    with tempfile.TemporaryDirectory() as folder, mock.patch.object(config, 'ROOT', Path(folder)):
        for file in files:
            before = state.artifacts_digest(check)
            path = Path(folder, check.artifacts_dir, file)
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(b'one')
            if state.artifacts_digest(check) == before:
                ignored.append(file)
    return ignored


def missing_inputs(inputs):
    """The named inputs of a check that aren't there."""
    return [path for path in inputs if not path.startswith(':') and not (config.ROOT / path).exists()]


REAL_RUN_CHECK = runner.run_check
REAL_RUN_STEP = runner.run_step


class Output(io.StringIO):
    def reconfigure(self, **kwargs):
        pass


def parse_yaml_subset(text):
    """Parse indentation-based YAML mappings, lists of mappings, and block scalars."""
    root = {}
    stack = [(-1, root, None, None)]
    block = None

    def unquote(val):
        if len(val) >= 2 and val[0] == val[-1] and val[0] in ("'", '"'):
            return val[1:-1]
        return val

    def value(val):
        val = val.strip()   # a block's header can have a comment: `run: |  # why`
        return val.split(' ', 1)[0] if re.match(r'[|>]-?\s+#', val) else val

    for raw in text.splitlines():
        if block is not None:
            stripped = raw.strip()
            indent = len(raw) - len(raw.lstrip(' '))
            if stripped and indent <= block[0]:
                block[1][block[2]] = '\n'.join(block[3])
                block = None
            else:
                block[3].append(raw)
                continue

        stripped = raw.strip()
        if not stripped or stripped.startswith('#'):
            continue
        indent = len(raw) - len(raw.lstrip(' '))
        while len(stack) > 1 and stack[-1][0] >= indent:
            stack.pop()
        parent = stack[-1][1]

        if stripped.startswith('- '):
            if isinstance(parent, dict) and not parent and stack[-1][2] is not None:
                new_list = []
                stack[-1][2][stack[-1][3]] = new_list
                stack[-1] = (stack[-1][0], new_list, stack[-1][2], stack[-1][3])
                parent = new_list
            rest = stripped[2:].strip()
            if rest.startswith('{') or ':' not in rest:
                if isinstance(parent, list):
                    parent.append(rest)
                continue
            item = {}
            if isinstance(parent, list):
                parent.append(item)
            key, _, val = rest.partition(':')
            key, val = key.strip(), value(val)
            if val in ('|', '|-', '>', '>-'):
                item[key] = ''
                block = (indent, item, key, [])
            elif val == '':
                child = {}
                item[key] = child
                stack.append((indent + 1, item, None, None))
                stack.append((indent + 2, child, item, key))
            else:
                item[key] = unquote(val)
                stack.append((indent + 1, item, None, None))
            continue

        if ':' in stripped and isinstance(parent, dict):
            key, _, val = stripped.partition(':')
            key, val = key.strip(), value(val)
            if val in ('|', '|-', '>', '>-'):
                parent[key] = ''
                block = (indent, parent, key, [])
            elif val == '':
                child = {}
                parent[key] = child
                stack.append((indent, child, parent, key))
            else:
                parent[key] = unquote(val)

    if block is not None:
        block[1][block[2]] = '\n'.join(block[3])
    return root


class SchedulerHarnessMixin:
    """Shared scratch workspace and fake-step runner for scheduler test suites."""

    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.out = self.root / 'build' / 'validate'
        self.shared_passes = self.root / 'shared' / 'passes.json'
        self.source = {'revision': 'c' * 40, 'dirty': False, 'worktree': str(self.root)}

    def py_step(self, title, code='pass', *, kind='test'):
        return config.Step(title, [sys.executable, '-c', code], cwd=self.root, kind=kind)

    def run_cli(self, fake_checks, args, *, run_step=REAL_RUN_STEP, stdout=None, ci=False, fingerprint_fn=None,
                out=None, shared_passes=None):
        """cli.main(args) over `fake_checks`, each step through `run_step`: its exit code and summary.json."""
        out = out or self.out
        with mock.patch.object(config, 'ROOT', self.root), \
                mock.patch.object(config, 'OUT', out), \
                mock.patch.object(config, 'WINDOWS', False), \
                mock.patch.object(config, 'GROUPS', False), \
                mock.patch.object(config, 'CI', ci), \
                mock.patch.object(checks, 'CHECKS', fake_checks), \
                mock.patch.object(state, 'revision', return_value='ccccccc'), \
                mock.patch.object(state, 'source_snapshot', return_value=dict(self.source)), \
                mock.patch.object(state, 'shared_passes_path', return_value=shared_passes or self.shared_passes), \
                mock.patch.object(state, 'fingerprint',
                                  side_effect=fingerprint_fn or (lambda check: f'fp-{check.name}')), \
                mock.patch.object(runner, 'run_step', side_effect=run_step), \
                mock.patch('sys.stdout', stdout or Output()):
            code = cli.main(list(args))
        return code, json.loads((out / 'summary.json').read_text(encoding='utf-8'))

    def run_scheduler(self, fake_checks, args, *, ci=False, fingerprint_fn=None):
        stdout = Output()
        code, report = self.run_cli(fake_checks, args, stdout=stdout, ci=ci, fingerprint_fn=fingerprint_fn)
        summary_txt = (self.out / 'summary.txt').read_text(encoding='utf-8')
        return code, report, stdout.getvalue(), summary_txt

    @staticmethod
    def assert_no_test_overlaps(test_case, report):
        intervals = []
        for record in report['checks']:
            for step in record.get('steps') or []:
                if step.get('kind') == 'test':
                    intervals.append((record['name'], step['title'], step['started_at'], step['finished_at']))
        intervals.sort(key=lambda item: (item[2], item[3]))
        for i in range(1, len(intervals)):
            prev_name, prev_title, _, prev_end = intervals[i - 1]
            cur_name, cur_title, cur_start, _ = intervals[i]
            test_case.assertGreaterEqual(
                cur_start, prev_end,
                f'test steps overlapped: {prev_name}/{prev_title} ended {prev_end}, '
                f'{cur_name}/{cur_title} started {cur_start}',
            )
