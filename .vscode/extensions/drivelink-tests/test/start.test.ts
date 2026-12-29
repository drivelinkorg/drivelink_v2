import assert from 'node:assert/strict';
import { test } from 'node:test';

import type { QuestionEvent } from '../src/contract.ts';
import { attendedDialog, questionDialog, START } from '../src/dialogs.ts';
import { BUTTONS, command, listArguments, runArguments, select, selectionOf } from '../src/start.ts';
import type { Button, Selection } from '../src/start.ts';
import type { Node } from '../src/tree.ts';
import { allCases, boards, EVENTS_TEXT, find, list } from './helpers.ts';

const SMOKE = 's3 test_smoke.py::test_smoke@normal';
const CAPTURE = 's3 test_capture.py::test_capture@normal';
const STALL = 's3 test_stall.py::test_stall@bench';
const WIRED = 's3 test_encoder.py::test_encoder@normal';
const LED = 's3 test_led.py::test_led@normal';
const PINS = 'h723 test_pins.py::test_pins[pwm-1]@normal';
const S3_CORE = [SMOKE, CAPTURE, WIRED, LED];

function picked(nodes: Node[], ids: string[] | undefined, exclude: string[] = []): Selection {
  return select(nodes, ids?.map((id) => find(nodes, id)), exclude.map((id) => find(nodes, id)));
}

function ids(selection: Selection): string[] {
  return selection.cases.map((found) => found.id);
}

function started(selection: Selection, button?: Button): string[] {
  return runArguments(selection, 'FILE', button);
}

test('the cases of a click', () => {
  const nodes = boards();
  assert.deepEqual(ids(picked(nodes, undefined)).toSorted(), allCases(list()).map((found) => found.id).toSorted());
  assert.deepEqual(ids(picked(nodes, ['s3 core'])), S3_CORE);
  assert.deepEqual(ids(picked(nodes, ['h723'])), ['h723 test_smoke.py::test_smoke@normal', PINS]);
  assert.deepEqual(ids(picked(nodes, [STALL, 's3 core', SMOKE])), [STALL, ...S3_CORE]);
  assert.deepEqual(ids(picked(nodes, undefined, ['s3', 'h723 core'])), [PINS]);
  assert.deepEqual(ids(picked(nodes, ['s3 core'], [CAPTURE, LED])), [SMOKE, WIRED]);
  assert.deepEqual(ids(picked(nodes, [])), []);
});

test('a group leaves its full-only cases out; its board, Run All and a pick run them', () => {
  const nodes = boards(CAPTURE);
  const group = picked(nodes, ['s3 core']);
  assert.deepEqual(ids(group), [SMOKE, WIRED, LED]);
  assert.deepEqual(group.left.map((found) => found.id), [CAPTURE]);
  for (const include of [['s3'], undefined, [CAPTURE], ['s3 core', CAPTURE], [CAPTURE, 's3 core']]) {
    const selection = picked(nodes, include);
    assert.ok(ids(selection).includes(CAPTURE), String(include));
    assert.deepEqual(selection.left, []);
  }
  assert.deepEqual(picked(nodes, ['s3 core'], [CAPTURE]).left, []); // excluded, so not a word about it
});

test('the target is the board of the cases, or all', () => {
  const nodes = boards();
  const run = ['--events', '--client', 'vscode'];
  assert.deepEqual(started(picked(nodes, [SMOKE])), ['run', 's3', '--ids', 'FILE', ...run]);
  assert.deepEqual(started(picked(nodes, [PINS])), ['run', 'h723', '--ids', 'FILE', ...run]);
  assert.deepEqual(started(picked(nodes, [SMOKE, PINS])), ['run', 'all', '--ids', 'FILE', ...run]);
});

test('wired cases need no option: the runner asks about the wiring', () => {
  const nodes = boards();
  assert.deepEqual(started(picked(nodes, [WIRED])), ['run', 's3', '--ids', 'FILE', '--events', '--client', 'vscode']);
  assert.deepEqual(started(picked(nodes, undefined)), ['run', 'all', '--ids', 'FILE', '--events', '--client', 'vscode']);
});

