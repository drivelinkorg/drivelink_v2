// Read-only Figma export of the DriveLink design tokens.
// Run through the Figma MCP `use_figma` tool against the design file
// 49NRHfKe8rOoVlloLLCqLh. It changes nothing in the file.
//
// MODE (the first code line) picks what it returns:
//   'json'         the whole export (about 27 KB). Save it as a file and run
//                  python host/gui/theme/gen_theme.py --import FILE.
//   'hash'         a drift check: {"count", "hash"}, under 100 bytes.
//   'hash:groups'  the same plus one hash per collection, textStyles and
//                  effectStyles.
//   'hash:<group>' one hash per entry of a group, such as 'hash:Color'.
// python host/gui/theme/gen_theme.py --hash [groups|<group>] prints the same
// value for tokens.json, and --compare-hash 'RESULT' names what differs. The
// hashes are SHA-256 over each exported entry as JSON with sorted keys (see
// the gen_theme.py docstring).
const MODE = 'json';

const round = (x) => Math.round(x * 10000) / 10000;
const value = (v) => {
  if (v && typeof v === 'object' && v.type === 'VARIABLE_ALIAS') return { alias: v.id };
  if (v && typeof v === 'object' && 'r' in v) {
    return { r: round(v.r), g: round(v.g), b: round(v.b), a: round('a' in v ? v.a : 1) };
  }
  return v;
};

const collections = await figma.variables.getLocalVariableCollectionsAsync();
const variables = await figma.variables.getLocalVariablesAsync();
const names = Object.fromEntries(variables.map((v) => [v.id, v.name]));
const byCollection = {};
for (const v of variables) (byCollection[v.variableCollectionId] ??= []).push(v);

const out = { file: '49NRHfKe8rOoVlloLLCqLh', collections: [], textStyles: [], effectStyles: [] };
for (const c of collections) {
  const modes = Object.fromEntries(c.modes.map((m) => [m.modeId, m.name]));
  out.collections.push({
    name: c.name,
    modes: c.modes.map((m) => m.name),
    variables: (byCollection[c.id] ?? [])
      .sort((a, b) => a.name.localeCompare(b.name))
      .map((v) => {
        const values = {};
        for (const [modeId, raw] of Object.entries(v.valuesByMode)) {
          const val = value(raw);
          values[modes[modeId]] = val && val.alias ? { alias: names[val.alias] } : val;
        }
        return { name: v.name, type: v.resolvedType, description: v.description, values };
      }),
  });
}

const bound = (style) => Object.fromEntries(
  Object.entries(style.boundVariables ?? {}).map(([k, a]) => [k, names[a.id]]));
for (const s of await figma.getLocalTextStylesAsync()) {
  out.textStyles.push({
    name: s.name, description: s.description, family: s.fontName.family,
    style: s.fontName.style, size: s.fontSize, lineHeight: s.lineHeight,
    letterSpacing: s.letterSpacing, bound: bound(s),
  });
}
for (const s of await figma.getLocalEffectStylesAsync()) {
  out.effectStyles.push({
    name: s.name, description: s.description,
    effects: s.effects.map((e) => ({
      type: e.type, radius: e.radius, spread: e.spread ?? 0,
      offset: e.offset ?? { x: 0, y: 0 }, color: e.color ? value(e.color) : null,
    })),
  });
}
if (MODE === 'json') return out;

