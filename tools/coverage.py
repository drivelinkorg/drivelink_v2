#!/usr/bin/env python3
"""Measure line and branch coverage of the host-built tests (Linux, GCC).

    python3 tools/coverage.py                # native, aux native, host (no GUI), Python
    python3 tools/coverage.py --only native aux-native
    python3 tools/coverage.py --gui          # also build and test the Qt GUI
    python3 tools/coverage.py --diff         # only the suites the change touches, then the changed
                                             # lines since origin/main that no test runs
    python3 tools/coverage.py --only aux-native python --diff main
    python3 tools/coverage.py show --depth 2          # folder totals, two levels down (no rebuild)
    python3 tools/coverage.py show firmware/components  # its subfolders and files, weakest first
    python3 tools/coverage.py show host/vdev/src/main.cpp --json

Needs gcovr, coverage.py and diff-cover: python3 -m pip install gcovr pytest-cov diff-cover
Builds into build/coverage/<suite> with --coverage -O0 and writes
build/coverage/report/:
  coverage.json       one summary for tools and agents: totals, every folder's
                      totals, then every measured file (C++ and Python) with
                      line and branch percentages and its uncovered line ranges
  diff-coverage.json  with --diff: the changed lines no test runs, per file
  cpp/index.html, python/index.html, summary.txt, cobertura.xml, python.xml
`show` only reads coverage.json, so run the measurement first. Code that only
builds under ESP-IDF, for the STM32 or RP2350 targets, or runs on the HIL bench
is not measured here.
"""
import argparse
import datetime
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / 'build/coverage'
FLAGS = '--coverage -O0'
CPP_SUITES = {
    'native': ('firmware/test/native', [f'-DPython3_EXECUTABLE={sys.executable}']),
    'aux-native': ('aux_controller/test/native', []),
    'host': ('host/superbuild', ['-DDRIVELINK_BUILD_GUI=OFF', '-DDRIVELINK_COVERAGE_FLUSH=ON']),
}
# The same Python suites tools/validate.py runs (gen, hil-unit, guide).
PY_SUITES = [
    ['-m', 'unittest', 'discover', '-s', 'tools/gen/tests'],
    ['-m', 'unittest', 'discover', '-s', 'tools/hwcaps/tests'],
    ['-m', 'unittest', 'discover', '-s', 'tools/tests'],
    ['-m', 'unittest', 'discover', '-s', 'tools/tests/hil'],
    ['-m', 'unittest', 'discover', '-s', 'host/test/bench/tests', '-t', 'host/test'],
    ['-m', 'pytest', '-q', '-c', 'host/test/hil/pytest.ini', 'host/test/hil/tests'],
    ['-m', 'unittest', 'discover', '-s', 'host/gui/theme', '-p', 'test_*.py'],
    ['-m', 'unittest', 'discover', '-s', 'guide/tests'],
    ['firmware/test/uart_comm/protocol.py'],
]
# The validate.py checks whose input paths decide, under --diff, which suites a
# change needs (tools/validation/checks.py). Python also takes any changed .py.
SUITE_CHECKS = {'native': ('native',), 'aux-native': ('aux-native',), 'host': ('host-linux', 'agent'),
                'python': ('hil-unit', 'guide')}
PY_PATHS = ('*.py', 'tools/gen', 'tools/hwcaps', 'host/gui/theme')
COVERAGERC = """[run]
branch = True
parallel = True
relative_files = True
data_file = {data}
source = tools, host/test/bench, host/test/hil, guide, host/gui/theme, firmware/test/uart_comm
omit = */tests/*, */test_*.py, */conftest.py, tools/coverage.py
[report]
skip_empty = True
"""


def run(*command, cwd=ROOT):
    print('+', ' '.join(map(str, command)), flush=True)
    subprocess.run(list(map(str, command)), cwd=cwd, check=True)


def ranges(lines):
    """[3, 4, 5, 9] -> '3-5,9'"""
    out, start, prev = [], None, None
    for line in sorted(set(lines)):
        if start is None:
            start = prev = line
        elif line == prev + 1:
            prev = line
        else:
            out.append(f'{start}-{prev}' if prev > start else f'{start}')
            start = prev = line
    if start is not None:
        out.append(f'{start}-{prev}' if prev > start else f'{start}')
    return ','.join(out)


