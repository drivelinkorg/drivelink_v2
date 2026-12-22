// The handbook's Mermaid diagrams (handbook/D-37, handbook/D-44): rehype-mermaid renders
// each fence in Playwright's Chromium with placeholder colours, and this plugin swaps them
// for the site's --dg-* tokens, so one inline SVG follows the light and dark themes.
// guide/tests/mermaid.test.mjs checks that nothing else is painted.
import rehypeMermaid from 'rehype-mermaid';

/** The diagram types whose colours the test covers. Add a fixture there before a new type here. */
export const DIAGRAM_TYPES = ['flowchart', 'sequenceDiagram', 'stateDiagram-v2', 'classDiagram'];

/** Theme variable -> token. The first 16 are the inputs of Mermaid's 'base' theme; the
 *  last three it would derive on its own. */
export const THEME_TOKENS = {
  primaryColor: '--dg-cyan-bg',
  primaryTextColor: '--dg-text',
  primaryBorderColor: '--dg-cyan-stroke',
  secondaryColor: '--dg-slate-bg',
  secondaryTextColor: '--dg-text',
  secondaryBorderColor: '--dg-slate-stroke',
  tertiaryColor: '--dg-pill-bg',
  tertiaryTextColor: '--dg-text',
  tertiaryBorderColor: '--dg-pill-border',
  lineColor: '--dg-wire',
  textColor: '--dg-text',
  mainBkg: '--dg-cyan-bg',
  background: '--dg-canvas',
  noteBkgColor: '--dg-amber-bg',
  noteTextColor: '--dg-amber-text',
  noteBorderColor: '--dg-amber-stroke',
  arrowheadColor: '--dg-wire',
  sequenceNumberColor: '--dg-canvas',
  activationBorderColor: '--dg-cyan-stroke',
};

/** Theme variable -> placeholder colour: #a00001, #a00002, ... in THEME_TOKENS order. */
export const PLACEHOLDERS = Object.fromEntries(
  Object.keys(THEME_TOKENS).map((name, index) => [name, `#a000${(index + 1).toString(16).padStart(2, '0')}`]),
);

const TOKEN_OF = new Map(Object.entries(PLACEHOLDERS).map(([name, colour]) => [colour, THEME_TOKENS[name]]));

