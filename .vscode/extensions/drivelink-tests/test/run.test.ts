import assert from 'node:assert/strict';
import { test } from 'node:test';
import { setImmediate } from 'node:timers/promises';

import { Lines } from '../src/child.ts';
import { Run, STOPPING } from '../src/run.ts';
import type { Client, Ending } from '../src/run.ts';
import { EVENTS_TEXT, Recorder } from './helpers.ts';

const SMOKE = 's3 test_smoke.py::test_smoke@normal';
const CAPTURE = 's3 test_capture.py::test_capture@normal';
const STALL = 's3 test_stall.py::test_stall@bench';
const ENCODER = 's3 test_encoder.py::test_encoder@normal';
const LED = 's3 test_led.py::test_led@normal';
const PINS = 'h723 test_pins.py::test_pins@normal';
const RECORDED = [SMOKE, CAPTURE, STALL, ENCODER, LED];
const LOST = { message: 'AssertionError: lost 3 samples\nassert 3 == 0', file: 'host/test/hil/test_capture.py', line: 41 };
const OK: Ending = { code: 0, errors: '' };
const isItOn = (other: string): object => ({ id: 1, kind: 'attended', text: 'Is it on?', choices: ['yes', other], case: LED });

/** A run of these cases. `sent` is what its stdin got. */
class Fake implements Client {
  readonly view = new Recorder();
  readonly sent: object[] = [];
  closed = false;
  readonly run: Run;

  constructor(...ids: string[]) {
    this.run = new Run(ids, this.view, this);
  }

  skipped(...ids: string[]): void {
    assert.deepEqual(ids.map((id) => this.last(id)), ids.map((id) => ['skipped', id]));
  }

  send(line: object): void {
    this.sent.push(line);
  }

  close(): void {
    this.closed = true;
  }

  event(event: string, fields: object = {}): this {
    this.run.line(JSON.stringify({ v: 1, event, time: '', ...fields }));
    return this;
  }

  plan(...ids: string[]): this {
    return this.event('plan', { cases: ids.map((id) => ({ id, wired: false, attended: false, reasons: [] })) });
  }

  result(id: string, verdict: string, fields: object = {}): this {
    return this.event('case-result', {
      case: id, attempt: 1, verdict, final: true, duration_s: 2, message: null, file: null, line: null, ...fields,
    });
  }

  firstFailure(id: string): this {
    return this.result(id, 'fail', { final: false, ...LOST });
  }

  building(): this {
    return this.event('phase', { target: 's3', phase: 'build', image: 'normal', text: 'Building normal' });
  }

  boardEnd(fields: object = {}): this {
    return this.event('run-end', { target: 's3', verdict: 'pass', report: '/bench/report.json', restored: true, stopped: null, ...fields });
  }

  end(ending: Ending = OK): this {
    this.event('end', { code: ending.code });
    this.run.finish(ending);
    return this;
  }

  /** The last state of a case. */
  last(id: string): unknown[] | undefined {
    return this.view.states().filter((call) => call[1] === id).at(-1);
  }
}

test('the recorded run, whole', async () => {
  const fake = new Fake(...RECORDED);
  for (const line of new Lines().take(Buffer.from(EVENTS_TEXT))) {
    fake.run.line(line);
    await setImmediate(); // the answer to a question
  }
  fake.run.finish(OK);
  assert.deepEqual(fake.view.states(), [
    ['enqueued', SMOKE], ['enqueued', CAPTURE], ['enqueued', STALL], ['skipped', ENCODER], ['enqueued', LED],
    ['started', SMOKE], ['passed', SMOKE, 3], ['started', CAPTURE], ['started', LED], ['passed', LED, 1.5],
    ['started', CAPTURE], ['passed', CAPTURE, 3], ['started', STALL], ['passed', STALL, 3],
  ]);
  assert.deepEqual(fake.sent, [{ answer: 1, choice: 'start' }, { answer: 2, choice: 'yes' }]);
  assert.match(fake.view.text(ENCODER), /^Not run: missing equipment: fixture; wired: verify/);
  assert.match(fake.view.text(CAPTURE), /fail, 3 s: AssertionError.* \(host\/test\/hil\/test_capture\.py:41\)/s);
  assert.match(fake.view.text(CAPTURE), /Passed in the rerun\. It failed first: AssertionError: lost 3 samples/);
  assert.match(fake.view.text(), /Building normal \(normal on r8-xip\)\n/);
  assert.match(fake.view.text(), /s3: pass-after-rerun, \/bench\/20270115-080000-1234567\/report\.json/);
  assert.deepEqual(fake.view.of('alert'), []);
});