def metric(covered, total):
    return {'covered': covered, 'total': total, 'percent': round(100 * covered / total, 1) if total else None}


def cpp_files(report):
    """Per-file C++ entries from gcovr's summary (for counts) and full JSON (for missed lines)."""
    summary = {f['filename']: f for f in json.loads((report / 'cpp-summary.json').read_text())['files']}
    missed, functions = {}, {}
    for entry in json.loads((report / 'cpp.json').read_text())['files']:
        hits = {}
        for line in entry['lines']:
            number = line['line_number']
            hits[number] = hits.get(number, 0) + line['count']  # one entry per function or template instance
        missed[entry['file']] = [number for number, count in hits.items() if count == 0]
        calls = {}
        for function in entry.get('functions', []):
            if function.get('gcovr/excluded') or 'execution_count' not in function:
                continue
            key = (function.get('demangled_name') or function.get('name'), function['lineno'])
            calls[key] = calls.get(key, 0) + function['execution_count']
        functions[entry['file']] = calls
    files = []
    for name, f in summary.items():
        calls = functions.get(name, {})
        files.append({'path': name, 'language': 'cpp',
                      'lines': metric(f['line_covered'], f['line_total']),
                      'branches': metric(f['branch_covered'], f['branch_total']),
                      'functions': metric(sum(1 for count in calls.values() if count), len(calls)),
                      'uncovered_lines': ranges(missed.get(name, [])),
                      'uncovered_functions': [{'name': fn, 'line': line}
                                              for (fn, line), count in sorted(calls.items(), key=lambda c: c[0][1])
                                              if count == 0]})
    return files


def python_files(report):
    data = json.loads((report / 'python.json').read_text())
    files = []
    for name, f in data['files'].items():
        s = f['summary']
        defs = [(fn, d) for fn, d in f.get('functions', {}).items() if fn and d['summary']['num_statements']]
        files.append({'path': name, 'language': 'python',
                      'lines': metric(s['covered_lines'], s['num_statements']),
                      'branches': metric(s['covered_branches'], s['num_branches']),
                      'functions': metric(sum(1 for _, d in defs if d['summary']['covered_lines']), len(defs)),
                      'uncovered_lines': ranges(f['missing_lines']),
                      'uncovered_functions': sorted(({'name': fn, 'line': d.get('start_line')}
                                                     for fn, d in defs if not d['summary']['covered_lines']),
                                                    key=lambda u: u['line'] or 0)})
    return files


def totals(files):
    return {kind: metric(sum(f[kind]['covered'] for f in files), sum(f[kind]['total'] for f in files))
            for kind in ('lines', 'branches')}


def uncovered(entry):
    return entry['lines']['total'] - entry['lines']['covered']


def weakest_first(entries):
    """Most uncovered lines first, then lowest line coverage, then path."""
    return sorted(entries, key=lambda e: (-uncovered(e), e['lines']['percent'] or 0, e['path']))


def folder_totals(files):
    """Totals for every folder that holds measured files, keyed by path."""
    sums = {}
    for f in files:
        parts = f['path'].split('/')[:-1]
        for depth in range(1, len(parts) + 1):
            folder = '/'.join(parts[:depth])
            t = sums.setdefault(folder, [0, 0, 0, 0, 0])
            t[0] += f['lines']['covered']
            t[1] += f['lines']['total']
            t[2] += f['branches']['covered']
            t[3] += f['branches']['total']
            t[4] += 1
    return {folder: {'path': folder, 'files': t[4], 'lines': metric(t[0], t[1]), 'branches': metric(t[2], t[3])}
            for folder, t in sorted(sums.items())}


