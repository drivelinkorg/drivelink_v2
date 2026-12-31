"""Breaks and keeps each rule of the models in tools/renode_h723/, on the bare registers and without our firmware.

A small program in the emulated flash carries out a list of register accesses, so they come from the CPU as our
firmware's do. A kept rule must give the values that the manual says, without a breach. A broken one must report a
breach that names its section. `tools/renode_h723.py --models` runs them all in one Renode. The order counts where a
state outlives a reset: the supply is set once for each power-on, and the NOR never resets.
"""
import dataclasses
import struct
import zlib

# Vector table, then: take {kind, address, value} from 0x20000000 on, one after the other. 1 writes a word, 2 reads one
# into the list, 3 and 4 do so with a byte, 5 waits until (word & value) is 0, 6 until it isn't. 0 clears its own
# value, to say that the list is done, and starts again.
#   start: mov r4, 0x20000000; next: ldmia r4!, {r0, r1, r2}; cmp r0, #1; beq write; cmp r0, #2; beq read; cmp r0, #3;
#   beq writebyte; cmp r0, #4; beq readbyte; cmp r0, #5; beq clear; cmp r0, #6; beq set; str r0, [r4, #-4]; b start;
#   write: str r2, [r1]; b next; read: ldr r2, [r1]; str r2, [r4, #-4]; b next; writebyte: strb r2, [r1]; b next;
#   readbyte: ldrb r2, [r1]; str r2, [r4, #-4]; b next; clear: ldr r3, [r1]; tst r3, r2; bne clear; b next;
#   set: ldr r3, [r1]; tst r3, r2; beq set; b next
PROGRAM = bytes.fromhex('00000220090000084ff0005407cc01280cd002280cd003280ed004280ed0052810d0062812d044f8040cede70a60ede70a68'
                        '44f8042ce9e70a70e7e70a7844f8042ce3e70b681342fcd1dfe70b681342fcd0dbe7')
LIST = 0x20000000

RCC, PWR, FLASH = 0x58024400, 0x58024800, 0x52002000
OSPI, OSPIM = 0x52005000, 0x5200B400
USART3, IWDG1, CRC, TIM5 = 0x40004800, 0x58004800, 0x58024C00, 0x40000C00
GPIOA, GPIOE = 0x58020000, 0x58021000
AIRCR = 0xE000ED0C
RSR, AHB3ENR, AHB4ENR, AHB4RSTR, APB1LENR = RCC + 0xD0, RCC + 0xD4, RCC + 0xE0, RCC + 0x88, RCC + 0xE8
CR, CFGR, PLLCKSELR, PLLCFGR, PLL1DIVR = RCC, RCC + 0x10, RCC + 0x28, RCC + 0x2C, RCC + 0x30
SECTOR_1, SECTOR_BYTES = 0x08020000, 0x20000


@dataclasses.dataclass(frozen=True)
class Access:
    kind: int
    address: int
    value: int = 0          # what to write, the mask of a wait
    wanted: int = None      # what a read must give


def write(address, value):
    return Access(1, address, value)


def read(address, wanted):
    return Access(2, address, 0, wanted)


def write8(address, value):
    return Access(3, address, value)


def read8(address, wanted):
    return Access(4, address, 0, wanted)


def until_clear(address, mask):
    return Access(5, address, mask)


def until_set(address, mask):
    return Access(6, address, mask)


@dataclasses.dataclass(frozen=True)
class Rule:
    """`steps` are lists of accesses, commands to Renode (text) and pauses in emulated seconds (numbers). The MCU gets a
    pin reset first. With `section`, the rule is broken: this section must report it, and no value is looked at."""
    name: str
    steps: tuple
    section: str = None


def kept(name, *steps):
    return Rule(name, steps)


def broken(name, section, *steps):
    return Rule(name, steps, section)


# --- Sequences ---------------------------------------------------------------

