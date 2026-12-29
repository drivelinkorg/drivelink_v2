"""CLI argument parsing and top-level orchestration for tools/validate.py."""
import argparse
import os
import sys
import time

from . import checks, ci_affected, ci_images, config, report, scheduler, slots, state, toolchains

DESCRIPTION = 'Run DriveLink\'s validation checks: one list, used locally and by CI.'


def build_parser():
    parser = argparse.ArgumentParser(description=DESCRIPTION)
    parser.add_argument('mode', nargs='?', choices=['quick', 'full', 'affected'], default='quick',
                        help='quick: before a push, gen, dup, lint, layers and docs (compiles nothing); affected: the checks CI would select for the changes since --base, '
                             'uncommitted ones included, that this OS can run; full: every check but the nightly ones')
    parser.add_argument('--base', default='origin/main', metavar='REV',
                        help='with the affected mode, the revision to compare with (default origin/main)')
    parser.add_argument('--only', nargs='+', metavar='CHECK', help='run just these checks')
    parser.add_argument('--skip', nargs='+', metavar='CHECK', help='leave these checks out')
    parser.add_argument('--force', action='store_true', help='also run checks whose code is unchanged')
    parser.add_argument('--fail-fast', action='store_true', help='stop at the first failure')
    parser.add_argument('--jobs', type=int, default=os.cpu_count() or 4,
                        help='compile jobs for the CMake builds (default: all CPUs)')
    parser.add_argument('--concurrency', choices=config.CONCURRENCY_LEVELS, default=None,
                        help='check scheduling level: serial, builds (default locally), or full')
    parser.add_argument('--max-builds', type=int, default=config.DEFAULT_MAX_BUILDS, metavar='N',
                        help=f'concurrent build steps under builds/full concurrency (default: {config.DEFAULT_MAX_BUILDS})')
    parser.add_argument('-v', '--verbose', action='store_true', help='show the command output')
    parser.add_argument('--list', action='store_true', help='list the checks and exit')
    parser.add_argument('--deps-key', action='store_true',
                        help='print the FetchContent cache key and exit')
    parser.add_argument('--affected', nargs='?', const='', metavar='REV',
                        help='print (JSON) the checks, CI jobs, and matrices the commits since the merge '
                             'base with REV touch, and exit; without REV, all of them')
    parser.add_argument('--full', action='store_true',
                        help='with --affected, select every check and CI job on every architecture '
                             '(the ci:full PR label)')
    parser.add_argument('--draft', action='store_true',
                        help='with --affected REV, only the CI jobs a draft PR runs')
    parser.add_argument('--ci-images', action='store_true',
                        help='print prebuilt CI image refs (and missing GHCR builds with --check-ghcr) and exit')
    parser.add_argument('--owner', default='drivelinkorg',
                        help='repository owner for ghcr.io/<owner>/drivelink-ci tags')
    parser.add_argument('--jobs-json', default=None,
                        help='JSON from --affected (or jobs mapping) to scope --check-ghcr')
    parser.add_argument('--check-ghcr', action='store_true',
                        help='with --ci-images, query GHCR for missing image tags/architectures')
    parser.add_argument('--allow-push', action='store_true',
                        help='with --ci-images --check-ghcr, emit build/manifest matrices for missing tags')
    parser.add_argument('--stock', action='store_true',
                        help='with --ci-images, emit stock ubuntu:/ros: image refs without querying GHCR')
    parser.add_argument('--image-epoch', default=None, metavar='YYYY-MM',
                        help='override the monthly UTC epoch used in prebuilt CI image tags')
    return parser


