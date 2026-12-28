# Bench minutes of a PR: how they were estimated

Evidence of SIM2 for [design §13](design.md#13-targets-and-limits). It covers the 53 firmware PRs of the
[audit's baseline](audit-hardware-tests.md#prs-without-a-bench-run-main-measure) and the runner reports in `C:/hil/state` up to
2026-12-28. SIM15 repeats the count, by then with the table of hw_tests T10a in place of the one below.

**Rule.** A PR's minutes are the sum of the median times of the cases that its files select, plus the median time that a passing run
needs beside its cases, once for each board.

**What it assumes** (*inferred*, from the audit's [areas](audit-hardware-tests.md#5-areas)):

- `ABOUT` is the audit's column "Cases about the area", without the wired aux cases, S3-28, S3-18 (a repeat of S3-19) and the cases that no suite runs. `bus()` leaves out
  S3-F9. By the review of the PR, adding either changes no rounded median. Each selected board also runs one smoke test.
- `bus()` splits the safety list into core safety, S3 boot and update, and H723 loader.
- `today` takes whole suites, as `hil.py affected` answers. The cases that hw_tests T5 adds aren't in it.
- Free code selects nothing. Whether its proofs hold isn't asked.

**Run.** Take `areas.py` and `counts.py` from the [audit](audit-hardware-tests.md#appendix-scripts). In `counts.py`, put this in place of everything from the
line `ci = pages('ci')` on. Run it as described there; only `pr/` of the data is needed. Not merged as a tool.

```python
PORT=re.compile(r'^(firmware/components/(?!.*/backend/)|protocol/|hwcaps/|aux_controller/common/|vendor/xio_fusion/)')
LISTS=re.compile(r'^firmware/targets/.*CMakeLists\.txt$')
# Seconds of each case, and what a passing run needs beside its cases
D_=collections.defaultdict(list); O=collections.defaultdict(list)
for f in glob.glob('C:/hil/state/20*/report.json'):
    r=json.load(open(f,encoding='utf-8')); run=r.get('run')
    if not run or not run.get('ended') or run['started'] >= HI[:19]: continue    # the audit's window
    k=run.get('board_kind') or 'esp32s3'; s=0
    for t in r['tests']:
        x=t.get('duration_s') or 0; s+=x
        if x: D_[k,t['id'].split('::')[-1]].append(x)
    if r['verdict'].startswith('pass'): O[k,run['suite']].append((when(run['ended'])-when(run['started'])).total_seconds()-s)
N={'S3-01':'test_hardware_smoke','S3-02':'test_smoke_protocol_firmware','S3-03':'test_smoke_core_firmware',
   'S3-04':'test_smoke_safety_firmware','S3-05':'test_smoke_sources_firmware','S3-06':'test_identity',
   'S3-07':'test_capture_mock','S3-08':'test_testgen_mock','S3-09':'test_motor_mock',
   'S3-10':'test_motor_real_no_motor','S3-11':'test_motor_pool','S3-12':'test_servo_real_no_servo',
   'S3-13':'test_servo_pool','S3-14':'test_imu_missing_sensor*','S3-15':'test_aux_bus_bench',
   'S3-16':'test_conformance_pinless','S3-17':'test_conformance_gpio','S3-18':'test_loop_affinity',
   'S3-19':'test_loop_affinity_link','S3-20':'test_link_rate_trial','S3-21':'test_time_sync',
   'S3-22':'test_ota_bench','S3-23':'test_smoke_core_safe_mode','S3-24':'test_smoke_safety_bench',
   'S3-25':'test_smoke_safety_wdt','S3-26':'test_motor_mock_stall','S3-27':'test_loop_affinity_bench',
   'S3-F2':'test_fixture_pwm','S3-F3':'test_fixture_servo','S3-F4':'test_fixture_reversal',
   'S3-F5':'test_fixture_disarm','S3-F6':'test_fixture_watchdog','S3-F7':'test_fixture_encoder',
   'S3-F9':'test_fixture_stall_recovery','H7-01':'test_h723_cdc','H7-02':'test_h723_time*',
   'H7-03':'test_h723_stack','H7-04':'test_conformance_pinless','H7-05':'test_h723_motor_no_motor',
   'H7-06':'test_h723_shared_timer','H7-F2':'test_h723_fixture_pwm','H7-F3':'test_h723_fixture_servo',
   'H7-F4':'test_h723_fixture_shared_timer','H7-F5':'test_h723_fixture_reversal','H7-F6':'test_h723_fixture_disarm',
   'H7-F7':'test_h723_fixture_watchdog','H7-F8':'test_h723_fixture_encoder','H7-R1':'test_h723_fixture_qual',
   'H7-R2':'test_h723_install_reset*','H7-R3':'test_h723_unconfirmed_rollback','H7-R4':'test_h723_rollback_reset*',
   'H7-R5':'test_h723_erased_app_hold','H7-R6':'test_h723_startup_hold*','H7-R7':'test_h723_install_time_capacity'}
def sec(i):
    b='h723' if i[0]=='H' else 'esp32s3'; n=N[i]
    return st.median(D_[b,n]) if n[-1]!='*' else sum(st.median(v) for (kb,t),v in D_.items() if kb==b and t.startswith(n[:-1]) and 'late-start' not in t and (n!='test_imu_missing_sensor*' or '[' in t))
K=lambda s:s.split()
ABOUT={'STO':K('S3-01 S3-16 H7-04'),'CORE':K('S3-01 S3-03 S3-05 S3-06 S3-07 S3-08 S3-16 H7-04'),'OS':K('S3-19 S3-21 S3-27 H7-02 H7-03'),'LINK':K('S3-02 S3-05 S3-20 S3-21 H7-01 H7-02'),'MOT':K('S3-09 S3-10 S3-11 H7-05 S3-F2 S3-F4 S3-F7'),'SRV':K('S3-12 S3-13 S3-F3 H7-F3'),'TIM':K('H7-05 H7-06 H7-F2 H7-F3 H7-F4 H7-F5 H7-F8'),'SENS':K('S3-14'),'BUSD':K('S3-14 S3-15'),'AUX':K('S3-15'),'PIN':K('S3-11 S3-17 H7-06'),'PROTO':K('S3-02 S3-16 H7-04'),'CAT':K('S3-16 H7-04'),'TGT':K('S3-19 H7-01 H7-03')}
KEEP=set(K('S3-19 S3-21 S3-25 S3-26 S3-F2 S3-F3 S3-F4 S3-F5 S3-F6 S3-F7 S3-F9 H7-01 H7-02 H7-03 H7-F2 H7-F3 H7-F4 H7-F5 H7-F6 H7-F7 H7-F8 H7-R1 H7-R5 H7-R6 H7-R7'))
LOADER=re.compile(r'stm32h723/bootloader/|stm32/(boot|flash|nor|octospi)/|components/fw_update/|ota_stm32|stm32h723/linker/|memory_map|boot_|rom_jump')
def bus(f):                                                       # the safety list in three parts; aux code selects no unwired case
    if f.startswith('aux_controller/') or 'mod_aux_link' in f: return []
    if LOADER.search(f): return K('H7-R1 H7-R2 H7-R3 H7-R4 H7-R5 H7-R6 H7-R7')+(K('S3-22') if 'fw_update' in f else [])
    if re.search(r'ota|update|boot|partitions|sdkconfig|app_descriptor|link_service|safe_mode',f): return K('S3-22 S3-23 S3-25 H7-R3')
    if 'mod_motor' in f or 'mod_servo' in f: return K('S3-04 S3-10 S3-12 S3-F5 S3-F6 H7-F6 H7-F7')
    return K('S3-04 S3-23 S3-24 S3-25 S3-26 S3-F5 S3-F6 H7-F6 H7-F7')
def boards(f):
    if 'esp_idf' in f or 'targets/esp32s3' in f and f.startswith('firmware'): return 'S'
    if 'stm32' in f and f.startswith('firmware'): return 'H'
    return 'SH'
def select(files, free, reduced):
    out=set()
    for f in files:
        a=area(f)
        if not a or (a!='BUS' and free(f)): continue
        cs=bus(f) if a=='BUS' else [c for c in ABOUT.get(a,[]) if not reduced or c in KEEP or a in('OS','LINK')]
        b=boards(f); out|={c for c in cs if c[0] in b}
        out|={c for c,x in(('S3-01','S'),('H7-01','H')) if x in b and not f.startswith('aux_controller/')}
    return out
def minutes(cs):
    t=sum(sec(c) for c in cs)/60
    if any(c[0]=='S' for c in cs): t+=OV['S']+(OVB if any(c in cs for c in K('S3-23 S3-24 S3-25 S3-26 S3-27')) else 0)
    if any(c[0]=='H' for c in cs): t+=OV['H']
    return t
OV={'S':st.median(O['esp32s3','bare'])/60,'H':st.median(O['h723','bare'])/60}; OVB=max(0,st.median(O['esp32s3','bare-bench'])/60-OV['S'])
SU={'S':{'bare':['S3-%02d'%i for i in range(1,23)]},'H':{'bare':['H7-%02d'%i for i in range(1,7)]}}
SU['S']['bare-bench']=SU['S']['bare']+['S3-%02d'%i for i in range(23,28)]; SU['S']['nightly']=SU['S']['bare-bench']+K('S3-F2 S3-F3 S3-F4 S3-F5 S3-F6 S3-F7 S3-F9'); SU['S']['fixture']=[]
SU['H']['nightly']=SU['H']['bare']+['H7-F%d'%i for i in range(2,9)]; R7=['H7-R%d'%i for i in range(1,8)]
SU['H']['recovery']=SU['H']['bare']+R7; SU['H']['nightly-recovery']=SU['H']['nightly']+R7
def show(n,v): print('MIN',n,'PRs with a run',len(v),'median',round(st.median(v)),'p25',round(sorted(v)[len(v)//4]),'p90',round(p90(v)))
today={n:minutes(set(SU['S'].get(a['suite'],[])+SU['H'].get(b['suite'],[]))) for n,(a,b) in sel.items()}
show('today',list(today.values()))
no=lambda f:False; por=lambda f:PORT.match(f) or area(f) in('CORE','SENS','PROTO','CAT'); lst=lambda f:por(f) or LISTS.match(f)
no_aux=lambda g:lambda f:g(f) and area(f)!='AUX'                      # the aux part comes later (D-44)
NEW_BUILD_FILE={390}                                              # read by hand: it sets a definition (D-43)
def rows(name,free,add=0):
    s=[select(d,no if n in NEW_BUILD_FILE else free,False) for n,(_,_,d) in got.items()]
    show(name,[minutes(c)+(add if 'S3-24' in c else 0) for c in s if c])
rows('by area',no); rows('and portable code free',no_aux(por)); rows('and names in build files free',no_aux(lst))
T5=98/60+1.5                                                      # the H723's safety cases of T5 and its bench image
rows('  the same with T5',no_aux(lst),T5)
old=sec
def sec(i): return 150 if i in('H7-02','S3-21') else old(i)       # T8: 75 s idle and 75 s with traffic
rows('  the same with T8',no_aux(lst)); rows('  the same with both',no_aux(lst),T5)
```

Output, after the lines of `counts.py`:

```text
MIN today PRs with a run 53 median 29 p25 27 p90 43
MIN by area PRs with a run 53 median 11 p25 5 p90 28
MIN and portable code free PRs with a run 43 median 13 p25 5 p90 28
MIN and names in build files free PRs with a run 40 median 14 p25 5 p90 29
MIN   the same with T5 PRs with a run 40 median 15 p25 5 p90 31
MIN   the same with T8 PRs with a run 40 median 11 p25 5 p90 25
MIN   the same with both PRs with a run 40 median 14 p25 5 p90 27
```

The last three rows add the cases that hw_tests T5 brings to the H723 (measured in its PR) and the shorter clock cases planned for T8.
