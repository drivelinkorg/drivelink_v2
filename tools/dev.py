#!/usr/bin/env python3
"""Everyday development commands, with each toolchain set up as validate.py does.

  fw build|menuconfig|size|fullclean   idf.py on firmware/targets/esp32s3/ (generic image, build/)
  host configure|build [TARGET...]     this OS's debug preset of host/superbuild
  host test [REGEX]                    every test, or those whose CTest name matches
  native test [NAME]                   the firmware's native tests, or those with NAME in
                                       their name; with a * in it, NAME is the whole name
  aux-native test [NAME]               the same for the aux controller's
  native|aux-native debug-build        build their test programs with debug information,
                                       in build/dev/debug/, for the VS Code entries
  vdev [OPTION...]                     the virtual device, on tcp://127.0.0.1:8765 unless
                                       --port or --pty says otherwise; every option goes
                                       to drivelink-vdev (--help shows them)
  vdev --reset [--board ID]            remove the kept state of that board, or of every
                                       board, instead of starting it
  scenario [--board ID | --state DIR | --scenario-file PATH] ACTION [ARGUMENT...]
                                       send one scenario action to a running vdev and
                                       print its answer (host/vdev/README.md); builds nothing
  gui [--vdev | --endpoint URL]        build and open the GUI; --vdev starts (and
                                       then stops) a virtual device for it;
                                       --endpoint auto (or serial://auto) is the
                                       board's port from bench.local.toml
  cli ARGS...                          build and run drivelink-cli
  guide setup|build|serve              the Astro user guide (npm ci and Playwright's
                                       Chromium first when either is missing)
  notices                              rewrite the third-party notices

The test commands build only the programs the tests need, with at most four
compile jobs, and fail when no test matches. They take no build slot, so they
don't wait for a validate.py that is building.

The VS Code tasks (.vscode/tasks.json) call these. vdev keeps a state folder for each
board in build/dev/vdev/, with its scenario file; the --vdev GUI's settings are in
build/dev/ too. Flash with tools/bench_fw.py (its default
image is r8-xip; --image generic flashes the build here): nothing
here writes to a board, except what you do in the GUI or ask the CLI for.

Exit codes: 0 ok, 1 failed or a tool's own code, 2 a prerequisite is missing,
130 Ctrl+C.
"""
import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import threading

import bench_port
import cmake_tests
import jtag
import package_common
from validation import config, containers, plans, toolchains, workspace

ROOT = config.ROOT
WINDOWS = config.WINDOWS
OUT = ROOT / 'build' / 'dev'  # ignored by .gitignore (build/)
DEBUG_BUILDS = {name: OUT / 'debug' / name for name in ('native', 'aux-native')}  # named by .vscode/launch.json
VDEV_STATES = OUT / 'vdev'  # one folder for each board
OLD_VDEV_STATE = OUT / 'vdev-state'  # one for all boards, before simulation/D-55
GUI_SETTINGS = OUT / 'gui.ini'
VDEV_PORT = 8765  # vdev's default, as is the board
VDEV_BOARD = 'esp32s3_devkit'
GUIDE_NODE_MODULES = ROOT / 'guide' / 'node_modules'
TEST_JOBS = str(min(4, os.cpu_count() or 4))  # one test runs beside other builds on the PC
IDF_ACTIONS = {'build': ['build'], 'menuconfig': ['menuconfig'], 'size': ['size-components'],
               'fullclean': ['fullclean']}
NOTICES = [[], *(['--manifest', f'{folder}/notices.json', '--output', f'{folder}/THIRD_PARTY_NOTICES.txt']
                 for folder in (f'{config.FW_S3}/notices', f'{config.FW_H723}/notices',
                                f'{config.AUX_F411}/notices', f'{config.FIXTURE_DIR}/notices', 'host/notices'))]  # []: the GUI's, the script's default


class ToolError(Exception):
    """A clean error message for the user."""


