"""Unit tests for gen_theme.py (run by validate.py gen)."""
import contextlib
import copy
import io
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import gen_theme  # noqa: E402

# Runs export_tokens.js in Node against a fake `figma` built from a tokens file,
# so the JavaScript hashes can be compared with gen_theme.py's.
FAKE_FIGMA = r"""
const fs = require('fs');
const [tokensPath, mode, scriptPath] = process.argv.slice(2);
const tokens = JSON.parse(fs.readFileSync(tokensPath, 'utf8'));
const ids = {};
const variables = [];
const collections = tokens.collections.map((c, i) => {
  const modes = c.modes.map((name, j) => ({ modeId: `${i}:${j}`, name }));
  for (const v of c.variables) {
    ids[v.name] = `V${variables.length}`;
    variables.push({ id: ids[v.name], c: `C${i}`, modes, v });
  }
  return { id: `C${i}`, name: c.name, modes };
});
const figma = {
  variables: {
    getLocalVariableCollectionsAsync: async () => collections,
    getLocalVariablesAsync: async () => variables.map(({ id, c, modes, v }) => ({
      id, name: v.name, variableCollectionId: c, resolvedType: v.type, description: v.description,
      valuesByMode: Object.fromEntries(modes.map((m) => {
        const raw = v.values[m.name];
        return [m.modeId, raw && raw.alias ? { type: 'VARIABLE_ALIAS', id: ids[raw.alias] } : raw];
      })),
    })),
  },
  getLocalTextStylesAsync: async () => (tokens.textStyles || []).map((s) => ({
    name: s.name, description: s.description, fontName: { family: s.family, style: s.style },
    fontSize: s.size, lineHeight: s.lineHeight, letterSpacing: s.letterSpacing,
    boundVariables: Object.fromEntries(Object.entries(s.bound).map(([k, n]) => [k, { id: ids[n] }])),
  })),
  getLocalEffectStylesAsync: async () => (tokens.effectStyles || []).map((s) => ({
    name: s.name, description: s.description, effects: s.effects,
  })),
};
const source = fs.readFileSync(scriptPath, 'utf8').replace("const MODE = 'json';", `const MODE = '${mode}';`);
const AsyncFunction = (async () => {}).constructor;
new AsyncFunction('figma', source)(figma).then(
  (result) => process.stdout.write(JSON.stringify(result)),
  (error) => { console.error(error.message); process.exit(1); });
"""


