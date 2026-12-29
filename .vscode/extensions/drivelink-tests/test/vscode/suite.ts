// Runs inside VS Code (launch.ts): the extension as VS Code loads it, with a fake runner.

import assert from 'node:assert/strict';
import { readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { setTimeout } from 'node:timers/promises';

import * as vscode from 'vscode';

import type { List } from '../../src/contract.ts';
import type { Dialog } from '../../src/dialogs.ts';
import { START, VERIFIED, WITHOUT } from '../../src/dialogs.ts';
import type { Panel } from '../../src/panel.ts';
import type { SoftwarePanel } from '../../src/software.ts';
import { tree } from '../../src/tree.ts';
import type { Node } from '../../src/tree.ts';
import { list } from '../helpers.ts';

const RUN = 2; // TestRunProfileBitset.Run of VS Code
const SMOKE = 's3 test_smoke.py::test_smoke@normal';
const CAPTURE = 's3 test_capture.py::test_capture@normal';
const ENCODER = 's3 test_encoder.py::test_encoder@normal';
const LED = 's3 test_led.py::test_led@normal';
const STALL = 's3 test_stall.py::test_stall@bench'; // which the fake runner's list marks as full-only

interface Shown {
  name: string | undefined;
  calls: unknown[][];
  ended: boolean;
}

function tools(name: string): string {
  const folder = vscode.workspace.workspaceFolders?.[0];
  assert.ok(folder);
  return join(folder.uri.fsPath, 'tools', name);
}

/** What the fake runner logged. */
function calls(key: string): unknown[] {
  return readFileSync(tools('calls.jsonl'), 'utf8').trimEnd().split('\n').map((line) => JSON.parse(line) as Record<string, unknown>)
    .filter((entry) => key in entry).map((entry) => entry[key]);
}

async function until(what: string, holds: () => boolean, seconds = 30): Promise<void> {
  for (const end = Date.now() + seconds * 1000; !holds(); await setTimeout(50)) {
    assert.ok(Date.now() < end, `timed out: ${what}`);
  }
}

/** Keeps what the panel tells VS Code about each run, and passes it on. A run gets the token that `stopAtOnce` gives. */
function watchRuns(panel: Pick<Panel, 'controller'>, stopAtOnce: () => vscode.CancellationTokenSource | undefined): Shown[] {
  const runs: Shown[] = [];
  const create = panel.controller.createTestRun;
  panel.controller.createTestRun = (request, name, persist) => {
    const shown: Shown = { name, calls: [], ended: false };
    runs.push(shown);
    const early = stopAtOnce();
    return new Proxy(create(request, name, persist), {
      get(run, property) {
        if (property === 'token' && early) {
          queueMicrotask(() => early.cancel()); // once the panel listens to it
          return early.token;
        }
        const value: unknown = Reflect.get(run, property);
        if (typeof value !== 'function' || property === 'onDidDispose') {
          return value;
        }
        return (first?: { id?: string }, ...rest: unknown[]) => {
          if (property === 'end') {
            shown.ended = true;
          } else {
            assert.ok(!shown.ended, `${String(property)} after the end of the run`);
            shown.calls.push(property === 'appendOutput' ? [property, first, (rest[1] as vscode.TestItem | undefined)?.id]
              : [property, first?.id, ...rest]);
          }
          return (value as (...args: unknown[]) => unknown)(first, ...rest);
        };
      },
    });
  };
  return runs;
}

function states(run: Shown | undefined): unknown[][] {
  return run?.calls.filter(([name]) => name !== 'appendOutput') ?? [];
}

function shownNode(item: vscode.TestItem): unknown {
  return {
    id: item.id, label: item.label, description: item.description, tags: item.tags.map((tag) => tag.id),
    line: item.range && item.range.start.line + 1, file: item.uri && vscode.workspace.asRelativePath(item.uri),
    children: [...item.children].map(([, child]) => shownNode(child)),
  };
}

function expectedNode({ id, label, description, tags, children, case: found }: Node): unknown {
  return { id, label, description, tags, line: found?.line, file: found?.file, children: children.map(expectedNode) };
}

/** Click on the run button of these items. */
function click(...path: string[][]): Thenable<unknown> {
  return vscode.commands.executeCommand('vscode.runTestsById', RUN, ...path.map((ids) => ['drivelink-tests', ...ids].join('\0')));
}

async function step(name: string, body: () => Promise<void>): Promise<void> {
  await body();
  console.log(`ok: ${name}`);
}

export async function run(): Promise<void> {
  const extension = vscode.extensions.getExtension<{ hardware: Panel; software: SoftwarePanel }>('drivelink.drivelink-tests');
  assert.ok(extension);
  const { hardware: panel, software } = await extension.activate();
  await step('software cases show, run by selection, and stop independently', () => checkSoftware(software));
  let early: vscode.CancellationTokenSource | undefined;
  const runs = watchRuns(panel, () => early);
  const dialogs: Dialog[] = [];
  let answers: (string | undefined)[] = [];
  panel.ask = async (dialog) => {
    dialogs.push(dialog);
    assert.ok(answers.length > 0, `no answer for: ${dialog.text}`);
    return answers.shift();
  };
  const told: string[][] = [];
  let press: string | undefined; // the button of the next message that has one, once the run is over
  panel.tell = async (...message) => {
    told.push(message);
    if (message.length === 2 || press === undefined) {
      return undefined;
    }
    await until('the end', idle);
    return press;
  };
  /** The run has ended, and the panel has read the results again. */
  const idle = (): boolean => runs.every((shown) => shown.ended) && !panel.running && (calls('argv').at(-1) as string[])[0] === 'list';

  await step('the tree is the list', async () => {
    await vscode.commands.executeCommand('testing.refreshTests');
    await until('the tree', () => panel.controller.items.size > 0);
    assert.deepEqual([...panel.controller.items].map(([, item]) => shownNode(item)), tree(list(STALL)).map(expectedNode));
  });
  /** An item of the board s3. */
  const item = (group: string, id?: string): vscode.TestItem | undefined => {
    const found = panel.controller.items.get('s3')?.children.get(group);
    return id === undefined ? found : found?.children.get(id);
  };
  /** A click as VS Code passes it on. No command of it takes what is excluded, or an item that is gone. */
  const request = async (include: (vscode.TestItem | undefined)[], exclude: (vscode.TestItem | undefined)[] = [],
    profile = panel.profile): Promise<void> => {
    const items = (from: typeof include) => from.map((found) => found ?? assert.fail('no such item'));
    await profile.runHandler(new vscode.TestRunRequest(items(include), items(exclude), profile),
      new vscode.CancellationTokenSource().token);
  };

  await step('one case runs', async () => {
    answers = ['start'];
    await click(['s3', 's3 core', SMOKE]);
    await until('the end', idle);
    assert.deepEqual(states(runs[0]), [['enqueued', SMOKE], ['started', SMOKE], ['passed', SMOKE, 3000]]);
    assert.match(dialogs.at(-1)?.text ?? '', /This run takes about 7 min/);
    assert.deepEqual(calls('argv').at(-1), ['list', '--json']);
    assert.deepEqual(calls('argv').at(-2), ['run', 's3', '--ids', 'ids.txt', '--events', '--client', 'vscode']);
    assert.deepEqual(calls('ids').at(-1), [SMOKE]);
    assert.deepEqual(calls('answer').at(-1), { answer: 1, choice: 'start' });
  });

  await step('a dialog that is closed starts nothing', async () => {
    const before = calls('ids').length;
    answers = [undefined, undefined, undefined];
    await click(['s3', 's3 core', ENCODER]);
    await click(['s3', 's3 core', LED]);
    await vscode.commands.executeCommand('drivelink-tests.runEverything');
    assert.deepEqual([dialogs.at(-3)?.choices, dialogs.at(-2)?.choices, dialogs.at(-1)?.choices],
      [[VERIFIED, WITHOUT], [START], [VERIFIED, WITHOUT]]);
    assert.deepEqual([calls('ids').length, runs.length], [before, 1]);
  });

  await step('Run long keeps the selected case and passes --long', async () => {
    answers = ['start'];
    assert.equal(panel.longProfile.label, 'Run long');
    assert.equal(panel.longProfile.isDefault, false);
    await request([item('s3 core', SMOKE)], [], panel.longProfile);
    await until('the end', idle);
    assert.deepEqual(calls('ids').at(-1), [SMOKE]);
    assert.deepEqual(calls('argv').at(-2), ['run', 's3', '--ids', 'ids.txt', '--events', '--client', 'vscode', '--long']);
  });

  await step('the question about the wiring counts the cases of now, not those of the last list', async () => {
    const whole = readFileSync(tools('list.json'), 'utf8');
    const changed = JSON.parse(whole) as List;
    changed.targets[0]?.cases.filter(({ id }) => id === SMOKE).forEach((found) => {
      found.wired = true;
    });
    writeFileSync(tools('list.json'), JSON.stringify(changed));
    answers = [undefined];
    await click(['s3', 's3 core']);
    assert.match(dialogs.at(-1)?.detail ?? '', /^s3: core \(2\)\n/);
    writeFileSync(tools('list.json'), whole);
    await vscode.commands.executeCommand('testing.refreshTests');
    await until('the old list', () => item('s3 core', SMOKE)?.tags.length === 0);
  });

  await step('a wired case that the yes did not count stops the run', async () => {
    answers = [VERIFIED];
    await click(['s3', 's3 core']);
    await until('the end', idle);
    assert.match(dialogs.at(-1)?.detail ?? '', /^s3: core \(1\)\n/);
    assert.match(told.at(-1)?.[1] ?? '', /did not count them/);
    assert.deepEqual(calls('answer').at(-1), { stop: true });
    assert.ok(states(runs.at(-1)).slice(-3).every(([name]) => name === 'skipped'));
  });

  await step('a failure is shown at its line, and a board that is still changed offers Recover', async () => {
    answers = [VERIFIED, undefined];
    press = 'Recover';
    await click(['s3', 's3 core', ENCODER]);
    await until('the dialog of Recover', () => answers.length === 0);
    press = undefined;
    assert.deepEqual(calls('argv').at(-2), ['run', 's3', '--ids', 'ids.txt', '--events', '--client', 'vscode', '--confirm-pins']);
    const [name, id, message, duration] = states(runs.at(-1)).at(-1) as [string, string, vscode.TestMessage, number];
    assert.deepEqual([name, id, message.message, duration], ['failed', ENCODER, 'assert 3 == 0', 1500]);
    assert.ok(message.location);
    assert.deepEqual([vscode.workspace.asRelativePath(message.location.uri), message.location.range.start.line], ['host/test/hil/test_encoder.py', 40]);
    assert.deepEqual(told.slice(-1), [['error', "s3: the board wasn't restored. r", 'Recover']]);
    assert.match(dialogs.at(-1)?.text ?? '', /^Recover the boards/);
  });

  await step('what is excluded, and what only everything runs, is left out', async () => {
    answers = ['start'];
    await request([item('s3 core'), item('s3 safety')], [CAPTURE, ENCODER, LED].map((id) => item('s3 core', id)));
    await until('the end', idle);
    assert.deepEqual(calls('ids').at(-1), [SMOKE]);
    assert.deepEqual(states(runs.at(-1)).map(([name, id]) => [name, id]),
      [['skipped', STALL], ['enqueued', SMOKE], ['started', SMOKE], ['passed', SMOKE]]);
    assert.ok(runs.at(-1)?.calls.some(([, text, id]) => id === STALL && /only in everything/.test(String(text))));
  });

  await step('an item that the list no longer has starts nothing, nor does a run that is stopped at once', async () => {
    const before = [calls('ids').length, runs.length] as const;
    await request([item('s3 core', SMOKE), panel.controller.createTestItem('gone', 'gone')]);
    assert.match(told.at(-1)?.[1] ?? '', /has changed/);
    assert.deepEqual([calls('ids').length, runs.length], before);
    early = new vscode.CancellationTokenSource();
    await click(['s3', 's3 core', SMOKE]);
    early = undefined;
    assert.deepEqual([calls('ids').length, runs.length, runs.at(-1)?.ended, panel.running], [before[0], before[1] + 1, true, false]);
  });

  await step('a button runs what the runner selects', async () => {
    answers = ['start', 'yes'];
    await vscode.commands.executeCommand('drivelink-tests.runFailed');
    await until('the end', idle);
    assert.deepEqual(calls('argv').at(-2), ['run', 'all', '--failed', '--events', '--client', 'vscode']);
    assert.equal(runs.at(-1)?.name, 'Run Failed');
    assert.deepEqual(states(runs.at(-1)).at(-1), ['passed', STALL, 3000]);
  });

  await step('a stop stays visible until the board is restored', async () => {
    const before = runs.length;
    const whole = readFileSync(tools('list.json'), 'utf8');
    answers = ['start'];
    const done = click(['s3', 's3 core', CAPTURE]);
    await until('the case', () => states(runs[before]).some(([name]) => name === 'started'));
    await click(['s3', 's3 core', SMOKE]); // refused: one run at a time
    assert.equal(runs.length, before + 1);
    assert.match(told.at(-1)?.[1] ?? '', /under way/);
    writeFileSync(tools('list.json'), whole.replaceAll('test_capture', 'test_renamed'));
    await vscode.commands.executeCommand('testing.refreshTests');
    await until('the new list', () => !item('s3 core', CAPTURE));
    await vscode.commands.executeCommand('testing.cancelRun');
    await until('the second run', () => runs.length === before + 2, 10); // then VS Code ends the first
    assert.ok(panel.running);
    await done;
    await until('the end', idle);
    assert.equal(calls('after').at(-1), '{"stop":true}');
    assert.equal(runs[before + 1]?.name, 'Restoring the board');
    assert.deepEqual(states(runs[before]), [['enqueued', CAPTURE], ['started', CAPTURE]]);
    assert.deepEqual(states(runs[before + 1]), [['started', CAPTURE], ['skipped', CAPTURE]]);
    writeFileSync(tools('list.json'), whole);
    await vscode.commands.executeCommand('testing.refreshTests');
    await until('the old list', () => item('s3 core', CAPTURE) !== undefined);
  });

  await step('status and recover run in a terminal, recover after a yes', async () => {
    const ended = (): Promise<vscode.TaskProcessEndEvent> => new Promise((resolve) => {
      const listener = vscode.tasks.onDidEndTaskProcess((event) => {
        listener.dispose();
        resolve(event);
      });
    });
    let end = ended();
    await vscode.commands.executeCommand('drivelink-tests.status');
    assert.equal((await end).exitCode, 0);
    assert.deepEqual(calls('argv').at(-1), ['status', '--all']);
    answers = [undefined, 'Recover'];
    await vscode.commands.executeCommand('drivelink-tests.recover');
    end = ended();
    await vscode.commands.executeCommand('drivelink-tests.recover');
    assert.equal((await end).exitCode, 0);
    assert.deepEqual(calls('argv').filter((argv) => (argv as string[])[0] === 'recover'), [['recover']]);
  });

  await step('VS Code closes in a run', async () => {
    answers = ['start'];
    void click(['s3', 's3 core', CAPTURE]);
    await until('the case', () => states(runs.at(-1)).some(([name]) => name === 'started') && !runs.at(-1)?.ended);
  }); // launch.ts checks the rest
}

async function checkSoftware(panel: SoftwarePanel): Promise<void> {
  await panel.load();
  const suite = panel.controller.items.get('tools')?.children.get('tools:suite');
  assert.ok(suite);
  assert.match(String(panel.controller.items.get('vdev')?.error), /Configure the host build/);
  const one = (id: string): vscode.TestItem => suite.children.get('tools:suite|' + id) ?? assert.fail(id);
  const waiting = one('waiting');
  assert.equal(one('pass').range?.start.line, 5);
  assert.equal(suite.children.size, 3);

  const runs = watchRuns(panel, () => undefined);
  const cancel = new vscode.CancellationTokenSource();
  try {
    await panel.profile.runHandler(new vscode.TestRunRequest([suite], [waiting], panel.profile), cancel.token);
    const marks = states(runs[0]);
    assert.deepEqual(marks.map(([state, id]) => [state, id]), [
      ['enqueued', 'tools:suite|pass'], ['enqueued', 'tools:suite|fail'],
      ['passed', 'tools:suite|pass'], ['failed', 'tools:suite|fail'],
    ]);
    const error = marks.at(-1)?.[2] as vscode.TestMessage;
    assert.equal(error.message, 'bad value');
    assert.equal(error.location?.range.start.line, 9);
    assert.ok(runs[0]?.calls.some(([state, output]) => state === 'appendOutput' && output === 'software run log\r\n'));

    const pending = panel.profile.runHandler(new vscode.TestRunRequest([waiting], [], panel.profile), cancel.token);
    const exists = (name: string): boolean => {
      try {
        readFileSync(tools(name));
        return true;
      } catch {
        return false;
      }
    };
    await until('software case starting', () => exists('software-started'));
    cancel.cancel();
    await pending;
    assert.ok(exists('software-stopped'));
    assert.deepEqual(states(runs[1]), [['enqueued', waiting.id], ['skipped', waiting.id]]);
    assert.ok(runs.every((shown) => shown.ended));
  } finally {
    cancel.dispose();
  }
}