test('the recorded run, cut at any byte into two chunks, gives the same lines', () => {
  const bytes = Buffer.from(EVENTS_TEXT);
  const whole = EVENTS_TEXT.trimEnd().split('\n');
  for (let at = 0; at <= bytes.length; at += 1) {
    const lines = new Lines();
    const found = [...lines.take(bytes.subarray(0, at)), ...lines.take(bytes.subarray(at))];
    assert.equal(found.length, whole.length, `cut at ${at}`);
    assert.equal(found.join('\n'), whole.join('\n'), `cut at ${at}`);
  }
  const umlaut = Buffer.from('{"text": "ü"}\r\n\n');
  const lines = new Lines();
  assert.deepEqual([...umlaut].flatMap((byte) => lines.take(Buffer.of(byte))).map((line) => line.trim()), ['{"text": "ü"}']);
});

test('the recorded run, broken off after any event, gives every case one last state', async () => {
  const lines = EVENTS_TEXT.trimEnd().split('\n');
  const names = lines.map((line) => JSON.parse(line).event as string);
  for (let count = 0; count < lines.length; count += 1) {
    const fake = new Fake(...RECORDED);
    lines.slice(0, count).forEach((line) => fake.run.line(line));
    fake.run.finish({ code: 1, errors: 'Traceback\nKeyError: 7' });
    await setImmediate();
    const final = fake.view.states().filter(([name]) => !['enqueued', 'started'].includes(name as string));
    assert.deepEqual(final.map((call) => call[1]).toSorted(), RECORDED.toSorted(), `after ${count} events`);
    assert.equal(fake.view.of('alert').length, 1);
    if (count === names.indexOf('case-result') + 3) { // the capture failed first, and its rerun didn't come
      assert.deepEqual(fake.last(CAPTURE), ['failed', CAPTURE, LOST]);
      assert.equal(fake.last(STALL)?.[0], 'errored');
      assert.match(JSON.stringify(fake.last(STALL)), /broke off \(exit code 1\).*KeyError: 7/);
    }
  }
});

test('a final failure and an error show their message and place', () => {
  const fake = new Fake(SMOKE, CAPTURE, STALL).plan(SMOKE, CAPTURE, STALL);
  fake.result(CAPTURE, 'fail', LOST).result(SMOKE, 'error', { message: 'no port' }).result(STALL, 'error').boardEnd().end();
  assert.deepEqual(fake.last(CAPTURE), ['failed', CAPTURE, LOST, 2]);
  assert.deepEqual(fake.last(SMOKE), ['errored', SMOKE, { message: 'no port', file: null, line: null }, 2]);
  assert.deepEqual(fake.last(STALL), ['errored', STALL, { message: 'error', file: null, line: null }, 2]);
});

test('a deferred and a stopped case are skipped with the reason, but a first failure stands', () => {
  for (const verdict of ['deferred', 'stopped']) {
    const fake = new Fake(SMOKE, CAPTURE).plan(SMOKE, CAPTURE).firstFailure(CAPTURE);
    fake.result(SMOKE, verdict, { message: 'no loop pins' });
    assert.deepEqual(fake.last(SMOKE), ['skipped', SMOKE]);
    assert.match(fake.view.text(SMOKE), /no loop pins/);
    assert.deepEqual(fake.last(CAPTURE), ['enqueued', CAPTURE]);
    fake.result(CAPTURE, verdict, { attempt: 2, message: 'the run was stopped' });
    assert.deepEqual(fake.last(CAPTURE), ['failed', CAPTURE, LOST]);
  }
});

