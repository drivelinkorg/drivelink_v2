"""Linux checks in CI's prebuilt images, where the machine lacks their toolchain (ci_gate/D-27).

`plan(check, jobs)` is the check's own plan. When a tool is missing on Linux and
Docker is there, it is one step instead: this checkout's validate.py, run for that
check in the image its CI job uses. `tools/dev.py` runs itself again the same way.

The checkout is mounted at its own path, so build folders and Git worktrees work
on both sides. Files belong to the user who started it. The compiler and dependency
caches of the images are kept in ~/.cache/drivelink/ci-images.
"""
import datetime
import functools
import os
from pathlib import Path
import shutil
import subprocess
import sys

from . import ci_images, config, slots, state, toolchains, workspace

# The image of each check that may run in one: that of the check's CI job.
# Native tests are not here: any distribution's compiler runs them.
IMAGES = {
    'host-linux': 'image-host', 'agent': 'image-agent-2604',
    'fw-h723': 'image-arm', 'fw-h723-package': 'image-arm', 'aux-f411': 'image-arm', 'fixture': 'image-arm',
    'clang-tidy': 'image-arm', 'clang-tidy-host': 'image-host', 'clang-tidy-ros': 'image-ros-lyrical',
    'faults': 'image-host', 'renode-h723': 'image-host',
}
OWNER = 'drivelinkorg'
INSIDE = config.CI_IMAGE_VARIABLE  # set in the container, which never starts another
CA_BUNDLE = '/etc/ssl/certs/ca-certificates.crt'  # Ubuntu's, read by curl, CMake, Git and Python


def usable():
    """Whether a missing toolchain may be replaced by an image on this machine."""
    return not config.WINDOWS and not config.CI and not os.environ.get(INSIDE) and bool(shutil.which('docker'))


def last_month(today=None):
    today = today or datetime.datetime.now(datetime.timezone.utc).date()
    return (today.replace(day=1) - datetime.timedelta(days=1)).strftime('%Y-%m')


def refs(key):
    """This month's image, then last month's: a new month's tag exists only once CI has built it."""
    spec = next(spec for spec in ci_images.CI_IMAGES if spec.key == key)
    return [ci_images.ci_image_ref(spec, OWNER), ci_images.ci_image_ref(spec, OWNER, epoch=last_month())]


def docker(*args):
    return subprocess.run(['docker', *args], capture_output=True, text=True, errors='replace')


@functools.cache
def image(key):
    """The reference of an image that is on this machine, pulled when it isn't."""
    toolchains.need_running_docker()
    problems = []
    for ref in refs(key):
        if docker('image', 'inspect', ref).returncode == 0:
            return ref
        print(f'Pulling the CI image {ref}', file=sys.stderr, flush=True)
        done = docker('pull', '--quiet', ref)
        if done.returncode == 0:
            return ref
        problems.append((done.stderr.strip().splitlines() or ['no message'])[-1])
    raise config.Unavailable(
        f'no CI image could be pulled ({"; ".join(dict.fromkeys(problems))}). CI builds a new one '
        'when a change to tools/setup_linux.sh is on main; a cloud environment with limited network access must allow '
        'pkg-containers.githubusercontent.com (docs/cloud.md)')


def command(key, argv, env=()):
    """The `docker run` command for `argv` in the image, from the checkout's root; env: {name: value}."""
    ref = image(key)
    home = Path.home() / '.cache/drivelink/ci-images'
    home.mkdir(parents=True, exist_ok=True)
    mounts = [config.ROOT, home]
    common = state.git_common_dir()  # a worktree's Git data is outside it
    if common and not common.is_relative_to(config.ROOT.resolve()):
        mounts.append(common)
    out = ['docker', 'run', '--rm', '--init', '--user', f'{os.getuid()}:{os.getgid()}', '--workdir', str(config.ROOT)]
    for path in mounts:
        out += ['--volume', f'{path}:{path}']
    # A cloud session's proxy signs HTTPS with its own certificate.
    bundle = os.environ.get('SSL_CERT_FILE')
    if bundle and Path(bundle).is_file():
        out += ['--volume', f'{bundle}:{CA_BUNDLE}:ro']
    # Ctrl+C has to reach the build's whole process group, not only its first process.
    variables = {'HOME': home, INSIDE: ref, 'TINI_KILL_PROCESS_GROUP': '1'}
    if os.environ.get('CCACHE_DISABLE'):
        variables['CCACHE_DISABLE'] = os.environ['CCACHE_DISABLE']
    for name, value in {**variables, **dict(env)}.items():
        out += ['--env', f'{name}={value}']
    return [*out, ref, *argv]


def plan(check, jobs):
    """The check's steps, or the one step that runs it in its CI image. Raises Unavailable."""
    try:
        return check.plan(jobs)
    except workspace.SettingError:
        raise
    except config.Unavailable as missing:
        key = IMAGES.get(check.name)
        if not key or not usable():
            raise
        out = f'build/validate/ci-image/{check.name}'
        try:
            argv = command(key, ['python3', 'tools/validate.py', '--only', check.name, '--force', '--verbose',
                                 '--jobs', jobs],
                           # Its report must not replace this run's, and this run holds the build slot.
                           {config.OUT_VARIABLE: out, slots.VARIABLE: '0'})
        except config.Unavailable as error:
            raise config.Unavailable(f'{missing}; its CI image: {error}') from None
        return [config.Step('in the CI image', argv, kind='build',
                            inner_report=config.ROOT / out / 'summary.json')]
