# Figma guide for agents

Read this before a Figma task. Design rules: [design.md](design.md). Phases, old ids and the session log: [history](design-figma-history.md) (not needed for a task).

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

## When editing the file

- Edit Figma in the step that needs it, on its branch, with the helpers in `host/gui/theme/figma-prelude.js`. Record decisions in design.md.
- Screens are 2560×1440, checked at 1920×1080 and in Light. In a 1920 copy, move the scrim to 1920×1024 at y 56 and recentre dialogs.
- Set overlays ABSOLUTE before positioning them. Scrims use `color/bg/scrim`, small caps `color/text/secondary`.
- Trees and loop tables use the three-loop sample, built from TreeItem rows per frame (no shared tree); loop rows are 52 px.
- Instance children can't be resized: ProgressBar's value is the Track's `paddingRight`; TableCells don't shrink with their card.
- After a swap, recheck overrides: a Switch in a ParamRow keeps "Show legend"; StatusBar and Badge swaps reset badge tone and label.
- A `use_figma` return over 48 KB rolls the call back. One screenshot per call.
