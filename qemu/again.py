"""How often does a flash of the two small parts fail? Fresh QEMU each time, stub and ROM loader at 921600."""
import sys,tempfile
from pathlib import Path
from concurrent.futures import ThreadPoolExecutor
exec(Path(__file__).with_name('qemu_trials.py').read_text().split("with ThreadPoolExecutor(5)")[0])
def go(job):
    how,i=job; out=[]
    with tempfile.TemporaryDirectory(prefix='du1-') as t:
        f=Path(t)/'flash.bin'; f.write_bytes(image(W/'fw/new'))
        with Qemu(f,True,Path(t)/'q') as q: d=run(out.append,[FLASHER,q.end,'--baud','921600',*how,'0x0',W/'fw/new/bootloader.bin','0x8000',W/'fw/new/partition-table.bin'],60)
    return ' '.join(how) or 'stub', d.returncode, [l.strip() for l in out if 'FAIL' in l or 'retry' in l or 'connected' in l]
with ThreadPoolExecutor(4) as pool: got=list(pool.map(go,[(h,i) for i in range(20) for h in ([],['--rom'])]))
for h in ('stub','--rom'): print(h,'ok',sum(g[1]==0 for g in got if g[0]==h),'of 20')
for g in got:
    if g[1]: print(g)