def minimal():
    return {
        'file': 'test',
        'collections': [
            {'name': 'Primitives', 'modes': ['Value'], 'variables': [
                {'name': 'gray/0', 'type': 'COLOR', 'description': '',
                 'values': {'Value': {'r': 1, 'g': 1, 'b': 1, 'a': 1}}},
                {'name': 'gray/950', 'type': 'COLOR', 'description': '',
                 'values': {'Value': {'r': 0.0431, 'g': 0.051, 'b': 0.0627, 'a': 1}}},
                {'name': 'scrim/dark', 'type': 'COLOR', 'description': '',
                 'values': {'Value': {'r': 0, 'g': 0, 'b': 0, 'a': 0.6}}},
            ]},
            {'name': 'Color', 'modes': ['Dark', 'Light'], 'variables': [
                {'name': 'color/bg/app', 'type': 'COLOR', 'description': 'QML: Theme.bgApp',
                 'values': {'Dark': {'alias': 'gray/950'}, 'Light': {'alias': 'gray/0'}}},
                {'name': 'color/text/on-accent', 'type': 'COLOR', 'description': '',
                 'values': {'Dark': {'alias': 'gray/0'}, 'Light': {'alias': 'gray/0'}}},
                {'name': 'color/bg/scrim', 'type': 'COLOR', 'description': 'Theme.bgScrim. Dims.',
                 'values': {'Dark': {'alias': 'scrim/dark'}, 'Light': {'alias': 'scrim/dark'}}},
                {'name': 'color/border/focus', 'type': 'COLOR', 'description': 'QML: Theme.borderFocus',
                 'values': {'Dark': {'alias': 'gray/0'}, 'Light': {'alias': 'gray/950'}}},
            ]},
            {'name': 'Size', 'modes': ['Value'], 'variables': [
                {'name': 'border/focus', 'type': 'FLOAT', 'description': 'QML: Theme.borderFocus',
                 'values': {'Value': 2}},
                {'name': 'space/4', 'type': 'FLOAT', 'description': '', 'values': {'Value': 4}},
            ]},
            {'name': 'Type', 'modes': ['Value'], 'variables': [
                {'name': 'type/family/ui', 'type': 'STRING', 'description': 'QML: Theme.typeFamilyUi',
                 'values': {'Value': 'Inter'}},
            ]},
        ],
        'textStyles': [
            {'name': 'Body/Numeric', 'description': 'Tabular numerals (tnum) on.', 'family': 'Inter',
             'style': 'Regular', 'size': 14, 'lineHeight': {'unit': 'PIXELS', 'value': 20},
             'letterSpacing': {'unit': 'PERCENT', 'value': 0}, 'bound': {}},
            {'name': 'Label/Caps', 'description': '', 'family': 'Inter', 'style': 'Semi Bold',
             'size': 11, 'lineHeight': {'unit': 'PIXELS', 'value': 16},
             'letterSpacing': {'unit': 'PERCENT', 'value': 6}, 'bound': {}},
        ],
        'effectStyles': [
            {'name': 'Elevation/Popup', 'description': '', 'effects': [
                {'type': 'DROP_SHADOW', 'radius': 12, 'spread': 0, 'offset': {'x': 0, 'y': 4},
                 'color': {'r': 0, 'g': 0, 'b': 0, 'a': 0.32}}]},
        ],
    }