def run(argv, cwd=ROOT, env=None):
    """Run in this terminal. Ctrl+C goes to the program; wait for it to end."""
    env = dict(os.environ) if env is None else env
    program = shutil.which(str(argv[0]), path=env.get('PATH'))
    if not program:
        raise config.Unavailable(f'{argv[0]} not found')
    print('$ ' + ' '.join(map(str, argv)), file=sys.stderr, flush=True)
    process = subprocess.Popen([program, *map(str, argv[1:])], cwd=cwd, env=env)
    while True:
        try:
            return process.wait()
        except KeyboardInterrupt:
            pass


def output_of(argv, cwd, env):
    """What a program prints on standard output; its errors go to this terminal."""
    program = shutil.which(str(argv[0]), path=env.get('PATH'))
    if not program:
        raise config.Unavailable(f'{argv[0]} not found')
    result = subprocess.run([program, *map(str, argv[1:])], cwd=cwd, env=env, stdout=subprocess.PIPE,
                            encoding='utf-8', errors='replace')
    if result.returncode:
        print(result.stdout, file=sys.stderr)
        raise ToolError(f'{argv[0]} failed (exit {result.returncode})')
    return result.stdout


def run_all(steps):
    """Run validation Steps until one fails."""
    for step in steps:
        code = run(step.argv, step.cwd, step.env)
        if code:
            return code
    return 0


# --- Firmware ---------------------------------------------------------------

def idf_command(args):
    return IDF_ACTIONS[args.action]


def firmware(args):
    env = toolchains.idf_env()
    idf_py = str(Path(env['IDF_PATH']) / 'tools' / 'idf.py')
    return run(['python', idf_py, *idf_command(args)], ROOT / config.FW_S3, env)


# --- Native tests -----------------------------------------------------------

def refresh(build_dir, configure, build):
    """Configure a new build folder, and an old one whose CMake files changed."""
    if not (build_dir / 'build.ninja').is_file():
        return run_all([configure])
    return run([*build.argv, '--target', 'build.ninja'], build.cwd, build.env)


class Native:
    """One native test project, with the steps of validate.py's check of it."""

    def __init__(self, plan, *options):
        self.configure, self.build, self.all_tests = plan(TEST_JOBS, *options)
        self.build_dir = ROOT / self.build.argv[self.build.argv.index('--build') + 1]

    def test(self, wanted=''):
        if not wanted:
            return run_all([self.configure, self.build, self.all_tests])
        code = refresh(self.build_dir, self.configure, self.build)
        if code:
            return code
        programs = cmake_tests.programs_with(self.build_dir, wanted)
        if not programs:
            raise ToolError(f'no test in {self.build.argv[2]} matches {wanted!r}')
        code = run([*self.build.argv, '--target', *programs], self.build.cwd, self.build.env)
        if code:
            return code
        chosen, ran = cmake_tests.doctest_filter(wanted), 0
        for program in (str(self.build_dir / name) for name in programs):
            # doctest passes when its filter matches nothing, so ask it for the number first.
            count = cmake_tests.case_count(output_of([program, '--count', chosen], self.build_dir, self.build.env))
            if count:
                ran += count
                code = run([program, chosen], self.build_dir, self.build.env) or code
        if not ran:
            raise ToolError(f'no test matching {wanted!r} is compiled in')
        return code


def native(args):
    plan = {'native': plans.plan_native, 'aux-native': plans.plan_aux_native}[args.command]
    if args.action == 'test':
        return Native(plan).test(args.name)
    if args.name:
        raise ToolError(f'{args.command} debug-build builds every test program and takes no name')
    tools = Native(plan, ['-DCMAKE_BUILD_TYPE=Debug'], DEBUG_BUILDS[args.command].relative_to(ROOT).as_posix())
    # An object that ccache takes from another worktree names that one's sources, so no breakpoint would bind.
    tools.build.env.pop('CCACHE_NOHASHDIR', None)
    return refresh(tools.build_dir, tools.configure, tools.build) or run_all([tools.build])


# --- Host -------------------------------------------------------------------

