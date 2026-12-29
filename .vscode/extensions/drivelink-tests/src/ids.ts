// The file of case IDs for `hil.py run --ids`.

import { mkdtemp, rm, writeFile } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

export interface IdsFile {
  path: string;
  /** Never rejects: a file that stays in the temporary folder does no harm. */
  remove(): Promise<void>;
}

export async function idsFile(ids: string[]): Promise<IdsFile> {
  const folder = await mkdtemp(join(tmpdir(), 'drivelink-tests-'));
  const path = join(folder, 'ids.txt');
  await writeFile(path, ids.map((id) => `${id}\n`).join(''));
  return { path, remove: () => rm(folder, { recursive: true, force: true }).catch(() => undefined) };
}
