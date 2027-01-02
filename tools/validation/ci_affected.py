"""CI job graph, architecture matrices, and --affected selection."""
import json
import subprocess
import sys

from . import checks, config, pathspecs, state

# What the installed GUI's smoke test runs: no check reads host/test for it.
INSTALLED_GUI_SMOKE = ('host/test/installed_gui_smoke.py', 'host/test/sim_package.py', 'host/test/ota_fixture.py')
# The same of the installer's update test. host-windows-tests covers its probe and index tools.
APP_RELEASE_SMOKE = ('host/test/app_release_smoke.py', 'host/test/app_installation.py')
# The updates of the packages, and the tools that make its index.
UBUNTU_UPDATE_SMOKE = ('host/test/ubuntu_update_smoke.py', 'tools/channel_index.py', 'tools/ed25519.py', 'tools/package_record.py')

# CI jobs of .github/workflows/ci.yml (the tag-only jobs and the ones that report
# the result aside): the checks each runs and the jobs it needs. `--affected`
# turns changed files into these jobs' run flags and architecture matrices. A
# draft PR leaves out the Windows host, package, ROS and guide jobs
# (draft=False, ci_gate/D-6).
CI_JOBS = {
    'host-windows-tests': config.CiJob(('host-win',), draft=False),
    'host-windows-package': config.CiJob(('installer',), inputs=(*INSTALLED_GUI_SMOKE, *APP_RELEASE_SMOKE), draft=False),
    'host-linux-tests': config.CiJob(('host-linux',)),
    'agent': config.CiJob(('agent',)),
    'ros': config.CiJob(('ros',), draft=False),
    'linux-package': config.CiJob(('deb',), draft=False),
    'linux-install': config.CiJob(('deb',), needs=('linux-package',),  # installs the job's .deb
                                   inputs=('host/test/installed_packages_smoke.py', *UBUNTU_UPDATE_SMOKE, *INSTALLED_GUI_SMOKE),
                                   draft=False),
    'ros-deb': config.CiJob(('ros-deb',), draft=False),
    'apt-repo': config.CiJob(('apt-repo',), needs=('linux-package', 'ros-deb'), draft=False),
    'apt-install': config.CiJob(('ros-deb-install',), needs=('apt-repo',), draft=False),
    # The release images build in firmware-package, so fw-s3 and its XiP
    # siblings stay local.
    'firmware': config.CiJob(('fw-s3-hil-app', 'fw-s3-bench')),
    'aux-s3': config.CiJob(('aux-s3',)),
    'firmware-package': config.CiJob(('fw-s3-package',)),
    # Runs the images of the two jobs above, also on a draft (simulation/D-47).
    'qemu-s3': config.CiJob(('qemu-s3',), needs=('firmware', 'firmware-package')),
    # The F411 aux image uses the same Arm toolchain, so it builds in this job.
    'fw-h723': config.CiJob(('fw-h723', 'fw-h723-package', 'aux-f411')),
    'fixture': config.CiJob(('fixture',)),
    # docs.yml is the guide's PR check, so a guide change alone doesn't build the
    # packages this job needs; it runs on PRs when its own inputs change (the
    # screenshot list is rendered by host-linux-tests and checked here).
    'guide-preview': config.CiJob(('guide',), needs=('host-linux-tests', 'firmware-package', 'apt-repo'),
                                   inputs=('tools/apt_repo.py', 'tools/package_fw.py', 'guide/screenshots.json'),
                                   pr_checks=False, draft=False),
    'hil-unit': config.CiJob(('hil-unit',)),
    'vscode': config.CiJob(('vscode',)),
    'dup': config.CiJob(('dup',)),
    'lint': config.CiJob(('lint',)),
    'codeql': config.CiJob(('codeql',)),
    'layers': config.CiJob(('layers',)),
    'clang-tidy': config.CiJob(('clang-tidy',)),
    'clang-tidy-host': config.CiJob(('clang-tidy-host',)),
    'clang-tidy-ros': config.CiJob(('clang-tidy-ros',)),
    'native-tests': config.CiJob(('gen', 'native', 'aux-native')),
    'faults': config.CiJob(('faults',)),
    'tools-linux': config.CiJob(('tools',)),
    'tools-windows': config.CiJob(('tools',)),
    'docs': config.CiJob(('docs',)),
}

