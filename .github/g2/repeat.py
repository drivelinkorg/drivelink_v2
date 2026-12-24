"""TEMPORARY (ci_gate G2): repeat the Windows host tests on the runner.

    repeat.py build               configure and build, as validate.py's host-win
    repeat.py waits               measure timed waits and vdev's tick loss
    repeat.py stage N             the whole test step N times
    repeat.py loop REGEX MINUTES COPIES   some tests over and over, COPIES at once

Never retries: each run counts, and one failure fails the job. A test program
older than HUNG_S gets its stacks and its vdev's saved before CTest stops it.
"""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import threading
import time

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
from validation import plans  # noqa: E402

OUT = ROOT / 'build/g2'
BUILD = ROOT / 'host/superbuild/build/windows-mingw'
GDB = 'C:/Qt/Tools/mingw1310_64/bin/gdb.exe'
# Longer than each program takes in a normal stage, shorter than its CTest limit.
HUNG_S = {'gui_aux_update_tests.exe': 130, 'gui_aux_page_tests.exe': 100, 'gui_tune_tests.exe': 170,
          'gui_backend_tests.exe': 240, 'gui_monitor_tests.exe': 100, 'gui_panel_tests.exe': 100,
          'gui_settings_tests.exe': 80, 'host_concurrency_tests.exe': 45, 'host_tests.exe': 80}


def steps():
    return {step.title: step for step in plans.plan_host_win(str(os.cpu_count() or 4))}


def run(step, extra=(), **kwargs):
    argv = [str(a) for a in step.argv] + list(extra)
    path = next(v for k, v in step.env.items() if k.upper() == 'PATH')
    argv[0] = shutil.which(argv[0], path=path) or argv[0]
    print('$', ' '.join(argv), flush=True)
    return subprocess.run(argv, cwd=step.cwd, env=step.env, shell=False, **kwargs)


def dump(process, name):
    """The stacks of every thread, of the program and of its children."""
    for target in [process, *process.children(recursive=True)]:
        path = OUT / f'stacks-{name}-{target.pid}-{target.name()}.txt'
        try:
            result = subprocess.run([GDB, '-batch', '-p', str(target.pid), '-ex', 'set pagination off',
                                     '-ex', 'info threads', '-ex', 'thread apply all bt 40'],
                                    capture_output=True, text=True, errors='replace', timeout=100)
            text = result.stdout + result.stderr
        except (OSError, subprocess.TimeoutExpired) as error:
            text = f'gdb failed: {error}'
        path.write_text(text, encoding='utf-8')
        print(f'::warning::stacks of a slow {target.name()} in {path.name}\n{text[:20000]}', flush=True)


def watch(stop):
    import psutil
    seen = set()
    while not stop.wait(5):
        for process in psutil.process_iter(['name', 'create_time', 'pid']):
            limit = HUNG_S.get(process.info['name'])
            key = (process.info['pid'], process.info['create_time'])
            if limit is None or key in seen or time.time() - process.info['create_time'] < limit:
                continue
            seen.add(key)
            try:
                dump(process, time.strftime('%H%M%S'))
            except psutil.Error as error:
                print('no stacks:', error, flush=True)


def ctest(step, log, extra=()):
    with log.open('w', encoding='utf-8') as out:
        code = run(step, extra, stdout=out, stderr=subprocess.STDOUT).returncode
    text = log.read_text(encoding='utf-8', errors='replace')
    if code:
        print(f'::error::{log.name} failed (exit {code})\n{text}', flush=True)
    return code


def stage(count):
    step = steps()['test']
    failed = []
    for i in range(1, count + 1):
        started = time.time()
        code = ctest(step, OUT / f'stage-{i}.log')
        print(f'RESULT stage {i}/{count}: {"FAIL" if code else "pass"} in {time.time() - started:.0f} s', flush=True)
        if code:
            failed.append(i)
    return failed


def loop(regex, minutes, copies):
    step = steps()['test']
    argv = [str(a) for a in step.argv]
    step.argv = argv[:argv.index('--parallel')] + ['-R', regex, '--no-tests=error', '--output-on-failure']
    end, failed, total, lock = time.time() + minutes * 60, [], [0], threading.Lock()

    def worker(copy):
        run_number = 0
        while time.time() < end:
            run_number += 1
            # CTest writes its own logs: only one copy may use the build folder's.
            code = ctest(step, OUT / f'loop-{copy}-{run_number}.log', ('--test-output-size-failed', '200000'))
            with lock:
                total[0] += 1
                if code:
                    failed.append((copy, run_number))
    threads = [threading.Thread(target=worker, args=(c,)) for c in range(copies)]
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    print(f'RESULT loop {regex}: {len(failed)} of {total[0]} runs failed', flush=True)
    return failed