test('a stop is sent once, and the run stays open until its end', () => {
  const fake = new Fake(SMOKE, CAPTURE, STALL, PINS).plan(SMOKE, CAPTURE, STALL, PINS).firstFailure(CAPTURE);
  fake.run.stop();
  fake.run.stop();
  assert.deepEqual(fake.sent, [{ stop: true }]);
  assert.equal(fake.closed, false);
  assert.ok(fake.view.text().endsWith(STOPPING));
  assert.deepEqual(fake.last(SMOKE), ['enqueued', SMOKE]);
  fake.boardEnd({ verdict: 'stopped', stopped: { reason: 'the client asked for it', phase: 'test' } });
  assert.deepEqual(fake.last(SMOKE), ['skipped', SMOKE]);
  assert.deepEqual(fake.last(CAPTURE), ['failed', CAPTURE, LOST]);
  assert.deepEqual(fake.last(PINS), ['enqueued', PINS]); // its board comes later
  fake.end({ code: 2, errors: '' });
  assert.deepEqual(fake.last(PINS), ['skipped', PINS]);
  assert.deepEqual(fake.view.of('alert'), []);
});

test('a stop that came from the runner skips the boards that it did not start', () => {
  const fake = new Fake(SMOKE, PINS).plan(SMOKE, PINS);
  fake.boardEnd({ verdict: 'stopped', stopped: { reason: 'stdin was closed', phase: 'test' } }).end({ code: 2, errors: '' });
  fake.skipped(SMOKE, PINS);
});

test('"skip" as an answer in an attended case explains no missing result', () => {
  const fake = new Fake(LED).plan(LED);
  fake.event('question', isItOn('skip'));
  fake.event('question-closed', { id: 1, choice: 'skip', by: 'vscode' }).end();
  assert.equal(fake.last(LED)?.[0], 'errored');
});

test('a run that breaks off after a stop is an error, since nobody knows the state of the board', () => {
  const fake = new Fake(SMOKE).plan(SMOKE);
  fake.run.stop();
  fake.run.finish({ code: null, errors: '' });
  assert.equal(fake.last(SMOKE)?.[0], 'errored');
  assert.deepEqual(fake.view.of('alert').map((call) => call[2]), [true]);
});

test('"skip" before a long run skips its cases', async () => {
  const fake = new Fake(SMOKE, CAPTURE).plan(SMOKE, CAPTURE);
  fake.view.answer = async () => undefined; // the dialog was closed
  fake.event('question', { id: 1, kind: 'long-run', text: 'Start it?', choices: ['start', 'skip'], case: null });
  await setImmediate();
  assert.deepEqual(fake.sent, [{ answer: 1, choice: 'skip' }]);
  fake.event('question-closed', { id: 1, choice: 'skip', by: 'vscode' }).end({ code: 2, errors: '' });
  fake.skipped(SMOKE, CAPTURE);
});

test('closing the dialog of an attended question stops the run, also when it cannot be shown', async () => {
  for (const answer of [async () => undefined, () => Promise.reject(new Error('no dialogs here'))]) {
    const fake = new Fake(LED).plan(LED);
    fake.view.answer = answer;
    fake.event('question', isItOn('skip'));
    await setImmediate();
    assert.deepEqual(fake.sent, [{ stop: true }]);
  }
});

test('an answer that comes after the question closed, or after a stop, is not sent', async () => {
  for (const close of [(fake: Fake) => fake.event('question-closed', { id: 1, choice: null, by: null }), (fake: Fake) => fake.run.stop()]) {
    const fake = new Fake(LED).plan(LED);
    let click = (_choice: string | undefined): void => undefined;
    fake.view.answer = () => new Promise((resolve) => {
      click = resolve;
    });
    fake.event('question', isItOn('no'));
    await setImmediate();
    close(fake);
    const before = fake.sent.length;
    click('yes');
    await setImmediate();
    assert.equal(fake.sent.length, before);
    assert.match(fake.view.text(), /"yes" came too late/);
  }
  // Nor is it the answer to the next question.
  const fake = new Fake(LED).plan(LED);
  const clicks: ((choice: string) => void)[] = [];
  fake.view.answer = () => new Promise((resolve) => clicks.push(resolve));
  const question = { kind: 'attended', text: 'Is it on?', choices: ['yes', 'no'], case: LED };
  fake.event('question', { id: 1, ...question });
  await setImmediate();
  fake.event('question-closed', { id: 1, choice: null, by: null }).event('question', { id: 2, ...question });
  await setImmediate();
  clicks[0]?.('yes');
  clicks[1]?.('no');
  await setImmediate();
  assert.deepEqual(fake.sent, [{ answer: 2, choice: 'no' }]);
});

