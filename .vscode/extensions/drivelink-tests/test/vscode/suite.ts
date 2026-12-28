// Runs inside VS Code (launch.ts): the extension as VS Code loads it, with a fake runner.

import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { setTimeout } from 'node:timers/promises';

import * as vscode from 'vscode';

import type { Dialog } from '../../src/dialogs.ts';
import { START, VERIFIED, WITHOUT } from '../../src/dialogs.ts';
import type { Panel } from '../../src/panel.ts';
import { tree } from '../../src/tree.ts';
import type { Node } from '../../src/tree.ts';
import { list } from '../helpers.ts';

const RUN = 2; // TestRunProfileBitset.Run of VS Code
const SMOKE = 's3 test_smoke.py::test_smoke@normal';
const CAPTURE = 's3 test_capture.py::test_capture@normal';
const ENCODER = 's3 test_encoder.py::test_encoder@normal';
const LED = 's3 test_led.py::test_led@normal';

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

/** Keeps what the panel tells VS Code about each run, and passes it on. */
function watchRuns(panel: Panel): Shown[] {
  const runs: Shown[] = [];
  const create = panel.controller.createTestRun;
  panel.controller.createTestRun = (request, name, persist) => {
    const shown: Shown = { name, calls: [], ended: false };
    runs.push(shown);
    return new Proxy(create(request, name, persist), {
      get(run, property) {
        const value: unknown = Reflect.get(run, property);
        if (typeof value !== 'function' || property === 'onDidDispose') {
          return value;
        }
        return (first?: { id?: string }, ...rest: unknown[]) => {
          if (property === 'end') {
            shown.ended = true;
          } else {
            assert.ok(!shown.ended, `${String(property)} after the end of the run`);
            shown.calls.push([property, typeof first === 'string' ? first : first?.id]);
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
  const extension = vscode.extensions.getExtension<Panel>('drivelink.drivelink-tests');
  assert.ok(extension);
  const panel = await extension.activate();
  assert.ok(panel);
  const runs = watchRuns(panel);
  const dialogs: Dialog[] = [];
  let answers: (string | undefined)[] = [];
  panel.ask = async (dialog) => {
    dialogs.push(dialog);
    assert.ok(answers.length > 0, `no answer for: ${dialog.text}`);
    return answers.shift();
  };
  /** The run has ended, and the panel has read the results again. */
  const idle = (): boolean => runs.every((shown) => shown.ended) && !panel.running && (calls('argv').at(-1) as string[])[0] === 'list';

  await step('the tree is the list', async () => {
    await vscode.commands.executeCommand('testing.refreshTests');
    await until('the tree', () => panel.controller.items.size > 0);
    assert.deepEqual([...panel.controller.items].map(([, item]) => shownNode(item)), tree(list()).map(expectedNode));
  });

  await step('one case runs', async () => {
    answers = ['start'];
    await click(['s3', 's3 core', SMOKE]);
    await until('the end', idle);
    assert.deepEqual(states(runs[0]), [['enqueued', SMOKE], ['started', SMOKE], ['passed', SMOKE]]);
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

  await step('a button runs what the runner selects', async () => {
    answers = ['start', 'yes'];
    await vscode.commands.executeCommand('drivelink-tests.runFailed');
    await until('the end', idle);
    assert.deepEqual(calls('argv').at(-2), ['run', 'all', '--failed', '--events', '--client', 'vscode']);
    assert.equal(runs.at(-1)?.name, 'Run Failed');
    assert.deepEqual(states(runs.at(-1)).at(-1), ['passed', 's3 test_stall.py::test_stall@bench']);
  });

  await step('a stop stays visible until the board is restored', async () => {
    const before = runs.length;
    answers = ['start'];
    const done = click(['s3', 's3 core', CAPTURE]);
    await until('the case', () => states(runs[before]).some(([name]) => name === 'started'));
    await click(['s3', 's3 core', SMOKE]); // refused: one run at a time
    assert.equal(runs.length, before + 1);
    await vscode.commands.executeCommand('testing.cancelRun');
    await until('the second run', () => runs.length === before + 2);
    assert.ok(panel.running);
    await done;
    await until('the end', idle);
    assert.equal(calls('after').at(-1), '{"stop":true}');
    assert.equal(runs[before + 1]?.name, 'Restoring the board');
    assert.deepEqual(states(runs[before]), [['enqueued', CAPTURE], ['started', CAPTURE]]);
    assert.deepEqual(states(runs[before + 1]), [['started', CAPTURE], ['skipped', CAPTURE]]);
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
