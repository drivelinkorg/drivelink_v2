"""F3d bare-board smoke. Main firmware, both USB connections, no hardware attached.
Creates temporary mock instances, saves/reboots, runs actions and cleans them up.
--safe-mode requires CONFIG_CORE_BENCH_CRASH=y; normal builds reject BenchCrash.
"""
import argparse
import struct
import time
import serial
from protocol import UartCommProto, CORE_PROTOCOL_VERSION

# What GET_INFO must report: MCU, cores, board, transport and the start of the image name.
S3_DEVKIT="1,2,1,1,esp32s3"
# A BenchCrash waits for this uptime. The startup is marked healthy at most 2 s after a boot; three
# crashes before that end in the H723 loader's hold, not in safe mode.
CRASH_AFTER_S=3
CRASH_COUNT_CLEARS_S=30 # core::CoreConfig::crash_clear_delay_us
# From the reset until a USB port is back, beside the time the reset itself may take.
PORT_RETURN_S=15

def add_link_args(parser):
    """The port, and the board behind it: host/test/bench/boards.py gives the values for a HIL run."""
    where=parser.add_mutually_exclusive_group(required=True)
    where.add_argument("--port",help="serial port of a board whose port stays when it reboots")
    where.add_argument("--uid",help="USB serial number of a board that is its own USB device: its port goes away "
                       "at each reboot and may come back under another name")
    parser.add_argument("--baud",type=int,default=921600)
    parser.add_argument("--identity",default=S3_DEVKIT,metavar="MCU,CORES,BOARD,TRANSPORT,IMAGE",
                        help="the identity the board must report (default: the ESP32-S3 devkit)")

class Client:
    def __init__(self, args):
        *numbers,self.image=args.identity.split(",")
        self.identity=tuple(map(int,numbers))
        self.cores=self.identity[1]
        self.port,self.baud=args.port,args.baud
        self.uid=args.uid and args.uid.casefold()
        self.serial=self.proto=None
        self.seq=0
        if self.uid is None:self.open()
    def open(self):
        if self.uid is None:
            self.serial=serial.Serial(self.port,self.baud,timeout=.1)
        else:
            from smoke_h723_cdc import match_uid, open_cdc # here: a board with a fixed port needs no port list
            found=match_uid(self.uid)
            if found is None:raise OSError(f"no USB port of board {self.uid}")
            self.port=found.device
            self.serial=open_cdc(self.port)
        self.proto=UartCommProto(self.serial)
    def close(self):
        if self.serial is not None:self.serial.close()
        self.serial=self.proto=None
    def send(self,family,op,body=b"",msg_type=0x01):
        self.seq=(self.seq+1)&255
        self.proto.send_command(msg_type,bytes((CORE_PROTOCOL_VERSION,self.seq,family,op))+body)
    def request(self,family,op,body=b"",accepted=(0,),msg_type=0x01):
        self.send(family,op,body,msg_type)
        deadline=time.monotonic()+4
        while time.monotonic()<deadline:
            kind,p=self.proto.read_frame(timeout=max(.01,deadline-time.monotonic()))
            if kind==0x41 and len(p)>=6 and p[1]==self.seq:
                assert p[:4]==bytes((CORE_PROTOCOL_VERSION,self.seq,family,op)),p
                assert p[4] in accepted, (family,op,p.hex())
                return p[6:]
        raise TimeoutError("core response")
    def info(self):
        p=self.request(1,1)
        offset=1
        for _ in range(2):
            n=struct.unpack_from("<H",p,offset)[0];offset+=2+n
        hash_,capacity,limit,count,flags=struct.unpack_from("<IIHBB",p,offset)
        offset+=struct.calcsize("<IIHBB")
        loop_count=p[offset];offset+=1;loops=[]
        for _ in range(loop_count):
            id_=p[offset];name_len=struct.unpack_from("<H",p,offset+1)[0];offset+=3
            name=p[offset:offset+name_len].decode();offset+=name_len
            rate,loop_flags=struct.unpack_from("<IB",p,offset);offset+=5
            loops.append(dict(id=id_,name=name,rate_hz=rate,realtime=bool(loop_flags&1)))
        id_len=p[offset];offset+=1
        device_id=p[offset:offset+id_len].hex();offset+=id_len
        n=p[offset];offset+=1
        name=p[offset:offset+n].decode("utf-8");offset+=n
        link_trial_ms,=struct.unpack_from("<I",p,offset);offset+=4
        mcu,cores,board,hwcaps_hash,transport=struct.unpack_from("<BBHIB",p,offset);offset+=9
        image_len=p[offset];offset+=1
        image=p[offset:offset+image_len].decode("ascii");offset+=image_len
        closed_groups=p[offset];offset+=1
        assert 1<=id_len<=16 and n<=16 and image_len<=16 and closed_groups&~3==0 and offset==len(p)
        assert (mcu,cores,board,transport)==self.identity and hwcaps_hash and image.startswith(self.image),(mcu,cores,board,transport,image)
        assert self.uid in (None,device_id),f"the board on the port of {self.uid} is {device_id}"
        return dict(hash=hash_,limit=limit,count=count,flags=flags,loops=loops,device_id=device_id,name=name,
                    link_trial_ms=link_trial_ms,image=image,closed_groups=closed_groups)
    def connect(self):
        deadline=time.monotonic()+12;last=None
        while time.monotonic()<deadline:
            try:
                if self.serial is None:self.open()
                return self.info()
            except OSError as error: # a TimeoutError is one too
                if self.uid is None and not isinstance(error,TimeoutError):raise
                last=error
            except AssertionError as error:last=error
            # A USB port can open on the device that just went away: take a new handle for each try.
            if self.uid is not None:self.close()
            time.sleep(.2)
        raise TimeoutError(f"board did not boot: {last}") from last
    def restarted(self,settle):
        """GET_INFO of the next boot, after a request that resets the board within about `settle` seconds."""
        if self.uid is None:
            time.sleep(settle)
        else:
            from smoke_h723_cdc import wait_for_reconnect
            self.close()
            wait_for_reconnect(self.port,self.uid,settle+PORT_RETURN_S)
        return self.connect()
    def uptime(self):
        """Seconds since the boot, from the next STATUS frame."""
        deadline=time.monotonic()+3
        while True:
            kind,p=self.proto.read_frame(timeout=max(.01,deadline-time.monotonic()))
            if kind==0x80 and p[0]==CORE_PROTOCOL_VERSION:return struct.unpack_from("<Q",p,4)[0]/1e6
            if time.monotonic()>=deadline:raise TimeoutError("no STATUS frame")
    def crash(self,settle,*,counted=False):
        """BenchCrash once the startup is healthy, then GET_INFO of the next boot. With `counted`, only
        while the crash count of the boot before still stands."""
        up=self.uptime()
        if up<CRASH_AFTER_S:
            time.sleep(CRASH_AFTER_S-up);up=CRASH_AFTER_S
        assert not counted or up<CRASH_COUNT_CLEARS_S,f"up for {up:.0f} s: the crash count has cleared"
        self.request(1,254)
        return self.restarted(settle)
    def page(self,op,prefix=b""):
        result=[];cursor=0
        while True:
            p=self.request(3,op,prefix+struct.pack("<H",cursor))
            total,next_,count=struct.unpack_from("<HHB",p)
            assert count or next_==65535
            result.append(p[5:])
            if next_==65535:return total,result
            assert next_>cursor;cursor=next_
    def reboot(self):
        self.request(1,8);return self.restarted(.7)
    def add(self,type_,label,loop=255):
        name=label.encode();p=self.request(2,2,bytes((type_,loop,len(name)))+name)
        return p[0]
    def action(self,type_,inst,id_,values=(0,0,0,0),blob=b""):
        return self.request(8,1,struct.pack("<BBH4IH",type_,inst,id_,*values,len(blob))+blob)


