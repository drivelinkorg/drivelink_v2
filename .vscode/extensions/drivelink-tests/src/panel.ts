// The hardware tests in VS Code's Testing panel. It shows, asks and passes on; tools/hil.py decides what runs.

import * as vscode from 'vscode';

import { Child, output } from './child.ts';
import { parseList } from './contract.ts';
import type { List, QuestionEvent } from './contract.ts';
import { questionDialog, RECOVER, RECOVER_DIALOG, startDialogs } from './dialogs.ts';
import type { Ask, Dialog } from './dialogs.ts';
import { idsFile } from './ids.ts';
import type { IdsFile } from './ids.ts';
import { Run, STOPPING } from './run.ts';
import type { Failure, View } from './run.ts';
import { approve, command, listArguments, runArguments, select, selectionOf } from './start.ts';
import type { Button, Selection } from './start.ts';
import { tree } from './tree.ts';
import type { Node } from './tree.ts';

/** VS Code ends a test run by itself 10 s after its stop, and a restore can take longer. */
const HAND_OVER_MS = 8000;
const NAMES: Record<Button, string> = { changed: 'Run Changed', failed: 'Run Failed', everything: 'Run Everything' };

async function modal({ text, detail, choices, closing }: Dialog): Promise<string | undefined> {
  const items = choices.map((title) => ({ title, isCloseAffordance: title === closing }));
  return (await vscode.window.showWarningMessage(text, { modal: true, detail }, ...items))?.title;
}

/** Shows a message that waits for nothing. Resolves to the button that was clicked. */
type Tell = (kind: 'error' | 'warning', text: string, ...buttons: string[]) => Thenable<string | undefined>;

const message: Tell = (kind, text, ...buttons) => (
  kind === 'error' ? vscode.window.showErrorMessage(text, ...buttons) : vscode.window.showWarningMessage(text, ...buttons));

function textOf(error: unknown): string {
  return error instanceof Error ? error.message : String(error);
}

export class Panel implements vscode.Disposable {
  readonly controller = vscode.tests.createTestController('drivelink-tests', 'DriveLink hardware tests');
  /** Every dialog goes through this. A test in VS Code replaces it, since that shows no modal dialog. */
  ask: Ask = modal;
  /** Every warning and error about a run goes through this, for the same reason. */
  tell: Tell = message;
  readonly profile: vscode.TestRunProfile;
  readonly longProfile: vscode.TestRunProfile;
  private readonly log = vscode.window.createOutputChannel('DriveLink Tests');
  private readonly folder: vscode.WorkspaceFolder;
  private boards: Node[] = [];
  private readonly nodes = new Map<string, Node>();
  private readonly items = new Map<string, vscode.TestItem>();
  private loading: Promise<void> = Promise.resolve();
  /** From the click, its dialogs included, to the end of the process. */
  private busy = false;
  private child: Child | undefined;
  private closed = false;

  constructor(folder: vscode.WorkspaceFolder) {
    this.folder = folder;
    this.controller.resolveHandler = async (item) => {
      if (!item) {
        await this.load();
      }
    };
    this.controller.refreshHandler = () => this.load();
    this.profile = this.controller.createRunProfile('Run', vscode.TestRunProfileKind.Run, (request) => this.start(request), true);
    this.longProfile = this.controller.createRunProfile('Run long', vscode.TestRunProfileKind.Run, (request) => this.start(request), false);
  }

  get running(): boolean {
    return this.busy;
  }

  /** Read the list again. */
  load(): Promise<void> {
    this.loading = this.loading.then(async () => {
      try {
        const list = await this.list();
        this.show(tree(list));
        list.notes.forEach((note) => this.log.appendLine(note));
      } catch (error) {
        this.show([]);
        const item = this.controller.createTestItem('error', 'hil.py list failed');
        item.error = textOf(error);
        this.controller.items.replace([item]);
        this.log.appendLine(textOf(error));
      }
    });
    return this.loading;
  }

  async runButton(button: Button): Promise<void> {
    await this.exclusively(async () => {
      let list: List;
      try {
        list = await this.list(button);
      } catch (error) {
        void vscode.window.showErrorMessage(`${NAMES[button]}: ${textOf(error)}`);
        return;
      }
      const selection = selectionOf(tree(list));
      const ids = selection.cases.map((found) => found.id);
      if (ids.length === 0) {
        this.log.appendLine([`${NAMES[button]}: nothing to run`, ...list.notes].join('\n'));
        void vscode.window.showInformationMessage([`${NAMES[button]}: nothing to run.`, ...list.notes].join(' '));
        return;
      }
      if (ids.some((id) => !this.items.has(id))) {
        await this.load();
      }
      const items = ids.flatMap((id) => this.items.get(id) ?? []);
      await this.run(new vscode.TestRunRequest(items, undefined, this.profile), selection, { button, notes: list.notes });
    });
  }