test('a question that closed at once, or that comes after a stop, shows no dialog', async () => {
  const closed = new Fake(LED).plan(LED).event('question', isItOn('no')).event('question-closed', { id: 1, choice: null, by: null });
  const stopped = new Fake(SMOKE).plan(SMOKE);
  stopped.run.stop();
  stopped.event('question', { id: 1, kind: 'long-run', text: 'Start it?', choices: ['start', 'skip'], case: null });
  await setImmediate();
  assert.deepEqual([closed.view.of('ask'), stopped.view.of('ask')], [[], []]);
});

test('a crash of the runner, which still sends its last event, is an error with its reason', () => {
  const crash = { code: 1, errors: "Traceback\nAttributeError: 'x'" };
  for (const stop of [false, true]) {
    const begun = [new Fake(SMOKE), new Fake(SMOKE).plan(SMOKE), new Fake(SMOKE).plan(SMOKE).building()];
    for (const fake of begun) {
      if (stop) {
        fake.run.stop();
      }
      fake.event('end', { code: 3 }).run.finish(crash);
      assert.match(JSON.stringify(fake.last(SMOKE)), /errored.*broke off \(exit code 1\).*AttributeError/);
      assert.deepEqual(fake.view.of('alert').map((call) => call[2]), [true]);
    }
  }
});

test('an error that ends the run in the middle of a board says so, also after a stop', () => {
  const begin = [(fake: Fake) => fake.building(), (fake: Fake) => fake.event('case-start', { case: SMOKE, attempt: 1 })];
  for (const [begun, stop] of begin.flatMap((how) => [[how, false], [how, true]] as const)) {
    const fake = begun(new Fake(SMOKE, CAPTURE).plan(SMOKE, CAPTURE));
    if (stop) {
      fake.run.stop();
    }
    fake.event('error', { text: 'no space left' }).end({ code: 3, errors: '' });
    assert.match(JSON.stringify([fake.last(SMOKE), fake.last(CAPTURE)]), /errored.*no space left.*errored.*no space left/);
    assert.deepEqual(fake.view.of('alert').map((call) => call[2]), [true]);
  }
});

test('an error after a stop, before any board, is no skip', () => {
  const fake = new Fake(SMOKE).plan(SMOKE);
  fake.run.stop();
  fake.event('error', { text: 'no inventory' }).end({ code: 3, errors: '' });
  assert.deepEqual(fake.last(SMOKE), ['errored', SMOKE, { message: 'no inventory', file: null, line: null }]);
  assert.deepEqual(fake.view.of('alert'), []);
});

test('an answer that the runner refused is no reason of a missing result', () => {
  const fake = new Fake(SMOKE).plan(SMOKE).event('error', { text: 'stdin: no open question has the ID 1' }).end();
  assert.match(JSON.stringify(fake.last(SMOKE)), /errored.*ended without a result/);
  assert.match(fake.view.text(), /ERROR stdin: no open question/);
});

test('a planned case that was not asked for gets a result too', () => {
  assert.equal(new Fake(SMOKE).plan(SMOKE, STALL).result(SMOKE, 'pass').boardEnd().end().last(STALL)?.[0], 'errored');
});

test('a wired case that the yes did not count stops the run before it starts', () => {
  const plan = (reasons: string[], confirmed?: string[]) => {
    const fake = new Fake();
    const run = new Run([ENCODER, PINS], fake.view, fake, confirmed && new Set(confirmed));
    run.line(JSON.stringify({ v: 1, event: 'plan', cases: [
      { id: SMOKE, wired: false, attended: false, reasons: [] }, { id: ENCODER, wired: true, attended: false, reasons: [] },
      { id: PINS, wired: true, attended: false, reasons }] }));
    return [fake.sent, fake.view.of('alert').map((call) => String(call[1]).endsWith(PINS))];
  };
  assert.deepEqual(plan([], [ENCODER]), [[{ stop: true }], [true]]);
  assert.deepEqual(plan([], [ENCODER, PINS]), [[], []]);
  assert.deepEqual(plan(['missing equipment: fixture'], [ENCODER]), [[], []]);
  assert.deepEqual(plan([]), [[], []]); // without a yes the runner alone decides
});

