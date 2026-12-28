// The runner as a real process: a small Python program in its place, through the same calls.

import assert from 'node:assert/strict';
import { existsSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { after, test } from 'node:test';
import { setTimeout } from 'node:timers/promises';

import { Child, output } from '../src/child.ts';
import { idsFile } from '../src/ids.ts';
import { Run } from '../src/run.ts';
import { command } from '../src/start.ts';
import { Recorder } from './helpers.ts';

const CASE = 's3 test_a.py::test_a@normal';
const folder = mkdtempSync(join(tmpdir(), 'drivelink-child-'));
after(() => rmSync(folder, { recursive: true, force: true }));

/** Starts a case, then waits for the end of stdin or a stop, and writes `restored` after it, as the runner restores. */
const RUNNER = `
import json, pathlib, sys, time
def emit(event, **fields):
    print(json.dumps(dict(v=1, event=event, time='', **fields)), flush=True)
emit('plan', cases=[dict(id='${CASE}', wired=False, attended=False, reasons=[])])
emit('case-start', case='${CASE}', attempt=1)
line = sys.stdin.readline()
time.sleep(.3)
pathlib.Path(sys.argv[1]).write_text('stop line' if line else 'closed stdin')
stopped = dict(reason='x', phase='test')
emit('run-end', target='s3', verdict='stopped', report='r', restored=True, stopped=stopped)
emit('end', code=2)
sys.exit(2)
`;

function start(script: string, ...args: string[]) {
  const view = new Recorder();
  let began = (): void => undefined;
  const started = new Promise<void>((resolve) => {
    began = resolve;
  });
  const { program } = command([]);
  const child = new Child({ program, args: ['-c', script, ...args] }, folder, (line) => {
    run.line(line);
    if (view.of('started').length > 0) {
      began();
    }
  });
  const run = new Run([CASE], view, child);
  return { view, child, run, started };
}

test('a stop reaches the runner, which ends the run itself', async () => {
  const file = join(folder, 'stop');
  const { view, child, run, started } = start(RUNNER, file);
  await started;
  run.stop();
  const ending = await child.ended;
  assert.deepEqual(ending, { code: 2, errors: '' });
  run.finish(ending);
  assert.equal(readFileSync(file, 'utf8'), 'stop line');
  assert.deepEqual(view.states().at(-1), ['skipped', CASE]);
  assert.deepEqual(view.of('alert'), []);
});

test('a closed stdin reaches it too, and it lives on to restore the board', async () => {
  const file = join(folder, 'closed');
  const { child, started } = start(RUNNER, file);
  await started;
  child.close();
  assert.ok(!existsSync(file));
  assert.equal((await child.ended).code, 2);
  assert.equal(readFileSync(file, 'utf8'), 'closed stdin');
  child.send({ stop: true }); // to a process that has ended: nothing happens
  await setTimeout(20);
});

test('a crash gives the end of stderr as the error', async () => {
  const { view, child, run } = start('import sys; print("x" * 9000, file=sys.stderr); raise KeyError("lost")');
  const ending = await child.ended;
  assert.equal(ending.code, 1);
  assert.ok(ending.errors.length <= 4000);
  run.finish(ending);
  assert.match(JSON.stringify(view.states().at(-1)), /errored.*KeyError: 'lost'/);
});

test('a last line without a line end, and output that comes with the exit, are not lost', async () => {
  const lines: string[] = [];
  const { program } = command([]);
  const child = new Child({ program, args: ['-c', 'for n in range(20000): print("{}")'] }, folder, (line) => lines.push(line));
  await child.ended;
  assert.equal(lines.length, 20000);
  assert.equal(await output({ program, args: ['-c', 'print("{\\n}", end="")'] }, folder), '{\n}');
});

test('a program that stays behind with the pipes does not hold the end up', async () => {
  const { program } = command([]);
  const behind = 'import subprocess, sys; subprocess.Popen([sys.executable, "-c", "import time; time.sleep(3); print(7)"])';
  const lines: string[] = [];
  const began = Date.now();
  assert.equal((await new Child({ program, args: ['-c', behind] }, folder, (line) => lines.push(line)).ended).code, 0);
  assert.ok(Date.now() - began < 2900);
  await setTimeout(1500);
  assert.deepEqual(lines, []); // what it writes later belongs to no run
});

test('a missing program is an error with its name', async () => {
  const child = new Child({ program: 'no-such-python', args: [] }, folder, () => undefined);
  child.send({ stop: true });
  assert.match((await child.ended).errors, /no-such-python didn't start/);
  await assert.rejects(output({ program: 'no-such-python', args: [] }, folder), /didn't start/);
});

test('a start that the system refuses at once is an error too', async () => {
  writeFileSync(join(folder, 'file'), '');
  const child = new Child({ program: process.execPath, args: ['--version'] }, join(folder, 'file'), () => undefined);
  child.send({ stop: true });
  child.close();
  const { code, errors } = await child.ended;
  assert.equal(code, null);
  assert.match(errors, /didn't start/);
});

test('a line that fails keeps neither the next lines nor the end from coming', async () => {
  const { program } = command([]);
  const lines: string[] = [];
  const child = new Child({ program, args: ['-c', 'print("1\\n2\\n3", end="")'] }, folder, (line) => {
    lines.push(line);
    throw new Error(`no item ${line}`);
  });
  const { code, errors } = await child.ended;
  assert.deepEqual([code, lines], [0, ['1', '2', '3']]);
  assert.match(errors, /no item 1\n.*no item 3/s);
});

test('a runner that no longer reads its stdin is no error', async () => {
  const { program } = command([]);
  const child = new Child({ program, args: ['-c', 'import os, time; os.close(0); print("{}", flush=True); time.sleep(.5)'] }, folder, () => child.send({ stop: true }));
  assert.equal((await child.ended).code, 0);
});

test('the output of a command, or its error', async () => {
  const { program } = command([]);
  writeFileSync(join(folder, 'here'), '');
  assert.equal(await output({ program, args: ['-c', 'import os; print(os.path.exists("here"))'] }, folder), 'True');
  await assert.rejects(output({ program, args: ['-c', 'import sys; sys.exit("no pytest")'] }, folder), /^Error: no pytest$/);
  await assert.rejects(output({ program, args: ['-c', 'raise SystemExit(3)'] }, folder), /ended with exit code 3/);
});

test('the file of IDs has one on each line, and goes', async () => {
  const file = await idsFile(['s3 a', 's3 b']);
  assert.equal(readFileSync(file.path, 'utf8'), 's3 a\ns3 b\n');
  await file.remove();
  assert.ok(!existsSync(join(file.path, '..')));
  await file.remove();
});
