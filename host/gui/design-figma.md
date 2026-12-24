# Figma guide for agents

Read this before a Figma task. The design rules are in [design.md](design.md).

## Files

- Design `49NRHfKe8rOoVlloLLCqLh`, team `drivelink`, View seat (`use_figma` can still write). Pages: Cover `0:1`, G0 Foundations `2:2`, G1 Wireframes `2:3`, G2 Design system `2:4`, Screens – Local `2:5`, Screens – Remote `2:6`, Custom panels `2:7`.
- Flows (FigJam) `bB3a7SnibAjHCvw6wuLPlO`: screen map `15:944`, flows `15:945`–`15:954` and `11:799`.
- `search_design_system` finds nothing (not a published library) and Code Connect is unavailable: read the file.

## Components and tokens

Set descriptions name the QML control, variable descriptions the `Theme` property. Look variables up by name. G2 sets (`inst()` in figma-prelude.js): Button `29:104`, IconButton `29:139`, ArmButton `29:188`, TextField `31:37`, SpinBox `31:108`, ComboBox `31:131`, MenuItem `31:154`, Switch `32:84`, CheckBox `32:119`, RefPicker `32:169`, StateChip `33:106`, Badge `33:189`, DeviceChip `33:208`, ParamRow `35:267`, NavItem `36:216`, TabButton `36:260`, TreeItem `36:347`, TableHeaderCell `37:240`, TableCell `37:268`, Banner `37:359`, Dialog `37:390`, Toast `37:414`, ProgressBar `37:435`, SignalChip `38:288`, PlotFrame `38:417`, Slider `42:776`, GainControl `43:781`, CommandControl `43:885`, StatusBar `63:1182`, CheckItem `63:834`, LeaseChip `133:984`, CalibrationLevel `160:999`, OrientationPreview `160:1050`, SourcePicker `176:1231`, SourceRow `176:1369`. Single components (`comp()`): Menu `31:174`, NavRail `36:247`, Tooltip `37:419`, AddMenu `176:1385`. Icons: `Icon/<lucide name>`.

Tokens: edit in Figma, export with `host/gui/theme/export_tokens.js`, import with `host/gui/theme/gen_theme.py` as its docstring says; the drift check is described there too.

## Find a screen

Screens pages are grouped into feature sections; a section is too large to read whole (`get_metadata` on one is about 50 KB). List its frames by name (under 1.2 KB), then read one frame:

```js
const page = await figma.getNodeByIdAsync('2:5');  // Remote: '2:6'
await figma.setCurrentPageAsync(page);
const sec = page.children.find(n => n.type === 'SECTION' && n.name === 'Device');
if (!sec) throw new Error('no section');
const walk = n => n.children.flatMap(c => c.type === 'SECTION' ? walk(c) : c.type === 'FRAME' ? [c.id + ' ' + c.name] : []);
return walk(sec);
```

| Page | Sections |
|---|---|
| Screens – Local `2:5` | Connect `290:30305`, Device `290:30306`, Overlays `290:30307`, Layout · instances `290:30308`, Layout · loops `290:30309`, Layout · sources `290:30310`, Tune `290:30311`, Monitor `290:30312`, Device settings `290:30313`, Link settings `290:30314`, Disconnect · issue #101 `240:12804`, Checks `290:30315` |
| Screens – Remote `2:6` | Connect `290:30316`, Device `290:30317`, Lease `290:30318`, Tune `290:30319`, Monitor `290:30320`, Device settings `290:30321`, Link settings `290:30322`, Disconnect · issue #101 `241:18020`, Checks `290:30323` |
| Custom panels `2:7` | IMU calibration frames `G7 · Calibration ·` at the top level; FlySky receiver `280:2643`, its components `281:4991` and layout context `281:4996` |

Frames are named `<phase> · <feature> · <state>`; the Disconnect frames are numbered (`01 · …`). On the screens pages, the 1920×1080 and Light copies sit in Checks.

Not in Figma, by decision: the `loop.core` enum, the agent's device list, the
Settings page, the Aux page and its update dialog, and the drive setting beside
a pin in the param row are built in code only.

## When editing the file

- Edit Figma in the step that needs it, on its branch, with the helpers in
  `host/gui/theme/figma-prelude.js`. Record decisions in design.md.
