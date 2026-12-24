"""The agent files: MCP configs (code_duplication/D-25) and skills with their .agents stubs (code_duplication/D-24)."""
import json
from pathlib import Path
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


if __name__ == '__main__':
    unittest.main()