class Host:
    """This OS's debug preset, with the steps of validate.py's host check."""

    def __init__(self, jobs=None):
        jobs = jobs or str(os.cpu_count() or 4)
        if WINDOWS:
            self.preset, steps = 'windows-mingw', plans.plan_host_win(jobs)
        else:
            toolchains.linux_probe()
            self.preset, steps = 'linux', plans.plan_host('linux', 'linux', jobs)
        self.steps = {step.title: step for step in steps}
        self.build_dir = ROOT / 'host/superbuild/build' / self.preset
        self.env = dict(self.steps['build'].env or os.environ)
        if WINDOWS:  # the Qt DLLs, for running the programs
            self.env['PATH'] = f"{workspace.qt_root() / 'bin'};{self.env['PATH']}"

    def program(self, name):
        folder = name.removeprefix('drivelink-')
        return str(self.build_dir / folder / (name + ('.exe' if WINDOWS else '')))

    def configure(self):
        return run_all([self.steps['configure']])

    def build(self, targets=()):
        if not (self.build_dir / 'build.ninja').is_file():
            code = self.configure()
            if code:
                return code
        step = self.steps['build']
        return run([*step.argv, *(['--target', *targets] if targets else [])], step.cwd, step.env)

    def test(self, regex=''):
        if not regex:
            return self.build() or run_all([self.steps['test']])
        step = self.steps['test']
        code = refresh(self.build_dir, self.steps['configure'], self.steps['build'])
        if code:
            return code
        names = cmake_tests.ctest_names(output_of(
            ['ctest', '--preset', self.preset, '-R', regex, '--show-only=json-v1'], step.cwd, dict(step.env or os.environ)))
        if not names:
            raise ToolError(f'no host test matches {regex!r}')
        try:
            programs = cmake_tests.programs_of(self.build_dir, names)
        except LookupError as error:
            raise ToolError(error) from error
        code = self.build(programs) if programs else 0  # a Python test may need none
        return code or run(['ctest', '--preset', self.preset, '-R', regex, '--no-tests=error'], step.cwd, step.env)


def host(args):
    if args.action == 'test' and len(args.operands) > 1:
        raise ToolError('host test takes one regex')
    if args.action == 'test':
        return Host(TEST_JOBS).test(*args.operands)
    tools = Host()
    if args.action == 'configure':
        return tools.configure()
    return tools.build(args.operands)


# --- vdev -------------------------------------------------------------------

def option(args, name):
    """The value that vdev takes for `name`, its last one, or None. vdev itself complains about a missing one."""
    values = [value for word, value in zip(args[:-1], args[1:], strict=True) if word == name]
    return values[-1] if values else None


def vdev_state(board=None):
    """The state folder of a board (an hwcaps ID) in build/dev/vdev/."""
    board = VDEV_BOARD if board is None else board
    if not re.fullmatch(r'\w+', board, re.ASCII):  # it names a folder that --reset removes
        raise ToolError(f'{board!r} is not a board ID')
    return VDEV_STATES / board


def scenario_file(board=None, state=None):
    return (Path(state) if state else vdev_state(board)) / 'scenario'


def vdev_command(tools, args=()):
    """drivelink-vdev with the user's options, behind the defaults of those that dev.py fills in."""
    board, state = option(args, '--board'), option(args, '--state')
    need_free(Path(state) if state else vdev_state(board))  # before its scenario file goes
    defaults = []
    if state is None:
        defaults += ['--state', str(vdev_state(board))]
    if option(args, '--port') is None and '--pty' not in args:
        defaults += ['--port', str(VDEV_PORT)]
    if option(args, '--scenario-file') is None:
        leftover = scenario_file(board, state)
        leftover.unlink(missing_ok=True)  # vdev would run its action
        defaults += ['--scenario-file', str(leftover)]
    return [tools.program('drivelink-vdev'), *defaults, *args]


def need_vdev_port(args=()):
    """Refuse a port in use: on Windows two vdevs would share it. vdev picks a free one for port 0."""
    text = option(args, '--port') or str(VDEV_PORT)
    try:
        port = int(text, 16 if text.startswith('0x') else 10)  # as vdev reads it
    except ValueError:
        return  # vdev says so
    if '--pty' not in args and 0 < port < 65536 and jtag.listening(port):
        raise ToolError(f'port {port} is in use (another vdev? stop it first)')


