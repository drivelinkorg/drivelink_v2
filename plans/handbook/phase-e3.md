# Engineering Handbook — Phase E3 plan

Generate the settings and platform references for contributors and integrators.
The agent Markdown and handbook data use the same models. E0 is the only
dependency. E4 and E5 can use the generated sections when they build the
handbook tooling and components.

## Inputs and decisions

- The seven first-party Kconfig files declare 34 settings. They cover integer,
  boolean and string settings, menus, prompt and help text, defaults, ranges,
  and one selection of a FreeRTOS symbol. The aux S3 file also declares the
  SPI/I²C board choice and two `depends on` conditions. A small parser records
  these declarations and rejects unsupported syntax with a source location.
- The two physical targets pass `module_catalog::kModuleTypes` to core startup.
  Both currently register the same 16 factories. Vdev registers 12 factories
  for either simulated main-board profile. A YAML manifest describes these
  lists for the generators and tests. Production registration stays in C++.
- Platform facts that are C++ literals move into shared data. Reuse hwcaps
  topology, ESP32-S3 image fragments and H723 memory-map generation. The H723
  CPU frequency remains derived from its clock plan and is checked against the
  reference value at compile time.
- A dedicated handbook generator shares its builders with
  `tools/guide.py prepare`. It owns the `settings` and `platforms` sections in
  `generated.json`. It can check or refresh them independently of release and
  asset staging.

## Steps

1. Model system, loop and module params from the validated protocol
   definitions. Parse first-party Kconfig and ESP32-S3 image fragments using
   `tools/s3_images.py` for image names and fragment order. Test conditional
   aux settings, the board choice, defaults, explicit unsets and bad syntax.
2. Add a target type manifest with one list for both physical targets and one
   for vdev. Validate entries against the protocol definitions. Use generated
   test expectations to compare the physical factory order in the native
   catalog test and vdev's advertised types in the host integration test for
   both profiles.
3. Model platform capabilities from hwcaps, the image settings and target
   inputs. Publish platform-specific limits with their scope and source.
   Use the shared H723 memory map for the capture ring budget and shared
   constants for facts currently declared only in C++. Preserve the existing
   values and compare compiled settings and memory placement with the baseline.
4. Generate `docs/settings.md`, `docs/platforms.md` and both JSON sections.
   Reuse the generator driver for owned files. Verify that a stale check
   fails without writing and that regeneration preserves unrelated JSON
   fields. Index both docs and document the generation and module workflow.
5. Add reference generation and tests to the `gen` check. Track generator
   inputs in the checks that consume them and exercise affected selection.

## Gate

Run the changed `gen` check once on Windows. Run affected validation before
pushing, including the relevant native, host, firmware and docs checks. Build
the Guide through its normal check. Record local evidence and the CI jobs in
the PR. Use the standard affected amd64 gate.

Compare the affected firmware against the same base and configuration.
Matching settings, symbols, registration and memory placement establish that
the move to shared data preserves device behavior. If parity cannot be
established or behavior changes, use the affected board's pinless bare-board
conformance under the bench rules and restore its configuration.

## Exit criteria

- Markdown and JSON describe the same settings and platforms.
- Both physical targets and both vdev profiles agree with the manifest.
- Stale outputs fail the check. Guide preparation uses the same builders.
- The PR records firmware parity or the applicable bare-board evidence.

Size estimate is 2,000–3,000 changed lines excluding generated files.
