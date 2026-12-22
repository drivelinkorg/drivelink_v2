// Which rows of a filterable table stay visible. Pure, for guide/tests/handbook.test.mjs.

/** A row's values by filter key; several values are separated by spaces. */
export type RowValues = Record<string, string | undefined>;

/** Whether a row matches every filter that is set. `text` searches the row's text. */
export function rowMatches(row: RowValues, filters: Record<string, string>, rowText = ''): boolean {
  return Object.entries(filters).every(([key, wanted]) => {
    if (!wanted) return true;
    if (key === 'text') {
      const text = rowText.toLowerCase();
      return wanted.toLowerCase().split(/\s+/).filter(Boolean).every((word) => text.includes(word));
    }
    return (row[key] ?? '').split(' ').includes(wanted);
  });
}
