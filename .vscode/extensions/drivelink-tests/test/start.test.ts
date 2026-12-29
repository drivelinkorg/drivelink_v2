import assert from 'node:assert/strict';
import { test } from 'node:test';

import type { QuestionEvent } from '../src/contract.ts';
import { questionDialog, START, startDialogs, VERIFIED, WITHOUT } from '../src/dialogs.ts';
import type { Dialog } from '../src/dialogs.ts';
import { approve, BUTTONS, command, listArguments, runArguments, select, selectionOf } from '../src/start.ts';
import type { Button, Selection } from '../src/start.ts';
import type { Node } from '../src/tree.ts';
import { allCases, boards, find, list } from './helpers.ts';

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

/** What a click starts when the user answers each dialog with `clicks`, and the dialogs that came. */
async function started(selection: Selection, clicks: (string | undefined)[], button?: Button) {
  const dialogs: Dialog[] = [];
  const approved = await approve(selection, startDialogs(async (dialog) => {
    dialogs.push(dialog);
    return clicks.shift();
  }));
  return { dialogs, args: approved && runArguments(selection.cases, approved, 'FILE', button) };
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

test('the target is the board of the cases, or all', async () => {
  const nodes = boards();
  const run = ['--events', '--client', 'vscode'];
  assert.deepEqual((await started(picked(nodes, [SMOKE]), [])).args, ['run', 's3', '--ids', 'FILE', ...run]);
  assert.deepEqual((await started(picked(nodes, [PINS]), [])).args, ['run', 'h723', '--ids', 'FILE', ...run]);
  assert.deepEqual((await started(picked(nodes, [SMOKE, PINS]), [])).args, ['run', 'all', '--ids', 'FILE', ...run]);
});

test('wired cases start only after "Wiring verified"', async () => {
  const nodes = boards();
  for (const include of [[WIRED], ['s3 core'], ['s3'], undefined]) {
    const selection = picked(nodes, include);
    const yes = await started(selection, [VERIFIED]);
    assert.equal(yes.dialogs.length, 1);
    assert.match(yes.dialogs[0]?.detail ?? '', include && include[0] !== 's3' ? /^s3: core \(1\)\n/ : /^s3: core \(2\)\n/);
    assert.ok(yes.args?.includes('--confirm-pins'));
    const without = await started(selection, [WITHOUT]);
    assert.ok(without.args && !without.args.includes('--confirm-pins'));
    assert.equal((await started(selection, [undefined])).args, undefined);
    assert.equal((await started(selection, ['something else'])).args, undefined);
  }
  assert.equal((await started(picked(nodes, [SMOKE, PINS]), [])).dialogs.length, 0);
});

test('an attended case starts only when it was picked itself, and after its dialog', async () => {
  const nodes = boards();
  const alone = await started(picked(nodes, [LED]), [START]);
  assert.deepEqual(alone.args, ['run', 's3', '--ids', 'FILE', '--events', '--client', 'vscode', '--attended']);
  assert.match(alone.dialogs[0]?.detail ?? '', /test_led/);
  assert.equal((await started(picked(nodes, [LED]), [undefined])).args, undefined);
  // VS Code names a case here for a filter, for a group with one case and for "Rerun Failed Tests" too.
  for (const include of [['s3 core'], ['s3'], undefined, [LED, SMOKE], [LED, 's3 core'], [LED, 's3 test_led.py::test_led@generic']]) {
    const { args, dialogs } = await started(picked(nodes, include), [WITHOUT]);
    assert.ok(args && !args.includes('--attended'), String(include));
    assert.ok(dialogs.every((dialog) => !dialog.choices.includes(START)));
  }
});

test('a case that is attended and wired needs both dialogs', async () => {
  const nodes = boards();
  const both = find(nodes, LED);
  assert.ok(both.case);
  both.case.wired = true;
  const answers: [(string | undefined)[], string[] | undefined][] = [
    [[START, VERIFIED], ['--confirm-pins', '--attended']], [[START, WITHOUT], ['--attended']], [[START, undefined], undefined],
    [[undefined], undefined]];
  for (const [clicks, expected] of answers) {
    assert.deepEqual((await started(select(nodes, [both]), clicks)).args?.slice(7), expected);
  }
});

test('a button lets the runner select, and never starts an attended case', async () => {
  const nodes = boards();
  const button = selectionOf(nodes);
  assert.deepEqual(listArguments(), ['list', '--json']);
  for (const [name, words] of Object.entries(BUTTONS) as [Button, readonly string[]][]) {
    assert.deepEqual(listArguments(name), ['list', ...words, '--json']);
    assert.deepEqual((await started(button, [WITHOUT], name)).args, ['run', ...words, '--events', '--client', 'vscode']);
    // The yes covers the cases that the dialog counted, and no other.
    assert.deepEqual((await started(button, [VERIFIED], name)).args,
      ['run', 'all', '--ids', 'FILE', '--events', '--client', 'vscode', '--confirm-pins']);
    assert.equal((await started(button, [undefined], name)).args, undefined);
    // Also when the only failed case is an attended one.
    const one = selectionOf([find(nodes, LED)]);
    assert.deepEqual((await started(one, [], name)).args, ['run', ...words, '--events', '--client', 'vscode']);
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
  const question: QuestionEvent = { event: 'question', id: 1, kind: 'long-run', text: 'Start it?', choices: ['start', 'skip'], case: null };
  assert.deepEqual(questionDialog(question),
    { text: 'Start it?', detail: 'Closing this dialog means "skip".', choices: ['start', 'skip'], closing: 'skip' });
  assert.deepEqual(questionDialog({ ...question, kind: 'attended', choices: ['skip', 'yes'], case: LED }),
    { text: 'Start it?', detail: `${LED}\n\nCancel stops the run and restores the board.`, choices: ['skip', 'yes'] });
});