UNLOCK = [write(FLASH + 0x04, 0x45670123), write(FLASH + 0x04, 0xCDEF89AB)]
PG, SER_1, START_1 = 0x22, 0x124, 0x1A4         # with x32 parallelism; sector 1
FLASH_IDLE = until_clear(FLASH + 0x10, 4)
ERASE_1 = [write(FLASH + 0x0C, START_1), FLASH_IDLE, write(FLASH + 0x0C, 0x20)]


def program(address, words):
    return [write(FLASH + 0x0C, PG), *(write(address + 4 * i, word) for i, word in enumerate(words)), FLASH_IDLE]


WORDS = [0x11111111 * (i + 1) for i in range(8)]
OSPI_ON = [write(AHB3ENR, 1 << 14 | 1 << 21), write(OSPIM + 8, 0), write(OSPIM + 4, 0x10101),
           write(OSPI + 0x08, 22 << 16), write(OSPI, 1)]


def frame(opcode, data=0, address=None, dummy=0, lines=1, reads=False, address_bytes=3, address_lines=1):
    """The registers of one command, up to the write that starts it when no data goes out."""
    mode = 1 | (address_lines << 8 | address_bytes - 1 << 12 if address is not None else 0) | ({1: 1, 2: 2, 4: 3}[lines] << 24 if data else 0)
    return [until_clear(OSPI + 0x20, 1 << 5), write(OSPI + 0x24, 0x1B), write(OSPI, 1 | reads << 28),
            write(OSPI + 0x40, max(data, 1) - 1), write(OSPI + 0x108, dummy), write(OSPI + 0x100, mode),
            write(OSPI + 0x110, opcode), *([write(OSPI + 0x48, address)] if address is not None else [])]


DONE = until_set(OSPI + 0x20, 2)


def nor(opcode, **options):
    return [*frame(opcode, **options), DONE]


def nor_write(opcode, data, **options):
    return [*frame(opcode, data=len(data), **options), *(write8(OSPI + 0x50, byte) for byte in data), DONE]


def nor_read(opcode, wanted, **options):
    return [*frame(opcode, data=len(wanted), reads=True, **options), *(read8(OSPI + 0x50, byte) for byte in wanted), DONE]


def quad_enable(on):
    return [*nor(0x50), *nor_write(0x01, [0, 2 * on])]


NOR_ERASE = [*nor(0x06), *nor(0x20, address=0x3000)]
NOR_DONE_S = 0.06           # an erase takes 50 ms

FIFO, RTO = 1 << 29, 1 << 26
UART_ON = [write(APB1LENR, 1 << 18), write(USART3 + 0x0C, 64), write(USART3 + 0x04, 1 << 23), write(USART3 + 0x14, 20),
           write(USART3 + 0x08, 2 << 25), write(USART3, FIFO | 0xD)]   # 1 Mbaud from 64 MHz, RXFT at 8, timeout at 20 bits
UART_IDLE = 0x08E000C0      # TXFT, TXFE, REACK, TEACK, TXFNF, TC


def host(*text):
    return tuple(f'usart3 WriteChar {byte:#x}' for byte in text)


HSE_ON = [write(CR, 1 << 16 | 1), until_set(CR, 1 << 17)]
PLL_ON = [*HSE_ON, write(PLLCKSELR, 0x02020052), write(PLLCFGR, 0x01FF0004), write(PLL1DIVR, 0x010103BF),
          write(CR, 1 << 24 | 1 << 16 | 1), until_set(CR, 1 << 25)]

