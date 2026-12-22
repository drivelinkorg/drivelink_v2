// The inline Markdown of decision rows as HTML: code, bold, italics, links and decision
// IDs. Everything else is escaped. Pure, for guide/tests/handbook.test.mjs.

const escapeHtml = (text: string) =>
  text.replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/"/g, '&quot;');

export interface InlineOptions {
  /** A link target as written -> the href, or undefined to keep the plain text. */
  link(target: string): string | undefined;
  /** A decision ID as written (qualified as in `imu_i2c/D-3`, or only its number part) -> the href, or undefined. */
  decision(id: string): string | undefined;
}

const TOKEN = /`([^`]+)`|\[([^\]]+)\]\(([^)\s]+)\)|\*\*(.+?)\*\*|\*([^*\s](?:[^*]*[^*\s])?)\*|(?<![\w/-])((?:[a-z0-9_]+\/)?D-\d+)(?![\w-])/g;

export function inlineMarkdown(text: string, options: InlineOptions): string {
  let html = '';
  let last = 0;
  for (const match of text.matchAll(TOKEN)) {
    html += escapeHtml(text.slice(last, match.index));
    last = match.index + match[0].length;
    const [whole, code, label, target, bold, italic, id] = match;
    if (code !== undefined) {
      html += `<code>${escapeHtml(code)}</code>`;
    } else if (label !== undefined) {
      const href = options.link(target!);
      const inner = inlineMarkdown(label, { ...options, decision: () => undefined });
      html += href ? `<a href="${escapeHtml(href)}">${inner}</a>` : inner;
    } else if (bold !== undefined) {
      html += `<strong>${inlineMarkdown(bold, options)}</strong>`;
    } else if (italic !== undefined) {
      html += `<em>${inlineMarkdown(italic, options)}</em>`;
    } else {
      const href = options.decision(id!);
      html += href ? `<a href="${escapeHtml(href)}">${escapeHtml(whole)}</a>` : escapeHtml(whole);
    }
  }
  return html + escapeHtml(text.slice(last));
}

/** A relative link of a file in the repository, as a repository path (`..` resolved). */
export function resolvePath(from: string, target: string): string {
  const parts = from.split('/').slice(0, -1);
  for (const part of target.split('#')[0]!.split('/')) {
    if (part === '..') parts.pop();
    else if (part && part !== '.') parts.push(part);
  }
  return parts.join('/');
}
