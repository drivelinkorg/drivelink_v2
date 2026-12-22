// What the site knows about its two sections and the handbook's page kinds. Pure, so
// guide/tests/handbook.test.mjs can import it.

/** The kinds of handbook page (handbook/D-40); tools/guide.py's HANDBOOK_KINDS is the same list. */
export const HANDBOOK_KINDS = ['overview', 'explanation', 'subsystem', 'reference', 'decision'] as const;

export type HandbookKind = (typeof HANDBOOK_KINDS)[number];

export interface Section {
  id: 'guide' | 'handbook';
  label: string;
  /** The section's landing page, below the site's base path. */
  path: string;
}

export const SECTIONS: readonly Section[] = [
  { id: 'guide', label: 'Guide', path: 'start/' },
  { id: 'handbook', label: 'Handbook', path: 'handbook/' },
];

/** The section a page belongs to, from its URL path (with the site's base path). */
export function sectionOf(pathname: string, base: string): Section {
  const mount = base.endsWith('/') ? base : `${base}/`;
  const rest = pathname.startsWith(mount) ? pathname.slice(mount.length) : '';
  return rest === 'handbook' || rest.startsWith('handbook/') ? SECTIONS[1]! : SECTIONS[0]!;
}

interface Link {
  type: 'link';
  href: string;
}

interface Group<T> {
  type: 'group';
  entries: T[];
}

/** The sidebar entries that hold only links of `section`; a mixed group keeps that part. */
export function sidebarOf<T extends Link | Group<T>>(sidebar: T[], section: Section, base: string): T[] {
  return sidebar.flatMap((entry) => {
    if (entry.type === 'link') return sectionOf(entry.href, base).id === section.id ? [entry] : [];
    const entries = sidebarOf(entry.entries, section, base);
    return entries.length > 0 ? [{ ...entry, entries }] : [];
  });
}

/** A repository path's page on GitHub: `main`, or the release's tag (handbook/D-42). */
export function sourceUrl(projectUrl: string, path: string, release?: string): string {
  const clean = path.trim().replace(/\/+$/, '');
  return `${projectUrl}/blob/${release ? `v${release}` : 'main'}/${clean}`;
}
