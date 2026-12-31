"""WeAct MiniSTM32H723 pins for the bare cases (multi_controller/D-159).

The inventory names H723 pins as STM32 pins ("PB0"); the device takes the
`hwcaps` pin code, port index in the high nibble and pin number in the low.
`TIMER_PINS` lists the timer channels of the WeAct's free header pins (the
`hwcaps` H723VG table less the board's own pins, `BOARD_PINS`);
`test_h723_pins.py` checks both against the board and vendor pin data. A layout's unit is the timer (TIMn).
"""
from itertools import permutations
import re

PIN_RE = re.compile(r'P([A-K])(1[0-5]|[0-9])')
# TIM5 is the system clock (board reserved_units); the driver and the checker refuse it.
RESERVED_TIMERS = frozenset({5})
# TIM1/2/3/4/5/8/23/24 decode quadrature on CH1 and CH2.
ENCODER_TIMERS = frozenset({1, 2, 3, 4, 5, 8, 23, 24})

# Pins the WeAct board itself wires (hwcaps/defs/boards/weact_mini_stm32h723.yaml,
# flags `reserved` and `board_used`): crystals, SWD, USB, both flash chips, the LED,
# K1, and the TFT, microSD and camera headers. Only `TFT_SPI_PINS` can be declared unconnected.
BOARD_PINS = frozenset({
    'PH0', 'PH1', 'PC14', 'PC15', 'PA13', 'PA14', 'PA11', 'PA12',
    'PB2', 'PB6', 'PD11', 'PD12', 'PE2', 'PD13', 'PB3', 'PB4', 'PD7', 'PD6',
    'PE3', 'PC13',
    'PE10', 'PE11', 'PE12', 'PE13', 'PE14',
    'PC8', 'PC9', 'PC10', 'PC11', 'PC12', 'PD2', 'PD4',
    'PC6', 'PC7', 'PE0', 'PE1', 'PE4', 'PD3', 'PE5', 'PE6', 'PB7', 'PA4', 'PA6', 'PA8', 'PB8', 'PB9', 'PA7',
})

# The camera header's I2C pair (no camera fitted). The aux harness (M11, multi_controller/D-166) may use
# them, though the board wires them to its camera connector.
CAMERA_I2C_PINS = frozenset({'PB8', 'PB9'})
# SPI4 on the TFT header, for the bare bus cases: they may be declared unconnected while no display is
# plugged in. No pin outside the harnesses reaches another SPI MISO (hw_tests/D-80).
TFT_SPI_PINS = frozenset({'PE12', 'PE13', 'PE14'})

# The aux harness roles (M11, multi_controller/D-166), `[harness.<name>.<h723>] aux_roles`. CS0 and NRST are GPIO.
AUX_ROLES = ('aux_sclk', 'aux_mosi', 'aux_miso', 'aux_cs0', 'aux_sda', 'aux_scl', 'aux_nrst')
# Needed only by the recover case (aux_controller Phase 11): the buses' BOOT0 output, wired to nothing while the
# F411's button stands in for it (aux_controller/D-48), and the reset line of the S3 aux beside the F411.
AUX_OPTIONAL_ROLES = ('aux_boot0', 'aux_peer_nrst')
# The H723 pins on the aux's motor and encoder lines (aux_controller/D-10), `motor_roles` beside `aux_roles`.
MOTOR_ROLES = ('motor_pwm', 'motor_dir', 'encoder_a', 'encoder_b')
# multi_controller/D-166's wiring, used by the bare case before the harness is declared.
AUX_HARNESS = {'aux_sclk': 'PB13', 'aux_mosi': 'PB15', 'aux_miso': 'PB14', 'aux_cs0': 'PB12',
               'aux_sda': 'PB9', 'aux_scl': 'PB8', 'aux_nrst': 'PD10'}

# pin: ((peripheral, unit, function), ...): the SPI and I2C functions of the pins of the
# aux harness and of the bare bus cases, from the vendor table (`test_h723_pins.py` checks them).
BUS_PINS = {
    'PB8': (('i2c', 1, 'i2c_scl'), ('i2c', 4, 'i2c_scl')),
    'PB9': (('i2c', 1, 'i2c_sda'), ('i2c', 4, 'i2c_sda'), ('spi', 2, 'spi_nss')),
    'PB10': (('i2c', 2, 'i2c_scl'), ('spi', 2, 'spi_sclk')),
    'PB11': (('i2c', 2, 'i2c_sda'),),
    'PB12': (('spi', 2, 'spi_nss'),),
    'PB13': (('spi', 2, 'spi_sclk'),),
    'PB14': (('spi', 2, 'spi_miso'),),
    'PB15': (('spi', 2, 'spi_mosi'),),
    'PE12': (('spi', 4, 'spi_sclk'),),
    'PE13': (('spi', 4, 'spi_miso'),),
    'PE14': (('spi', 4, 'spi_mosi'),),
}

