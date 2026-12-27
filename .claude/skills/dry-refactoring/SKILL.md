---
name: dry-refactoring
description: Guided workflow to eliminate copy-paste duplication detected by jscpd. Refactor exact, renamed and near-miss clones using extract function, parameterize, module, constant, or base class strategies, starting from the hotspots the summary ranks.
---

# dry-refactoring

> Copied from [kucherenko/jscpd](https://github.com/kucherenko/jscpd) at tag `v5.4.4`,
> `skills/dry-refactoring/SKILL.md`, under the MIT licence in `LICENSE` beside this file.
> Changed for DriveLink (code_duplication/D-24):
> - Commands run `python tools/dup.py jscpd -- ...` in place of the upstream npx command; the renamed pass is gone from the prerequisites (the config's `ignoreIdentifiers` reports renamed copies in every run) and a `--ignore-literals` pass takes its place.
> - Added "In this repo": the config, the gate and baseline, acting only when CI flags a copy or the task asks (code_duplication/D-12), and the reduction rules of design §11 and code_duplication/D-17 (behaviour kept, asking before a wire, safety-rule, timing or memory change, no shims, no hand-edited generated outputs, the baseline updated in the same PR).
> - Workflow step 8 and "Always ensure" check the gate and refresh the baseline; the tips on gating and `--baseline` point at `python tools/dup.py gate` and `tools/dup/baseline.yaml`.
> Update it from the same path when the jscpd pin in `tools/requirements-dev.txt` moves.

Guided workflow to eliminate copy-paste duplication in source code. Use after running [jscpd](../jscpd/SKILL.md) to detect clones.

## In this repo

- Run jscpd as `python tools/dup.py jscpd -- ARGS`, never through npx or a bare `jscpd`. It finds the pinned jscpd 5.4.4 and adds the repo's settings, `tools/dup/jscpd.json` (formats, ignored vendored and generated code, 50 tokens, 5 lines, `ignoreIdentifiers: consistent`, json and sarif reporters), unless ARGS give `--config`. Leave those settings alone on the command line, so what you see matches the gate; pass `--reporters` for other output and a path for a narrower scan. Write reports under `build/` (ignored by Git).
- The repo's own duplication check is `python tools/dup.py gate` against `tools/dup/baseline.yaml` (exact and renamed copies); `nightly` and `deep` add near-miss and semantic copies as reports only ([tools/dup/README.md](../../../tools/dup/README.md), [design](../../../plans/code_duplication/design.md)). Use none of jscpd's own gating (`--threshold`, `--fail-on-new-clones`, `--baseline`).
- During a task, act on duplication only when CI flags it (a failing gate, a finding on your own PR) or the task asks for a reduction (code_duplication/D-12). Otherwise report what you found and leave the code as it is.
- An `--ignore` on the command line replaces the config's whole ignore list (checked with jscpd 5.4.4), so vendored and generated code comes back unless you repeat its entries. Narrow a scan with a path or `--pattern` instead.
- A change that removes duplication follows the reduction rules ([design §11](../../../plans/code_duplication/design.md#11-reductions-d-16-d-17), code_duplication/D-17): keep behaviour; ask the user before any change to the wire protocol, a safety rule, hot-path timing or board memory; move the shared part to the narrowest common home (a helper in the component, a shared component, `protocol/`, a test support library); move every caller and delete the copies in the same PR, with no shims or forwarding wrappers; never hand-edit generated outputs (change the generator's input and regenerate).
- Shrink the baseline in the same PR. Run `python tools/dup.py update` after a known copy is edited, renamed or removed. Use `python tools/dup.py accept FILE:LINE --category ... --reason ...` for new or grown copies. For known copies you keep, edit the category, reason and required category fields. Run `python tools/validate.py quick` before pushing.

## Prerequisites

First, run jscpd to identify duplications:

```bash
python tools/dup.py jscpd -- --reporters ai <path>
```

In codebases that mix related formats (e.g. JavaScript and TypeScript), add `--cross-formats` so clones spanning both are detected too:

```bash
python tools/dup.py jscpd -- --reporters ai --cross-formats "js-ts" <path>
```

On larger codebases, add `--summary` to get a refactoring-hotspot overview alongside the clone list — top files and folders with a `dup%` column showing how much of each file is duplicated:

```bash
python tools/dup.py jscpd -- --reporters ai --summary <path>
```

jscpd's default scan reports only **exact** copies, and those are the ones to refactor first: an exact clone is almost always a real copy-paste. This repo's config also reports **renamed** copies in every run, because its gate covers them. Two more passes find copies that were edited after pasting. They are **noisier**: they ignore names, values or a few statements on purpose, so they also surface blocks that merely look alike (models and DTOs, config tables, test setup, generated code, shared idioms). Run them only after the exact clones are dealt with, one family at a time, with tight settings, and treat what they report as leads to read rather than defects to fix:

```bash
# Type-2: renamed copies (other variable names) are in every run with the repo's config, reported as "(renamed)".
# Add --ignore-literals for copies whose constants differ too.
python tools/dup.py jscpd -- --reporters ai --ignore-literals <path>

# Type-3: near-miss copies (one or two edited lines, or JS/TS/Python functions with the same structure),
# reported as "[~0.91 gap]" and "[~0.85 ast]". Widen only if the tight run finds nothing.
python tools/dup.py jscpd -- --reporters ai --max-gap-lines 1 --similarity <path>
```

See the **[jscpd](../jscpd/SKILL.md)** skill for full option reference, including cross-format group syntax, the clone-kind suffixes and how to read the summary.

## Workflow

1. Run jscpd with `--reporters ai` on the target path (add `--summary` on larger codebases to pick a starting point: files with high `dup%` and high token counts pay off most)
2. Parse each clone line to identify the two duplicated locations (file + line range) and its kind: no suffix is an exact copy, `(renamed)` differs only in names or values, `[~N gap]` has a few edited lines in the middle, `[~N ast]` is a function pair with the same structure
3. Read both code fragments from the source files
4. Understand what the duplicated code does, and for renamed and similar clones list exactly what differs between the two sides
5. **Triage renamed and similar clones before touching them.** Skip the pair, and say so, when any of these holds: the two sides do different things despite the same shape (a `switch` over different enums, two reducers with unrelated semantics); the sameness is intentional boilerplate (models, DTOs, config, route tables, test fixtures); the code is generated; a shared abstraction would need a vague name like `processData`; or the pair is under about 10 lines. Only a pair that would let you delete code and give the extraction a precise name goes on to the next step
6. Design a refactoring: extract a shared function, class, module, or constant; the kind decides the strategy (below)
7. Apply the refactoring — update both locations and all other usages
8. Re-run jscpd **with the same flags** to confirm the clone is eliminated and the `dup%` of the touched files went down; with the repo's config a `(renamed)` clone shows in every run. Then check that `python tools/dup.py gate` reports the old copy as stale, and refresh the baseline with `python tools/dup.py update`
9. Repeat for remaining clones, highest-impact first: exact clones, then renamed, then similar. Report the skipped candidates separately from the refactored ones, with the reason, so nobody mistakes a normalized run's count for real duplication

## Refactoring Strategies

**Extract function** — when the duplicate is a block of logic:
```ts
// Before: same block in two places
// After: shared function called from both places
```

**Extract module/utility** — when the duplicate spans multiple files in different domains:
```ts
// Move shared logic to a shared utility file and import it
```

**Extract constant or config** — when the duplicate is repeated data or configuration.

**Template/base class** — when the duplicate is structural (e.g., repeated class shape).

**Parameterize** — for `(renamed)` clones. The two sides are the same algorithm over different names or values, so the things that differ become parameters:
```ts
// Before: computeCartTotal(items) and computeBasketTotal(entries), same body, other names;
//         limits-dev.js and limits-prod.js, same shape, other numbers
// After: one function whose parameters are the identifiers that differed,
//        or one function reading the values that differed from a config object
```
A renamed clone whose only difference is a literal is a missing constant or config entry, not a missing function.

**Unify near-miss copies** — for `[~N gap]` clones. Read the unmatched lines: the gap is the one place the copies diverged, typically a guard, a log call or an extra field. Extract the common body and pass the divergence in:
```ts
// Before: saveUser and saveAccount, identical except one inserted validation line
// After: one saveRecord(record, { validate }) with the inserted line behind the option,
//        or the inserted line moved to the caller before the shared call
```
If the gap changes the meaning rather than adding a step, keep two functions but extract the shared halves.

**Merge similar functions** — for `[~N ast]` clones. The structure matches but names, literals and some statements do not. Diff the two functions first; the `ast` score tells how much is shared (`0.9` is a copy with one edit, `0.75` a copy with a couple of added statements plus renames). Extract the shared skeleton and inject what differs, as arguments, a strategy object, or a callback:
```ts
// Before: buildInvoice(order, customer, taxRate) and buildCreditNote(refund, account, vatRate):
//         same loop, same rounding, one extra guard and one extra log call in the second
// After: buildDocument(source, party, rate, { filter, onBuilt }) used by both
```
Below about `0.8` the pair usually shares an idiom, not an implementation; leave those alone unless the summary shows the file is a hotspot anyway.

Always ensure:
- All call sites are updated, not just the two reported by jscpd
- Tests still pass after refactoring
- The extracted abstraction has a clear, descriptive name
- The re-run uses the same detection flags as the run that found the clone
- The baseline shrank in the same PR (`python tools/dup.py update`)

## Tips

- Start with clones that have the highest line count — they have the most impact
- Use the summary's `dup%` column to order the work: a large file with a high share of duplicated lines pays back first
- A clone between test files may indicate a missing test helper
- Clones across unrelated modules may signal a missing shared utility
- A cross-format clone (same logic in a `.js` and a `.ts` file, found with `--cross-formats`) often means code was ported without deleting the original — consolidate into one implementation (usually the TypeScript one) and update imports, rather than extracting a third shared copy
- Many `(renamed)` clones in one file usually mean one abstraction is missing, not many: look for the shared shape before extracting pair by pair. Many `(renamed)` clones across *test* files usually mean nothing: test cases are supposed to look alike
- This repo gates exact and renamed copies through `python tools/dup.py gate`; the near-miss passes are reports only. Use none of jscpd's own gating options
- `--similarity` covers JavaScript, TypeScript, Python, Java, Kotlin, Scala, C#, Go, Rust, C, C++, PHP, Ruby, Swift and Clojure, also inside Markdown code blocks and Vue, Svelte and Astro scripts; for other languages rely on the exact and `--max-gap-lines` passes
- Use `--min-lines 10` to filter noise and focus on meaningful duplications
- The repository gate uses `tools/dup/baseline.yaml`. Edit category metadata for known groups and use `python tools/dup.py update` or `accept` to manage group inventory. Leave jscpd's own `--baseline` unset.