- Screens are 2560×1440, checked at 1920×1080 and in Light.
- Trees and loop tables use the three-loop sample (`control`, `sensor`,
  `fusion`, with `fusion.mock` labelled `odom`), built from TreeItem rows per
  frame (no shared tree); loop rows are 52 px.
- Scrims use `color/bg/scrim` (one made from `color/bg/app` does not dim in
  Light), small caps `color/text/secondary` (`color/text/tertiary` is 3.8:1 on
  surface in Light).
- Two variables share the QML name `Theme.borderFocus`; the Size one is
  `borderFocusWidth` in code.

## Editing traps

**Calls**

- Call `create_session` with the file key before any other Figma tool, and pass
  its ID on every call. Run `use_figma` calls one at a time and switch page once
  per call.
- A `use_figma` return over 48 KB rolls the call back: split bulk work into
  bounded groups.
- Check with `return await node.screenshot({scale: …})` inside `use_figma`, one
  screenshot per call; a second one can return the first image again. They
  render on white.
- On a failed call, follow `safeToRetryWithoutCanvasRead` when supplied.
  Otherwise inspect the canvas before retrying: a transport error may follow a
  successful mutation.
- `effectStyleId = undefined` throws; leave it unset. Apostrophes in
  `description` get HTML-escaped.

**Sizing**

- `figma.createAutoLayout()` makes an empty frame 100×100. Resize a spacer to
  1 px on the cross axis.
- `resize()` sets both sizing modes to FIXED, also a TEXT's width. Set
  `primaryAxisSizingMode` / `counterAxisSizingMode` back to `AUTO`, or a text's
  `layoutSizingHorizontal` to `FILL`, afterwards.
- Text that fills a fixed-width parent needs `textAutoResize = "TRUNCATE"` and
  `maxLines = 1` (the prelude's `trunc()`), or it wraps and grows the row.
- Fixed-width TableCells don't shrink with their card: resize the columns.
- Old TreeItem loop rows keep a 32 px override: resize them to 52 px.
- PlotFrame Live has fixed coordinates, so its plot area can't fill; use the
  Remote live variant. At smaller widths fit the axis text again.

**Instances and variants**

- Children of an instance can't be resized or moved (`resize()` is ignored
  silently); only fills, visibility and characters change. A nested instance can
  take `layoutSizingHorizontal = "FILL"`. Bake a variant for a position you
  need.
- ProgressBar's value is the Track's `paddingRight`; recompute it after the bar's
  width changes.
- Binding a TEXT component property makes every variant show its default. For
  text that differs per variant, set the characters per variant instead.
- A cloned variant loses its `componentPropertyReferences`; rebind them.
- After a swap, recheck overrides: a Switch in a ParamRow keeps "Show legend";
  StatusBar and Badge swaps reset badge tone and label; a lock icon swapped into
  the Pending ParamRow keeps the violet stroke; GainControl Dragging to Default
  resets the tick labels.
- ParamRow Normal's Note clips to "…" when given characters: leave it " " and put
  the text elsewhere.
- StatusBar has no state with both pending and unsaved: set its Unsaved boolean.
- `findOne(TEXT)` in a row that holds an instance can return the instance's text:
  pick the row's direct TEXT child. `instance.resetOverrides()` undoes the
  mistake.

**Overlays, paint and vectors**

- Set overlays (dialogs, tooltips, drawers, scrims) ABSOLUTE before positioning
  them, or the body can collapse. They keep their 2560 coordinates in a resized
  copy: in a 1920 copy, move the scrim to 1920×1024 at y 56 and recentre
  dialogs, popovers and tooltips.
- A cloned frame keeps its banners and tooltips, so recompute its height.
- Paint `opacity` on a variable-bound paint is dropped when rebuilt; fade with
  the node's `opacity`. For the scrim token, build the fallback from
  `resolveForConsumer()` and keep the binding.
- `vectorPaths` on an existing vector keeps the old origin and shifts the path;
  set `x`/`y` to the path's minimum afterwards. `figma.flatten()` in a section
  keeps page coordinates; fix the glyph position.

**Design system page**

- Growing the QML mapping table can make its section overlap the next one: check
  section bounds.
- Find cards by name whose parent is a "Column N" frame, because key/value rows
  can have the same name as a card.