def waits():
    env = steps()['test'].env
    probe = OUT / 'waits.exe'
    subprocess.run(['C:/Qt/Tools/mingw1310_64/bin/g++.exe', '-std=c++20', '-O1', '-D_WIN32_WINNT=0x0A00',
                    str(ROOT / '.github/g2/waits.cpp'), '-o', str(probe), '-lwinmm', '-static'], check=True, env=env)
    subprocess.run([str(probe)], check=True, env=env)
    vdev, cli = BUILD / 'vdev/drivelink-vdev.exe', BUILD / 'cli/drivelink-cli.exe'
    for hz in (100, 1000):
        with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as folder:
            process = subprocess.Popen([str(vdev), '--port', '0', '--state', folder], text=True,
                                       stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                                       env=dict(env, DRIVELINK_VDEV_NO_SYNC='1', DRIVELINK_VDEV_TEST_PRIORITY='1'))
            try:
                endpoint = process.stdout.readline().split()[1]

                def call(*args):
                    result = subprocess.run([str(cli), '--endpoint', endpoint, '--json', *args],
                                            capture_output=True, text=True, timeout=30, env=env)
                    return json.loads(result.stdout.splitlines()[0])['data']

                def status():
                    data = call('status')
                    return data['timestamp_us'], data['overruns'][0]['overruns']
                call('set', f'5:0:1={hz}'); call('save'); call('reboot')
                time.sleep(1.5)
                t0, n0 = status(); time.sleep(10); t1, n1 = status()
                due = (t1 - t0) * hz / 1e6
                print(f'RESULT vdev at {hz} Hz: {n1 - n0} of {due:.0f} ticks missed ({100 * (n1 - n0) / due:.0f} %)',
                      flush=True)
            finally:
                process.kill(); process.wait()


def direct(minutes, copies, program, *functions):
    """Run a Qt test program without CTest. A dead one shows its exit code even while its vdev
    still holds the output; one that hangs gets the stacks of itself and of every vdev."""
    names = next(c for c in json.loads(subprocess.run(
        ['C:/Qt/Tools/CMake_64/bin/ctest.exe', '--show-only=json-v1'], cwd=BUILD, capture_output=True, text=True,
        check=True).stdout)['tests'] if program in c.get('command', [''])[0])
    env = dict(steps()['test'].env)
    path = next(k for k in env if k.upper() == 'PATH')
    for change in next(q['value'] for q in names['properties'] if q['name'] == 'ENVIRONMENT_MODIFICATION'):
        name, rest = change.split('=', 1)
        how, value = rest.split(':', 1)
        if how == 'set':
            env[name] = value
        else:
            env[path] = value + os.pathsep + env[path]
    end, bad, total, lock = time.time() + float(minutes) * 60, [], [0], threading.Lock()

    def worker(copy):
        n = 0
        while time.time() < end:
            n += 1
            log = OUT / f'direct-{copy}-{n}.log'
            with log.open('wb') as out:
                process = subprocess.Popen([names['command'][0], *functions], cwd=BUILD, env=env, stdout=out, stderr=out)
                try:
                    code = f'{process.wait(140) & 0xffffffff:#x}'
                except subprocess.TimeoutExpired:
                    code = 'hung'
                    listing = subprocess.run(['tasklist', '/fo', 'csv', '/nh', '/fi', 'imagename eq drivelink-vdev.exe'],
                                             capture_output=True, text=True).stdout
                    pids = [process.pid] + [int(x.split('","')[1]) for x in listing.splitlines() if x.startswith('"')]
                    for pid in pids:
                        text = subprocess.run([GDB, '-batch', '-p', str(pid), '-ex', 'set pagination off',
                                               '-ex', 'thread apply all bt 40'], capture_output=True, text=True,
                                              errors='replace', timeout=100).stdout
                        (OUT / f'stacks-{copy}-{n}-{pid}.txt').write_text(text, encoding='utf-8')
                        print(f'STACKS {pid}{" (the test)" if pid == process.pid else ""}\n{text[-15000:]}', flush=True)
                    process.kill()
            with lock:
                total[0] += 1
                if code != '0x0':
                    bad.append(code)
                    print(f'RESULT {log.name}: exit {code}\n' + log.read_text(encoding='utf-8', errors='replace'), flush=True)
    threads = [threading.Thread(target=worker, args=(c,)) for c in range(int(copies))]
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    print(f'RESULT direct {program} {functions}: {len(bad)} of {total[0]} runs failed {bad}', flush=True)
    if os.environ.get('GITHUB_ACTIONS'):
        print(subprocess.run(['pwsh', '-NoProfile', '-Command', "Get-WinEvent -FilterHashtable @{LogName='Application';"
                          "ProviderName='Application Error','Windows Error Reporting'} -MaxEvents 10 -ErrorAction "
                          "SilentlyContinue | Format-List TimeCreated,Message"], capture_output=True, text=True).stdout, flush=True)
    return bad