def write_summary(report, suites):
    files = []
    if (report / 'cpp.json').exists():
        files += cpp_files(report)
    if (report / 'python.json').exists():
        files += python_files(report)
    files.sort(key=lambda f: (-(f['lines']['total'] - f['lines']['covered']), f['path']))
    commit = subprocess.run(['git', 'rev-parse', 'HEAD'], cwd=ROOT, capture_output=True, text=True).stdout.strip()
    summary = {
        'format': 'drivelink-coverage/3',
        'commit': commit,
        'generated': datetime.datetime.now(datetime.timezone.utc).isoformat(timespec='seconds'),
        'suites': suites,
        'note': 'Folders and files sorted by uncovered lines, most first. Code built only for ESP-IDF, '
                'STM32, RP2350, the Qt GUI (without --gui), ROS or the HIL bench is not measured. '
                'Query it with: tools/coverage.py show [PATH] [--depth N] [--json].',
        'totals': {lang: totals([f for f in files if f['language'] == lang])
                   for lang in ('cpp', 'python') if any(f['language'] == lang for f in files)},
        'folders': weakest_first(folder_totals(files).values()),
        'files': files,
    }
    path = report / 'coverage.json'
    path.write_text(json.dumps(summary, indent=1) + '\n')
    for lang, t in summary['totals'].items():
        print(f"{lang}: lines {t['lines']['percent']}%, branches {t['branches']['percent']}%")
    print(f'summary: {path}')


def git_lines(*args):
    done = subprocess.run(['git', *args], cwd=ROOT, capture_output=True, text=True)
    if done.returncode != 0:
        raise RuntimeError(done.stderr.strip() or f'git {args[0]} failed')
    return [line for line in done.stdout.splitlines() if line]


def changed_files(base, pathspecs=()):
    """Files changed since the merge base with `base`: commits, staged, unstaged and untracked."""
    merge_base = git_lines('merge-base', base, 'HEAD')[0]
    spec = ['--', *pathspecs] if pathspecs else []
    return sorted({*git_lines('diff', '--name-only', merge_base, *spec),
                   *git_lines('ls-files', '--others', '--exclude-standard', *spec)})


def suites_for_diff(base):
    """The suites whose inputs the change touches; every suite if git cannot tell."""
    try:
        changed = changed_files(base)
        sys.path.insert(0, str(ROOT / 'tools'))
        from validation import checks  # the repo's own map of which paths each check reads
        inputs = {check.name: check.inputs for check in checks.CHECKS}
        chosen = []
        for suite, names in SUITE_CHECKS.items():
            specs = [spec for name in names for spec in (inputs.get(name) or ())]
            if suite == 'python':
                specs += PY_PATHS
            if changed and changed_files(base, specs):
                chosen.append(suite)
    except (RuntimeError, ImportError, IndexError) as error:
        print(f'cannot tell which suites {base} changes need ({error}); running all', flush=True)
        return list(CPP_SUITES) + ['python']
    print(f"changed since {base}: {len(changed)} files; suites: {', '.join(chosen) or 'none'}", flush=True)
    return chosen


def diff_coverage(report, base):
    """Changed lines since the merge base with `base` that no test runs (diff-cover)."""
    xml = [path for path in (report / 'cobertura.xml', report / 'python.xml') if path.exists()]
    raw = report / 'diff-cover.json'
    run(sys.executable, '-m', 'diff_cover.diff_cover_tool', *xml, '--compare-branch', base,
        '--format', f'json:{raw}', '--include-untracked', '--quiet')
    data = json.loads(raw.read_text())
    files = []
    for name, stats in sorted(data.get('src_stats', {}).items()):
        changed = len(stats.get('covered_lines', [])) + len(stats.get('violation_lines', []))
        files.append({'path': name, 'changed_measured_lines': changed,
                      'percent_covered': stats.get('percent_covered'),
                      'uncovered_lines': ranges(stats.get('violation_lines', []))})
    result = {'format': 'drivelink-diff-coverage/1', 'base': base,
              'total_changed_measured_lines': data.get('total_num_lines', 0),
              'total_uncovered_lines': data.get('total_num_violations', 0),
              'percent_covered': data.get('total_percent_covered'),
              'note': 'Only changed lines in measured files count; untested lines are listed per file.',
              'files': files}
    path = report / 'diff-coverage.json'
    path.write_text(json.dumps(result, indent=1) + '\n')
    raw.unlink()
    print(f"changed lines covered: {result['percent_covered']}% "
          f"({result['total_uncovered_lines']} of {result['total_changed_measured_lines']} not run)")
    for f in files:
        if f['uncovered_lines']:
            print(f"  {f['path']}: {f['uncovered_lines']}")
    print(f'diff: {path}')