def state_in_use(state):
    """Whether a vdev holds its lock on this state folder."""
    try:
        with (state / 'process.lock').open('r+b') as lock:  # Windows refuses it while vdev has it open
            if not WINDOWS:
                import fcntl
                fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except FileNotFoundError:
        return False
    except OSError:
        return True
    return False


def need_free(*states):
    busy = [str(state) for state in states if state_in_use(state)]
    if busy:
        raise ToolError(f'a running vdev uses {", ".join(busy)}; stop it first')


def reset_vdev(args):
    """Remove the state of one board, or everything in build/dev/vdev/ and the old folder."""
    if args and (len(args) != 2 or args[0] != '--board'):  # so it never removes a folder elsewhere
        raise ToolError('vdev --reset takes only --board ID')
    every = sorted(path for path in VDEV_STATES.glob('*') if path.is_dir()) + [OLD_VDEV_STATE]
    states = [vdev_state(args[1])] if args else every
    kept = [state for state in states if state.exists()]
    need_free(*kept)
    for state in kept:
        shutil.rmtree(state)
        print(f'vdev state removed: {state}')
    if not kept:
        print(f'no vdev state in {states[0] if args else VDEV_STATES}')
    return 0


def vdev(args):
    if '--reset' in args.args:
        return reset_vdev([word for word in args.args if word != '--reset'])
    asks_help = '--help' in args.args
    if not asks_help:
        need_vdev_port(args.args)
    tools = Host()
    code = tools.build(['drivelink-vdev'])
    if code:
        return code
    if asks_help:
        return run([tools.program('drivelink-vdev'), '--help'], env=tools.env)
    # In the caller's folder, where a relative path of theirs also counts for `scenario`.
    return run(vdev_command(tools, args.args), cwd=Path.cwd(), env=tools.env)


def scenario(args):
    bench_port.bench()  # puts host/test on the path
    from bench.scenario import send
    path = Path(args.scenario_file) if args.scenario_file else scenario_file(args.board, args.state)
    action = ' '.join([args.action, *args.arguments])
    try:
        print(send(path, action))
    except (AssertionError, ValueError) as error:  # refused, no answer, or nothing that vdev could read
        raise ToolError('; '.join([str(error), *getattr(error, '__notes__', [])])) from error
    if action.split()[0] in ('stats', 'aux-outputs'):
        print(Path(f'{path}.stats').read_text(encoding='utf-8'), end='')
    return 0


def start_vdev(tools):
    """Start vdev, echoing its output. Returns it and its endpoint once READY."""
    process = subprocess.Popen(vdev_command(tools), cwd=ROOT, env=tools.env, stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT, text=True, errors='replace')

    def echo():
        for line in process.stdout:
            print(line, end='', flush=True)

    for line in process.stdout:
        print(line, end='', flush=True)
        if line.startswith('READY '):
            threading.Thread(target=echo, daemon=True).start()
            return process, line.split(None, 1)[1].strip()
    package_common.stop(process)
    raise ToolError('drivelink-vdev did not print READY')


def gui(args):
    if args.vdev:
        need_vdev_port()
    endpoint = bench_port.resolve_endpoint(args.endpoint)  # before the build, so a missing board costs nothing
    tools = Host()
    code = tools.build(['drivelink-gui', *(['drivelink-vdev'] if args.vdev else [])])
    if code:
        return code
    program = tools.program('drivelink-gui')
    if not args.vdev:
        return run([program, *(['--endpoint', endpoint] if endpoint else [])], env=tools.env)
    OUT.mkdir(parents=True, exist_ok=True)
    device, endpoint = start_vdev(tools)
    try:
        return run([program, '--endpoint', endpoint, '--settings', str(GUI_SETTINGS)], env=tools.env)
    finally:
        package_common.stop(device)


def cli_arguments(argv):
    """drivelink-cli's arguments with `--endpoint auto` resolved (tools/bench_port.py)."""
    out = list(argv)
    for index, value in enumerate(out[:-1]):
        if value == '--endpoint':
            out[index + 1] = bench_port.resolve_endpoint(out[index + 1])
    return out


def cli(args):
    argv = cli_arguments(args.args)  # before the build, so a missing board costs nothing
    tools = Host()
    return (tools.build(['drivelink-cli'])
            or run([tools.program('drivelink-cli'), *argv], env=tools.env))