def main(argv=None):
    ap=argparse.ArgumentParser();add_link_args(ap);ap.add_argument("--safe-mode",action="store_true")
    args=ap.parse_args(argv);c=Client(args)
    try:
        original=c.connect();print("GET_INFO",original,flush=True)
        if not args.safe_mode:
            c.request(1,254,accepted=(1,)) # normal builds must reject crash injection
        total,_=c.page(1);assert total>=4
        for type_ in (0,112,113,115):c.page(2,bytes((type_,)))
        c.page(4);print("PASS discovery and complete descriptor paging",flush=True)
        assert not original["flags"]&1,"discard or apply existing pending edits before smoke"
        background=next(loop["id"] for loop in original["loops"] if not loop["realtime"])
        actuator=c.add(112,"f3b_motor");feedback=c.add(113,"f3b_encoder");fusion=c.add(115,"f3b_fusion",background)
        wiring=(112<<8)|actuator
        c.request(4,2,bytes((1,))+struct.pack("<BBHI",113,feedback,1,wiring),accepted=(8,))
        pending=c.request(2,1,b"\x01\x00\x00");assert struct.unpack_from("<H",pending)[0]==original["count"]+3
        c.request(1,5);info=c.reboot();assert info["count"]==original["count"]+3
        half=struct.unpack("<I",struct.pack("<f",.5))[0]
        c.action(112,actuator,768,(half,0,0,0));time.sleep(.15)
        out=c.action(112,actuator,768,(half,0,0,0));assert struct.unpack_from("<f",out)[0]==0
        out=c.action(113,feedback,768);assert struct.unpack_from("<f",out)[0]==0
        out=c.action(112,actuator,769,blob=b"echo");assert out[18:]==b"echo"
        print("PASS layout, persistence, loop/paused actions and mocks",flush=True)
        if args.safe_mode:
            for crash in range(3):
                info=c.crash(.7,counted=crash>0)
            assert info["flags"]&8,info
            assert info["count"]==0
            assert info["loops"]==[]
            c.request(1,9);info=c.restarted(.7);assert not info["flags"]&8
            assert info["count"]==original["count"]+3
            print("PASS crash-loop safe mode and recovery",flush=True)
        for type_,inst in ((113,feedback),(112,actuator),(115,fusion)):
            c.request(2,3,bytes((type_,inst)))
        c.request(1,5);info=c.reboot();assert info["count"]==original["count"]
        deadline=time.monotonic()+3
        while True:
            kind,p=c.proto.read_frame(timeout=max(.01,deadline-time.monotonic()))
            if kind==0x80:assert len(p)==19+5*p[17] and p[0]==CORE_PROTOCOL_VERSION;break
            assert time.monotonic()<deadline
        print("PASS cleanup and status stream",flush=True)
    finally:c.close()
if __name__=="__main__":main()