  status(): void {
    this.terminal('Bench Status', ['status', '--all']);
  }

  async recover(): Promise<void> {
    await this.exclusively(async () => {
      if (await this.ask(RECOVER_DIALOG) === RECOVER) {
        this.terminal('Recover', ['recover']);
      }
    });
  }

  /** VS Code closes: stop the run. The runner outlives this process and restores the board. */
  close(): void {
    this.closed = true;
    this.child?.send({ stop: true });
    this.child?.close();
  }

  dispose(): void {
    this.controller.dispose();
    this.log.dispose();
  }

  private async start(request: vscode.TestRunRequest): Promise<void> {
    await this.exclusively(async () => {
      if (this.boards.length === 0) {
        await this.load();
      }
      let selection = this.selected(request);
      if (selection?.cases.some((found) => found.wired)) { // a yes must count the wired cases of now, not of the last reading
        await this.load();
        selection = this.selected(request);
      }
      if (selection) {
        await this.run(request, selection);
      } else {
        void this.tell('warning', 'The list of the tests has changed. Refresh the panel and run it again.');
      }
    });
  }

  /** The cases of a click in the tree of now, or undefined when something that was clicked isn't there. */
  private selected({ include, exclude }: vscode.TestRunRequest): Selection | undefined {
    const nodes = (items: readonly vscode.TestItem[] = []): Node[] => items.flatMap(({ id }) => this.nodes.get(id) ?? []);
    const included = include && nodes(include);
    return included?.length === include?.length ? select(this.boards, included, nodes(exclude)) : undefined;
  }

  /** One run at a time. `action` returns when the panel is done; `busy` lasts until the process has ended. */
  private async exclusively(action: () => Promise<void>): Promise<void> {
    if (this.busy) {
      void this.tell('warning', 'A hardware run is under way. Wait for its end, or stop it first.');
      return;
    }
    this.busy = true;
    try {
      await action();
    } finally {
      this.busy = this.child !== undefined;
    }
  }

  private list(button?: Button): Promise<List> {
    return output(command(listArguments(button)), this.folder.uri.fsPath).then(parseList);
  }

  private show(boards: Node[]): void {
    this.boards = boards;
    this.nodes.clear();
    this.items.clear();
    this.controller.items.replace(boards.map((node, index) => this.item(node, index)));
  }

  private item(node: Node, index: number): vscode.TestItem {
    const uri = node.case && vscode.Uri.joinPath(this.folder.uri, node.case.file);
    const item = this.controller.createTestItem(node.id, node.label, uri);
    item.description = node.description;
    item.tags = node.tags.map((tag) => new vscode.TestTag(tag));
    item.sortText = String(index).padStart(5, '0');
    if (node.case) {
      item.range = new vscode.Range(node.case.line - 1, 0, node.case.line - 1, 0);
    }
    item.children.replace(node.children.map((child, at) => this.item(child, at)));
    this.nodes.set(node.id, node);
    this.items.set(node.id, item);
    return item;
  }

  private async run(request: vscode.TestRunRequest, selection: Selection, from?: { button: Button; notes: string[] }): Promise<void> {
    if (selection.cases.length + selection.left.length === 0) {
      return;
    }
    const approved = await approve(selection, startDialogs(this.ask));
    if (!approved) {
      return;
    }
    let run: Run | undefined;
    const shown = new Shown(this.controller, this.items, this.folder.uri, request, from && NAMES[from.button], {
      stop: () => run?.stop(),
      ask: (question) => this.ask(questionDialog(question)),
      tell: (...told) => this.tell(...told),
      recover: () => void this.recover(),
    }, request.profile ?? this.profile);
    from?.notes.forEach((note) => shown.output(note));
    for (const { id } of selection.left) {
      shown.output('Not run: only in everything. Pick the case itself, its board or Run All.', id);
      shown.skipped(id);
    }
    const ids = selection.cases.map((found) => found.id);
    if (ids.length === 0) {
      shown.end();
      return;
    }
    let file: IdsFile;
    try {
      file = await idsFile(ids);
    } catch (error) {
      shown.alert(`The run didn't start: ${textOf(error)}`, false);
      shown.end();
      return;
    }
    if (this.closed || shown.stopped) {
      shown.end();
      await file.remove();
      return;
    }
    const args = runArguments(selection.cases, approved, file.path, from?.button, request.profile === this.longProfile);
    const child = new Child(command(args), this.folder.uri.fsPath, (line) => run?.line(line));
    this.child = child;
    const wired = selection.cases.filter((found) => found.wired).map((found) => found.id);
    run = new Run(ids, shown, child, approved.confirmPins ? new Set(wired) : undefined);
    const done = child.ended.then(async (ending) => {
      try {
        run.finish(ending);
      } finally {
        shown.end();
        await file.remove();
        this.child = undefined;
        this.busy = false; // `exclusively` may have returned long ago
        void this.load();
      }
    });
    await Promise.race([done, shown.handedOver]);
  }

