// The runner as a child process. Nothing here may end it: a stop is a line on its stdin, or its stdin closing. Killed,
// it couldn't restore the board.

import { spawn } from 'node:child_process';
import type { ChildProcessWithoutNullStreams } from 'node:child_process';
import { StringDecoder } from 'node:string_decoder';

import type { Client, Ending } from './run.ts';
import type { Command } from './start.ts';

/** How much of stderr an error shows. */
const ERRORS_KEPT = 4000;
/** For output that is still under way when the process has ended. A program it left behind may keep the pipes open. */
const DRAIN_MS = 2000;

/** Joins chunks of bytes, cut anywhere, to lines. */
export class Lines {
  private readonly decoder = new StringDecoder('utf8');
  private rest = '';

  take(chunk: Buffer): string[] {
    const lines = (this.rest + this.decoder.write(chunk)).split(/\r?\n/);
    this.rest = lines.pop() ?? '';
    return lines.filter((line) => line.trim() !== '');
  }

  /** What is left after the last line end. */
  end(): string[] {
    return this.take(Buffer.from('\n'));
  }
}

export class Child implements Client {
  /** Resolves when the process has ended and its last line was passed on. Never rejects. */
  readonly ended: Promise<Ending>;
  /** Missing when the system refused to start it. */
  private readonly process: ChildProcessWithoutNullStreams | undefined;

  constructor({ program, args }: Command, folder: string, line: (text: string) => void) {
    const refused = (error: unknown): Ending => (
      { code: null, errors: `${program} didn't start: ${error instanceof Error ? error.message : String(error)}` });
    let started: ChildProcessWithoutNullStreams;
    try {
      started = spawn(program, args, { cwd: folder, stdio: 'pipe', shell: false, windowsHide: true });
    } catch (error) { // Node reports a missing program as an event, and throws other errors
      this.ended = Promise.resolve(refused(error));
      return;
    }
    this.process = started;
    const lines = new Lines();
    let errors = '';
    const decoder = new StringDecoder('utf8');
    const pass = (text: string): void => {
      try {
        line(text);
      } catch (error) { // the lines after it and the end still count
        errors += `\n${String(error)}`;
      }
    };
    let over = false; // what comes later is from a program that stayed behind
    started.stdout.on('data', (chunk: Buffer) => {
      if (!over) {
        lines.take(chunk).forEach(pass);
      }
    });
    started.stderr.on('data', (chunk: Buffer) => {
      errors = (errors + decoder.write(chunk)).slice(-ERRORS_KEPT);
    });
    started.stdin.on('error', () => undefined); // it has ended, and `ended` tells that
    this.ended = new Promise((resolve) => {
      started.on('error', (error) => {
        if (started.pid === undefined) {
          resolve(refused(error));
        }
      });
      let drain: NodeJS.Timeout | undefined;
      const end = (code: number | null): void => {
        clearTimeout(drain);
        if (!over) {
          lines.end().forEach(pass);
          over = true;
        }
        resolve({ code, errors });
      };
      started.on('exit', (code) => {
        drain = setTimeout(end, DRAIN_MS, code);
      });
      started.on('close', end);
    });
  }

  send(line: object): void {
    if (this.process?.stdin.writable) {
      this.process.stdin.write(`${JSON.stringify(line)}\n`);
    }
  }

  close(): void {
    this.process?.stdin.end();
  }
}

/** Run a command to its end, without input, and return its stdout. An exit code other than 0 is an error. */
export async function output({ program, args }: Command, folder: string): Promise<string> {
  const lines: string[] = [];
  const child = new Child({ program, args }, folder, (line) => lines.push(line));
  child.close();
  const { code, errors } = await child.ended;
  if (code !== 0) {
    throw new Error(errors.trim() || `${args.join(' ')} ended with exit code ${code}`);
  }
  return lines.join('\n');
}
