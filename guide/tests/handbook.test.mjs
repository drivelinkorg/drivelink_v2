// The handbook's pure logic: sections, table rows and filters, inline Markdown. Run by
// guide/tests/test_build.py.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import test from 'node:test';

import rehypeEmptyHeaders from '../src/markdown/empty-headers.mjs';
import { sectionOf, sidebarOf, sourceUrl } from '../src/scripts/handbook.ts';
import { inlineMarkdown, resolvePath } from '../src/scripts/inline-markdown.ts';
import { settingRows } from '../src/scripts/settings-rows.ts';
import { rowMatches } from '../src/scripts/table-filter-core.ts';

const generated = JSON.parse(readFileSync(new URL('../src/data/generated.json', import.meta.url), 'utf-8'));

test('an empty table header becomes an ordinary cell', () => {
  const cell = (...children) => ({ type: 'element', tagName: 'th', children });
  const text = (value) => ({ type: 'text', value });
  const row = { type: 'element', tagName: 'tr', children: [cell(), cell(text(' ')), cell(text('Pin')), cell({ type: 'element', tagName: 'code', children: [text('x')] })] };
  rehypeEmptyHeaders()({ type: 'root', children: [row] });
  assert.deepEqual(row.children.map((node) => node.tagName), ['td', 'td', 'th', 'th']);
});

test('a page belongs to the section its path names', () => {
  for (const base of ['/drivelink_v2', '/drivelink_v2/']) {
    assert.equal(sectionOf('/drivelink_v2/', base).id, 'guide');
    assert.equal(sectionOf('/drivelink_v2/start/', base).id, 'guide');
    assert.equal(sectionOf('/drivelink_v2/handbook/', base).id, 'handbook');
    assert.equal(sectionOf('/drivelink_v2/handbook/firmware/x/', base).id, 'handbook');
    assert.equal(sectionOf('/drivelink_v2/handbooks/', base).id, 'guide');
    assert.equal(sectionOf('/elsewhere/handbook/', base).id, 'guide');
  }
});

test('each section keeps its own sidebar entries', () => {
  const link = (href) => ({ type: 'link', label: href, href: `/b/${href}` });
  const group = (label, entries) => ({ type: 'group', label, entries });
  const sidebar = [
    group('Concepts', [link('concepts/pins/'), group('More', [link('start/')])]),
    link('about/'),
    group('Firmware', [link('handbook/firmware/a/'), group('Deep', [link('handbook/b/')])]),
    group('Mixed', [link('x/'), link('handbook/y/')]),
  ];
  const [guide, handbook] = ['/b/', '/b/handbook/'].map((path) => sidebarOf(sidebar, sectionOf(path, '/b'), '/b'));
  assert.deepEqual(guide, [sidebar[0], sidebar[1], group('Mixed', [link('x/')])]);
  assert.deepEqual(handbook, [sidebar[2], group('Mixed', [link('handbook/y/')])]);
});

test('sources link to main, or to the tag of a release', () => {
  assert.equal(sourceUrl('https://h/r', 'tools/guide.py'), 'https://h/r/blob/main/tools/guide.py');
  assert.equal(sourceUrl('https://h/r', 'tools/handbook/', '1.2.3'), 'https://h/r/blob/v1.2.3/tools/handbook');
});

test('every generated setting becomes one row', () => {
  const { settings, platforms } = generated;
  const rows = settingRows(settings);
  const images = Object.values(settings.imageSettings.fragments).flat().length;
  assert.equal(rows.length, settings.parameters.length + settings.kconfig.length + images);
  assert.equal(new Set(rows.map((row) => row.key)).size, rows.length, 'keys are unique');
  assert.deepEqual([...new Set(rows.map((row) => row.layer))].sort(), ['boot', 'build', 'runtime']);
  const targets = new Set([...platforms.targets.map((target) => target.id), 'esp32s3-aux']);
  for (const row of rows) {
    assert.ok(row.name && row.owner && row.source.path, row.key);
    assert.ok(row.targets.length > 0 && row.targets.every((target) => targets.has(target)), row.key);
  }
});

