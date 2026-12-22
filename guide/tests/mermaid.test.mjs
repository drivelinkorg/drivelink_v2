// The build-time Mermaid renderer (handbook/D-37): rehype-mermaid's inline-svg strategy
// in Playwright's Chromium. Run by guide/tests/test_build.py when Chromium is installed
// (python tools/dev.py guide setup); the guide check requires it.
//
// It proves what the handbook's diagrams rely on (guide/src/markdown/mermaid.mjs):
// - each fence becomes an inline <svg> with a <title> and a <desc> from accTitle and
//   accDescr, and the theming makes it role="img" (handbook/D-38);
// - rendered with the placeholder colours, nothing else is painted, and after the swap
//   every painted colour is a --dg-* token that both themes define;
// - how long rendering takes, and that Chromium measured the labels in the shipped font.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import test from 'node:test';

import { toHtml } from 'hast-util-to-html';
import { chromium } from 'playwright';
import rehypeMermaid from 'rehype-mermaid';

import rehypeThemedMermaid, {
  DIAGRAM_FONT, DIAGRAM_TYPES, PLACEHOLDERS, THEME_TOKENS, fenceProblem, mermaidOptions, swapPlaceholders,
} from '../src/markdown/mermaid.mjs';

export const FIXTURES = {
  flowchart: `flowchart LR
  accTitle: Command path
  accDescr: A command travels from the host over the link to the firmware.
  host[Host] -->|frame| link{Link}
  link --> fw([Firmware])
  link -. retry .-> host
  subgraph device [Device]
    fw
  end`,
  sequence: `sequenceDiagram
  accTitle: Save handshake
  accDescr: The host asks the device to save, and the device answers once the settings are stored.
  autonumber
  participant H as Host
  participant D as Device
  H->>+D: SAVE
  Note right of D: Writes the next generation
  D-->>-H: OK
  loop Status
    D-)H: status frame
  end`,
  state: `stateDiagram-v2
  accTitle: Arming
  accDescr: The device starts disarmed, arms on request and returns to disarmed on a fault.
  [*] --> Disarmed
  Disarmed --> Armed: arm
  Armed --> Disarmed: disarm
  state Armed {
    [*] --> Idle
    Idle --> Running: command
  }
  Armed --> Fault: fault
  Fault --> Disarmed: clear
  note right of Fault: Latched until cleared`,
  class: `classDiagram
  accTitle: Module parts
  accDescr: A module has parameters and signals and runs in one loop.
  class Module {
    +String type
    +start() bool
  }
  class Loop {
    <<interface>>
    +tick()
  }
  Module "1" --> "*" Param : owns
  Module ..|> Loop
  Module o-- Signal`,
};

// Colours that no theme variable sets: literals in Mermaid's own CSS, and colour
// attributes that no CSS rule overrides, so Chromium paints them. themeSvg() replaces them
// besides the placeholders. Attributes that
// Mermaid's CSS overrides (the sequence diagram's default #eaeaea, #666, #999, #EDF2AE)
// are never painted and not listed.
export const HARDCODED = {
  '#000000': 'flowchart: .node .katex path fill and stroke (KaTeX labels only)',
  '#e0e0e0': 'state: .stateGroup .alt-composit fill',
  red: 'state: .statediagram .edgeLabel color',
  black: 'sequence: stroke attribute of the -stickTopArrowHead and -stickBottomArrowHead marker paths (async arrows)',
};

const KEYWORDS = new Set(['none', 'transparent', 'currentcolor', 'inherit', 'initial', 'unset', 'revert',
  'context-fill', 'context-stroke']);
const COLOUR_PROPERTIES = ['fill', 'stroke', 'color', 'stop-color', 'flood-color', 'lighting-color',
  'background-color', 'background', 'border-color', 'outline-color'];
// hast property names of the colour attributes on SVG elements.
const COLOUR_ATTRIBUTES = { fill: 'fill', stroke: 'stroke', color: 'color', stopColor: 'stop-color',
  floodColor: 'flood-color', lightingColor: 'lighting-color' };
const DECLARATION = new RegExp(`(?<![\\w/-])(${COLOUR_PROPERTIES.join('|')})\\s*:\\s*([^;{}]+)`, 'gi');

/** Split a CSS value into top-level tokens (parentheses kept together). */
function tokens(value) {
  const out = [];
  let depth = 0;
  let current = '';
  for (const char of value) {
    if (char === '(') depth += 1;
    if (char === ')') depth -= 1;
    if (depth === 0 && /[\s,]/.test(char)) {
      if (current) out.push(current);
      current = '';
    } else {
      current += char;
    }
  }
  if (current) out.push(current);
  return out;
}

