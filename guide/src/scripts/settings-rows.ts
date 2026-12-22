// One row per setting from the generated `settings` data: device parameters, Kconfig
// options and the ESP32-S3 image options. Pure, for guide/tests/handbook.test.mjs.

export type Layer = 'runtime' | 'boot' | 'build';

export interface SettingRow {
  key: string;
  name: string;
  /** Module type, Kconfig menu or image that has the setting. */
  owner: string;
  group: string;
  layer: Layer;
  type: string;
  range: string;
  default: string;
  flags: string[];
  description: string;
  targets: string[];
  source: { path: string; line?: number };
}

interface Value {
  name: string;
  value: number;
}

interface Parameter {
  name: string;
  type: string;
  unit?: string | null;
  min: unknown;
  max: unknown;
  default?: unknown;
  values: Value[];
  flags: string[];
  description: string;
  moduleType: string;
  itemId: number;
  targets: string[];
  layer: string;
  source: { path: string; line?: number };
}

interface KconfigOption {
  name: string;
  type?: string;
  menu: string[];
  prompt?: string | null;
  default?: unknown;
  range?: unknown[] | null;
  help?: string | null;
  unit?: string | null;
  targets: string[];
  source: { path: string; line?: number };
}

interface ImageOption {
  name: string;
  value: unknown;
  source: { path: string; line?: number };
}

export interface SettingsData {
  parameters: unknown[];
  kconfig: unknown[];
  imageSettings: {
    targets: string[];
    images: { name: string; fragments: string[] }[];
    fragments: Record<string, unknown[]>;
  };
}

export function showValue(value: unknown): string {
  if (value === undefined || value === null || value === '') return '';
  if (value === true) return 'on';
  if (value === false) return 'off';
  return String(value);
}

function showRange(min: unknown, max: unknown): string {
  const low = showValue(min);
  const high = showValue(max);
  if (low && high) return `${low} to ${high}`;
  if (low) return `at least ${low}`;
  return high ? `at most ${high}` : '';
}

const withUnit = (value: string, unit?: string | null) => (value && unit ? `${value} ${unit}` : value);

/** The settings, parameters first, in the order of their definition files. */
export function settingRows(data: SettingsData): SettingRow[] {
  const parameters = (data.parameters as Parameter[]).map((item): SettingRow => ({
    key: `${item.moduleType}/${item.name}`,
    name: item.name,
    owner: item.moduleType,
    group: item.moduleType,
    layer: item.layer as Layer,
    type: item.type,
    range: item.values.length > 0
      ? item.values.map((value) => value.name).join(', ')
      : withUnit(showRange(item.min, item.max), item.unit),
    default: withUnit(showValue(item.default), item.unit),
    flags: item.flags,
    description: item.description,
    targets: item.targets,
    source: item.source,
  }));
  const kconfig = (data.kconfig as KconfigOption[]).map((item): SettingRow => ({
    key: `kconfig/${item.source.path}/${item.name}`,
    name: `CONFIG_${item.name}`,
    owner: item.menu.join(' › ') || 'Kconfig',
    group: 'kconfig',
    layer: 'build',
    type: item.type ?? '',
    range: item.range ? withUnit(showRange(item.range[0], item.range[1]), item.unit) : '',
    default: withUnit(showValue(item.default), item.unit),
    flags: [],
    description: item.prompt ?? '',
    targets: item.targets,
    source: item.source,
  }));
  const images = Object.entries(data.imageSettings.fragments).flatMap(([path, options]) => {
    const users = data.imageSettings.images.filter((image) => image.fragments.includes(path)).map((image) => image.name);
    return (options as ImageOption[]).map((item): SettingRow => ({
      key: `image/${path}/${item.name}`,
      name: item.name,
      owner: users.length === data.imageSettings.images.length ? 'every ESP32-S3 image' : users.join(', '),
      group: 'image',
      layer: 'build',
      type: '',
      range: '',
      default: showValue(item.value),
      flags: [],
      description: '',
      targets: data.imageSettings.targets,
      source: item.source,
    }));
  });
  return [...parameters, ...kconfig, ...images];
}
