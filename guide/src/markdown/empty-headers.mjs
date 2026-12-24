// A Markdown table whose first column has no title gets an empty header cell, which a screen
// reader announces as a header without a name. This turns it into an ordinary cell (handbook/D-65).
const isBlank = (node) => (node.type === 'text' ? node.value.trim() === '' : node.tagName !== 'img' && (node.children ?? []).every(isBlank));

/** The rehype plugin: `<th></th>` to `<td></td>`. */
export default function rehypeEmptyHeaders() {
  const visit = (node) => {
    if (node.tagName === 'th' && isBlank(node)) node.tagName = 'td';
    else node.children?.forEach(visit);
  };
  return visit;
}
