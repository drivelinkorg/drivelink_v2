# Handbook reference generator

Run `python tools/handbook/reference.py` from the repository root to
regenerate the [settings](../../docs/settings.md) and
[platforms](../../docs/platforms.md) references. The `gen` check runs
`python tools/handbook/reference.py --check` and the generator tests.

`settings.py` lists the first-party Kconfig files and the targets that use
them. Add a file there and in the Guide workflow path filters when a build
gains a new Kconfig source. The parser preserves declared choices and
conditions. ESP-IDF resolves them when configuring a build.

[The target manifest](target_types.yaml) feeds both references and the
factory tests. Update it with the C++ registration. Keep target properties
in the hardware definitions, image fragments or shared target data used by
the existing consumers.

The generator refreshes the `settings` and `platforms` keys of
`guide/src/data/generated.json`. `tools/guide.py prepare` uses the same
builders when it assembles the full file. `tools/guide.py build` gives Astro a
temporary copy so validation can read the tracked snapshot during a build.