def cpp_suite(name, gui):
    source, extra = CPP_SUITES[name]
    build = OUT / name
    if name == 'host':
        if gui:
            extra = ['-DDRIVELINK_COVERAGE_FLUSH=ON']
        deps = os.environ.get('DRIVELINK_DEPS_CACHE')
        if deps:
            extra = [*extra, f'-DFETCHCONTENT_BASE_DIR={deps}']
    run('cmake', '-S', source, '-B', build, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Debug',
        f'-DCMAKE_C_FLAGS={FLAGS}', f'-DCMAKE_CXX_FLAGS={FLAGS}',
        '-DCMAKE_EXE_LINKER_FLAGS=--coverage', '-DCMAKE_SHARED_LINKER_FLAGS=--coverage', *extra)
    run('cmake', '--build', build, '--parallel', str(os.cpu_count() or 2))
    for counts in build.rglob('*.gcda'):  # counts from an earlier run would add up
        counts.unlink()
    run('ctest', '--test-dir', build, '--output-on-failure', '--parallel', '4')
    tracefile = OUT / f'{name}.json'
    run(sys.executable, '-m', 'gcovr', '--root', '.', build,
        '--filter', '^(firmware|aux_controller|protocol|hwcaps|fixture|host)/',
        '--exclude', '.*/(test|tests|third_party)/', '--exclude', '^host/test/', '--exclude', '^host/cmake/',
        '--exclude-throw-branches', '--exclude-unreachable-branches',
        '--gcov-ignore-parse-errors=negative_hits.warn_once_per_file',
        '--merge-mode-functions=separate', '--json', tracefile)
    return tracefile


def python_suites(report):
    rc = OUT / 'coveragerc'
    rc.write_text(COVERAGERC.format(data=OUT / 'python.coverage'))
    run(sys.executable, '-m', 'coverage', 'erase', f'--rcfile={rc}')  # drop data from an earlier run
    for suite in PY_SUITES:
        run(sys.executable, '-m', 'coverage', 'run', f'--rcfile={rc}', *suite)
    run(sys.executable, '-m', 'coverage', 'combine', f'--rcfile={rc}')
    run(sys.executable, '-m', 'coverage', 'html', f'--rcfile={rc}', '-d', report / 'python')
    run(sys.executable, '-m', 'coverage', 'json', f'--rcfile={rc}', '-o', report / 'python.json')
    run(sys.executable, '-m', 'coverage', 'xml', f'--rcfile={rc}', '-o', report / 'python.xml')
    run(sys.executable, '-m', 'coverage', 'report', f'--rcfile={rc}', '--sort=cover')