# Module type -> the peripheral of its `unit`, and the parameters whose pins must reach that unit. Its
# other GPIO parameters take any pin.
MODULE_UNITS = {
    'actuator.pwm_dir': ('pwm', ('pwm_pin',)),
    'actuator.servo_pwm': ('pwm', ('pwm_pin',)),
    'feedback.quadrature': ('encoder', ('pin_a', 'pin_b')),
    'bus.spi': ('spi', ('sclk', 'mosi', 'miso')),
    'bus.i2c': ('i2c', ('sda', 'scl')),
}

# pin: ((timer, channel), ...), from hwcaps/defs/mcus/stm32h723vgtx.yaml's vendor table.
TIMER_PINS = {
    'PA0': ((2, 1), (5, 1)),
    'PA1': ((2, 2), (5, 2)),
    'PA2': ((2, 3), (5, 3), (15, 1)),
    'PA3': ((2, 4), (5, 4), (15, 2)),
    'PA5': ((2, 1),),
    'PA9': ((1, 2),),
    'PA10': ((1, 3),),
    'PB0': ((3, 3),),
    'PB1': ((3, 4),),
    'PB5': ((3, 2),),
    'PB10': ((2, 3),),
    'PB11': ((2, 4),),
    'PB14': ((12, 1),),
    'PB15': ((12, 2),),
    'PD14': ((4, 3),),
    'PD15': ((4, 4),),
    'PE9': ((1, 1),),
}


def code(name: str) -> int:
    """The `hwcaps` code of an STM32 pin name."""
    match = PIN_RE.fullmatch(name)
    if not match:
        raise ValueError(f'not an STM32 pin name: {name!r}')
    return ((ord(match[1]) - ord('A')) << 4) | int(match[2])


def name(pin_code: int) -> str:
    return f'P{chr(ord("A") + (pin_code >> 4))}{pin_code & 0xF}'


def timers(name_or_code, *, encoder=False, reserved=False):
    """The (timer, channel) pairs a pin reaches: encoder channels only with `encoder`,
    the board's reserved timers only with `reserved`."""
    pin = name(name_or_code) if isinstance(name_or_code, int) else name_or_code
    return tuple((t, ch) for t, ch in TIMER_PINS.get(pin, ())
                 if (reserved or t not in RESERVED_TIMERS)
                 and (not encoder or (t in ENCODER_TIMERS and ch in (1, 2))))


def timer_for(pin, preferred: int | None = None, *, encoder: bool = False) -> int:
    """Resolve one usable timer for `pin`, optionally selecting `preferred` on multi-timer pins."""
    found = sorted({t for t, _ in timers(pin, encoder=encoder)})
    if preferred is not None:
        if preferred not in found:
            raise ValueError(f'{pin}: preferred timer TIM{preferred} not available (found {found})')
        return preferred
    if len(found) != 1:
        raise ValueError(f'{pin}: expected one usable timer, found {found}')
    return found[0]


def pwm_timer(pin) -> int:
    """The one usable timer of a PWM pin; ValueError when it has none or several."""
    return timer_for(pin)


def encoder_timer(pin_a, pin_b) -> int:
    """The timer whose CH1 and CH2 the two pins are, either way round."""
    shared = [t for t, ch in timers(pin_a, encoder=True)
              for t2, ch2 in timers(pin_b, encoder=True) if t == t2 and ch != ch2]
    if len(shared) != 1:
        raise ValueError(f'{pin_a}/{pin_b}: expected one encoder timer, found {shared}')
    return shared[0]


def bus_unit(peripheral: str, **pins) -> int:
    """The lowest `peripheral` unit serving every pin in its named function
    (`sclk=`, `mosi=`, `miso=` for SPI; `sda=`, `scl=` for I2C). PB8/PB9 reach
    I2C1 and I2C4, so the harness takes I2C1 (multi_controller/D-166)."""
    units = None
    for function, pin in pins.items():
        pin = name(pin) if isinstance(pin, int) else pin
        found = {unit for kind, unit, fn in BUS_PINS.get(pin, ())
                 if kind == peripheral and fn == f'{peripheral}_{function}'}
        units = found if units is None else units & found
    if not units:
        raise ValueError(f'no {peripheral.upper()} unit serves {pins}')
    return min(units)


def module_unit(type_name, pins) -> int:
    """The unit that serves `pins`, by parameter, of a module type; ValueError when none or several do."""
    peripheral, needed = MODULE_UNITS[type_name]
    chosen = {param: pins[param] for param in needed}
    if peripheral == 'pwm':
        return pwm_timer(chosen['pwm_pin'])
    if peripheral == 'encoder':
        return encoder_timer(chosen['pin_a'], chosen['pin_b'])
    return bus_unit(peripheral, **chosen)


def module_pins(type_name, params, free):
    """Pins of `free`, by parameter, that one unit serves: the first set found in the order of `free`, and
    the pins left over for the other `params`. None when no set of them fits."""
    if type_name not in MODULE_UNITS:
        return dict(zip(params, free, strict=False))  # any pin
    _, needed = MODULE_UNITS[type_name]
    for chosen in permutations(free, len(needed)):
        pins = dict(zip(needed, chosen, strict=True))
        try:
            module_unit(type_name, pins)
        except ValueError:
            continue
        rest = [pin for pin in free if pin not in chosen]
        return pins | dict(zip([param for param in params if param not in needed], rest, strict=False))
    return None
