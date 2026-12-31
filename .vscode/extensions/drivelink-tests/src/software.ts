// Software tests use a separate controller so their process lifecycle stays independent of bench runs.
import * as vscode from 'vscode';

import { Child, output } from './child.ts';
import { idsFile } from './ids.ts';

const SOURCES = { tools: 'Tools', 'hil-unit': 'Offline HIL tests', vdev: 'HIL on vdev' };
type Source = keyof typeof SOURCES;
const sources = Object.keys(SOURCES) as Source[];

interface Location {
  file?: string;
  line?: number;
}

interface Case extends Location {
  event: 'case';
  id: string;
  suite: string;
  label: string;
}

interface Result extends Location {
  event: 'result';
  id: string;
  state: 'passed' | 'failed' | 'errored' | 'skipped';
  message?: string;
}

type RunEvent = Result | { event: 'start'; id: string } | { event: 'output'; text: string };

function command(action: 'list' | 'run', source: Source, args: string[] = []) {
  const program = process.platform === 'win32' ? 'python' : 'python3';
  return { program, args: ['tools/panel_tests.py', action, source, ...args] };
}

function describe(error: unknown): string {
  return error instanceof Error ? error.message : String(error);
}

export class SoftwarePanel implements vscode.Disposable {
  readonly controller = vscode.tests.createTestController('drivelink-software-tests', 'DriveLink software tests');
  readonly profile: vscode.TestRunProfile;
  private readonly groups = new Map<Source, vscode.TestItem>();
  private readonly cases = new Map<string, { source: Source; id: string }>();
  private folder: vscode.Uri;
  private loading: Promise<void> | undefined;
  private loaded = false;
  private child: Child | undefined;
  private busy = false;
  private closed = false;

  constructor(folder: vscode.Uri) {
    this.folder = folder;
    for (const source of sources) {
      const group = this.controller.createTestItem(source, SOURCES[source]);
      this.groups.set(source, group);
      this.controller.items.add(group);
    }
    this.controller.resolveHandler = async () => {
      if (!this.loaded) {
        await this.load();
      }
    };
    this.controller.refreshHandler = () => this.load();
    this.profile = this.controller.createRunProfile('Run', vscode.TestRunProfileKind.Run,
      (request, token) => this.start(request, token), true);
  }

  load(): Promise<void> {
    this.loading ??= this.refresh().finally(() => { this.loading = undefined; });
    return this.loading;
  }

  private async refresh(): Promise<void> {
    this.cases.clear();
    await Promise.all(sources.map(async (source) => {
      const group = this.groups.get(source)!;
      group.busy = true;
      try {
        const found = await output(command('list', source), this.folder.fsPath);
        const suites = new Map<string, vscode.TestItem>();
        const cases = new Map<string, { source: Source; id: string }>();
        for (const line of found.split('\n').filter(Boolean)) {
          const test = JSON.parse(line) as Case;
          const place = this.location(test);
          let suite = suites.get(test.suite);
          if (!suite) {
            suite = this.controller.createTestItem(source + ':' + test.suite, test.suite);
            suites.set(test.suite, suite);
          }
          const id = source + ':' + test.id;
          if (cases.has(id)) {
            throw new Error('Duplicate case: ' + test.id);
          }
          const item = this.controller.createTestItem(id, test.label, place?.uri);
          item.range = place?.range;
          item.description = test.file;
          suite.children.add(item);
          cases.set(id, { source, id: test.id });
        }
        if (!this.closed) {
          group.children.replace([...suites.values()]);
          group.error = undefined;
          cases.forEach((value, id) => this.cases.set(id, value));
        }
      } catch (error) {
        if (!this.closed) {
          group.children.replace([]);
          group.error = describe(error);
        }
      } finally {
        group.busy = false;
      }
    }));
    this.loaded = true;
  }

  private location({ file, line }: Location): vscode.Location | undefined {
    if (!file || !line) {
      return undefined;
    }
    const position = new vscode.Position(line - 1, 0);
    return new vscode.Location(vscode.Uri.joinPath(this.folder, file), position);
  }