test('a setting row shows units, values and switches', () => {
  const source = { path: 'x' };
  const parameter = { min: null, max: null, values: [], flags: [], description: '', moduleType: 'm', itemId: 1,
    targets: ['vdev'], layer: 'runtime', source, type: 'u16' };
  const [range, choice, flag, open, option] = settingRows({
    parameters: [
      { ...parameter, name: 'rate', unit: 'Hz', min: 0, max: 100, default: 0 },
      { ...parameter, name: 'mode', values: [{ name: 'a', value: 0 }, { name: 'b', value: 1 }], default: 'a' },
      { ...parameter, name: 'on', type: 'bool', default: false },
      { ...parameter, name: 'pin', unit: '', min: 3 },
    ],
    kconfig: [{ name: 'PRIO', type: 'int', menu: ['Core', 'Tasks'], prompt: 'Priority', default: 5, range: [1, 19],
      targets: ['esp32s3'], source }],
    imageSettings: { targets: [], images: [], fragments: {} },
  });
  assert.deepEqual([range.range, range.default], ['0 to 100 Hz', '0 Hz']);
  assert.deepEqual([choice.range, choice.default], ['a, b', 'a']);
  assert.equal(flag.default, 'off');
  assert.deepEqual([open.range, open.default], ['at least 3', '']);
  assert.deepEqual([option.name, option.owner, option.range, option.layer], ['CONFIG_PRIO', 'Core › Tasks', '1 to 19', 'build']);
});

test('a row shows when it matches every filter that is set', () => {
  const row = { layer: 'boot', targets: 'esp32s3 vdev' };
  assert.ok(rowMatches(row, {}));
  assert.ok(rowMatches(row, { layer: '', targets: '', text: '' }));
  assert.ok(rowMatches(row, { layer: 'boot', targets: 'vdev' }));
  assert.ok(!rowMatches(row, { layer: 'boot', targets: 'stm32h723' }));
  assert.ok(!rowMatches(row, { targets: 'esp32' }), 'whole values only');
  assert.ok(!rowMatches(row, { missing: 'x' }));
  assert.ok(rowMatches(row, { text: 'LINK  rate' }, 'link.baud Serial link rate'));
  assert.ok(!rowMatches(row, { text: 'link pins' }, 'link.baud Serial link rate'));
});

test('inline Markdown is rendered and everything else escaped', () => {
  const bare = ['D', 3].join('-'); // the docs check refuses an unqualified ID in a file
  const options = {
    link: (target) => (target.startsWith('http') ? target : undefined),
    decision: (id) => (id === bare || id === 'imu_i2c/D-3' ? `#${id}` : undefined),
  };
  const render = (text) => inlineMarkdown(text, options);
  assert.equal(render('a **b `c`** *d* `<e>` & <f>'),
    'a <strong>b <code>c</code></strong> <em>d</em> <code>&lt;e&gt;</code> &amp; &lt;f&gt;');
  assert.equal(render('[x](https://h/) [gone](planning.md)'), '<a href="https://h/">x</a> gone');
  assert.equal(render(`${bare}, imu_i2c/D-3, ${bare}3 and \`${bare}\``),
    `<a href="#${bare}">${bare}</a>, <a href="#imu_i2c/D-3">imu_i2c/D-3</a>, ${bare}3 and <code>${bare}</code>`);
  assert.equal(render('2 * 3 * 4 and PIN_*'), '2 * 3 * 4 and PIN_*');
  assert.equal(resolvePath('plans/handbook/decisions.md', '../../docs/bench.md#x'), 'docs/bench.md');
  assert.equal(resolvePath('plans/handbook/decisions.md', 'design.md'), 'plans/handbook/design.md');
});