RULES = (
    # RCC and PWR
    kept('a power-on and a pin reset add up in the reset flags, RMVF clears them (8.4.4)',
         [read(RSR, 0x00FA0000), write(RSR, 1 << 16), read(RSR, 1 << 16)]),
    kept('a pin reset sets its flag alone (8.4.4)', [read(RSR, 0x00420000), write(RSR, 1 << 16)]),
    kept('a software reset sets its flag beside that of the pin (8.4.4)',
         [write(RSR, 1 << 16), write(AIRCR, 0x05FA0004)], [read(RSR, 0x01420000), write(RSR, 1 << 16)]),
    kept('the watchdog resets the MCU and leaves its flag (8.4.4)',
         [write(RSR, 1 << 16), write(IWDG1, 0xCCCC), write(IWDG1, 0x5555), write(IWDG1 + 4, 0), write(IWDG1 + 8, 10),
          write(IWDG1, 0xAAAA)], .002, [read(RSR, 0x04420000), write(RSR, 1 << 16)]),
    broken('a register behind a clock that is off', 'RM0468 8.5.10', [read(GPIOE, 0)]),
    broken('a register of a unit that is held in reset', 'RM0468 8.5.10',
           [write(AHB4ENR, 1 << 4), write(AHB4RSTR, 1 << 4), write(GPIOE, 0)]),
    kept('a unit answers with its clock on, and its reset bit resets it (8.7.30)',
         [write(AHB4ENR, 0x11), read(GPIOA, 0xABFFFFFF), write(GPIOE + 0x14, 8), read(GPIOE + 0x14, 8),
          write(AHB4RSTR, 1 << 4), write(AHB4RSTR, 0), read(GPIOE + 0x14, 0)]),
    kept('PLL1 locks and becomes the system clock (8.7.6)', [*PLL_ON, write(CFGR, 3), read(CFGR, 0x1B)]),
    broken('the system clock switched to a PLL that is off', 'RM0468 8.7.6', [write(CFGR, 3)]),
    broken('a PLL without its input clock', 'RM0468 8.5.5', [write(PLLCKSELR, 0x02020052), write(CR, 1 << 24 | 1)]),
    broken('a PLL set up while it is on', 'RM0468 8.7.10', [*PLL_ON, write(PLL1DIVR, 0x01010280)]),
    broken('the system clock turned off', 'RM0468 8.7.2', [write(CR, 1 << 16)]),
    broken('the voltage scale before the supply', 'RM0468 6.8.4', [write(PWR + 0x18, 0xC000)]),
    kept('the supply once, then the voltage scale (6.8.4)',
         [read(PWR + 4, 0x4000), write(PWR + 0x0C, 2), read(PWR + 4, 0x6000), write(PWR + 0x18, 0xC000), read(PWR + 0x18, 0xE000)]),
    broken('a second supply', 'RM0468 6.8.4', [write(PWR + 0x0C, 4)]),
    # The flash
    kept('the two keys unlock FLASH_CR (4.5.1)', [read(FLASH + 0x0C, 1), *UNLOCK, read(FLASH + 0x0C, 0)]),
    broken('a wrong key', 'RM0468 4.5.1', [write(FLASH + 0x04, 1)]),
    broken('a second unlock', 'RM0468 4.5.1', [*UNLOCK, *UNLOCK]),
    broken('FLASH_CR while it is locked', 'RM0468 4.5.1', [write(FLASH + 0x0C, PG)]),
    kept('an erase and a program show QW, then the data (4.3.9, 4.3.10)',
         [*UNLOCK, write(FLASH + 0x0C, START_1), read(FLASH + 0x10, 5), FLASH_IDLE, write(FLASH + 0x0C, 0x20),
          *program(SECTOR_1, WORDS), *program(SECTOR_1 + SECTOR_BYTES - 32, WORDS), read(FLASH + 0x10, 0),
          *(read(SECTOR_1 + 4 * i, word) for i, word in enumerate(WORDS)), read(SECTOR_1 + 32, 0xFFFFFFFF)]),
    kept('flash keeps its content over a reset (4.3.12)', [read(SECTOR_1 + 4, WORDS[1]), read(SECTOR_1 + SECTOR_BYTES - 4, WORDS[7])]),
    broken('a flash word programmed twice', 'RM0468 4.3.9', [*UNLOCK, *program(SECTOR_1, WORDS)]),
    broken('a write without PG', 'RM0468 4.7.3', [*UNLOCK, write(SECTOR_1 + 64, 0)]),
    kept('a write without PG is rejected with PGSERR (4.7.3)',
         [*UNLOCK, write(FLASH + 0x14, 0), read(SECTOR_1 + 64, 0xFFFFFFFF)]),
    broken('a write to another flash word before the first is full', 'RM0468 4.7.5',
           [*UNLOCK, write(FLASH + 0x0C, PG), write(SECTOR_1 + 64, 0), write(SECTOR_1 + 96, 0)]),
    broken('a byte of the write buffer written twice', 'RM0468 4.7.4',
           [*UNLOCK, write(FLASH + 0x0C, PG), write(SECTOR_1 + 64, 0), write(SECTOR_1 + 64, 0)]),
    broken('an erase without SER', 'RM0468 4.3.10', [*UNLOCK, write(FLASH + 0x0C, 0x1A0)]),
    kept('an erase that a reset cuts leaves a part of the sector (4.3.12)',
         f'bench CutAt "flash-erase" {SECTOR_1:#x} {SECTOR_1 + SECTOR_BYTES:#x} 1', [*UNLOCK, *ERASE_1], .003,
         [read(SECTOR_1, 0xFFFFFFFF), read(SECTOR_1 + SECTOR_BYTES - 32, WORDS[0]), read(FLASH + 0x10, 0)]),
    # The NOR
    kept('the NOR gives its identity (10.40)', [*OSPI_ON, *nor_read(0x9F, [0x85, 0x20, 0x17])]),
    broken('a command that the NOR doesn\'t have', 'PY25Q64HA 10.1', [*OSPI_ON, *nor(0xFF)]),
    broken('a read with the wrong number of dummy cycles', 'PY25Q64HA 10.1',
           [*OSPI_ON, *nor_read(0x6B, [0], address=0, lines=4, dummy=0)]),
    broken('a read on the wrong number of lines', 'PY25Q64HA 10.1', [*OSPI_ON, *nor_read(0x6B, [0], address=0, dummy=8)]),
    broken('an address of the wrong size', 'PY25Q64HA 10.1', [*OSPI_ON, *nor_read(0x03, [0], address=0, address_bytes=4)]),
    broken('a command with the wrong length', 'PY25Q64HA 10.1', [*OSPI_ON, *nor_write(0x01, [0, 2, 0])]),
    broken('a quad read while QE is 0', 'PY25Q64HA 10.15',
           [*OSPI_ON, *quad_enable(False), *nor_read(0x6B, [0], address=0, lines=4, dummy=8)]),
    kept('50h and 01h set QE in the volatile status (10.4, 10.7)', [*OSPI_ON, *quad_enable(True), *nor_read(0x35, [2])]),
    kept('the volatile status outlives a reset of the MCU', [*OSPI_ON, *nor_read(0x35, [2])]),
    broken('an erase without a write enable', 'PY25Q64HA 10.26', [*OSPI_ON, *nor(0x20, address=0x3000)]),
    broken('a quad program while QE is 0', 'PY25Q64HA 10.31',
           [*OSPI_ON, *quad_enable(False), *nor(0x06), *nor_write(0x32, [0], address=0x3000, lines=4), *nor(0x04), *quad_enable(True)]),
    broken('a program without a write enable', 'PY25Q64HA 10.31', [*OSPI_ON, *nor_write(0x32, [0], address=0x3000, lines=4)]),
    kept('WREN and WRDI set and clear WEL (10.2, 10.3)',
         [*OSPI_ON, *nor(0x06), *nor_read(0x05, [2]), *nor(0x04), *nor_read(0x05, [0])]),
    kept('an erase goes on over a reset, and the NOR answers only for its status (10.5, 10.26)',
         [*OSPI_ON, *NOR_ERASE, *nor_read(0x05, [3])], 'bench PinReset', .001,
         [*OSPI_ON, *nor_read(0x05, [3]), *nor_read(0x9F, [0xFF] * 3)], NOR_DONE_S,
         [*nor_read(0x05, [0]), *nor_read(0x03, [0xFF] * 4, address=0x3000)]),
    kept('a program only clears bits and wraps in its page (10.31)',
         [*OSPI_ON, *nor(0x06), *nor_write(0x32, [0xF0, 0xF1, 0xF2, 0xF3], address=0x30FE, lines=4)], .001,
         [*nor_read(0x03, [0xF0, 0xF1], address=0x30FE), *nor_read(0x03, [0xF2, 0xF3, 0xFF], address=0x3000),
          *nor_read(0x6B, [0xFF, 0xFF], address=0x3100, lines=4, dummy=8), *nor_read(0x05, [0]),
          *nor(0x06), *nor_write(0x32, [0x3F], address=0x3000, lines=4)], .001, nor_read(0x03, [0x32], address=0x3000)),
    # OCTOSPI
    kept('BUSY lasts until the FIFO is empty, TCF comes with its last byte (25.4.8, 25.7.6)',
         [*OSPI_ON, *frame(0x03, data=34, address=0x3100, reads=True), read(OSPI + 0x20, 0x2020),
          read8(OSPI + 0x50, 0xFF), read8(OSPI + 0x50, 0xFF), read(OSPI + 0x20, 0x2022),
          *[read8(OSPI + 0x50, 0xFF)] * 31, read(OSPI + 0x20, 0x0122), read8(OSPI + 0x50, 0xFF), read(OSPI + 0x20, 2)]),
    kept('ABORT ends a transfer (25.7.1)',
         [*OSPI_ON, *frame(0x03, data=34, address=0x3100, reads=True), write(OSPI, 3), read(OSPI + 0x20, 0), read(OSPI, 1)]),
    broken('the data register read without data', 'RM0468 25.4.8', [*OSPI_ON, read8(OSPI + 0x50, 0)]),
    broken('the data register written without a command', 'RM0468 25.4.8', [*OSPI_ON, write8(OSPI + 0x50, 0)]),
    broken('a register written during a transfer', 'RM0468 25.4.14',
           [*OSPI_ON, *frame(0x03, data=34, address=0x3100, reads=True), write(OSPI + 0x100, 0)]),
    broken('a command while the controller is off', 'RM0468 25.7.1',
           [*OSPI_ON, write(OSPI, 0), write(OSPI + 0x100, 1), write(OSPI + 0x110, 0x06)]),
    broken('an access beyond the device', 'RM0468 25.4.16', [*OSPI_ON, *frame(0x03, data=2, address=0x7FFFFF, reads=True)]),
    kept('the last byte of the device', [*OSPI_ON, *nor_read(0x03, [0xFF], address=0x7FFFFF)]),
    broken('a command without the port', 'RM0468 26.4.2', [*OSPI_ON[:2], *OSPI_ON[3:], write(OSPI, 0), write(OSPIM + 4, 0),
                                                           write(OSPI, 1), *nor(0x06)]),
    broken('the port set up while the controller is on', 'RM0468 26.4.2', [*OSPI_ON, write(OSPIM + 4, 0x10101)]),
    # The USART
    kept('RXFT comes at its threshold, the timeout after the last byte (53.5.4, 53.5.16)',
         [*UART_ON, read(USART3 + 0x1C, UART_IDLE)], *host(*range(9)), .000095, [read(USART3 + 0x1C, UART_IDLE | 1 << 26 | 1 << 5)],
         .0002, [read(USART3 + 0x1C, UART_IDLE | 1 << 26 | 1 << 11 | 1 << 5), write(USART3 + 0x20, 1 << 11),
                 *(read(USART3 + 0x24, byte) for byte in range(9)), read(USART3 + 0x1C, UART_IDLE)]),
    kept('a byte too many sets ORE and is lost, the first ones stay (53.5.6)',
         UART_ON, *host(*range(18)), .0004,
         [read(USART3 + 0x1C, UART_IDLE | 1 << 26 | 1 << 24 | 1 << 11 | 1 << 5 | 1 << 3),
          *(read(USART3 + 0x24, byte) for byte in range(17)), read(USART3 + 0x1C, UART_IDLE | 1 << 11 | 1 << 3)]),
    broken('the receive register read while it is empty', 'RM0468 53.8.12', [*UART_ON, read(USART3 + 0x24, 0)]),
    broken('a byte sent while the transmitter is off', 'RM0468 53.5.5', [write(APB1LENR, 1 << 18), write(USART3 + 0x28, 0)]),
    broken('the baud rate changed while the USART is on', 'RM0468 53.8', [*UART_ON, write(USART3 + 0x0C, 32)]),
    # Renode's own models, where our firmware relies on them
    kept('the CRC unit gives the CRC-32 of zlib (21.4)',
         [write(AHB4ENR, 1 << 19), write(CRC + 0x10, 0xFFFFFFFF), write(CRC + 0x14, 0x04C11DB7), write(CRC + 8, 0xE1),
          *(write(CRC, word) for word in struct.unpack('<2I', b'12345678')), read(CRC, zlib.crc32(b'12345678') ^ 0xFFFFFFFF)]),
    kept('TIM5 counts microseconds', [write(APB1LENR, 1 << 3), write(TIM5 + 0x28, 63), write(TIM5 + 0x14, 1),
                                      write(TIM5, 1), until_set(TIM5 + 0x24, 1 << 6)]),
)