  private async start(request: vscode.TestRunRequest, token: vscode.CancellationToken): Promise<void> {
    if (this.busy || this.closed) {
      return;
    }
    this.busy = true;
    try {
      if (!this.loaded || this.loading) {
        await this.load();
      }
      await this.run(request, token);
    } finally {
      this.busy = false;
    }
  }

  private leaves(items: readonly vscode.TestItem[]): Map<string, vscode.TestItem> {
    const selected = new Map<string, vscode.TestItem>();
    const visit = (item: vscode.TestItem): void => {
      if (this.cases.has(item.id)) {
        selected.set(item.id, item);
      }
      item.children.forEach(visit);
    };
    items.forEach(visit);
    return selected;
  }

  private async run(request: vscode.TestRunRequest, token: vscode.CancellationToken): Promise<void> {
    const selected = this.leaves(request.include ?? [...this.groups.values()]);
    this.leaves(request.exclude ?? []).forEach((_, id) => selected.delete(id));
    if (selected.size === 0 || token.isCancellationRequested || this.closed) {
      return;
    }
    const bySource = new Map<Source, Map<string, vscode.TestItem>>();
    for (const [id, item] of selected) {
      const test = this.cases.get(id)!;
      const batch = bySource.get(test.source) ?? new Map();
      batch.set(test.id, item);
      bySource.set(test.source, batch);
    }
    const run = this.controller.createTestRun(request);
    const subscriptions = [token, run.token].map((signal) => signal.onCancellationRequested(() => this.child?.close()));
    const stopped = () => token.isCancellationRequested || run.token.isCancellationRequested || this.closed;
    selected.forEach((item) => run.enqueued(item));
    try {
      for (const [source, items] of bySource) {
        await this.runSource(source, items, run, stopped);
      }
    } finally {
      subscriptions.forEach((disposable) => disposable.dispose());
      run.end();
    }
  }

  private async runSource(source: Source, items: Map<string, vscode.TestItem>, run: vscode.TestRun,
    stopped: () => boolean): Promise<void> {
    let problem = '';
    try {
      if (!stopped()) {
        const file = await idsFile([...items.keys()]);
        try {
          if (!stopped()) {
            const child = new Child(command('run', source, ['--ids', file.path]), this.folder.fsPath, (line) => {
              const result = JSON.parse(line) as RunEvent;
              if (result.event === 'output') {
                run.appendOutput(result.text.replaceAll(/\r?\n/g, '\r\n'));
                return;
              }
              const item = items.get(result.id);
              if (!item) {
                return;
              }
              if (result.event === 'start') {
                run.started(item);
              } else {
                this.show(run, item, result);
                items.delete(result.id);
              }
            });
            this.child = child;
            const { code, errors } = await child.ended;
            if (code !== 0) {
              problem = errors.trim() || 'Software test adapter exited with code ' + code;
              run.appendOutput(problem.replaceAll(/\r?\n/g, '\r\n') + '\r\n');
            }
          }
        } finally {
          this.child = undefined;
          await file.remove();
        }
      }
    } catch (error) {
      problem = describe(error);
    }
    for (const item of items.values()) {
      if (stopped()) {
        run.skipped(item);
      } else {
        this.show(run, item, { event: 'result', id: item.id, state: 'errored',
          message: problem || 'The test returned no result. Refresh the test list and try again.' });
      }
    }
  }

  private show(run: vscode.TestRun, item: vscode.TestItem, result: Result): void {
    if (result.state === 'passed') {
      run.passed(item);
    } else if (result.state === 'skipped') {
      if (result.message) {
        run.appendOutput(result.message.replaceAll(/\r?\n/g, '\r\n') + '\r\n', undefined, item);
      }
      run.skipped(item);
    } else {
      const message = new vscode.TestMessage(result.message || 'Software test error');
      message.location = this.location(result) ?? (item.uri && item.range ? new vscode.Location(item.uri, item.range) : undefined);
      run[result.state](item, message);
    }
  }

  dispose(): void {
    this.closed = true;
    this.child?.close();
    this.controller.dispose();
  }
}
