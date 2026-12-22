# Handbook reference generator (`tools/handbook/`)

Generates the settings and platform references for agents
([settings.md](../../docs/settings.md), [platforms.md](../../docs/platforms.md))
and for the handbook, from the same sources the builds read.

```bash
python tools/handbook/reference.py            # regenerate; commit the outputs
python tools/handbook/reference.py --check    # exit 1 if an output is stale (the gen check)
python -m unittest discover -s tools/handbook/tests
```

| Output | Holds |
|---|---|
| `docs/settings.md`, `docs/platforms.md` | The agent references |
| The `settings` and `platforms` keys of `guide/src/data/generated.json` | The same data for the handbook |
| The module lists the native and vdev factory tests compare with, the capture-limit header of `core_os` and the STM32H723's platform header | Test expectations and firmware constants |

## Sources, and what to change where

| Source | Change it when |
|---|---|
| `protocol/defs/`, `hwcaps/defs/` | A parameter, MCU or board changes. Edit the definition |
| First-party Kconfig files, listed with the targets that use them in `settings.py` | A build gains a Kconfig source: add it there and in the path filters of `.github/workflows/docs.yml`. The parser keeps declared choices and conditions; ESP-IDF resolves them when configuring a build |
| ESP32-S3 image fragments and shared target data | An image or a platform limit changes. Keep each target property in the source its existing consumers use |
| [target_types.yaml](target_types.yaml) | A target's module types change. Update it with the C++ registration: it feeds both references and the factory tests |

`tools/guide.py prepare` uses the same builders when it assembles the full
`generated.json`. `tools/guide.py build` gives Astro a temporary copy, so
validation can read the tracked snapshot during a build.

| File | Holds |
|---|---|
| `reference.py` | The entry point, the outputs and the stale check |
| `settings.py`, `kconfig.py` | Parameters and build settings; the Kconfig and sdkconfig parser |
| `platforms.py`, `catalog.py` | The platform matrix and target facts; the per-target module lists |
| `markdown.py` | The two pages |
