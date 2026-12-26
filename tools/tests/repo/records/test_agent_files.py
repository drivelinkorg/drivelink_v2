"""The agent files: MCP configs (code_duplication/D-25) and skills with their .agents stubs (code_duplication/D-24),
and the hook that sets up a cloud session (ci_gate/D-30)."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[4]
MCP_COMMAND = ('python', ['tools/dup.py', 'mcp'])
# Copied from jscpd's v5.4.4 tag and adapted (.claude/skills/<name>/SKILL.md says how).
JSCPD_SKILLS = ('jscpd', 'dry-refactoring', 'codebase-refactoring', 'compare-codebases', 'code-migration')


def front_matter(path):
    """The name and description of a SKILL.md, from its leading --- block."""
    lines = path.read_text(encoding='utf-8').splitlines()
    if not lines or lines[0] != '---' or '---' not in lines[1:]:
        raise AssertionError(f'{path}: no front matter')
    fields = {}
    for line in lines[1:lines.index('---', 1)]:
        key, _, value = line.partition(':')
        fields[key.strip()] = value.strip()
    return fields.get('name'), fields.get('description')


class McpConfigTest(unittest.TestCase):
    def check(self, server, where):
        self.assertEqual((server.get('command'), server.get('args')), MCP_COMMAND, where)

    def test_json_configs_run_the_server(self):
        plugin = json.loads((ROOT / '.agents/plugins/jscpd/plugin.json').read_text(encoding='utf-8'))
        self.assertEqual(plugin.get('name'), 'jscpd')
        for name in ('.mcp.json', '.agents/plugins/jscpd/mcp_config.json'):   # Claude Code, Antigravity
            with self.subTest(file=name):
                data = json.loads((ROOT / name).read_text(encoding='utf-8'))
                self.check(data['mcpServers']['jscpd'], name)

    def test_codex_config_runs_the_server(self):
        try:
            import tomllib
        except ImportError:   # Python before 3.11
            self.skipTest('tomllib needs Python 3.11')
        data = tomllib.loads((ROOT / '.codex' / 'config.toml').read_text(encoding='utf-8'))
        self.check(data['mcp_servers']['jscpd'], '.codex/config.toml')


class SkillsTest(unittest.TestCase):
    def test_every_skill_has_a_stub_with_its_name_and_description(self):
        skills = {path.parent.name for path in (ROOT / '.claude' / 'skills').glob('*/SKILL.md')}
        stubs = {path.parent.name for path in (ROOT / '.agents' / 'skills').glob('*/SKILL.md')}
        self.assertEqual(skills, stubs)
        for name in sorted(skills):
            with self.subTest(skill=name):
                skill = ROOT / '.claude' / 'skills' / name / 'SKILL.md'
                stub = ROOT / '.agents' / 'skills' / name / 'SKILL.md'
                self.assertEqual(front_matter(skill), front_matter(stub))
                self.assertEqual(front_matter(skill)[0], name)

    def test_the_jscpd_skills_name_their_source_and_go_through_dup_py(self):
        for name in JSCPD_SKILLS:
            with self.subTest(skill=name):
                folder = ROOT / '.claude' / 'skills' / name
                text = (folder / 'SKILL.md').read_text(encoding='utf-8')
                self.assertIn('[kucherenko/jscpd](https://github.com/kucherenko/jscpd) at tag `v5.4.4`', text)
                self.assertNotIn('npx jscpd', text)
                self.assertNotIn('npx skills', text)
                self.assertIn('python tools/dup.py jscpd --', text)
                self.assertIn('The MIT License', (folder / 'LICENSE').read_text(encoding='utf-8'))
                stub = (ROOT / '.agents' / 'skills' / name / 'SKILL.md').read_text(encoding='utf-8')
                self.assertIn(f'`.claude/skills/{name}/SKILL.md`', stub)   # a pointer, not a second copy


@unittest.skipUnless(shutil.which('sh'), 'needs a POSIX shell (Git for Windows has one)')
class CloudSetupTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        (self.root / 'tools').mkdir()

    def write(self, name, text):
        path = self.root / name
        path.parent.mkdir(exist_ok=True)
        path.write_text(text, encoding='utf-8', newline='\n')
        path.chmod(0o755)

    def sh(self, *argv, cloud='true', path=None):
        env = dict(os.environ, CLAUDE_PROJECT_DIR=self.root.as_posix())
        env.pop('CLAUDE_CODE_REMOTE', None)
        if cloud:
            env['CLAUDE_CODE_REMOTE'] = cloud
        if path:
            env['PATH'] = f'{path}{os.pathsep}{env["PATH"]}'
        done = subprocess.run([shutil.which('sh'), *argv], cwd=self.root, env=env, capture_output=True, text=True)
        self.assertEqual((done.returncode, done.stderr), (0, ''))
        return done.stdout

    def test_the_hook_runs_the_setup_in_a_cloud_session_only(self):
        settings = json.loads((ROOT / '.claude/settings.json').read_text(encoding='utf-8'))
        entry, = settings['hooks']['SessionStart']
        hook, = entry['hooks']
        self.write('tools/cloud_setup.sh', 'echo ran\n')
        self.assertEqual(self.sh('-c', hook['command']), 'ran\n')
        self.assertEqual(self.sh('-c', hook['command'], cloud=''), '')
        self.assertTrue((ROOT / 'tools/cloud_setup.sh').is_file())

    def setup(self, jscpd_there, installs):
        """Run the real script on a machine with fake installers."""
        for name in ('tools/cloud_setup.sh', 'tools/requirements-dev.txt', 'tools/requirements-lint.txt'):
            self.write(name, (ROOT / name).read_text(encoding='utf-8'))
        self.write('tools/setup_linux.sh', f'echo "setup $*" >> calls\n[ "$1" != --check ] || exit {int(not jscpd_there)}\n'
                                           f'exit {int(not installs)}\n')
        self.write('bin/python3', f'#!/bin/sh\necho "python3 $*" >> calls\n[ "$1" != -c ] || exit {int(not jscpd_there)}\n'
                                  f'exit {int(not installs)}\n')
        out = self.sh('tools/cloud_setup.sh', path=self.root / 'bin')
        self.assertEqual(out.count('\n'), 1, out)  # it becomes part of the session's context
        self.assertIn('docs/cloud.md', out)
        return out, (self.root / 'calls').read_text(encoding='utf-8').splitlines()

    def test_it_installs_what_is_missing(self):
        out, calls = self.setup(jscpd_there=False, installs=True)
        self.assertIn('is done', out)
        self.assertEqual(calls[1], 'setup dup')
        self.assertRegex(calls[3], r'^python3 -m pip install --quiet pyserial==[\d.]+$')
        self.assertIn('lint_program', calls[4])
        self.assertEqual(calls[5], 'python3 -m pip install --quiet -r tools/requirements-lint.txt')

    def test_it_installs_nothing_twice(self):
        _, calls = self.setup(jscpd_there=True, installs=False)
        self.assertEqual(calls[:2], ['setup --check dup', 'python3 -c import serial'])
        self.assertIn('python3 -c import sys', calls[2])
        self.assertEqual(len(calls), 3)

    def test_a_failure_is_named_and_does_not_stop_the_session(self):
        out, _ = self.setup(jscpd_there=False, installs=False)
        self.assertIn('could not install: jscpd pyserial the lint tools', out)


if __name__ == '__main__':
    unittest.main()
