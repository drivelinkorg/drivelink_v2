#!/usr/bin/env python3
"""The full bench run on main: when it is due, its row in the hardware log, and the issue that shows it (docs/bench.md).

    python tools/full_bench.py status             the count since the last run, and whether one is due
    python tools/full_bench.py record RUN RUN     check a run of each main and write the row
    python tools/full_bench.py issue [--post]     the text of the tracking issue; --post writes it (CI, on main)
"""
import argparse
import datetime
import sys

from github_rest import GitHub, GitHubError
from hilrun import full_bench
from validation import config

LABEL = 'full-bench'
TITLE = 'Full bench run on main'


def today():
    return datetime.datetime.now(datetime.timezone.utc).date()


def marker(status):
    """In the body while a run is due. It names the last run, so each time a run becomes due has one of its own."""
    return f'<!-- due after {status.last.commit if status.last else "none"} -->'


def body(status):
    lines = [status.text, '', 'How to do it: [docs/bench.md](../blob/main/docs/bench.md#full-bench-run-on-main). '
                              'A nightly job rewrites this text (`tools/full_bench.py`).']
    if status.skipped:
        lines += ['', 'Merged without a bench run:', '', *(f'- #{number}' for number in status.skipped)]
    if status.due:
        lines += ['', marker(status)]
    return '\n'.join(lines) + '\n'


def issue(github, status, post):
    """Print or write the issue; returns what was done. An edit notifies nobody, so a comment says once that a run is due."""
    text, comment = body(status), f'{status.text} The next runs of the nightly job only update the text above.'
    if not post:
        print(text)
        return 'not posted'
    current = github.open_issue(LABEL)
    if current is None:
        return f"opened issue {github.post('issues', {'title': TITLE, 'body': text, 'labels': [LABEL]}).data['number']}"
    number, new = current['number'], status.due and marker(status) not in (current['body'] or '')
    # The comment first: when the edit then fails, the next run repeats it, but none is lost.
    if new:
        github.post(f'issues/{number}/comments', {'body': comment})
    github.patch(f'issues/{number}', {'body': text})
    return f'updated issue {number}' + (' with a comment' if new else '')


def record(names):
    """Write the row of a full bench run, or say why these runs are none."""
    import hil
    folders = {name: hil.run_directory(name, None) for name in names}
    reports = [hil.read_report(folder) for folder in folders.values()]
    found = full_bench.refusals(reports, full_bench.main_commits())
    if found:
        raise ValueError('no full bench run: ' + '; '.join(found))
    line = full_bench.row(reports, {folder.name: folder.as_posix() for folder in folders.values()})
    hil.add_log_row(line, reports[0]['run']['git']['sha'])
    return line


def main(argv=None, github=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest='command', required=True)
    commands.add_parser('status', help='the count, and whether a run is due')
    command = commands.add_parser('record', help='write the row of a run that passed')
    command.add_argument('runs', nargs=2, metavar='RUN', help='the run of each main, as `hil.py log` takes it')
    command = commands.add_parser('issue', help='the text of the tracking issue')
    command.add_argument('--post', action='store_true', help='write the issue')
    args = parser.parse_args(argv)
    try:
        if args.command == 'record':
            print(record(args.runs))
            return 0
        status = full_bench.status(today())
        if args.command == 'status':
            print('\n'.join([status.text, *(f'  #{number}' for number in status.skipped)]))
            return 0
        print(issue(github or (GitHub() if args.post else None), status, args.post), file=sys.stderr)
    except (GitHubError, RuntimeError, OSError, ValueError) as error:
        print(f'::error::{error}' if config.CI else f'full_bench: {error}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