def run(board, rule):
    """What is wrong with this rule, or None."""
    began = board.events('reset', 'breach')
    board.command('bench PinReset')
    board.run_for('0.0001')             # it comes once the machine runs
    wrong = []
    for step in rule.steps:
        if isinstance(step, str):
            board.command(step)
            continue
        if isinstance(step, float):
            board.run_for(f'{step:.6f}')
            continue
        # The list turns its own start into a 0, so that it runs once, also when it causes a reset. The program may be
        # about to clear the first value, so nothing depends on that one.
        accesses = [until_clear(LIST, 0), write(LIST, 0), *step]
        end = LIST + 12 * len(accesses)
        words = [word for access in accesses for word in (access.kind, access.address, access.value)] + [0, 0, 1]
        board.file('list').write_bytes(struct.pack(f'<{len(words)}I', *words))
        board.command(f'sysbus LoadBinary @{board.file("list")} {LIST:#x}')
        resets = len(board.events('reset'))
        for _ in range(12):                 # an erase takes 2 ms, a list without one far less than the first turn
            board.run_for('0.0003')
            if not board.word(end + 8) or len(board.events('reset')) > resets:
                break
        if rule.section:
            continue
        if board.word(end + 8) and len(board.events('reset')) == resets:
            wrong.append('the accesses did not come to an end')
        for index, access in enumerate(accesses):
            if access.wanted is not None:
                found = board.word(LIST + 12 * index + 8)
                if found != access.wanted:
                    wrong.append(f'0x{access.address:08X} reads 0x{found:X}, not 0x{access.wanted:X}')
    breaches = [event.text for event in board.events('reset', 'breach')[len(began):] if event.kind == 'breach']
    if rule.section and not any(text.startswith(f'{rule.section}:') for text in breaches):
        wrong.append(f'no breach of {rule.section}, but {breaches or "none"}')
    if not rule.section and breaches:
        wrong.append(f'breach: {breaches[0]}')
    return f'{rule.name}: {"; ".join(wrong)}' if wrong else None


def check(board):
    """The problems of all rules, as text."""
    board.file('program').write_bytes(PROGRAM)
    board.command(f'flash Load "{board.file("program")}" 0')
    problems = [problem for problem in (run(board, rule) for rule in RULES) if problem]
    if not problems:
        kinds = [bool(rule.section) for rule in RULES]
        print(f'      {len(RULES) - sum(kinds)} rules kept, {sum(kinds)} broken', flush=True)
    return problems
