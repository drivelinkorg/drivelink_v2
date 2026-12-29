import assert from 'node:assert/strict';
import { test } from 'node:test';

import { ContractError, parseList } from '../src/contract.ts';
import { casesOf, duration, tree } from '../src/tree.ts';
import { allCases, boards, find, list, LIST_TEXT } from './helpers.ts';

test('the leaves of the tree are the cases of the list, each once', () => {
  const leaves = boards().flatMap(casesOf).map((found) => found.id);
  assert.deepEqual(leaves.toSorted(), allCases(list()).map((found) => found.id).toSorted());
  assert.equal(new Set(leaves).size, leaves.length);
  assert.equal(leaves.length, 9);
});

test('a board holds its groups, and the cases on the generic image beside them', () => {
  assert.deepEqual(boards().map((board) => [board.id, board.description, board.children.map((node) => [node.id, node.children.length])]), [
    ['s3', 'ESP32-S3', [['s3 core', 4], ['s3 safety', 1], ['s3 @generic', 2]]],
    ['h723', 'H723', [['h723 core', 1], ['h723 outputs', 1]]],
  ]);
  assert.deepEqual(casesOf(find(boards(), 's3 @generic')).map((found) => found.id),
    ['s3 test_smoke.py::test_smoke@generic', 's3 test_capture.py::test_capture@generic']);
});

test('a case shows its name, usual time and last result', () => {
  const shown = (id: string, ...fullOnly: string[]) => {
    const { label, description, tags } = find(boards(...fullOnly), id);
    return [label, description, tags];
  };
  assert.deepEqual(shown('s3 test_smoke.py::test_smoke@normal'),
    ['test_smoke', '3 s · pass 2026-12-20 at 11111111, 7 commits back', []]);
  assert.deepEqual(shown('s3 test_capture.py::test_capture@normal'), ['test_capture', '4 min · fail 2026-12-24 at 22222222+', []]);
  assert.deepEqual(shown('s3 test_stall.py::test_stall@bench'),
    ['test_stall', '20 s · pass 2026-12-22 at 33333333, not in this checkout', []]);
  assert.deepEqual(shown('h723 test_pins.py::test_pins[pwm-1]@normal'), ['test_pins[pwm-1]', 'never ran', []]);
  assert.deepEqual(find(boards(), 's3 test_encoder.py::test_encoder@normal').tags, ['wired']);
  assert.deepEqual(find(boards(), 's3 test_led.py::test_led@normal').tags, ['attended']);
  const smoke = 's3 test_smoke.py::test_smoke@generic';
  assert.deepEqual(shown(smoke, smoke), ['test_smoke', 'only in everything · never ran', []]);
  assert.deepEqual([89.4, 0.5, 90, 150, 270, 480].map(duration), ['89 s', '0 s', '2 min', '2 min', '4 min', '8 min']);
});

test('a list of another version is refused, with what to do', () => {
  const other = JSON.stringify({ ...JSON.parse(LIST_TEXT), version: 1 });
  assert.throws(() => parseList(other), (error: Error) => error instanceof ContractError
    && /has version 1, and the panel reads version 2/.test(error.message) && /Reload Window/.test(error.message));
  assert.throws(() => parseList('Traceback'), /is no JSON object: Traceback/);
  assert.deepEqual(tree(parseList(JSON.stringify({ version: 2, targets: [], notes: [] }))), []);
});
