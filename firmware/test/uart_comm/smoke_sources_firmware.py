"""F4c bare-board source smoke and matched 0/16-value link timing.

Main firmware, no attached hardware. Requires a saved loops-only layout and
idle groups. Restores that layout without factory reset or settings changes.
"""
import argparse
import json
from pathlib import Path
import struct
import time

from protocol import CORE_PROTOCOL_VERSION
from smoke_core_firmware import Client, add_link_args
from smoke_safety_firmware import get, wait_frame


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    add_link_args(ap)
    ap.add_argument('--seconds', type=float, default=35)
    ap.add_argument('--pairs', type=int, default=8)
    ap.add_argument('--report')
    args = ap.parse_args()
    assert args.seconds >= 5
    assert args.pairs >= 1
    c = Client(args)
    created = []
    modified = False
    add_failed = False
    original = c.connect()
    assert not original['flags'] & 11, original
    assert original['flags'] & 4, 'requires a saved layout loaded from NVS'
    assert original['count'] == len(original['loops']), 'requires a loops-only layout'
    assert len(original['loops']) >= 2, 'requires two loops'
    assert not wait_frame(c, 0x80, lambda p: p[0] == CORE_PROTOCOL_VERSION)[13] & 8, 'unsaved edits'
    control = next(loop for loop in original['loops'] if loop['realtime'])['id']
    sensor = next(loop for loop in original['loops'] if not loop['realtime'])['id']
    limits = get(c, [(0,0,17), (0,0,21)])
    assert limits[0] >= 2 * args.pairs and limits[1] >= 2 * args.pairs, limits
    cursor = 0
    while True:
        page = c.request(5,6,struct.pack('<H',cursor))
        _, cursor, count = struct.unpack_from('<HHB',page)
        pos = 5
        for _ in range(count):
            assert not page[pos+2] & 1, 'group already configured'
            pos += 8 + 4*page[pos+7]
        assert pos == len(page)
        if cursor == 65535:
            break

    def add(type_, label, loop):
        nonlocal modified, add_failed
        modified = True
        try:
            instance = c.add(type_,label,loop)
        except BaseException:
            # ADD may have applied even if its response was lost. Both add
            # phases start from the saved original layout and never SAVE
            # until every allocated id is known.
            add_failed = True
            raise
        created.append((type_,instance))
        return instance

    def set_sources(entries):
        body = bytes((len(entries),)) + b''.join(struct.pack('<BBHI',115,instance,item,value)
                                                for instance,item,value in entries)
        c.request(4,2,body,accepted=(8,))

    def subscribe(loop, refs):
        result = c.request(5,1,struct.pack('<BBHB',0,loop,1,len(refs)) +
                           b''.join(struct.pack('<BBH',*ref) for ref in refs))
        return result[0], result[1]

    def sample(epoch, channel, count):
        p = wait_frame(c, channel, lambda p: len(p) == 12 + 4*count and p[1] == epoch)
        return list(struct.unpack_from('<'+'I'*count,p,12))

    def cleanup():
        nonlocal modified, add_failed
        if add_failed:
            # Never commit an unidentified temporary instance. Discard every
            # pending add and reboot directly into the saved original layout.
            c.request(2,5)
            info = c.reboot()
            assert info['count'] == original['count'] and info['loops'] == original['loops'], info
            created.clear()
            add_failed = modified = False
            return
        # Newest first: consumers are added after their producers, so producer
        # removal respects Referenced.
        for type_, instance in reversed(created):
            c.request(2,3,bytes((type_,instance)),accepted=(0,2))
        c.request(1,5)
        info = c.reboot()
        created.clear()
        modified = False
        assert info['count'] == original['count'] and info['loops'] == original['loops'], info

    report = {'seconds_per_run': args.seconds, 'loops': original['loops'], 'runs': []}
    try:
        feedback = add(113,'f4c_feedback',control)
        # The cross-loop source: another fusion.mock, on the sensor loop,
        # that passes on the feedback's position. Encoder noise (up to 100
        # counts, 0.44 rad) keeps every value moving, so zeros can't pass.
        producer = add(115,'f4c_producer',sensor)
        fusion = add(115,'f4c_fusion',control)
        set_sources([(producer,1,(113<<24)|(feedback<<16)|257),
                     (fusion,1,(113<<24)|(feedback<<16)|257), (fusion,2,(115<<24)|(producer<<16)|260)])
        c.request(4,2,bytes((1,))+struct.pack('<BBHf',113,feedback,5,100.0),accepted=(0,8)) # noise_counts
        c.request(1,5); c.reboot()
        epoch, channel = subscribe(control,[(115,fusion,item) for item in range(256,261)])
        for _ in range(20): # noise can round to 0 in a few samples, not in all
            values = sample(epoch,channel,5)
            assert values[1] == 0, values
            floats = [struct.unpack('<f',struct.pack('<I',values[i]))[0] for i in (0,2,4)]
            assert abs(floats[2] - (floats[0]+floats[1])) < 1e-5, floats
            if floats[0] and floats[1]:
                break
        assert values[3] != 0xFFFFFFFF and floats[0] and floats[1], (values, floats)
        cleanup()
        producers = [add(113,f'f4c_p{i}',control) for i in range(args.pairs)]
        consumers = [add(115,f'f4c_c{i}',sensor) for i in range(args.pairs)]
        # Identical modules, rates, subscription and observation time. Only
        # source refs change between baseline and linked runs.
        for linked in (False, True):
            if linked:
                set_sources([(consumer,item,(113<<24)|(producer<<16)|signal)
                             for producer,consumer in zip(producers,consumers, strict=True)
                             for item,signal in ((1,256),(2,257))])
            c.request(1,5); c.reboot()
            epoch, channel = subscribe(control,[(5,control,259),(5,control,257),(5,control,256)])
            end = time.monotonic()+args.seconds
            values = None
            while time.monotonic() < end:
                values = sample(epoch,channel,3)
            result = {'linked_values': 2 * args.pairs if linked else 0, 'max_run_us': values[0],
                      'overruns': values[1], 'ticks': values[2]}
            report['runs'].append(result)
            print(json.dumps(result),flush=True)
            assert values[2] > 100 and values[0] > 0, values
            if linked:
                c.request(5,3,b'\x00')
                epoch, channel = subscribe(sensor,[(115,consumers[0],257),(115,consumers[-1],259)])
                assert all(age != 0xFFFFFFFF for age in sample(epoch,channel,2))
        print(f'PASS source values/ages and matched {2 * args.pairs}-value link timing',flush=True)
    finally:
        try:
            if modified:
                cleanup()
        finally:
            c.close()
    report['restored'] = True
    if args.report:
        path = Path(args.report); path.parent.mkdir(parents=True,exist_ok=True)
        path.write_text(json.dumps(report,indent=2)+'\n')


if __name__ == '__main__':
    main()