function hslToRgb(h, s, l) {
  const k = (n) => (n + h / 30) % 12;
  const a = s * Math.min(l, 1 - l);
  const f = (n) => l - a * Math.max(-1, Math.min(k(n) - 3, Math.min(9 - k(n), 1)));
  return [f(0), f(8), f(4)].map((x) => Math.round(x * 255));
}

/**
 * A colour token as { key, rgb, alpha }: key is a lower-case hex (#rrggbb), a colour name
 * or the function as written; rgb is null when it isn't a plain colour.
 */
export function parseColour(token) {
  const text = token.trim().toLowerCase();
  let match = /^#([0-9a-f]{3,8})$/.exec(text);
  if (match) {
    let hex = match[1];
    if (hex.length === 3 || hex.length === 4) hex = [...hex].map((c) => c + c).join('');
    const rgb = [0, 2, 4].map((i) => parseInt(hex.slice(i, i + 2), 16));
    const alpha = hex.length === 8 ? parseInt(hex.slice(6, 8), 16) / 255 : 1;
    return { key: '#' + hex.slice(0, 6), rgb, alpha };
  }
  match = /^(rgba?|hsla?)\((.*)\)$/.exec(text);
  if (match) {
    const parts = match[2].split(/[\s,/]+/).filter(Boolean);
    const number = (part, scale) => (part.endsWith('%') ? (parseFloat(part) / 100) * scale : parseFloat(part));
    const alpha = parts.length > 3 ? number(parts[3], 1) : 1;
    let rgb;
    if (match[1].startsWith('rgb')) {
      rgb = parts.slice(0, 3).map((part) => Math.round(number(part, 255)));
    } else {
      rgb = hslToRgb(parseFloat(parts[0]), number(parts[1], 1), number(parts[2], 1));
    }
    const key = '#' + rgb.map((x) => x.toString(16).padStart(2, '0')).join('');
    return { key, rgb, alpha };
  }
  return { key: text, rgb: null, alpha: 1 };
}

function property(node, name) {
  const value = node.properties?.[name];
  return Array.isArray(value) ? value.join(' ') : value;
}

function textOf(node) {
  if (node.type === 'text') return node.value;
  return (node.children ?? []).map(textOf).join('');
}

function* walk(node, path = []) {
  yield [node, path];
  for (const child of node.children ?? []) {
    yield* walk(child, [...path, node]);
  }
}

/**
 * Every colour in an SVG's attributes, inline styles and <style> sheets, with where it is.
 * A colour attribute counts only where Chromium paints it: `overridden` holds the
 * `<index> <attribute>` pairs (index from markAttributes) that a CSS rule replaces.
 */
