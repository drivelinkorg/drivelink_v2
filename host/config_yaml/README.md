# DriveLink configuration files

The superbuild target `drivelink_config_yaml` reads and writes declarative
device configuration, generates editor schemas and loads the planning
catalogue. The API accepts text and values in memory; the caller owns device
communication and file access, except for the catalogue loader.

The host superbuild fetches a SHA256-pinned static rapidyaml bundle. Colcon
continues to build `libdrivelink` independently of this target.

## Configuration files

Include `drivelink/config_yaml.hpp`.

| Function | Result |
|---|---|
| `parseConfigYaml(text)` | A `DeviceConfig` from one YAML 1.2 mapping or a JSON object, or a configuration issue with a path and a source position when available |
| `parsePlanningConfigYaml(text)` | The same configuration and optional `planning.board` and `planning.aux_boards` declarations. Emitting its `DeviceConfig` writes ordinary configuration |
| `emitConfigYaml(config, schema_uri)` | Canonical YAML with flat parameter keys and an optional first-line `yaml-language-server` schema comment |
| `emitConfigJson(config)` | The structured configuration as JSON text |
| `emitConfigSchema(snapshot, patch)` | A JSON Schema draft 2020-12 document tied to the snapshot's descriptor hash |

**Reading**

- Nested parameter maps flatten to descriptor names such as `vel.kp`. The reader
  reports duplicate keys and flattened name collisions.
- Quoted scalars stay strings unless an explicit YAML 1.2 core tag supplies
  their type.
- Empty sections stay distinct from omitted sections.
- Use `validateConfig` or `planConfig` to check descriptors and apply the full
  or patch rules after parsing.
- Anchors and acyclic aliases can share scalars and mappings. Unknown tags and
  YAML 1.1 merge keys produce input errors.
- **Limits.** Files can nest up to 64 levels below the root. When aliases are
  present, the expanded document may visit at most 65,536 scalar or container
  slots and carry at most 8 MiB of scalar text.

**Editor schema**

- It describes the canonical flat form and the type of each parameter.
  Regenerate it when the descriptor hash changes.
- An optional `device.id` is 1 to 16 bytes encoded as pairs of lowercase hex
  digits. ESP32-S3 exports use 12 digits and STM32H723 exports use 24.
- Run config validation for exact integer input syntax, UTF-8 byte limits, pin
  conflicts and wiring across entries.

## Planning catalogue

`drivelink/planning_data.hpp` reads the versioned JSON catalogue into
`PlanningCatalogue`. Use `parsePlanningCatalogue` with text or
`loadPlanningCatalogue` with the application's absolute executable path.

- **Location.** The loader uses `planning.json` next to the executable in
  development and on Windows. A Linux installation can also use
  `share/drivelink-cli/planning.json` under its prefix. An explicit file path
  takes precedence.
- **Errors** identify the selected file and the invalid field when available.
- **Versions.** Catalogue v2 includes required and optional pin rules,
  conditional SPI chip-select slots, the drive setting of each output pin and
  aux link role, and the clock signal of an SPI bus. The loader can still read v1 for metadata.
  To use a v1 override with the allocation SDK, regenerate it with the current
  definitions and generator.
- **Trust.** Use catalogue files generated from trusted definitions.
  Compatibility hashes identify the definitions used by a firmware build; they
  do not authenticate the file itself.

See [protocol definitions](../../docs/protocol/definitions.md) for generation
instructions.

## Tests

The CTests `host-unit`, `host-config-cli` and `host-planning` cover this target;
see [host/test](../test/README.md).