# --- Guide and notices ------------------------------------------------------

def guide_setup():
    """The guide's npm dependencies, then the Chromium that renders its Mermaid diagrams
    (handbook/D-37) into Playwright's cache for this user. On Linux the browser's
    libraries come from `sudo sh tools/setup_linux.sh guide`."""
    return (run(['npm', '--prefix', 'guide', 'ci'])
            or run(['npx', '--prefix', 'guide', 'playwright', 'install', 'chromium']))


def guide(args):
    toolchains.need_yaml()
    toolchains.need('node', 'npm', 'npx')
    if args.action == 'setup' or not GUIDE_NODE_MODULES.is_dir() or toolchains.guide_chromium() is None:
        code = guide_setup()
        if code or args.action == 'setup':
            return code
    return run([sys.executable, 'tools/guide.py', args.action])


def notices(args):
    return run_all([config.Step('notices', [sys.executable, 'host/gui/notices/gen_notices.py', '--write', *options])
                    for options in NOTICES])


def arguments(argv):
    if argv and argv[0] in ('cli', 'vdev'):  # every argument is the program's, but vdev --reset
        return argparse.Namespace(handler={'cli': cli, 'vdev': vdev}[argv[0]], args=argv[1:])
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest='command', required=True)
    command = sub.add_parser('fw')
    command.add_argument('action', choices=[*IDF_ACTIONS])
    command.set_defaults(handler=firmware)
    command = sub.add_parser('host')
    command.add_argument('action', choices=['configure', 'build', 'test'])
    command.add_argument('operands', nargs='*', help='targets to build, or a ctest regex')
    command.set_defaults(handler=host)
    for name in ('native', 'aux-native'):
        command = sub.add_parser(name)
        command.add_argument('action', choices=['test', 'debug-build'])
        command.add_argument('name', nargs='?', default='', help='test: part of a test name, or a pattern with *')
        command.set_defaults(handler=native)
    sub.add_parser('vdev', help='every argument but --reset goes to drivelink-vdev')
    command = sub.add_parser('scenario')
    device = command.add_mutually_exclusive_group()
    device.add_argument('--board', help=f'the board a vdev with the default state runs (default {VDEV_BOARD})')
    device.add_argument('--state', help="the vdev's --state")
    device.add_argument('--scenario-file', help="the vdev's --scenario-file")
    command.add_argument('action', help='as in host/vdev/README.md; one quoted string or several words')
    command.add_argument('arguments', nargs=argparse.REMAINDER, metavar='ARGUMENT')
    command.set_defaults(handler=scenario)
    command = sub.add_parser('gui')
    device = command.add_mutually_exclusive_group()
    device.add_argument('--vdev', action='store_true', help='on a virtual device of its own')
    device.add_argument('--endpoint', help='connect to this device (auto, serial://PORT, tcp://HOST:PORT)')
    command.set_defaults(handler=gui)
    sub.add_parser('cli', help='every argument goes to drivelink-cli')
    command = sub.add_parser('guide')
    command.add_argument('action', choices=['setup', 'build', 'serve'])
    command.set_defaults(handler=guide)
    sub.add_parser('notices').set_defaults(handler=notices)
    return parser.parse_args(argv)


def with_ci_image(args, argv):
    """Run the command; a host command without its Linux packages runs in CI's image."""
    try:
        return args.handler(args)
    except workspace.SettingError:
        raise
    except config.Unavailable as missing:
        if args.handler is not host or not containers.usable():
            raise
        try:
            command = containers.command(containers.IMAGES['host-linux'], ['python3', 'tools/dev.py', *argv])
        except config.Unavailable as error:
            raise config.Unavailable(f'{missing}; its CI image: {error}') from None
        return run(command)


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    args = arguments(argv)
    try:
        return with_ci_image(args, argv)
    except config.Unavailable as error:
        print(f'ERROR: {error}', file=sys.stderr)
        return 2
    except (ToolError, OSError) as error:
        print(f'ERROR: {error}', file=sys.stderr)
        return 1
    except KeyboardInterrupt:
        return 130


if __name__ == '__main__':
    sys.exit(main())