# Architecture matrices in .github/workflows/ci.yml. PRs run amd64; pushes,
# tags, workflow_dispatch, and PRs labelled ci:full (every job) run every cell.
CI_ARCHES = ('amd64', 'arm64')
PR_ARCHES = ('amd64',)
CI_MATRICES = {
    'linux-package': (
        {'release': '26.04', 'arch': 'amd64', 'runner': 'ubuntu-latest', 'profile': 'host', 'image_key': 'image-host'},
        {'release': '26.04', 'arch': 'arm64', 'runner': 'ubuntu-24.04-arm', 'profile': 'host', 'image_key': 'image-host'},
        {'release': '24.04', 'arch': 'amd64', 'runner': 'ubuntu-latest', 'profile': 'agent', 'image_key': 'image-agent-2404'},
        {'release': '24.04', 'arch': 'arm64', 'runner': 'ubuntu-24.04-arm', 'profile': 'agent', 'image_key': 'image-agent-2404'},
    ),
    'linux-install': (
        {'release': '26.04', 'arch': 'amd64', 'runner': 'ubuntu-latest'},
        {'release': '26.04', 'arch': 'arm64', 'runner': 'ubuntu-24.04-arm'},
        {'release': '24.04', 'arch': 'amd64', 'runner': 'ubuntu-latest'},
        {'release': '24.04', 'arch': 'arm64', 'runner': 'ubuntu-24.04-arm'},
    ),
    'ros-deb': (
        {'distro': 'lyrical', 'arch': 'amd64', 'runner': 'ubuntu-latest'},
        {'distro': 'lyrical', 'arch': 'arm64', 'runner': 'ubuntu-24.04-arm'},
        {'distro': 'jazzy', 'arch': 'amd64', 'runner': 'ubuntu-latest'},
        {'distro': 'jazzy', 'arch': 'arm64', 'runner': 'ubuntu-24.04-arm'},
    ),
    'apt-install': (
        {'release': '26.04', 'distro': 'lyrical', 'arch': 'amd64', 'runner': 'ubuntu-latest'},
        {'release': '26.04', 'distro': 'lyrical', 'arch': 'arm64', 'runner': 'ubuntu-24.04-arm'},
        {'release': '24.04', 'distro': 'jazzy', 'arch': 'amd64', 'runner': 'ubuntu-latest'},
        {'release': '24.04', 'distro': 'jazzy', 'arch': 'arm64', 'runner': 'ubuntu-24.04-arm'},
    ),
}

# A change here selects every check: the commands or the jobs themselves moved.
SELECTS_ALL = ['.github', 'tools/validate.py', 'tools/validation', 'tools/ci.Dockerfile']


def _names(listing):
    return [path for path in listing.decode('utf-8', 'surrogateescape').split('\0') if path]


def every_check():
    """The names of the checks a change can select: all but the nightly ones."""
    return [c.name for c in checks.CHECKS if not c.nightly]


