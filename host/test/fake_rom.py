"""An ESP32-S3 in its ROM loader, on a TCP port: the serial protocol that the library esp-serial-flasher speaks.

`FakeBoard` has a flash, and the faults that a test asks for. TCP has no lines to reset a board with, so it stands for a
board without the reset circuit: the user's hand at its buttons is part of the fake. Like the chip, it refuses a wrong
length, a wrong checksum and a block out of order. It writes only what was erased, and it remembers every register that
was written: one of the eFuse controller would burn a real chip.
"""
import hashlib
import socket
import socketserver
import struct
import threading

MAC = '348518ac12f0'
S3, C3 = 9, 5  # the chip IDs of GET_SECURITY_INFO
SECTOR = 4096
ROM_REACH = 16 << 20
EFUSE = range(0x60007000, 0x60008000)
SPI = range(0x60002000, 0x60003000)
SPI_W0 = 0x60002058
EFUSE_BLOCK1 = 0x60007044
FLASH_BEGIN, FLASH_DATA, SYNC, WRITE_REG, READ_REG = 0x02, 0x03, 0x08, 0x09, 0x0A
SPI_PARAMS, SPI_ATTACH, READ_FLASH, CHANGE_BAUD, FLASH_MD5, SECURITY_INFO = 0x0B, 0x0D, 0x0E, 0x0F, 0x13, 0x14
SECURE_BOOT, SECURE_DOWNLOAD = 1, 4
PSRAM = {'': 0, 'octal': 1, 'quad': 2}


def unslip(data):
    return data.replace(b'\xdb\xdc', b'\xc0').replace(b'\xdb\xdd', b'\xdb')


def slip(data):
    return b'\xc0' + data.replace(b'\xdb', b'\xdb\xdd').replace(b'\xc0', b'\xdb\xdc') + b'\xc0'


class Gone(Exception):
    """The fault of a test: the cable is out."""


class FakeBoard(socketserver.ThreadingTCPServer):
    """Use `endpoint`, and `flash` for what is on the board.

    firmware    Where its running firmware answers, as a tcp:// endpoint. The fake passes everything on to it while the
                firmware runs: from the start with `running`, and once something was written and the port was closed.
    ignored     How many SYNCs nobody answers, until the user has pressed the buttons.
    cut         (address, bytes): the cable is out once so much of that part was written. Once only.
    wrong       {address: times}: that part has a wrong byte after so many writes of it.
    silent      Addresses: no answer once data for that part came, until the program goes away. Once for each.
    missed      Which GET_SECURITY_INFO gets no answer, counted from 1.
    lost_at_md5 The cable is out when the first part is compared. Once only.
    """
    allow_reuse_address = False
    daemon_threads = True

    def __init__(self, flash=None, *, flash_mb=16, psram='', mac=MAC, chip=S3, security=0, encryption=0, firmware=None, running=False,
                 ignored=0, cut=None, wrong=None, silent=(), missed=(), lost_at_md5=False):
        super().__init__(('127.0.0.1', 0), Connection)
        self.endpoint = f'tcp://127.0.0.1:{self.server_address[1]}'
        self.flash = bytearray(b'\xff' * (flash_mb << 20))
        for address, data in (flash or {}).items():
            self.flash[address:address + len(data)] = data
        self.chip, self.security, self.encryption = chip, security, encryption
        self.firmware, self.running, self.ignored, self.cut, self.wrong = firmware, running, ignored, cut, dict(wrong or {})
        self.silent, self.lost_at_md5 = set(silent), lost_at_md5
        self.missed, self.security_asked = missed, 0
        mac = bytes.fromhex(mac)
        self.registers = {EFUSE_BLOCK1: int.from_bytes(mac[2:], 'big'), EFUSE_BLOCK1 + 4: int.from_bytes(mac[:2], 'big'),
                          EFUSE_BLOCK1 + 16: PSRAM[psram] << 3, SPI_W0: (flash_mb << 20).bit_length() - 1 << 16 | 0x4020}
        self.begun = []      # the address of every FLASH_BEGIN with data
        self.erased = []     # (address, size) of every FLASH_BEGIN
        self.problems = []   # what a real chip would refuse, or not survive
        self.rates = []      # (new, old) of every CHANGE_BAUD
        self.reached = {}    # address -> an Event that is set once data for it came
        self.written = False
        threading.Thread(target=self.serve_forever, kwargs={'poll_interval': .02}, daemon=True).start()

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.shutdown()
        self.server_close()

    def handle_error(self, request, client_address):
        pass  # a program that goes away is part of the tests

    def on_data_for(self, address):
        return self.reached.setdefault(address, threading.Event())


