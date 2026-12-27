# Open questions

What the audit could not settle. Findings (`HWT-nn`) are in
[findings.md](findings.md).

## Answered by the user, 2026-12-27

Direction for the later initiative. The rules in `docs/bench.md`, the skills and
the decision logs are unchanged until that work updates them.

| # | Answer | Consequence |
|---|---|---|
| Q1 | A wired harness may be **flashed** without asking. A wired **test run** still needs a question first, because nothing but the user can tell whether the wiring is right | Wired runs stay attended at the start. One confirmation has to stand before the run; how many cases it may cover is open (Q1a) |
| Q2 | ST-Link may be used for **anything, without approval**. No motors are connected on this bench, so there is no safety issue | Flash, reset, register and memory access, and debugging can be automated. The reason ends when a motor or driver supply is connected. Option bytes: see Q2a |
| Q4 | **No** hardware evidence is required for a release for now | No release gate to build; `release-check` has no required role |
| Q5 | Other main or aux controllers **may come** | Extensibility on both sides is a real requirement. Which pairs are in scope now is still open (Q5a) |
| D8 | The bench was **never properly set up for the nightly**, not even once | Explains the failed nights as a group. Their pass rate says nothing about how a well-prepared schedule would do |

## Decisions for the user

Rows answered above are kept only where a part is still open.

| # | Question | Why it matters | Findings |
|---|---|---|---|
| Q1a | Does one wiring confirmation cover a whole session of wired cases while nothing is rewired, or only one case? Would an electrical self-check ever be enough proof? | `aux_hil_bench.py` asks at every case today | HWT-05, 22 |
| Q2a | Does "anything" include writing option bytes? The danger there is a permanently locked chip, not a motor. Until answered, multi_controller/D-77 (ask first) is taken to stand | A wrong readout-protection level can't be undone | HWT-14 |
| Q3 | Should all scheduled hardware runs end at once? Should manual dispatch, the private repository, its runner and its App stay? | The nightly is on today | HWT-18 |
| Q5a | Is S3 main × F411 aux a pair to support and test? Which further controllers are likely? | Sets the matrix and the size of any abstraction | HWT-02, 06 |
| Q6 | Which runs do you want as VS Code tasks first? One picker or many tasks? Is starting a task an approval in itself? | Shape of the interface | HWT-13, 21 |
| Q7 | Is new equipment acceptable: switched USB hub or load switch, logic analyzer, second fixture, known-good probes? | Power cuts, waveforms, parallel runs | HWT-15, 17, 23 |
| Q8 | Which shared behaviors must be proven on both mains, and which only once? | Coverage target | HWT-01, 04 |
| Q9 | How long must raw evidence be kept, and may a summary go into the public repository? | Evidence is only on the bench PC | HWT-25 |
| Q10 | Can both harnesses (fixture and aux) stay wired permanently? | Rewiring is the hidden cost of unattended runs | HWT-05, 23 |
| Q11 | Do the open phases D and E of `hil_automation` and phase 12 of `aux_controller` move into the new initiative, or stay? | They already plan parts of this work | HWT-05, 17 |

## Facts only the bench can give

M1 to M5 use only ST-Link and need no approval on this motorless bench (answer to
Q2). M7 needs the wiring question first (Q1). The others follow the present bench
rules.

| # | Unknown | How to find out |
|---|---|---|
| M1 | Models, serials and USB locations of both probes; whether the serials differ | Plug in both, list them |
| M2 | Which probe lines are wired to each board, NRST included | Look; one reset test per board |
| M3 | Error rate and time over SWD speed | 20 cycles per speed and board ([list](stlink-assessment.md#before-relying-on-it)) |
| M4 | Effect of a halt on the IWDG with each tool, and what stays set after detach | Halt 10 s, read the reset cause |
| M5 | Clone NRST electrical behavior beside the fixture and the main | Fixture or meter reading while the probe restarts |
| M6 | Which S3 cases pass unchanged on the H723 | Run them through CDC on a bare board |
| M7 | Duration of each wired aux case, and the human share | Timestamps in the report, then normal use |
| M8 | Whether S3 and H723 runs in parallel disturb timing cases | One parallel run |
| M9 | Which H723 startup images still answer over USB | Also asked by `h723-runner-recovery` |

## Facts that desk work can give

| # | Unknown | How |
|---|---|---|
| D1 | Unique coverage of each of the 22 UART app cases | Compare one by one with the native link tests |
| D2 | Shortest clock window that keeps the detection | Replay recorded samples |
| D3 | Which S3 cases can depend on the image | Reasoning by case, plus metrics of both images in retained reports |
| D4 | Share of CLI process start in case time | Transcripts and a vdev experiment |
| D5 | Why the H723 clock case waits a fixed 60.5 s while the S3 twin counts session time | M10b plan and PR |
| D6 | Reasons for each tolerance that differs between the fixture suites | M10b plan and evidence |
| D7 | Free pins and capture bandwidth of the fixture for an aux tap | Fixture design, phase E notes |
| D9 | Whether CubeProgrammer can select a probe by index or location reliably | Tool documentation, then M1 |

## Assumptions made in this audit

Correct these if they are wrong:

- The second probe has not been connected to this PC, or it reports the same
  serial as the first.
- The retained folders in `C:/hil/state` are representative of all hardware runs.
- "Retire scheduled runs" does not include software-only CI, vdev tests or the
  offline harness tests.
- Powered tests stay attended. The answers above assume a bench without motors.
