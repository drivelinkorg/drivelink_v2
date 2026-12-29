// Starts the panel in the workspace folder that has tools/hil.py.

import * as vscode from 'vscode';

import { Panel } from './panel.ts';
import { SoftwarePanel } from './software.ts';

let panel: Panel | undefined;

async function hasRunner(folder: vscode.WorkspaceFolder): Promise<boolean> {
  try {
    await vscode.workspace.fs.stat(vscode.Uri.joinPath(folder.uri, 'tools', 'hil.py'));
    return true;
  } catch {
    return false;
  }
}

/** Returns the panel for the test in VS Code. */
export async function activate(context: vscode.ExtensionContext): Promise<{ hardware: Panel; software: SoftwarePanel } | undefined> {
  const folders = vscode.workspace.workspaceFolders ?? [];
  const found = await Promise.all(folders.map(hasRunner));
  const folder = folders[found.indexOf(true)];
  if (!folder) {
    return undefined;
  }
  const opened = new Panel(folder);
  const software = new SoftwarePanel(folder.uri);
  panel = opened;
  context.subscriptions.push(
    opened,
    software,
    vscode.commands.registerCommand('drivelink-tests.runChanged', () => opened.runButton('changed')),
    vscode.commands.registerCommand('drivelink-tests.runFailed', () => opened.runButton('failed')),
    vscode.commands.registerCommand('drivelink-tests.runEverything', () => opened.runButton('everything')),
    vscode.commands.registerCommand('drivelink-tests.status', () => opened.status()),
    vscode.commands.registerCommand('drivelink-tests.recover', () => opened.recover()),
  );
  return { hardware: opened, software };
}

export function deactivate(): void {
  panel?.close();
}
