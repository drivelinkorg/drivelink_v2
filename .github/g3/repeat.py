"""TEMPORARY (ci_gate G3): build the host, then run validate.py's test step N times."""
from pathlib import Path
import re
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
from validation import config, plans, toolchains

plan = plans.plan_host_win('4') if config.WINDOWS else plans.plan_host('linux', 'linux', '4', env=toolchains.ccache_env())
steps = {step.title: step for step in plan}
build = ROOT / 'host/superbuild/build' / ('windows-mingw' if config.WINDOWS else 'linux')
out = ROOT / 'build/g3'
out.mkdir(parents=True, exist_ok=True)
for title in ('configure', 'build'):
    step = steps[title]
    subprocess.run(step.argv, cwd=step.cwd, env=step.env, check=True)
failed = 0
for number in range(1, int(sys.argv[1]) + 1):
    # A new build folder has no measured costs, so CTest starts by the COST values, as in CI.
    (build / 'Testing/Temporary/CTestCostData.txt').unlink(missing_ok=True)
    step, start = steps['test'], time.monotonic()
    done = subprocess.run(step.argv, cwd=step.cwd, env=step.env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    text = done.stdout.decode('utf-8', 'replace')
    (out / f'run-{number}.log').write_text(text, encoding='utf-8')
    print(f'run {number}: exit {done.returncode}, {time.monotonic() - start:.0f} s', flush=True)
    if number == 1 or done.returncode:
        print(text if done.returncode else '\n'.join(re.findall(r'^.*Test +#.*$', text, re.M)), flush=True)
    failed += done.returncode != 0
print(f'{failed} failed')
sys.exit(1 if failed else 0)
