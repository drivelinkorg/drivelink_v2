#!/usr/bin/env python3
"""What changed on main since the user guide was last brought up to date.

    python tools/guide_sync.py status               # the marker, the merged PRs and changed areas since it
    python tools/guide_sync.py status --files       # also list each changed file
    python tools/guide_sync.py status --base <ref>  # compare up to <ref> (default origin/main)
    python tools/guide_sync.py mark <commit>        # record that the guide now describes <commit>

guide/synced.json names the main commit the guide describes. Only a guide
session (the /guide skill, docs/agent-workflow.md) changes it: its PR moves
the marker to the commit it started from. The status groups the files changed
since then by user-facing area and leaves out what users never see (tests,
plans, CI, agent files). Standard library only; reads git.
"""
import argparse
import json
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
MARKER = Path('guide/synced.json')

# First matching prefix wins. Areas named None are not user-facing.
AREAS = [
    ('guide/src/data/generated.json', 'Guide data (generated)'),
    ('guide/', 'Guide (already edited)'),
    ('protocol/defs/', 'Protocol definitions (modules, settings, codes)'),
    ('docs/protocol/', 'Protocol reference'),
    ('protocol/', None),
    ('hwcaps/defs/boards/', 'Boards and pins'),
    ('hwcaps/', 'Boards and pins'),
    ('host/cli/', 'Command line'),
    ('host/gui/tests/', None),
    ('host/gui/', 'Desktop app'),
    ('host/ros/', 'ROS 2'),
    ('host/agent/', 'Agent'),
    ('host/vdev/', 'Virtual device'),
    ('host/libdrivelink/', 'Host library and SDK'),
    ('host/test/', None),
    ('host/', 'Host (other)'),
    ('firmware/test/', None),
    ('firmware/', 'Firmware behaviour'),
    ('aux_controller/test/', None),
    ('aux_controller/', 'Aux controller'),
    ('fixture/', None),
    ('packaging/', 'Install and packages'),
    ('installer/', 'Install and packages'),
    ('tools/setup_', 'Install and packages'),
    ('tools/bench_fw.py', 'Flashing and updates'),
    ('tools/h723_ota.py', 'Flashing and updates'),
    ('tools/package_', 'Install and packages'),
    ('tools/release.py', 'Releases'),
    ('VERSION', 'Releases'),
    ('docs/', 'Developer docs'),
    ('README.md', 'Developer docs'),
    ('tools/', None),
    ('plans/', None),
    ('vendor/', None),
    ('.github/', None),
    ('.claude/', None),
    ('.agents/', None),
    ('.vscode/', None),
    ('.gitignore', None),
]
PR_SUBJECT = re.compile(r'^Merge pull request #(\d+) from \S+|\(#(\d+)\)$')


def area(path):
    if path.endswith(('CLAUDE.md', 'AGENTS.md')) or re.search(r'(^|/)tests?/', path):
        return None
    for prefix, name in AREAS:
        if path == prefix or path.startswith(prefix):
            return name
    return 'Other'


def git(*args, root=ROOT):
    done = subprocess.run(['git', '-C', str(root), *args], capture_output=True, text=True)
    if done.returncode != 0:
        raise SystemExit(f'git {" ".join(args)} failed: {done.stderr.strip()}')
    return done.stdout


def read_marker(root=ROOT):
    path = root / MARKER
    data = json.loads(path.read_text(encoding='utf-8'))
    if not re.fullmatch(r'[0-9a-f]{40}', data.get('commit', '')):
        raise ValueError(f'{MARKER} needs a full 40-character commit')
    return data


def write_marker(commit, date, root=ROOT):
    data = {'commit': commit, 'date': date,
            'note': 'The main commit the guide describes. Only a guide session changes it (tools/guide_sync.py mark).'}
    (root / MARKER).write_text(json.dumps(data, indent=2) + '\n', encoding='utf-8', newline='\n')
    return data


def merged_prs(log_lines):
    """[(number, subject)] from 'sha subject' lines, first-parent merges and squash commits."""
    prs = []
    for line in log_lines:
        sha, _, subject = line.partition(' ')
        match = PR_SUBJECT.search(subject)
        if match:
            prs.append((int(match.group(1) or match.group(2)), subject))
    return prs


def group(paths):
    """{area: [paths]} for user-facing areas, and the count left out."""
    groups, skipped = {}, 0
    for path in paths:
        name = area(path)
        if name is None:
            skipped += 1
        else:
            groups.setdefault(name, []).append(path)
    return groups, skipped


def status(base='origin/main', files=False, run=git, root=ROOT):
    marker = read_marker(root)
    since = marker['commit']
    head = run('rev-parse', base).strip()
    lines = [f'Guide describes {since[:10]} ({marker.get("date", "?")}); {base} is {head[:10]}.']
    if head == since:
        lines.append('Up to date: nothing changed since the marker.')
        return lines
    commits = run('log', '--first-parent', '--format=%H %s', f'{since}..{head}').splitlines()
    prs = merged_prs(commits)
    lines.append(f'{len(commits)} first-parent commits since the marker, {len(prs)} merged PRs:')
    lines += [f'  #{number}  {subject}' for number, subject in prs]
    changed = [p for p in run('diff', '--name-only', f'{since}..{head}').splitlines() if p]
    groups, skipped = group(changed)
    lines.append(f'Changed files by area ({skipped} not user-facing left out):')
    for name in sorted(groups, key=lambda n: (-len(groups[n]), n)):
        lines.append(f'  {name}: {len(groups[name])}')
        if files:
            lines += [f'    {path}' for path in sorted(groups[name])]
    lines.append(f'Diff of one area: git diff {since[:10]}..{head[:10]} -- <paths>')
    return lines


def main(argv=None, run=git, root=ROOT):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    commands = parser.add_subparsers(dest='command', required=True)
    status_cmd = commands.add_parser('status', help='the merged PRs and changed areas since the marker')
    status_cmd.add_argument('--base', default='origin/main', help='compare up to this ref (default origin/main)')
    status_cmd.add_argument('--files', action='store_true', help='list each changed file')
    mark = commands.add_parser('mark', help='record the commit the guide now describes')
    mark.add_argument('commit')
    args = parser.parse_args(argv)

    if args.command == 'status':
        print('\n'.join(status(args.base, args.files, run, root)))
        return 0
    commit = run('rev-parse', '--verify', f'{args.commit}^{{commit}}').strip()
    date = run('show', '-s', '--format=%cs', commit).strip()
    write_marker(commit, date, root)
    print(f'{MARKER} -> {commit[:10]} ({date})')
    return 0


if __name__ == '__main__':
    sys.exit(main())