def show(argv):
    """Query a saved coverage.json: folder roll-ups, one folder's contents, or one file."""
    parser = argparse.ArgumentParser(prog='coverage.py show',
                                     description='Coverage by folder or file from a saved coverage.json '
                                                 '(no rebuild). Weakest (most uncovered lines) first.')
    parser.add_argument('path', nargs='?', default='', help='folder or file, relative to the repo root')
    parser.add_argument('--depth', type=int, default=1, help='folder levels below PATH to list (default 1)')
    parser.add_argument('--limit', type=int, default=0, help='show at most this many rows (default all)')
    parser.add_argument('--json', action='store_true', help='print JSON instead of a table')
    parser.add_argument('--report', type=Path, default=OUT / 'report/coverage.json')
    args = parser.parse_args(argv)
    if not args.report.is_file():
        parser.error(f'{args.report} not found: run python3 tools/coverage.py first')
    data = json.loads(args.report.read_text())
    files = data['files']
    path = args.path.strip('/').removeprefix('./')
    match = next((f for f in files if f['path'] == path), None)
    if match:
        if args.json:
            print(json.dumps(match, indent=1))
        else:
            functions = f", functions {pct(match['functions'])}" if 'functions' in match else ''
            print(f"{match['path']}: lines {pct(match['lines'])}, branches {pct(match['branches'])}{functions}")
            untested = match.get('uncovered_functions', [])
            print(f'functions no test calls: {len(untested) or "none"}')
            for function in untested:
                print(f"  {function['line']}: {function['name']}")
            print(f"uncovered lines: {match['uncovered_lines'] or 'none'}")
        return 0
    folders = folder_totals(files)
    if path and path not in folders:
        parser.error(f'{path!r} is not a measured folder or file (code built only for targets is not measured)')
    base = len(path.split('/')) if path else 0
    rows = {}
    for f in files:
        if path and not f['path'].startswith(path + '/'):
            continue
        parts = f['path'].split('/')
        if len(parts) - base <= args.depth:  # a file at most --depth levels down
            rows[f['path']] = dict(f, kind='file')
        else:
            key = '/'.join(parts[:base + args.depth])
            rows[key] = dict(folders[key], kind='folder')
    rows = weakest_first(rows.values())
    if args.limit:
        rows = rows[:args.limit]
    scope = folders[path] if path else {'path': '.', 'files': len(files), **totals(files)}
    if args.json:
        keep = ('path', 'kind', 'files', 'lines', 'branches', 'uncovered_lines')
        print(json.dumps({'path': scope['path'], 'lines': scope['lines'], 'branches': scope['branches'],
                          'commit': data.get('commit'),
                          'entries': [{k: r[k] for k in keep if k in r} for r in rows]}, indent=1))
        return 0
    print(f"{scope['path']}: lines {pct(scope['lines'])}, branches {pct(scope['branches'])} "
          f"({scope['files']} files, commit {str(data.get('commit'))[:9]})")
    width = max([len(r['path']) + (1 if r['kind'] == 'folder' else 0) for r in rows] + [4])
    print(f"{'path':{width}}  {'lines':>22}  {'branches':>22}  {'uncovered':>9}")
    for r in rows:
        name = r['path'] + ('/' if r['kind'] == 'folder' else '')
        print(f"{name:{width}}  {pct(r['lines'], True):>22}  {pct(r['branches'], True):>22}  {uncovered(r):>9}")
    return 0


def pct(m, counts=False):
    text = '-' if m['percent'] is None else f"{m['percent']:.1f}%"
    return f"{text} ({m['covered']}/{m['total']})" if counts else text


def main():
    if sys.argv[1:2] == ['show']:
        return show(sys.argv[2:])
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0],
                                     epilog='Then: tools/coverage.py show [PATH] [--depth N] [--json]')
    parser.add_argument('--only', nargs='+', choices=[*CPP_SUITES, 'python'],
                        help='suites to run (default: all, or with --diff the ones the change touches)')
    parser.add_argument('--gui', action='store_true', help='build the host superbuild with the Qt GUI')
    parser.add_argument('--diff', nargs='?', const='origin/main', metavar='BASE',
                        help='also report changed lines since BASE (default origin/main) that no test runs')
    args = parser.parse_args()
    if args.only:
        selected = args.only
    elif args.diff:
        selected = suites_for_diff(args.diff)
    else:
        selected = [*CPP_SUITES, 'python']
    report = OUT / 'report'
    shutil.rmtree(report, ignore_errors=True)
    (report / 'cpp').mkdir(parents=True)
    if not selected:
        (report / 'diff-coverage.json').write_text(json.dumps(
            {'format': 'drivelink-diff-coverage/1', 'base': args.diff, 'total_changed_measured_lines': 0,
             'total_uncovered_lines': 0, 'percent_covered': None,
             'note': 'No change since the base touches code these suites measure.', 'files': []}, indent=1) + '\n')
        print('no measured code changed; nothing to run')
        return 0
    tracefiles = [cpp_suite(name, args.gui) for name in CPP_SUITES if name in selected]
    if tracefiles:
        adds = [arg for path in tracefiles for arg in ('--add-tracefile', path)]
        run(sys.executable, '-m', 'gcovr', '--root', '.', *adds, '--merge-mode-functions=separate',
            '--html-nested', report / 'cpp/index.html', '--cobertura', report / 'cobertura.xml',
            '--txt', report / 'summary.txt', '--json', report / 'cpp.json',
            '--json-summary', report / 'cpp-summary.json', '--print-summary')
    if 'python' in selected:
        python_suites(report)
    write_summary(report, selected)
    if args.diff:
        diff_coverage(report, args.diff)
    print(f'reports: {report}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