  private terminal(name: string, args: string[]): void {
    const { program, args: rest } = command(args);
    const task = new vscode.Task({ type: 'process' }, this.folder, name, 'DriveLink',
      new vscode.ProcessExecution(program, rest, { cwd: this.folder.uri.fsPath }), []);
    task.presentationOptions = { panel: vscode.TaskPanelKind.Dedicated, clear: true };
    void vscode.tasks.executeTask(task);
  }
}

interface Actions {
  stop(): void;
  ask(question: QuestionEvent): Promise<string | undefined>;
  tell: Tell;
  recover(): void;
}

/** A run in the panel's results. */
class Shown implements View {
  /** Resolves when the stopped run went on in another one, so that VS Code can close the first. */
  readonly handedOver: Promise<void>;
  stopped = false;
  private ended = false;
  private readonly controller: vscode.TestController;
  private readonly items: Map<string, vscode.TestItem>;
  private readonly first: Map<string, vscode.TestItem>;
  private readonly root: vscode.Uri;
  private readonly actions: Actions;
  private readonly profile: vscode.TestRunProfile;
  private readonly open = new Map<string, 'enqueued' | 'started'>();
  private run!: vscode.TestRun;
  private timer: NodeJS.Timeout | undefined;
  private resolveHandedOver!: () => void;

  constructor(controller: vscode.TestController, items: Map<string, vscode.TestItem>, root: vscode.Uri,
    request: vscode.TestRunRequest, name: string | undefined, actions: Actions, profile: vscode.TestRunProfile) {
    this.controller = controller;
    this.items = items; // of the panel, which a refresh replaces
    this.first = new Map(items); // of the tree that the run began with
    this.root = root;
    this.actions = actions;
    this.profile = profile;
    this.handedOver = new Promise((resolve) => {
      this.resolveHandedOver = resolve;
    });
    this.begin(request, name);
  }

  enqueued(id: string): void {
    this.set(id, 'enqueued', (item) => this.run.enqueued(item));
  }

  started(id: string): void {
    this.set(id, 'started', (item) => this.run.started(item));
  }

  passed(id: string, seconds: number): void {
    this.set(id, undefined, (item) => this.run.passed(item, seconds * 1000));
  }

  bad(state: 'failed' | 'errored', id: string, { message, file, line }: Failure, seconds?: number): void {
    const shown = new vscode.TestMessage(message);
    if (file !== null) {
      shown.location = new vscode.Location(vscode.Uri.joinPath(this.root, file), new vscode.Position((line ?? 1) - 1, 0));
    }
    this.set(id, undefined, (item) => this.run[state](item, shown, seconds && seconds * 1000));
  }

  skipped(id: string): void {
    this.set(id, undefined, (item) => this.run.skipped(item));
  }

  output(text: string, id?: string): void {
    this.run.appendOutput(`${text.replaceAll(/\r?\n/g, '\r\n')}\r\n`, undefined, id === undefined ? undefined : this.item(id));
  }

  alert(text: string, recover: boolean): void {
    void this.actions.tell('error', text, ...(recover ? [RECOVER] : [])).then((choice) => {
      if (choice === RECOVER) {
        this.actions.recover();
      }
    });
  }

  ask(question: QuestionEvent): Promise<string | undefined> {
    return this.actions.ask(question);
  }

  end(): void {
    this.ended = true;
    clearTimeout(this.timer);
    this.run.end();
  }

  private begin(request: vscode.TestRunRequest, name: string | undefined): void {
    this.run = this.controller.createTestRun(request, name);
    this.run.token.onCancellationRequested(() => {
      if (this.ended) {
        return;
      }
      this.stopped = true;
      this.actions.stop();
      this.timer ??= setTimeout(() => this.handOver(), HAND_OVER_MS);
    });
  }

  /** The runner still restores the board: show the rest in a run that VS Code doesn't end. */
  private handOver(): void {
    this.timer = undefined;
    const ended = this.run;
    const open = [...this.open];
    this.begin(new vscode.TestRunRequest(open.flatMap(([id]) => this.item(id) ?? []), undefined, this.profile), 'Restoring the board');
    this.output(STOPPING);
    open.forEach(([id, state]) => this[state](id));
    ended.end();
    this.resolveHandedOver();
  }

  private set(id: string, state: 'enqueued' | 'started' | undefined, show: (item: vscode.TestItem) => void): void {
    if (state) {
      this.open.set(id, state);
    } else {
      this.open.delete(id);
    }
    const item = this.item(id);
    if (item) {
      show(item);
    }
  }

  private item(id: string): vscode.TestItem | undefined {
    return this.items.get(id) ?? this.first.get(id);
  }
}