def main(argv=None):
    parser = build_parser()
    args = parser.parse_args(argv)
    if args.max_builds < 1:
        parser.error('--max-builds must be at least 1')
    try:
        slots.slot_count()
    except config.Unavailable as error:
        parser.error(str(error))
    sys.stdout.reconfigure(errors='replace')

    if args.affected is not None:
        return ci_affected.print_affected(args.affected or None, full=args.full, draft=args.draft)

    if args.ci_images:
        return ci_images.print_ci_images(
            args.owner,
            jobs_json=args.jobs_json,
            check_ghcr=args.check_ghcr,
            allow_push=args.allow_push,
            stock=args.stock,
            epoch=args.image_epoch,
        )

    if args.deps_key:
        print(toolchains.deps_cache_key())
        return 0

    if args.list:
        for check in checks.CHECKS:
            print(f"{check.name:<11} {check.about}{' (Windows only)' if check.windows_only else ''}{' (nightly)' if check.nightly else ''}")
        return 0

    only, left_to_ci = args.only, []
    if args.mode == 'affected':
        if args.only:
            parser.error('the affected mode picks its own checks; use --skip to leave some out')
        picked, _, reason = ci_affected.affected(args.base, local=True)
        if reason.startswith('git diff failed'):
            parser.error(f'affected: {reason.removesuffix(": every check")}')
        here = [c.name for c in checks.CHECKS if config.WINDOWS or not c.windows_only]
        left_to_ci = [name for name in picked if name not in here]
        only = [name for name in picked if name in here and name not in (args.skip or [])]
        print(f"Affected checks ({reason}): {', '.join(picked) or 'none'}", flush=True)
        if not only:
            print('Nothing to run here' + (f"; left to CI: {', '.join(left_to_ci)}" if left_to_ci else '') + '.')
            return 0
    chosen, left_out = checks.select(args.mode, only, args.skip)
    concurrency = args.concurrency or config.default_concurrency()
    report_doc = {
        'schema_version': 1,
        'started_at': config.utc_now(),
        'finished_at': None,
        'concurrency': concurrency,
        'source': state.source_snapshot(),
        'request': {'mode': args.mode, 'only': args.only, 'skip': args.skip,
                    'base': args.base if args.mode == 'affected' else None,
                    'force': args.force, 'fail_fast': args.fail_fast,
                    'concurrency': concurrency, 'max_builds': args.max_builds},
        'status': None,
        'full_gate_passed': False,
        'hardware_status': 'not_run',
        'omitted_checks': left_out,
        'checks': [],
    }
    records = {}
    for check in checks.CHECKS:
        if check.windows_only and not config.WINDOWS:
            continue
        record = {'name': check.name, 'status': 'not_selected',
                  'input_fingerprint': None, 'duration_seconds': None,
                  'steps': None, 'log_path': None, 'failure_reason': None,
                  'diagnostic_excerpt': None, 'execution': None,
                  'compiler_crash_retried': None, 'ccache': None,
                  'concurrency': None}
        records[check.name] = record
        report_doc['checks'].append(record)

    verbose = args.verbose or config.GROUPS
    config.OUT.mkdir(parents=True, exist_ok=True)
    state_file = config.OUT / 'state.json'
    worktree_state = state.load_worktree_state(state_file)
    passes_file = state.shared_passes_path()
    shared_passes = state.load_shared_passes(passes_file)

    current_wt = (report_doc['source'].get('worktree')
                  if isinstance(report_doc.get('source'), dict) else None) or str(config.ROOT.resolve())
    work = scheduler.resolve_work_plan(chosen, args.jobs, args.force, worktree_state, shared_passes, current_wt)

    title = ' '.join(args.only) if args.only else args.mode
    summary = [f"DriveLink validation ({title}) at {state.revision()}, {time.strftime('%Y-%m-%d %H:%M')}"]
    print(summary[0], flush=True)
    for check, _, _, result, _, _ in work:
        if result and result.startswith('UNAVAILABLE'):
            print(f"  {check.name} cannot run here ({result.partition(': ')[2]})", flush=True)
    if args.mode == 'affected':
        # This run leaves what this PC can't run to CI instead of failing on it.
        missing = [item for item in work if item[3] and item[3].startswith('UNAVAILABLE')]
        left_to_ci += [f"{item[0].name} ({item[3].partition(': ')[2]})" for item in missing]
        unbuilt = {item[0].name for item in missing}
        for item in work:
            if item[0].name == 'qemu-s3' and item not in missing and unbuilt.intersection(item[0].after):
                missing.append(item)
                left_to_ci.append(f"qemu-s3 (needs the output of {', '.join(sorted(unbuilt.intersection(item[0].after)))})")
        work = [item for item in work if item not in missing]
    report_doc['left_to_ci'] = left_to_ci

    if concurrency == 'serial':
        summary.extend(scheduler.run_serial(
            work, records, report_doc, worktree_state, state_file, passes_file, shared_passes,
            verbose, args.fail_fast, concurrency,
        ))
    else:
        summary.extend(scheduler.run_scheduled(
            work, records, report_doc, worktree_state, state_file, passes_file, shared_passes,
            verbose, args.fail_fast, concurrency, args.max_builds,
        ))
    bad = sum(1 for check, *_ in work if records[check.name]['status'] not in ('passed', 'reused'))

    if left_to_ci:
        summary.append(f"  left to CI: {', '.join(left_to_ci)}")
    if left_out:
        summary.append(f"  not selected: {', '.join(left_out)}")
    summary.append('  hardware: not run (this script never flashes a board or opens a port)')
    verdict = f'FAIL ({bad} of {len(work)} checks)' if bad else 'PASS'
    if not bad and left_out:
        verdict += f' for {len(work)} of {len(work) + len(left_out)} checks; not the full gate'
    summary.append(f'Result: {verdict}')
    print('\n'.join(summary[-(2 + bool(left_out) + bool(left_to_ci)):]), flush=True)
    report.write_summary_text(summary)
    report_doc['finished_at'] = config.utc_now()
    report_doc['status'] = 'failed' if bad else 'passed'
    report_doc['full_gate_passed'] = args.mode == 'full' and not left_out and not bad
    report.write_report(report_doc)
    if config.GROUPS:
        report.write_github_summary(report_doc)
    return 1 if bad else 0