test('an attended case counts as picked only when it was clicked itself', () => {
  const nodes = boards();
  const alone = picked(nodes, [LED]);
  assert.deepEqual(started(alone), ['run', 's3', '--ids', 'FILE', '--events', '--client', 'vscode', '--attended']);
  assert.ok(alone.attended);
  assert.match(attendedDialog(alone.attended).detail, /test_led/);
  assert.deepEqual(attendedDialog(alone.attended).choices, [START]);
  // VS Code names a case here for a filter, for a group with one case and for "Rerun Failed Tests" too.
  for (const include of [['s3 core'], ['s3'], undefined, [LED, SMOKE], [LED, 's3 core'], [LED, 's3 test_smoke.py::test_smoke@generic']]) {
    const selection = picked(nodes, include);
    assert.equal(selection.attended, undefined);
    assert.ok(!started(selection).includes('--attended'), String(include));
  }
});

test('a button lets the runner select, and never starts an attended case', () => {
  const nodes = boards();
  assert.deepEqual(listArguments(), ['list', '--json']);
  for (const [name, words] of Object.entries(BUTTONS) as [Button, readonly string[]][]) {
    assert.deepEqual(listArguments(name), ['list', ...words, '--json']);
    // Also when the only failed case is an attended one.
    for (const held of [nodes, [find(nodes, LED)]]) {
      assert.deepEqual(started(selectionOf(held), name), ['run', ...words, '--events', '--client', 'vscode']);
    }
  }
  assert.deepEqual(BUTTONS, { changed: ['all', '--changed', '--worktree'], failed: ['all', '--failed'], everything: ['all', 'everything'] });
});

test('the command goes through devenv.py, with the Python of the platform', () => {
  assert.deepEqual(command(['list'], 'linux'),
    { program: 'python3', args: ['tools/devenv.py', 'bench', '--', 'python3', 'tools/hil.py', 'list'] });
  assert.deepEqual(command(['list'], 'win32'),
    { program: 'python', args: ['tools/devenv.py', 'bench', '--', 'python', 'tools/hil.py', 'list'] });
});

test('the dialog of a question says what closing it does', () => {
  const question: QuestionEvent = { event: 'question', id: 1, kind: 'long-run', text: 'Start it?', choices: ['start', 'skip'], case: null, harness: null };
  assert.deepEqual(questionDialog(question),
    { text: 'Start it?', detail: 'Closing this dialog means "skip".', choices: ['start', 'skip'], closing: 'skip' });
  assert.deepEqual(questionDialog({ ...question, kind: 'attended', choices: ['skip', 'yes'], case: LED }),
    { text: 'Start it?', detail: `${LED}\n\nCancel stops the run and restores the board.`, choices: ['skip', 'yes'] });
});

test('the question about the wiring shows every line, what a yes takes back and what closing means', () => {
  const recorded = EVENTS_TEXT.split('\n').filter(Boolean).map((line) => JSON.parse(line) as QuestionEvent)
    .find((event) => event.event === 'question' && event.kind === 'wiring');
  assert.ok(recorded?.harness);
  const { text, detail, choices, closing } = questionDialog(recorded);
  assert.equal(text, 'Is the harness "fixture" wired like this, with motor and driver supplies off?');
  assert.ok(recorded.harness.lines.length > 0);
  for (const { board, pin, to, role } of recorded.harness.lines) {
    assert.ok(detail.split('\n').includes(`${board} ${pin} → ${to} (${role})`), pin);
  }
  assert.match(detail, /for 12 hours\. .*\n\nClosing this dialog means "skip"\.$/);
  assert.doesNotMatch(detail, /takes back/);
  assert.deepEqual([choices, closing], [['confirm', 'skip'], 'skip']);
  const other = questionDialog({ ...recorded, harness: { ...recorded.harness, withdraws: ['a', 'b'] } });
  assert.match(other.detail, /takes back the confirmation of a, b, which/);
});
