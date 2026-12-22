# Engineering Handbook — Phase E7d plan

Write the Communication section of the handbook. Design §5 and §6; roadmap
[Running E7a to E8 together](roadmap.md#running-e7a-to-e8-together).

A guide phase, run in a cloud session on `handbook-e7` (D-59). No bench. The
marker stays where it is (D-60). The orchestrating session answers for the
user, so the decisions below were taken here and are open to its review.

## Pages

| Page | Kind | Subject |
|---|---|---|
| `communication/wire-layers` | overview | The layers from bytes to messages: the link, the frame, message types and channels, the protocols and their versions |
| `communication/self-description` | subsystem | Definition files, what a device tells about itself, the descriptor hash |
| `communication/core-operations` | subsystem | Requests and replies: families, results and details, batches, lost replies |
| `communication/live-data` | subsystem | What flows without a request: status, subscription and command groups, epochs, capture, test signals, events |
| `communication/time-sync` | explanation | How a host puts a device's timestamps on its own clock |
| `communication/aux-link` | subsystem | The link between the main controller and an aux controller: cyclic exchange, mailbox, session, watchdog |
| `communication/agent-protocol` | subsystem | What the agent adds to the wire: Hello, routing, group translation, lease messages, history, discovery |
| `communication/ota-protocol` | subsystem | The messages of a firmware update of the device |
| `communication/aux-updates` | subsystem | The messages of an aux controller's update through the main controller |
| `communication/protocol-reference` | reference | `<ProtocolModules />` and `<ProtocolCodes />` |

## Decisions

1. **Two pages more than the roadmap names.** `live-data` splits the streams
   from `core-operations`, and `aux-updates` splits from `ota-protocol`: each
   pair has two subjects and would pass 1500 words on one page. The
   roadmap's paths stay.
2. **Explain, don't restate the byte layouts.** One hand-drawn figure shows
   the frame, because every protocol is inside it. Other layouts are named by
   what they carry; the reader who writes a codec needs the specification.
3. **Numbers.** Defaults and ranges that a definition owns come from
   `<SettingsTable>`. Fixed constants of a protocol (sizes, windows,
   timeouts) are typed with their unit, after checking them in the code.
4. **Versions** are named once, on `wire-layers`, in a table. Other pages say
   "the version byte". The version of the fast DISARM header is left out: the
   specification and the code disagree and the question is with the user.
5. **Codes on the reference page** are all three tables. `<ProtocolCodes>` in
   parts puts each under its own heading, with a sentence on reading it.
6. **Safety.** Arming, the watchdog and stops belong to E7f. These pages say
   which message carries what and link once E7f's pages exist. The aux
   link's own watchdog is part of that link's contract and is described here
   from its specification and code.
7. **Diagrams** are Mermaid, apart from the frame figure
   (`FrameLayoutDiagram.astro`). The Guide's `WireFrameDiagram` is not
   reused: it holds typed versions and channels that have moved on.
8. **Glossary** terms go under a `Communication` heading, in the order of
   design §5.

## Steps

1. `wire-layers`, the frame figure, the sidebar group, the page count.
2. `self-description` and `core-operations`.
3. `live-data` and `time-sync`.
4. `aux-link` and `aux-updates`.
5. `agent-protocol` and `ota-protocol`.
6. `protocol-reference` and the glossary.
7. Check: every statement against its source, the specifications' versions,
   sizes and codes against the code, every diagram in the built pages in
   light and dark, the guide check and the affected checks.

## Gate

The `guide` check. No `ci:full`, no bench.

## Exit criteria

- Ten pages follow their templates, with valid `kind:` and `sources:`.
- Every diagram reads correctly in light and dark.
- No edit to the files that the orchestrating session owns.
- `python tools/validate.py --only guide` passes.
- The PR lists every difference found between the specifications and the code.

## Size

About 1200 to 1600 changed lines, no split. D 6, I 7.
