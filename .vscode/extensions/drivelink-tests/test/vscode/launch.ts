// Starts the pinned VS Code with the extension, a made-up workspace and suite.ts, then checks what VS Code left behind.
// The runner there is a fake: this never starts tools/hil.py of the repository.

import assert from 'node:assert/strict';
import { copyFileSync, mkdirSync, mkdtempSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { setTimeout } from 'node:timers/promises';

import { runTests } from '@vscode/test-electron';

const EXTENSION = join(import.meta.dirname, '..', '..');
const ROOT = join(EXTENSION, '..', '..', '..');
const { config } = JSON.parse(readFileSync(join(EXTENSION, 'package.json'), 'utf8')) as { config: { vscode: string } };

// From a terminal of VS Code these reach the one started here, and it would run as plain Node or join the first.
for (const name of Object.keys(process.env)) {
  if (name === 'ELECTRON_RUN_AS_NODE' || name.startsWith('VSCODE_')) {
    delete process.env[name];
  }
}

const folder = mkdtempSync(join(tmpdir(), 'dl-'));
const workspace = join(folder, 'workspace');
const tools = join(workspace, 'tools');
mkdirSync(tools, { recursive: true });
for (const name of ['devenv.py', 'hil.py', 'panel_tests.py']) {
  copyFileSync(join(import.meta.dirname, 'fake', name), join(tools, name));
}
for (const name of ['list.json', 'events.jsonl']) {
  copyFileSync(join(ROOT, 'tools', 'tests', 'hil', name), join(tools, name));
}

const calls = (): Record<string, unknown>[] => readFileSync(join(tools, 'calls.jsonl'), 'utf8').trimEnd().split('\n')
  .map((line) => JSON.parse(line) as Record<string, unknown>);

try {
  await runTests({
    version: config.vscode,
    cachePath: join(ROOT, 'build', 'vscode-test'),
    extensionDevelopmentPath: EXTENSION,
    extensionTestsPath: join(import.meta.dirname, 'suite.ts'),
    launchArgs: [workspace, '--disable-extensions', `--user-data-dir=${join(folder, 'user')}`,
      `--extensions-dir=${join(folder, 'extensions')}`],
  });
  // suite.ts ended in the middle of a run. VS Code is gone, and the runner has to restore its board all the same.
  const before = calls().filter((call) => 'restored' in call).length;
  for (let waited = 0; waited < 30 && calls().filter((call) => 'restored' in call).length === before; waited += 1) {
    await setTimeout(1000);
  }
  const restored = calls().filter((call) => 'restored' in call);
  assert.equal(restored.length, before + 1, 'the runner did not restore the board after VS Code closed');
  console.log(`After VS Code closed, the runner restored the board (${String(restored.at(-1)?.after)}).`);
} finally {
  rmSync(folder, { recursive: true, force: true, maxRetries: 5 });
}