// Drift check. Keep in step with hash_report() in gen_theme.py.
const sha256 = (text) => {
  const bytes = [];
  for (const ch of text) {
    const c = ch.codePointAt(0);
    if (c < 0x80) bytes.push(c);
    else if (c < 0x800) bytes.push(0xc0 | (c >> 6), 0x80 | (c & 63));
    else if (c < 0x10000) bytes.push(0xe0 | (c >> 12), 0x80 | ((c >> 6) & 63), 0x80 | (c & 63));
    else bytes.push(0xf0 | (c >> 18), 0x80 | ((c >> 12) & 63), 0x80 | ((c >> 6) & 63), 0x80 | (c & 63));
  }
  const bits = bytes.length * 8;
  bytes.push(0x80);
  while (bytes.length % 64 !== 56) bytes.push(0);
  for (let i = 7; i >= 0; i--) bytes.push(i > 3 ? 0 : (bits >>> (i * 8)) & 255);
  const k = [];
  for (let n = 2; k.length < 64; n++) {
    let prime = true;
    for (let d = 2; d * d <= n; d++) if (n % d === 0) { prime = false; break; }
    if (prime) k.push(((Math.cbrt(n) % 1) * 2 ** 32) >>> 0);
  }
  const h = [0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
    0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19];
  const rot = (x, n) => (x >>> n) | (x << (32 - n));
  for (let i = 0; i < bytes.length; i += 64) {
    const w = [];
    for (let t = 0; t < 64; t++) {
      if (t < 16) {
        const j = i + t * 4;
        w[t] = ((bytes[j] << 24) | (bytes[j + 1] << 16) | (bytes[j + 2] << 8) | bytes[j + 3]) >>> 0;
      } else {
        const s0 = rot(w[t - 15], 7) ^ rot(w[t - 15], 18) ^ (w[t - 15] >>> 3);
        const s1 = rot(w[t - 2], 17) ^ rot(w[t - 2], 19) ^ (w[t - 2] >>> 10);
        w[t] = (w[t - 16] + s0 + w[t - 7] + s1) >>> 0;
      }
    }
    let [a, b, c, d, e, f, g, hh] = h;
    for (let t = 0; t < 64; t++) {
      const t1 = (hh + (rot(e, 6) ^ rot(e, 11) ^ rot(e, 25)) + ((e & f) ^ (~e & g)) + k[t] + w[t]) >>> 0;
      const t2 = ((rot(a, 2) ^ rot(a, 13) ^ rot(a, 22)) + ((a & b) ^ (a & c) ^ (b & c))) >>> 0;
      [hh, g, f, e, d, c, b, a] = [g, f, e, (d + t1) >>> 0, c, b, a, (t1 + t2) >>> 0];
    }
    [a, b, c, d, e, f, g, hh].forEach((x, n) => { h[n] = (h[n] + x) >>> 0; });
  }
  return h.map((x) => x.toString(16).padStart(8, '0')).join('');
};
// JSON with sorted keys and no spaces, as json.dumps(sort_keys=True) in gen_theme.py.
const stable = (v) => {
  if (Array.isArray(v)) return `[${v.map((x) => (x === undefined ? 'null' : stable(x))).join(',')}]`;
  if (v && typeof v === 'object') {
    const keys = Object.keys(v).filter((key) => v[key] !== undefined).sort();
    return `{${keys.map((key) => `${JSON.stringify(key)}:${stable(v[key])}`).join(',')}}`;
  }
  return JSON.stringify(v);
};
const order = (a, b) => (a < b ? -1 : a > b ? 1 : 0);
const digest = (map) => sha256(Object.keys(map).sort(order).map((key) => `${key}\t${map[key]}\n`).join(''));

const groups = {};
for (const c of out.collections) {
  groups[c.name] = { '@modes': sha256(stable(c.modes)) };
  for (const v of c.variables) groups[c.name][v.name] = sha256(stable(v));
}
for (const key of ['textStyles', 'effectStyles']) {
  groups[key] = {};
  for (const s of out[key]) groups[key][s.name] = sha256(stable(s));
}
const groupHashes = {};
let count = 0;
for (const key of Object.keys(groups).sort(order)) {
  groupHashes[key] = digest(groups[key]);
  count += Object.keys(groups[key]).length;
}
const hash = digest(groupHashes).slice(0, 16);
if (MODE === 'hash') return { count, hash };
if (MODE === 'hash:groups') {
  const short = {};
  for (const key of Object.keys(groupHashes)) short[key] = groupHashes[key].slice(0, 8);
  return { count, hash, groups: short };
}
const group = MODE.slice('hash:'.length);
if (!MODE.startsWith('hash:') || !groups[group]) {
  throw new Error(`unknown MODE ${MODE}; groups: ${Object.keys(groups).join(', ')}`);
}
const entries = {};
for (const key of Object.keys(groups[group]).sort(order)) entries[key] = groups[group][key].slice(0, 8);
return { group, count: Object.keys(entries).length, entries };