def tcp():
    env = steps()['test'].env
    probe = OUT / 'tcp.exe'
    subprocess.run(['C:/Qt/Tools/mingw1310_64/bin/g++.exe', '-std=c++20', '-O1', '-D_WIN32_WINNT=0x0A00', '-DASIO_STANDALONE',
                    '-isystem', str(BUILD / '_deps/asio-src/asio/include'), str(ROOT / '.github/g2/tcp.cpp'),
                    '-o', str(probe), '-lws2_32', '-lmswsock', '-static'], check=True, env=env)
    subprocess.run([str(probe)], check=True, env=env)


def instrument():
    """On the runner's copy only: a crash prints its stack, a stall its state and every stack."""
    path = ROOT / 'host/gui/tests/test_aux_update.cpp'
    text = path.read_text(encoding='utf-8')
    for old, new in (
            ('// Connects and holds an update at 20 %', (ROOT / '.github/g2/stuck.cpp').read_text(encoding='utf-8')
             + '// Connects and holds an update at 20 %'),
            ('    if(!settled(c) ||', '    const bool ok=settled(c);if(!ok || qEnvironmentVariableIsSet("G2FORCE")) '
             '{g2Stuck(c,fixture.process.processId(),"settled");}\n    if(!ok ||'),
            ('c.retry();\n', 'c.retry();\n        if(!waitFor([&]{return c.auxUpdate()["retryBlocked"].toString().isEmpty();},20000)) '
             '{g2Stuck(c,fixture.process.processId(),"retry");}\n')):
        if text.count(old) != 1:
            raise SystemExit(f'{old!r}: {text.count(old)} places')
        text = text.replace(old, new)
    path.write_text(text + (ROOT / '.github/g2/crash.cpp').read_text(encoding='utf-8'), encoding='utf-8')


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    mode, *args = sys.argv[1:]
    if mode == 'build':
        if args and args[0].endswith('.patch'):
            subprocess.run(['git', 'apply', '--ignore-whitespace', f'.github/g2/{args[0]}'], cwd=ROOT, check=True)
        elif args:
            instrument()
        plan = steps()
        return any(run(plan[title]).returncode for title in ('configure', 'build'))
    if mode == 'waits':
        return waits()
    if mode == 'tcp':
        return tcp()
    if mode == 'claims':
        for clients, burners in ((1, 4), (4, 4), (8, 4), (4, 12)):
            subprocess.run([sys.executable, str(ROOT / '.github/g2/claims.py'), str(BUILD / 'vdev/drivelink-vdev.exe'),
                            str(BUILD / 'cli/drivelink-cli.exe'), args[0], str(clients), str(burners)],
                           env=steps()['test'].env, check=True)
        return 0
    if mode == 'reboots':
        return subprocess.run([sys.executable, str(ROOT / '.github/g2/reboots.py'),
                               str(BUILD / 'vdev/drivelink-vdev.exe'), *args], env=steps()['test'].env).returncode
    if mode == 'direct':
        return direct(*args)
    stop = threading.Event()
    watcher = threading.Thread(target=watch, args=(stop,), daemon=True)
    watcher.start()
    failed = stage(int(args[0])) if mode == 'stage' else loop(args[0], float(args[1]), int(args[2]))
    stop.set()
    watcher.join(210)
    return bool(failed)


if __name__ == '__main__':
    sys.exit(int(bool(main())))