def affected(rev, local=False):
    """(check names, job names, reason): the checks the commits since the merge
    base with `rev` touch, and the CI jobs whose own `inputs` they touch. No
    revision, a change in SELECTS_ALL, or a git error selects every check and
    job (fail open).

    `local` is `validate.py affected` on a PC: it also counts
    uncommitted and untracked files, and a SELECTS_ALL change doesn't widen
    the selection: the validator's own files (every check lists them so its
    cached pass is dropped) select only `gen` and `tools`, which runs the
    validator's tests. CI still runs every job for such a change."""
    everything = every_check()
    all_jobs = list(CI_JOBS)
    if rev is None:
        return everything, all_jobs, 'no base revision: every check'

    try:
        # One git process for the whole list (pathspecs.py matches it). Without
        # rename pairing a moved file lists both its old and new path, as a
        # `git diff -- <pathspec>` per check would see it.
        files = _names(state.git('diff', '--name-only', '--no-renames', '-z', f'{rev}...HEAD', '--'))
        if local:
            files += _names(state.git('diff', '--name-only', '--no-renames', '-z', 'HEAD', '--'))
            files += _names(state.git('ls-files', '--others', '--exclude-standard', '-z'))

        def changed(*spec):
            return any(pathspecs.matches(path, spec) for path in files)
        if changed(*SELECTS_ALL) and not local:
            return everything, all_jobs, f"{' or '.join(SELECTS_ALL)} changed: every check"
        def own(check):
            spec = checks.check_pathspec(check)
            return [s for s in spec if s not in checks.VALIDATE_INPUTS] if local else spec
        selected_checks = [c.name for c in checks.CHECKS if not c.nightly and changed(*own(c))]
        if local and 'qemu-s3' in selected_checks:
            # The builds of the images it runs, as CI_JOBS' `needs` brings them in CI. A build that is up to date is reused.
            builds = next(c.after for c in checks.CHECKS if c.name == 'qemu-s3')
            selected_checks = [c.name for c in checks.CHECKS if c.name in {*selected_checks, *builds}]
        jobs = [job for job, spec in CI_JOBS.items() if spec.inputs and changed(*spec.inputs)]
        return selected_checks, jobs, f'changes since {rev}'
    except (OSError, subprocess.CalledProcessError) as error:
        detail = getattr(error, 'stderr', b'') or b''
        detail = detail.decode('utf-8', 'replace').strip() or str(error)
        return everything, all_jobs, f'git diff failed ({detail}): every check'


def ci_jobs(selected_checks, jobs=(), pr=False, draft=False):
    """{job: run} for CI_JOBS: a job runs when one of its checks is selected
    (on a PR, only for jobs with pr_checks), it is in `jobs` (its own inputs
    changed), or a running job needs it. A `draft` runs only the jobs marked for
    it, which need no other."""
    run = {job for job, spec in CI_JOBS.items()
           if (spec.pr_checks or not pr) and set(spec.checks) & set(selected_checks)} | set(jobs)
    if draft:
        run = {job for job in run if CI_JOBS[job].draft}
    pending = list(run)
    while pending:
        for need in CI_JOBS[pending.pop()].needs:
            if need not in run:
                run.add(need)
                pending.append(need)
    return {job: job in run for job in CI_JOBS}


def ci_matrices(arches=CI_ARCHES):
    """{job: {'include': [cell, ...]}} for the matrix jobs filtered by `arches`."""
    wanted = set(arches)
    return {
        job: {'include': [dict(cell) for cell in cells if cell['arch'] in wanted]}
        for job, cells in CI_MATRICES.items()
    }


def print_affected(rev, full=False, draft=False):
    """Print the selection for CI. `full` (the ci:full PR label) selects every
    check and job on every architecture, whatever the commits touch. `draft`
    leaves out the jobs a draft PR doesn't run; a git error still selects them all."""
    if full:
        selected_checks, own, reason = every_check(), list(CI_JOBS), 'ci:full: every check'
    else:
        selected_checks, own, reason = affected(rev)
    everything = rev is None or full or reason.startswith('git diff failed')
    draft = draft and not everything
    jobs = ci_jobs(selected_checks, own, pr=rev is not None, draft=draft)
    arches = list(CI_ARCHES if everything else PR_ARCHES)
    matrices = ci_matrices(arches)
    if reason.startswith('git diff failed') and config.GROUPS:
        print(f'::warning::validate.py --affected: {reason}', file=sys.stderr, flush=True)
    print(f"Affected checks ({reason}): {', '.join(selected_checks) or 'none'}", file=sys.stderr)
    print(f"CI jobs to run: {', '.join(job for job, on in jobs.items() if on) or 'none'}", file=sys.stderr)
    print(f"CI architectures: {', '.join(arches)}", file=sys.stderr)
    if draft:
        print('Draft: the other affected jobs run when the PR is ready, or with the label ci:affected', file=sys.stderr)
    print(json.dumps({'checks': selected_checks, 'jobs': jobs, 'arches': arches, 'matrices': matrices, 'draft': draft},
                     separators=(',', ':')), flush=True)
    return 0