class Connection(socketserver.BaseRequestHandler):
    def handle(self):
        board = self.server
        self.request.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.job = None
        first = self.request.recv(1 << 16)
        if not first:
            return
        # A SYNC begins with the delimiter of SLIP, and a frame of DriveLink doesn't.
        if first[0] != 0xC0:
            if board.running:
                self.forward(first)
            return
        try:
            self.loader(first)
        except (Gone, ConnectionError):
            pass
        if board.written and board.firmware:
            board.running = True  # the user pressed RESET

    def forward(self, first):
        host, port = self.server.firmware.removeprefix('tcp://').split(':')
        with socket.create_connection((host, int(port))) as device:
            device.sendall(first)

            def back():
                try:
                    while data := device.recv(1 << 16):
                        self.request.sendall(data)
                except OSError:
                    pass
            reader = threading.Thread(target=back, daemon=True)
            reader.start()
            try:
                while data := self.request.recv(1 << 16):
                    device.sendall(data)
            except OSError:
                pass
            device.shutdown(socket.SHUT_RDWR)
            reader.join(5)

    def loader(self, data):
        pending = bytearray(data)
        while True:
            while (start := pending.find(b'\xc0')) >= 0 and (end := pending.find(b'\xc0', start + 1)) >= 0:
                packet = unslip(bytes(pending[start + 1:end]))
                del pending[:end + 1]
                if packet:
                    self.command(packet)
            more = self.request.recv(1 << 16)
            if not more:
                return
            pending += more

    def answer(self, command, value=0, data=b'', error=0):
        body = data + bytes([1 if error else 0, error, 0, 0])
        self.request.sendall(slip(struct.pack('<BBHI', 1, command, len(body), value) + body))

    def command(self, packet):
        board = self.server
        direction, command, size, checksum = struct.unpack_from('<BBHI', packet)
        body = packet[8:]
        if direction != 0 or size != len(body):
            board.problems.append(f'command {command:#x} has {len(body)} bytes, and says {size}')
            return self.answer(command, error=5)
        if command == SYNC:
            if board.ignored > 0:
                board.ignored -= 1
                return None
            board.running = False
            for _ in range(8):
                self.answer(command, 0x20120707)
            return None
        words = struct.unpack(f'<{len(body) // 4}I', body) if len(body) % 4 == 0 and command != FLASH_DATA else ()
        if command == SECURITY_INFO:
            board.security_asked += 1
            if board.security_asked in board.missed:
                return None
            return self.answer(command, data=struct.pack('<IB7xII', board.security, board.encryption, board.chip, 0))
        if command == CHANGE_BAUD:
            board.rates.append(words)
        if command in (SPI_PARAMS, SPI_ATTACH, CHANGE_BAUD):
            return self.answer(command)
        if command == READ_REG:
            return self.answer(command, board.registers.get(words[0], 0))
        if command == WRITE_REG:
            if words[0] not in SPI:
                board.problems.append(f'register {words[0]:#x} was written' + (', which can burn eFuses' if words[0] in EFUSE else ''))
            return self.answer(command)
        if command == READ_FLASH:
            address, length = words
            return self.answer(command, data=bytes(board.flash[address:address + length]))
        if command == FLASH_MD5:
            address, length = words[:2]
            if board.lost_at_md5:
                board.lost_at_md5 = False
                self.request.close()
                raise Gone
            return self.answer(command, data=hashlib.md5(board.flash[address:address + length]).hexdigest().encode())
        if command == FLASH_BEGIN:
            return self.begin(*words)
        if command == FLASH_DATA:
            return self.data(body, checksum)
        board.problems.append(f'command {command:#x} is unknown to the ROM')
        return self.answer(command, error=5)

    def begin(self, erase, blocks, block, offset, encrypted):
        board = self.server
        if offset % SECTOR or offset + erase > min(len(board.flash), ROM_REACH) or encrypted:
            board.problems.append(f'FLASH_BEGIN at {offset:#x} with {erase:#x} bytes, encrypted {encrypted}')
            return self.answer(FLASH_BEGIN, error=6)
        end = (offset + erase + SECTOR - 1) & ~(SECTOR - 1)
        board.flash[offset:end] = b'\xff' * (end - offset)
        board.erased.append((offset, erase))
        board.written = True
        self.job = [offset, block, 0, end]
        return self.answer(FLASH_BEGIN)

    def data(self, body, checksum):
        board = self.server
        length, sequence = struct.unpack_from('<II', body)
        block = body[16:]
        want = 0xEF
        for value in block:
            want ^= value
        if self.job is None or length != len(block) or checksum != want or sequence != self.job[2]:
            board.problems.append(f'block {sequence} with {len(block)} bytes is wrong or out of order')
            return self.answer(FLASH_DATA, error=7)
        offset, size, _, end = self.job
        at = offset + sequence * size
        if sequence == 0:
            board.begun.append(offset)
        if at + length > end or any(value != 0xFF for value in board.flash[at:at + length]):
            board.problems.append(f'{at:#x} was written without being erased')
        board.flash[at:at + length] = block
        if sequence == 0 and board.wrong.get(offset, 0) > 0:
            board.wrong[offset] -= 1
            board.flash[at] ^= 0x01
        self.job[2] += 1
        if board.cut and board.cut[0] == offset and (sequence + 1) * size >= board.cut[1]:
            board.cut = None
            self.request.close()
            raise Gone
        if offset in board.reached:
            board.reached[offset].set()
        if offset in board.silent:
            board.silent.discard(offset)
            while self.request.recv(1 << 16):
                pass
            raise Gone
        return self.answer(FLASH_DATA)