export function colours(svg, overridden = new Set()) {
  const found = [];
  const fromCss = (css, where) => {
    for (const [, name, declared] of css.matchAll(DECLARATION)) {
      // Mermaid's minified CSS writes `fill:#a0000a!important`, with no space.
      const value = declared.replace(/!\s*important\s*$/i, '');
      for (const token of tokens(value)) {
        if (KEYWORDS.has(token.toLowerCase()) || /^url\(/i.test(token) || /^var\(/i.test(token)) continue;
        if (/^[\d.]+(px|em|%)?$/.test(token)) continue; // a width inside a `background` shorthand
        found.push({ ...parseColour(token), token, where: `${where} ${name.toLowerCase()}` });
      }
    }
  };
  for (const [node] of walk(svg)) {
    if (node.type !== 'element') continue;
    if (node.tagName === 'style') {
      // Report the selector before each declaration.
      for (const rule of textOf(node).split('}')) {
        const [selector, body] = rule.split('{').length > 1 ? [rule.slice(0, rule.lastIndexOf('{')), rule.slice(rule.lastIndexOf('{') + 1)] : ['', rule];
        fromCss(body, `<style> ${selector.trim().slice(-60)}`);
      }
      continue;
    }
    for (const [name, cssName] of Object.entries(COLOUR_ATTRIBUTES)) {
      const value = property(node, name);
      if (value && !overridden.has(`${property(node, 'dataColourCheck')} ${cssName}`)) {
        fromCss(`${cssName}: ${value}`, `<${node.tagName}> attribute`);
      }
    }
    const style = property(node, 'style');
    if (style) fromCss(style, `<${node.tagName}> style`);
  }
  return found;
}

/** Number each element with a colour attribute (data-colour-check) so the browser can find it. */
export function markAttributes(svg) {
  let count = 0;
  for (const [node] of walk(svg)) {
    if (node.type === 'element' && Object.keys(COLOUR_ATTRIBUTES).some((name) => property(node, name))) {
      node.properties.dataColourCheck = String(count);
      count += 1;
    }
  }
  return count;
}

/**
 * The `<index> <attribute>` pairs whose colour attribute a CSS rule overrides in Chromium:
 * the computed value differs from the attribute's own colour. Marks the SVGs first.
 */
export async function overriddenAttributes(svgs) {
  for (const svg of svgs) markAttributes(svg);
  const browser = await chromium.launch();
  try {
    const page = await browser.newPage();
    await page.setContent(`<!doctype html><html><body>${svgs.map((svg) => toHtml(svg)).join('')}</body></html>`);
    return new Set(await page.evaluate((names) => {
      const probe = document.createElement('span');
      document.body.append(probe);
      const rgb = (value) => {
        probe.style.color = '';
        probe.style.color = value;
        return getComputedStyle(probe).color;
      };
      const out = [];
      for (const element of document.querySelectorAll('[data-colour-check]')) {
        const style = getComputedStyle(element);
        for (const name of names) {
          const value = element.getAttribute(name);
          if (value && rgb(value) !== style.getPropertyValue(name)) {
            out.push(`${element.getAttribute('data-colour-check')} ${name}`);
          }
        }
      }
      return out;
    }, Object.values(COLOUR_ATTRIBUTES)));
  } finally {
    await browser.close();
  }
}

/** Render `diagrams` (name -> Mermaid text) through a rehype plugin; name -> the node it leaves. */
export async function render(diagrams, options = {}, plugin = () => rehypeMermaid({ strategy: 'inline-svg', ...options })) {
  const names = Object.keys(diagrams);
  const tree = {
    type: 'root',
    children: names.map((name) => ({
      type: 'element',
      tagName: 'pre',
      properties: {},
      children: [{
        type: 'element',
        tagName: 'code',
        properties: { className: ['language-mermaid'] },
        children: [{ type: 'text', value: diagrams[name] }],
      }],
    })),
  };
  const file = {
    message(reason) {
      return reason instanceof Error ? reason : new Error(String(reason));
    },
    fail(reason) {
      throw new Error(reason);
    },
  };
  await plugin()(tree, file);
  return Object.fromEntries(names.map((name, index) => [name, tree.children[index]]));
}

function accessibleText(svg, attribute, tagName) {
  const ids = (property(svg, attribute) ?? '').split(/\s+/).filter(Boolean);
  const texts = [];
  for (const [node] of walk(svg)) {
    if (node.type === 'element' && node.tagName === tagName && ids.includes(property(node, 'id'))) {
      texts.push(textOf(node));
    }
  }
  return texts.join(' ');
}

function accValue(diagram, key) {
  return new RegExp(`^\\s*${key}:\\s*(.+)$`, 'm').exec(diagram)[1].trim();
}

/** Theme variables whose computed value is `key`, for the failure message. */
async function variablesWith(key, themeVariables) {
  try {
    const { default: mermaid } = await import('mermaid');
    mermaid.initialize({ theme: 'base', themeVariables });
    const computed = mermaid.mermaidAPI.getConfig().themeVariables;
    return Object.entries(computed)
      .filter(([, value]) => typeof value === 'string' && parseColour(value).key === key)
      .map(([name]) => name);
  } catch {
    return [];
  }
}

/** The width of `text` in the diagram font at 16 px, and the fonts Chromium drew it with. */
async function measureLabel(text) {
  const browser = await chromium.launch();
  try {
    const page = await browser.newPage();
    // A file: page, as the renderer's, so the font file loads the same way.
    await page.goto(new URL('../node_modules/mermaid-isomorphic/index.html', import.meta.url).href);
    await page.addStyleTag({ url: mermaidOptions.css.href });
    const width = await page.evaluate(async ([label, family]) => {
      await Promise.all(Array.from(document.fonts, (font) => font.load()));
      const span = document.createElement('span');
      span.id = 'sample';
      span.style.cssText = `font: 16px ${family}; white-space: nowrap`;
      span.textContent = label;
      document.body.append(span);
      return span.getBoundingClientRect().width;
    }, [text, DIAGRAM_FONT]);
    const cdp = await page.context().newCDPSession(page);
    await cdp.send('DOM.enable');
    await cdp.send('CSS.enable');
    const { root } = await cdp.send('DOM.getDocument');
    const { nodeId } = await cdp.send('DOM.querySelector', { nodeId: root.nodeId, selector: '#sample' });
    const { fonts } = await cdp.send('CSS.getPlatformFontsForNode', { nodeId });
    return { width, fonts: fonts.map((font) => font.familyName) };
  } finally {
    await browser.close();
  }
}

test('colour parsing and collection', () => {
  assert.deepEqual(parseColour('#A00001'), { key: '#a00001', rgb: [160, 0, 1], alpha: 1 });
  assert.equal(parseColour('#000').key, '#000000');
  assert.deepEqual(parseColour('rgba(160, 0, 4, 0.5)'), { key: '#a00004', rgb: [160, 0, 4], alpha: 0.5 });
  assert.equal(parseColour('rgb(0 0 0 / 0.4)').alpha, 0.4);
  assert.equal(parseColour('hsl(0, 100%, 50%)').key, '#ff0000');
  assert.equal(parseColour('Red').key, 'red');
  const svg = {
    type: 'element', tagName: 'svg', properties: { fill: '#a00001' }, children: [
      { type: 'element', tagName: 'style', properties: {}, children: [{ type: 'text',
        value: '#m .a{fill:#a00002;stroke:none;}#m .b{//stroke:#decc93;color:red;filter:drop-shadow(1px 2px rgba(1,2,3,1));}'
          + '#m .c{fill:#a00004!important;stroke:transparent!important}' }] },
      { type: 'element', tagName: 'path', properties: { style: 'stroke: rgba(160,0,3,0.5) !important', fill: 'url(#m-arrow)' }, children: [] },
      { type: 'element', tagName: 'rect', properties: { fill: '#eaeaea', stroke: 'black' }, children: [] },
    ],
  };
  assert.deepEqual(colours(svg).map((c) => [c.key, c.alpha]),
    [['#a00001', 1], ['#a00002', 1], ['red', 1], ['#a00004', 1], ['#a00003', 0.5], ['#eaeaea', 1], ['black', 1]]);
  // Only the elements with a colour attribute are numbered; an overridden attribute drops out.
  assert.equal(markAttributes(svg), 3);
  assert.equal(svg.children[2].properties.dataColourCheck, '2');
  assert.match(toHtml(svg.children[2]), /data-colour-check="2"/);
  assert.deepEqual(colours(svg, new Set(['2 fill', '0 fill'])).map((c) => c.key),
    ['#a00002', 'red', '#a00004', '#a00003', 'black']);
});

test('fences render to inline SVG with a title and a description', async () => {
  const start = performance.now();
  const svgs = await render(FIXTURES);
  const fixtures = performance.now() - start;

  for (const [name, svg] of Object.entries(svgs)) {
    assert.equal(svg.type, 'element', name);
    assert.equal(svg.tagName, 'svg', name);
    assert.equal(property(svg, 'role'), 'graphics-document document', `${name}: Mermaid's role`);
    assert.equal(accessibleText(svg, 'ariaLabelledBy', 'title'), accValue(FIXTURES[name], 'accTitle'), `${name} <title>`);
    assert.equal(accessibleText(svg, 'ariaDescribedBy', 'desc'), accValue(FIXTURES[name], 'accDescr'), `${name} <desc>`);
  }

  // Ten copies of each fixture in one render, as one build renders a page's diagrams.
  const many = {};
  for (let copy = 0; copy < 10; copy += 1) {
    for (const [name, text] of Object.entries(FIXTURES)) many[`${name}-${copy}`] = text;
  }
  const manyStart = performance.now();
  await render(many);
  const manyTime = performance.now() - manyStart;
  const count = Object.keys(many).length;
  const perDiagram = Math.max(0, (manyTime - fixtures) / (count - Object.keys(FIXTURES).length));
  console.log(`mermaid: ${Object.keys(FIXTURES).length} fixtures in ${fixtures.toFixed(0)} ms (browser start included)`);
  console.log(`mermaid: ${count} diagrams in ${manyTime.toFixed(0)} ms, about ${perDiagram.toFixed(0)} ms per diagram, `
    + `${((perDiagram * 150) / 1000).toFixed(1)} s for 150`);
});

test('the placeholder theme paints only placeholders and the listed literals', async () => {
  const keys = new Set(Object.values(PLACEHOLDERS));
  const svgs = await render(FIXTURES, mermaidOptions);
  // Colour attributes that Mermaid's own CSS replaces are never painted.
  const overridden = await overriddenAttributes(Object.values(svgs));

  const unexpected = [];
  const seen = new Set();
  for (const [name, svg] of Object.entries(svgs)) {
    for (const colour of colours(svg, overridden)) {
      seen.add(colour.key);
      if (!keys.has(colour.key) && !(colour.key in HARDCODED)) unexpected.push({ name, ...colour });
    }
  }
  const lines = [];
  for (const colour of unexpected) {
    const derivedFrom = await variablesWith(colour.key, PLACEHOLDERS);
    lines.push(`${colour.name}: ${colour.token} at ${colour.where}`
      + (derivedFrom.length ? ` (theme 'base' derives ${derivedFrom.join(', ')} to it)` : ' (not a theme variable)'));
  }
  assert.deepEqual(lines, [],
    'colours that are no placeholder: add the variable to THEME_TOKENS, or replace the literal in themeSvg() and list it in HARDCODED');
  assert.deepEqual(Object.keys(HARDCODED).filter((key) => !seen.has(key)), [], 'HARDCODED entries that no fixture uses');

  // The renderer measured the labels in the shipped font: the flowchart's Firmware label
  // box is as wide as that word in it.
  const { width, fonts } = await measureLabel('Firmware');
  assert.deepEqual(fonts.filter((font) => !/inter/i.test(font)), [], 'the diagram font did not load');
  const boxes = [...walk(svgs.flowchart)].map(([node]) => node)
    .filter((node) => node.tagName === 'foreignObject' && textOf(node).trim() === 'Firmware');
  assert.equal(boxes.length, 1);
  assert.ok(Math.abs(Number(property(boxes[0], 'width')) - width) < 1,
    `label box ${property(boxes[0], 'width')} px, text ${width} px`);
});

test('the themed plugin leaves figures that follow the site tokens', async () => {
  const css = readFileSync(new URL('../src/styles/custom.css', import.meta.url), 'utf-8');
  const [dark, light] = css.split(":root[data-theme='light']");
  for (const token of Object.values(THEME_TOKENS)) {
    assert.ok(dark.includes(`${token}:`) && light.includes(`${token}:`), `${token} is defined for both themes`);
  }

  const figures = await render(FIXTURES, {}, rehypeThemedMermaid);
  const svgs = Object.values(figures).map((figure) => figure.children[0]);
  const overridden = await overriddenAttributes(svgs);
  for (const [name, figure] of Object.entries(figures)) {
    const [svg, caption] = figure.children;
    assert.equal(figure.tagName, 'figure', name);
    assert.equal(svg.tagName, 'svg', name);
    assert.equal(property(svg, 'role'), 'img', name);
    assert.equal(property(svg, 'ariaRoleDescription'), undefined, name);
    assert.equal(textOf(caption), accValue(FIXTURES[name], 'accTitle'), name);
    assert.doesNotMatch(toHtml(figure), /#a000[0-9a-f]{2}|rgba?\(160, 0,/i, `${name}: a placeholder is left`);
    // var() references aside, no colour is painted.
    assert.deepEqual(colours(svg, overridden).filter((colour) => !/^color-mix\(/i.test(colour.token))
      .map((colour) => `${colour.token} at ${colour.where}`), [], name);
  }
});

test('placeholders swap in every notation', () => {
  assert.equal(swapPlaceholders('fill:#a00001;stroke:#A00003!important'),
    'fill:var(--dg-cyan-bg);stroke:var(--dg-cyan-stroke)!important');
  assert.equal(swapPlaceholders('rgb(160, 0, 11)'), 'var(--dg-text)');
  assert.equal(swapPlaceholders('rgba(160, 0, 4, 0.5)'), 'color-mix(in srgb, var(--dg-slate-bg) 50%, transparent)');
  assert.equal(swapPlaceholders('#a000ff rgb(161, 0, 1) #abcdef'), '#a000ff rgb(161, 0, 1) #abcdef');
  assert.equal(new Set(Object.values(PLACEHOLDERS)).size, Object.keys(THEME_TOKENS).length);
});

test('a fence that cannot follow the rules is refused', () => {
  for (const [name, text] of Object.entries(FIXTURES)) assert.equal(fenceProblem(text), null, name);
  assert.deepEqual(DIAGRAM_TYPES, Object.values(FIXTURES).map((text) => text.split(/\s/)[0]));
  const flow = 'flowchart LR\n  accTitle: T\n  accDescr: D\n  a --> b\n';
  assert.equal(fenceProblem(flow), null);
  assert.match(fenceProblem('pie\n  accTitle: T\n  accDescr: D'), /diagram type "pie"/);
  assert.match(fenceProblem(`${flow}  classDef hot fill:#f00`), /sets its own colours/);
  assert.match(fenceProblem(`${flow}  style a fill:red`), /sets its own colours/);
  assert.match(fenceProblem(`%%{init: {}}%%\n${flow}`), /diagram type|own colours/);
  assert.match(fenceProblem('flowchart LR\n  accDescr: D\n  a --> b'), /accTitle: is missing/);
  assert.match(fenceProblem('flowchart LR\n  accTitle: T\n  a --> b'), /accDescr: is missing/);
});
