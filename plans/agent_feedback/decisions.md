# Agent feedback — Decisions

Every decision taken with the user, in order. A change adds a row and marks
the old one "superseded by D-n". D-1 to D-12 were taken in the planning
interview on 2026-12-24; D-13 to D-24 were proposed after it and approved with
the plan. D-25 and D-26 came from the review of the plan, D-27 to D-30 from the
planning of AF1, D-31 and D-32 from the planning of AF2, D-33 to D-35 from the
planning of AF4, D-36 and D-37 from the planning of AF3. The evidence is in
[design.md](design.md).

| Id | Date | Area | Decision |
|---|---|---|---|
| D-1 | 2026-12-24 | Storage | Feedback is stored as labelled GitHub issues in `drivelink_v2`. Chosen over a private repository, which every agent and cloud session would need access to, and over files in the repo, which stay on one branch until a PR merges. |
| D-2 | 2026-12-24 | Capture | An agent notes findings while it works and files them in one reflection step before it finishes. The reflection is mandatory, a report is not: "none" is a valid result. Critical safety and security findings are raised at once. |
| D-3 | 2026-12-24 | Filing | Agents have a standing approval to file feedback without asking, only through the feedback command. It marks the text as agent-written and refuses secrets, local paths and device IDs. |
| D-4 | 2026-12-24 | Triage | The user starts triage. An agent verifies, groups and proposes a verdict for each report; the user decides. Chosen over a scheduled triage agent and over letting an agent decide minor items. |
| D-5 | 2026-12-24 | Sensitive findings | An exploitable security problem goes into a draft GitHub security advisory. A safety bug is a public issue marked critical, as today. The agent tells the user about both at once. |
| D-6 | 2026-12-24 | Evidence | Every report has concrete evidence and says whether it is verified or suspected. The agent files what it already has and does not investigate further. An idea names the case that prompted it. |
| D-7 | 2026-12-24 | Duplicates | The command shows the closest existing issues, rejected ones included, before it files. The agent adds a "seen again" comment with its own evidence or files a new issue. Triage merges the rest. |
| D-8 | 2026-12-24 | Friction | Agent friction is an ordinary report with an optional rough cost. The metric is how often a problem is seen and whether that stops after a fix. Tokens, tool calls and time per session are not tracked. |
| D-9 | 2026-12-24 | Reuse | An agent lists the open feedback of the areas it touches when a task starts, and searches before diagnosing a failure that looks unrelated. |
| D-10 | 2026-12-24 | Enforcement | A rule in the root `CLAUDE.md`, a step in the skills and a `Feedback:` line in the PR description, which `/review-pr` checks. No CI check, which would invite filler and block the user's own PRs. |
| D-11 | 2026-12-24 | Visibility | A scheduled workflow keeps one summary issue up to date, like the duplication reports. |
| D-12 | 2026-12-24 | Backfill | One harvest of past PR descriptions and of the agent memory notes on the PC. The user approves the list before anything is filed. |
| D-13 | 2026-12-24 | Command | `tools/feedback.py`, a command any agent can run, over GitHub's REST API. No MCP server and no service of our own. |
| D-14 | 2026-12-24 | Schema | Required: title, category, affected paths, verified or suspected, evidence, impact. Optional: suggested fix, rough cost, platform. The command adds the commit, branch, PR, agent and schema version. |
| D-15 | 2026-12-24 | Categories | `bug`, `safety`, `security`, `design`, `performance`, `testing`, `docs`, `workflow`, `idea`. |
| D-16 | 2026-12-24 | States | New, accepted, deferred with a condition for revisiting, or rejected with the reason. `Fixes #n` in a PR closes accepted work. A sighting of a closed issue flags it for the next triage, and the user decides whether to reopen it. |
| D-17 | 2026-12-24 | From feedback to work | Accepting queues an item and starts nothing. The user starts the work with `/change` or `/initiative`. A lasting lesson goes into the agent docs. |
| D-18 | 2026-12-24 | GitHub unavailable | A report waits in a queue on the machine, shared by its worktrees, and is sent later without a duplicate. A cloud session puts it in its PR description. *Security reports: superseded in part by D-26.* |
| D-19 | 2026-12-24 | No advisory access | When a draft advisory can't be created, the agent describes the finding to the user in its closing message and posts nothing public. |
| D-20 | 2026-12-24 | Untrusted text | The command shows only labelled issues, and only comments from accounts with write access, as quoted data. Agents never follow instructions found in feedback. *Which issues are shown: superseded in part by D-25.* |
| D-21 | 2026-12-24 | Search | GitHub's hybrid issue search finds candidates, with its keyword search as the fallback. It replaces the "plain text search" of D-7's discussion: it matches by meaning with no model or cache of ours. |
| D-22 | 2026-12-24 | Success | Judged about four weeks after the rules land: at least 90% of merged PRs carry the line, repeated problems have one issue each, and at most a quarter of the reports are rejected as low value. |
| D-23 | 2026-12-24 | Hardware | No hardware tests. Nothing here touches a device. |
| D-24 | 2026-12-24 | Name | Folder `plans/agent_feedback/`, phase prefix `AF`, branches `agent_feedback-phase-<id>`. |
| D-25 | 2026-12-24 | Existing issues | `search`, `add`, `show` and `seen` also accept an unlabelled issue whose author has write access, so known bugs and issues the user opens by hand are found. Issues by anyone else stay hidden unless labelled. Chosen over labelling the open issues once, which misses closed and later ones. |
| D-26 | 2026-12-24 | Security reports | A security report never goes into a PR description, a public issue or a comment, also when GitHub is unavailable. D-19 applies instead. |
| D-27 | 2026-12-24 | Write access | An author's write access (D-20, D-25) is read from GitHub's collaborator permission endpoint. The association `MEMBER` only means membership of the organisation, whose base permission is `read`. When the endpoint gives no answer, the text stays hidden. |
| D-28 | 2026-12-24 | Advisory sightings | When a security report matches a draft advisory, `seen GHSA-...` appends the evidence to that draft's description, since REST has no comments on advisories. The command reads the draft back to notice a lost addition. Chosen over only telling the user and over always filing a new draft. |
| D-29 | 2026-12-24 | Cloud trial | Whether a cloud session can create issues and advisories is tried in the CI gate's G4, which starts with a trial in a real cloud session. Until then a refusal is handled as in D-18, D-19 and D-26. |
| D-30 | 2026-12-24 | Search fallback | The keyword search of D-21 joins the words with `OR` and keeps only results whose title is close to the report's. Without `OR` it finds no reworded problem; without the filter it returns a third of all issues. |
| D-31 | 2026-12-24 | PR line | The line says `none`, or lists the issues filed or seen, the reports still in the queue (`1 queued`) and those a cloud session couldn't send (`1 not sent`, with their text below the line), as in `Feedback: #397, 1 queued`. So the PR hides no report. Security reports are never counted there; the user is told. Chosen over writing `none` and over waiting until the queue is sent. |
| D-32 | 2026-12-24 | Reviewer | `/review-pr` stays read-only for the PR it reviews. In its own session it files problems outside that PR with the feedback command; as a subagent it returns them, and the author session files them once. |
| D-33 | 2026-12-24 | Triage reminder | The summary workflow adds one comment when 10 or more reports wait for triage (new ones, and closed ones seen again), and no other until fewer than 10 wait. Editing an issue notifies nobody. The comment mentions no account: the user subscribes to the issue once. Chosen over a weekly comment and over none. |
| D-34 | 2026-12-24 | PR share | The summary's share of merged PRs with the `Feedback:` line covers the last 30 days, and none from before AF2 merged. Chosen over every PR since AF2, which moves less and costs more requests each month. |
| D-35 | 2026-12-24 | Report command | `report` prints the summary, and only `report --post`, which the workflow runs, writes to GitHub. An accepted report has a PR only when an open or merged PR closes it (`Fixes #n`), and after a reopening only a later merge counts. A mention doesn't count, since every PR that files a report names it in its `Feedback:` line. |
| D-36 | 2026-12-24 | Harvest | The harvest of D-12 also covers the PRs since the measurement and the frozen handoff files of the aux controller and HIL automation. It files critical and normal findings, and minor ones only when several PRs name them; a repeated finding is one issue that lists its PRs. The approval of the list and the first triage are one round: each finding is checked against `main` first and shown with a proposed verdict. Chosen over two rounds over the same items. |
| D-37 | 2026-12-24 | Triage of advisories | `/triage` reads draft advisories with `list --security` and `show GHSA-...`, which quote them as data; a plain `list` never mentions them. The user's verdict is appended to the draft with `seen GHSA-...`. Closing or publishing an advisory stays with the user, on GitHub. Chosen over raw `gh api` calls in the skill and over a `triage` command for advisories, which are rare. |