class GenThemeTest(unittest.TestCase):
    def render(self, tokens=None):
        return gen_theme.render(tokens or minimal())

    def test_aliases_resolve_per_mode(self):
        text = self.render()
        self.assertIn('readonly property color bgApp: dark ? "#0b0d10" : "#ffffff"', text)

    def test_equal_modes_collapse_and_alpha_is_argb(self):
        text = self.render()
        self.assertIn('readonly property color textOnAccent: "#ffffff"', text)
        self.assertIn('readonly property color bgScrim: "#99000000"', text)

    def test_names_from_description_path_and_renames(self):
        text = self.render()
        self.assertIn('property color textOnAccent', text)  # derived from the path
        self.assertIn('property color bgScrim', text)  # "Theme.bgScrim." in prose
        self.assertIn('property color borderFocus', text)
        self.assertIn('readonly property real borderFocusWidth: 2', text)  # reviewed rename
        self.assertIn('readonly property real space4: 4', text)
        self.assertIn('readonly property string typeFamilyUi: "Inter"', text)

    def test_unreviewed_name_clash_fails(self):
        tokens = minimal()
        tokens['collections'][2]['variables'].append(
            {'name': 'space/other', 'type': 'FLOAT', 'description': 'QML: Theme.space4', 'values': {'Value': 5}})
        with self.assertRaisesRegex(gen_theme.TokenError, 'space4'):
            self.render(tokens)

    def test_text_styles(self):
        text = self.render()
        self.assertIn('fontBodyNumeric: Qt.font({ family: "Inter", pixelSize: 14, weight: Font.Normal, '
                      'features: { "tnum": 1 } })', text)
        self.assertIn('readonly property real lineBodyNumeric: 20', text)
        self.assertIn('weight: Font.DemiBold, letterSpacing: 0.66', text)

    def test_effects(self):
        text = self.render()
        self.assertIn('readonly property color elevationPopupColor: "#52000000"', text)
        self.assertIn('readonly property real elevationPopupBlur: 12', text)
        self.assertIn('readonly property real elevationPopupOffsetY: 4', text)

    def test_missing_mode_or_alias_fails(self):
        tokens = minimal()
        del tokens['collections'][1]['variables'][0]['values']['Light']
        with self.assertRaisesRegex(gen_theme.TokenError, 'no Light value'):
            self.render(tokens)
        tokens = minimal()
        tokens['collections'][1]['variables'][0]['values']['Dark'] = {'alias': 'gray/nope'}
        with self.assertRaisesRegex(gen_theme.TokenError, 'unknown alias'):
            self.render(tokens)

    def test_output_is_deterministic_and_order_independent(self):
        tokens = minimal()
        shuffled = copy.deepcopy(tokens)
        for collection in shuffled['collections']:
            collection['variables'].reverse()
        self.assertEqual(self.render(tokens), self.render(shuffled))
        self.assertEqual(gen_theme.canonical(tokens), gen_theme.canonical(shuffled))

    def test_check_reports_stale_and_import_normalises(self):
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            exported = tmp / 'exported.json'
            exported.write_text(json.dumps(minimal()), encoding='utf-8')
            tokens, output = tmp / 'tokens.json', tmp / 'Theme.qml'
            args = ['--tokens', str(tokens), '--output', str(output)]
            self.assertEqual(gen_theme.main(['--import', str(exported), *args]), 0)
            self.assertEqual(gen_theme.main(['--check', *args]), 0)
            output.write_text(output.read_text(encoding='utf-8') + '// edited\n', encoding='utf-8')
            self.assertEqual(gen_theme.main(['--check', *args]), 1)
            self.assertEqual(gen_theme.main(args), 0)
            self.assertEqual(gen_theme.main(['--check', *args]), 0)

    def test_js_number_matches_javascript(self):
        cases = {0: '0', 1.0: '1', -2.5: '-2.5', 0.0001: '0.0001', 1.5e-05: '0.000015',
                 1e-07: '1e-7', 1.25e-08: '1.25e-8', 1e21: '1e+21', 0.9922: '0.9922'}
        for value, text in cases.items():
            self.assertEqual(gen_theme.js_number(value), text, value)

    def test_stable_json_sorts_keys_and_drops_spaces(self):
        self.assertEqual(gen_theme.stable_json({'b': [1.0, None, 'é'], 'a': {'y': True, 'x': 0.5}}),
                         '{"a":{"x":0.5,"y":true},"b":[1,null,"é"]}')

    def test_hash_levels(self):
        tokens = minimal()
        summary = gen_theme.hash_report(tokens)
        self.assertEqual(set(summary), {'count', 'hash'})
        self.assertEqual(summary['count'], 17)  # 10 variables, 4 mode lists, 3 styles
        self.assertEqual(len(summary['hash']), 16)
        groups = gen_theme.hash_report(tokens, 'groups')
        self.assertEqual(list(groups['groups']),
                         ['Color', 'Primitives', 'Size', 'Type', 'effectStyles', 'textStyles'])
        color = gen_theme.hash_report(tokens, 'Color')
        self.assertEqual(color['count'], 5)
        self.assertIn('@modes', color['entries'])
        with self.assertRaisesRegex(gen_theme.TokenError, 'unknown hash group'):
            gen_theme.hash_report(tokens, 'Nope')

    def test_hash_ignores_order_and_names_the_change(self):
        tokens = minimal()
        shuffled = copy.deepcopy(tokens)
        for collection in shuffled['collections']:
            collection['variables'].reverse()
            for variable in collection['variables']:
                variable['values'] = dict(reversed(variable['values'].items()))
        self.assertEqual(gen_theme.hash_report(tokens, 'groups'), gen_theme.hash_report(shuffled, 'groups'))
        for level in ('summary', 'groups', 'Color'):
            self.assertEqual(gen_theme.compare_hash(tokens, gen_theme.hash_report(shuffled, level)), [])

        figma = copy.deepcopy(tokens)
        figma['collections'][1]['variables'][0]['values']['Light'] = {'alias': 'gray/950'}
        figma['collections'][1]['variables'].append(
            {'name': 'color/bg/new', 'type': 'COLOR', 'description': '',
             'values': {'Dark': {'alias': 'gray/0'}, 'Light': {'alias': 'gray/0'}}})
        summary = gen_theme.compare_hash(tokens, gen_theme.hash_report(figma))
        self.assertIn("next: MODE = 'hash:groups'", summary)
        self.assertEqual(gen_theme.compare_hash(tokens, gen_theme.hash_report(figma, 'groups')),
                         ['group changed: Color', "next: MODE = 'hash:<group>' for each group named"])
        self.assertEqual(gen_theme.compare_hash(tokens, gen_theme.hash_report(figma, 'Color')),
                         ['changed: color/bg/app', 'only in Figma: color/bg/new'])

    def test_hash_cli(self):
        with tempfile.TemporaryDirectory() as tmp, \
                contextlib.redirect_stdout(io.StringIO()) as out, contextlib.redirect_stderr(io.StringIO()):
            tokens = Path(tmp) / 'tokens.json'
            tokens.write_text(gen_theme.canonical(minimal()), encoding='utf-8')
            result = json.dumps(gen_theme.hash_report(minimal(), 'groups'))
            self.assertEqual(gen_theme.main(['--tokens', str(tokens), '--compare-hash', result]), 0)
            self.assertEqual(gen_theme.main(['--tokens', str(tokens), '--compare-hash',
                                             '{"count":1,"hash":"0000000000000000"}']), 1)
            self.assertEqual(gen_theme.main(['--tokens', str(tokens), '--compare-hash', '{}']), 1)
            self.assertEqual(gen_theme.main(['--tokens', str(tokens), '--hash', 'Size']), 0)
        self.assertTrue(out.getvalue().startswith('match\nhash differs'))
        self.assertIn('"group":"Size"', out.getvalue())

    # docs.yml sets DRIVELINK_REQUIRE_NODE=1 so this runs in CI; elsewhere it skips without Node.
    @unittest.skipUnless(shutil.which('node') or os.environ.get('DRIVELINK_REQUIRE_NODE') == '1',
                         'node not installed')
    def test_export_script_matches_python(self):
        tokens = minimal()
        # Non-ASCII text and a number that Python and JavaScript write differently.
        tokens['collections'][3]['variables'][0]['description'] = 'Schrift für die Oberfläche ✓ 𝄞'
        tokens['textStyles'][1]['letterSpacing']['value'] = 1.5e-05
        committed = json.loads(gen_theme.TOKENS.read_text(encoding='utf-8'))
        with tempfile.TemporaryDirectory() as tmp:
            harness = Path(tmp) / 'fake_figma.js'
            harness.write_text(FAKE_FIGMA, encoding='utf-8')
            for name, data in (('minimal', tokens), ('committed', committed)):
                path = Path(tmp) / f'{name}.json'
                path.write_text(json.dumps(data, ensure_ascii=False), encoding='utf-8')

                def run(mode):
                    out = subprocess.run(
                        ['node', str(harness), str(path), mode,
                         str(gen_theme.HERE / 'export_tokens.js')],
                        capture_output=True, text=True, encoding='utf-8', check=True)
                    return json.loads(out.stdout)

                exported = run('json')
                self.assertEqual(exported['file'], '49NRHfKe8rOoVlloLLCqLh')
                exported['file'] = data['file']
                self.assertEqual(gen_theme.canonical(exported), gen_theme.canonical(data), name)
                self.assertEqual(run('hash'), gen_theme.hash_report(data), name)
                self.assertEqual(run('hash:groups'), gen_theme.hash_report(data, 'groups'), name)
                for group in ('Color', 'textStyles'):
                    self.assertEqual(run(f'hash:{group}'), gen_theme.hash_report(data, group), name)

    def test_committed_theme_is_current(self):
        self.assertEqual(gen_theme.main(['--check']), 0)


if __name__ == '__main__':
    unittest.main()