/** Colours that Mermaid writes itself and no theme variable sets, in its own CSS. */
const CSS_LITERALS = [
  [/#e0e0e0\b/gi, 'var(--dg-slate-bg)'], // state: .alt-composit fill
  [/(\bcolor\s*:\s*)red\b/gi, '$1var(--dg-text)'], // state: .edgeLabel color
  [/#000(?:000)?\b/gi, 'var(--dg-text)'], // flowchart: KaTeX labels
];

/** The family the diagrams are rendered and shown in (src/styles/diagram-font.css). */
export const DIAGRAM_FONT = "'DriveLink Diagram', sans-serif";

export const mermaidOptions = {
  strategy: 'inline-svg',
  css: new URL('../styles/diagram-font.css', import.meta.url),
  mermaidConfig: {
    theme: 'base',
    fontFamily: DIAGRAM_FONT,
    themeVariables: { ...PLACEHOLDERS, fontFamily: DIAGRAM_FONT },
  },
};

/** Replace every placeholder colour in a CSS or attribute value with its token. */
export function swapPlaceholders(text) {
  return text
    .replace(/#a000[0-9a-f]{2}\b/gi, (colour) => {
      const token = TOKEN_OF.get(colour.toLowerCase());
      return token ? `var(${token})` : colour;
    })
    .replace(/rgba?\(\s*160[\s,]+0[\s,]+(\d+)\s*(?:[,/]\s*([\d.]+)(%?)\s*)?\)/gi, (colour, blue, alpha, percent) => {
      const token = TOKEN_OF.get(`#a000${Number(blue).toString(16).padStart(2, '0')}`);
      if (!token) return colour;
      const share = alpha === undefined ? 100 : Number(alpha) * (percent ? 1 : 100);
      return share >= 100 ? `var(${token})` : `color-mix(in srgb, var(${token}) ${share}%, transparent)`;
    });
}

function textOf(node) {
  return node.type === 'text' ? node.value : (node.children ?? []).map(textOf).join('');
}

/** Bind one rendered <svg> to the tokens and make it one image to a screen reader (handbook/D-38). */
export function themeSvg(svg) {
  const visit = (node) => {
    if (node.type !== 'element') return;
    for (const [name, value] of Object.entries(node.properties ?? {})) {
      if (typeof value !== 'string') continue;
      node.properties[name] = swapPlaceholders(value);
      // The async arrowheads of a sequence diagram: stroke="black", which no CSS overrides.
      if ((name === 'stroke' || name === 'fill') && value === 'black') node.properties[name] = 'var(--dg-wire)';
    }
    if (node.tagName === 'style') {
      for (const child of node.children) {
        if (child.type !== 'text') continue;
        child.value = CSS_LITERALS.reduce((css, [from, to]) => css.replace(from, to), swapPlaceholders(child.value));
      }
      return;
    }
    node.children?.forEach(visit);
  };
  // Mermaid defines black drop shadows for looks this theme doesn't use.
  const html = JSON.stringify(svg);
  const unused = (node) => node.tagName === 'filter' && !html.includes(`#${node.properties?.id})`);
  const prune = (node) => {
    if (!node.children) return;
    node.children = node.children.filter((child) => !unused(child));
    node.children.forEach(prune);
  };
  prune(svg);
  visit(svg);
  svg.properties.role = 'img';
  delete svg.properties.ariaRoleDescription;
  return svg;
}

/** Why a fence can't be published, or null. */
export function fenceProblem(source) {
  const lines = source.split('\n').map((line) => line.trim()).filter((line) => line && !line.startsWith('%% '));
  const type = lines[0]?.split(/\s/)[0];
  if (!DIAGRAM_TYPES.includes(type)) {
    return `diagram type ${JSON.stringify(type ?? '')} is not one of ${DIAGRAM_TYPES.join(', ')}`;
  }
  const own = lines.find((line) => /^(classDef|style|linkStyle|rect)\s|^%%\{/.test(line));
  if (own) return `"${own}" sets its own colours or theme; the diagram would not follow the site's themes`;
  for (const key of ['accTitle', 'accDescr']) {
    if (!lines.some((line) => new RegExp(`^${key}\\s*[:{]`).test(line))) return `${key}: is missing`;
  }
  return null;
}

function isFence(node) {
  return node.type === 'element' && node.tagName === 'pre' && node.children?.[0]?.tagName === 'code'
    && [node.children[0].properties?.className].flat().includes('language-mermaid');
}

/** The rehype plugin: ```mermaid fences to themed inline SVG in the site's figure wrapper. */
export default function rehypeThemedMermaid() {
  const transform = rehypeMermaid(mermaidOptions);
  return async (tree, file) => {
    const places = [];
    const collect = (node) => node.children?.forEach((child, index) => {
      if (isFence(child)) places.push({ parent: node, index, source: textOf(child) });
      else collect(child);
    });
    collect(tree);
    if (places.length === 0) return;
    for (const { source } of places) {
      const problem = fenceProblem(source);
      if (problem) file.fail(`Mermaid fence: ${problem}`);
    }
    await transform(tree, file);
    // The renderer replaces each fence in its place, so the positions still hold.
    for (const { parent, index } of places) {
      const svg = themeSvg(parent.children[index]);
      const title = svg.children.find((child) => child.tagName === 'title');
      parent.children[index] = {
        type: 'element',
        tagName: 'figure',
        // not-content: Starlight's text spacing must not reach the labels inside the SVG.
        properties: { className: ['dl-diagram', 'dl-diagram--mermaid', 'not-content'] },
        children: [svg, {
          type: 'element',
          tagName: 'figcaption',
          properties: { className: ['dl-diagram__caption'] },
          children: [{
            type: 'element', tagName: 'strong', properties: {}, children: [{ type: 'text', value: title ? textOf(title) : '' }],
          }],
        }],
      };
    }
  };
}
