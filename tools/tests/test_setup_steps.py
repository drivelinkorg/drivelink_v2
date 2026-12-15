"""Checks of tools/setup_steps.py and of the blocks docs/setup.md marks for it."""
import io
from pathlib import Path
import re
import sys
import tempfile
import unittest
from contextlib import redirect_stdout

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import setup_steps

ROOT = setup_steps.ROOT
GUIDE = setup_steps.GUIDE.read_text(encoding='utf-8')
WORKFLOW = (ROOT / '.github/workflows/fresh-setup.yml').read_text(encoding='utf-8')

SAMPLE = """# Guide
```powershell
not marked
```
```powershell setup-windows one
echo 1
```
````bash setup-linux one
```inner```
echo L
````
```powershell setup-windows two
echo 2
```
"""


def names(os_name, text=GUIDE):
    return [name for block_os, name, _ in setup_steps.blocks(text) if block_os == os_name]


class BlocksTest(unittest.TestCase):
    def test_only_marked_blocks_in_order(self):
        self.assertEqual(setup_steps.blocks(SAMPLE), [
            ('windows', 'one', 'echo 1'), ('linux', 'one', '```inner```\necho L'), ('windows', 'two', 'echo 2')])

    def test_script_has_the_header_and_skips(self):
        script = setup_steps.script(SAMPLE, 'windows', skip=['one'])
        self.assertTrue(script.startswith('$ErrorActionPreference = "Stop"'))
        self.assertIn('# --- docs/setup.md: two\necho 2', script)
        self.assertNotIn('echo 1', script)
        self.assertNotIn('echo L', script)

    def test_only(self):
        script = setup_steps.script(SAMPLE, 'linux', only=['one'])
        self.assertTrue(script.startswith('set -ex'))
        self.assertIn('echo L', script)

    def test_unknown_name_is_an_error(self):
        with self.assertRaisesRegex(setup_steps.StepsError, 'no setup-linux block named two'):
            setup_steps.script(SAMPLE, 'linux', skip=['two'])

    def test_unclosed_block_is_an_error(self):
        with self.assertRaisesRegex(setup_steps.StepsError, 'not closed'):
            setup_steps.blocks('```bash setup-linux open\necho\n')

    def test_near_miss_fences_are_errors(self):
        for text in ('```powershell setup-window one\necho\n```\n',
                     '  ```powershell setup-windows one\necho\n  ```\n',
                     '```setup-windows one\necho\n```\n'):
            with self.subTest(text=text), self.assertRaises(setup_steps.StepsError):
                setup_steps.blocks(text)

    def test_main_prints_the_script(self):
        with tempfile.TemporaryDirectory() as folder:
            guide = Path(folder) / 'setup.md'
            guide.write_text(SAMPLE, encoding='utf-8')
            out = io.StringIO()
            with redirect_stdout(out):
                self.assertEqual(setup_steps.main(['windows', '--only', 'two', '--guide', str(guide)]), 0)
            self.assertIn('echo 2', out.getvalue())
            with self.assertRaises(SystemExit) as stop:
                setup_steps.main(['windows', '--only', 'three', '--guide', str(guide)])
            self.assertIn('no setup-windows block named three', str(stop.exception))


class GuideTest(unittest.TestCase):
    """The guide keeps the blocks the fresh-setup workflow runs."""

    def test_windows_blocks(self):
        self.assertEqual(names('windows'),
                         ['folders', 'python', 'qt', 'msys2', 'esp-idf', 'local-file', 'check', 'validate'])

    def test_linux_blocks(self):
        self.assertEqual(names('linux'), ['packages', 'esp-idf', 'check', 'validate'])

    def test_workflow_names_existing_blocks(self):
        for os_name, args in re.findall(r'setup_steps\.py (windows|linux) (--\S+ [^|>\n]+)', WORKFLOW):
            for name in re.findall(r'[\w-]+', args.replace('--skip', '').replace('--only', '')):
                self.assertIn(name, names(os_name), f'{os_name} {args}')

    def test_workflow_replaces_every_folder(self):
        block = next(body for block_os, name, body in setup_steps.blocks(GUIDE) if name == 'folders')
        guide_vars = set(re.findall(r'^\$(\w+) =', block, re.M))
        workflow_vars = set(re.findall(r'^\s+\$(\w+) = \'C:', WORKFLOW, re.M))
        self.assertEqual(guide_vars, {'QtDir', 'Msys2Dir', 'IdfDir', 'IdfToolsDir'})
        self.assertEqual(workflow_vars, guide_vars)

    def test_local_file_uses_every_folder(self):
        block = setup_steps.script(GUIDE, 'windows', only=['local-file'])
        for name in ('QtDir', 'Msys2Dir', 'IdfDir', 'IdfToolsDir'):
            self.assertIn(f'${name}', block)

    def test_aqt_pin_matches_ci(self):
        action = (ROOT / '.github/actions/windows-qt/action.yml').read_text(encoding='utf-8')
        pin = re.search(r'aqtinstall/archive/(\w+)\.zip', action).group(1)
        self.assertIn(f'aqtinstall/archive/{pin}.zip', GUIDE)

    def test_pytest_pin_matches_ci(self):
        requirements = (ROOT / 'tools/requirements-dev.txt').read_text(encoding='utf-8')
        ci = (ROOT / '.github/workflows/ci.yml').read_text(encoding='utf-8')
        pins = set(re.findall(r'pytest==([\d.]+)', ci))
        self.assertEqual(pins, set(re.findall(r'^pytest==([\d.]+)', requirements, re.M)))

    def test_node_version_matches_ci(self):
        nvmrc = (ROOT / 'guide/.nvmrc').read_text(encoding='utf-8').strip()
        ci = (ROOT / '.github/workflows/ci.yml').read_text(encoding='utf-8')
        self.assertEqual(set(re.findall(r'node-version: (\d+)', ci)), {nvmrc})


if __name__ == '__main__':
    unittest.main()