test('an error of the runner goes to the cases of its board that have no result', () => {
  const fake = new Fake(SMOKE, CAPTURE, PINS).plan(SMOKE, CAPTURE, PINS).result(SMOKE, 'pass');
  fake.event('error', { text: 'the build failed' }).boardEnd({ verdict: 'error', restored: null });
  assert.deepEqual(fake.last(CAPTURE), ['errored', CAPTURE, { message: 'the build failed', file: null, line: null }]);
  assert.deepEqual(fake.last(SMOKE), ['passed', SMOKE, 2]);
  fake.end({ code: 3, errors: '' });
  assert.equal(fake.last(PINS)?.[0], 'errored'); // planned, not stopped, and no result
  assert.doesNotMatch(JSON.stringify(fake.last(PINS)), /build failed/);
  assert.deepEqual(fake.view.of('alert'), []);
});

test('an error before the plan goes to every case', () => {
  const fake = new Fake(SMOKE).event('error', { text: 'no case has the ID x' }).end({ code: 3, errors: '' });
  assert.deepEqual(fake.last(SMOKE), ['errored', SMOKE, { message: 'no case has the ID x', file: null, line: null }]);
});

test('the cases of a board that is not connected are skipped', () => {
  const fake = new Fake(SMOKE, PINS).event('note', { text: 'h723: not connected, skipped' }).plan(SMOKE).result(SMOKE, 'pass').boardEnd().end();
  assert.deepEqual(fake.last(PINS), ['skipped', PINS]);
  assert.match(fake.view.text(), /h723: not connected/);
  assert.deepEqual(new Fake(PINS).event('note', { text: 'h723: not connected, skipped' }).end({ code: 2, errors: '' }).last(PINS), ['skipped', PINS]);
});

test('a board that was not restored offers Recover', () => {
  const alerts = (restored: boolean | null) => new Fake().boardEnd({ restored }).end().view.of('alert');
  assert.deepEqual(alerts(false), [['alert', "s3: the board wasn't restored. /bench/report.json", true]]);
  assert.deepEqual([alerts(true), alerts(null)], [[], []]);
});

test('wrong arguments end without an event: stderr has the reason', () => {
  const fake = new Fake(SMOKE);
  fake.run.finish({ code: 2, errors: 'usage: hil.py\nhil.py: error: --client requires --events\n' });
  assert.match(JSON.stringify(fake.last(SMOKE)), /errored.*--client requires --events/);
  assert.match(fake.view.text(), /ERROR hil\.py broke off \(exit code 2\)/);
});

test('events of another version stop the run by the line and the closed stdin', () => {
  const fake = new Fake(SMOKE).plan(SMOKE);
  fake.run.line(JSON.stringify({ v: 2, event: 'case-begin', case: SMOKE }));
  fake.run.line(JSON.stringify({ v: 2, event: 'end' }));
  assert.deepEqual([fake.sent, fake.closed], [[{ stop: true }], true]);
  assert.match(String(fake.view.of('alert')[0]?.[1]), /events of hil\.py run have version 2.*Reload Window/);
  fake.run.finish(OK);
  assert.match(JSON.stringify(fake.last(SMOKE)), /errored.*have version 2/);
  assert.deepEqual(fake.view.of('alert').map((call) => call[2]), [false, true]); // nobody saw whether the board is back
});

test('an event that the panel trips over stops the run too', () => {
  const fake = new Fake(SMOKE).plan(SMOKE).event('plan').event('end', { code: 2 });
  assert.deepEqual([fake.sent, fake.closed], [[{ stop: true }], true]);
  fake.run.finish({ code: 2, errors: '' });
  assert.match(JSON.stringify(fake.last(SMOKE)), /errored.*can't follow this run/);
});

test('an event that is new in this version changes nothing', () => {
  const fake = new Fake(SMOKE).plan(SMOKE).event('progress', { percent: 7 }).result(SMOKE, 'pass').boardEnd().end();
  assert.deepEqual(fake.last(SMOKE), ['passed', SMOKE, 2]);
});
