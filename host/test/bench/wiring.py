"""What each line of a harness connects: the fixture's or the aux's end for every role of the bench file."""
from __future__ import annotations

from . import h723_pins
from .inventory import AUX_PEER, BenchFile, BoardLines, WiredHarness

# The Pico's end of the lines of a main, by its kind (fixture/src/board_pins.hpp; a test compares them).
FIXTURE_ENDS = {
    'esp32s3': {'pwm': 6, 'dir': 7, 'servo': 8, 'enc_a': 9, 'enc_b': 10, 'reset': 18},
    'h723': {'pwm': 4, 'dir': 5, 'pwm_b': 27, 'servo': 11, 'enc_a': 14, 'enc_b': 15, 'reset': 22, 'led': 26},
}
_RESET_PINS = {'esp32s3': 'EN', 'h723': 'NRST'}
_LED_PIN = 'PE3'  # of the WeAct H723

# The aux's end of `aux_roles` and `motor_roles`. The S3 aux:
H723_WIRING = (('aux_cs0', 'GPIO10 CS'), ('aux_mosi', 'GPIO11 MOSI'), ('aux_sclk', 'GPIO12 SCLK'),
               ('aux_miso', 'GPIO13 MISO'), ('aux_sda', 'GPIO4 SDA'), ('aux_scl', 'GPIO5 SCL'), ('aux_nrst', 'EN'))
# The aux's motor PWM and DIR and its encoder A/B (aux_controller/D-10, Phase 9b); the H723 never drives them.
H723_MOTOR_WIRING = (('motor_pwm', 'GPIO1 PWM'), ('motor_dir', 'GPIO2 DIR'),
                     ('encoder_a', 'GPIO6 encoder A'), ('encoder_b', 'GPIO7 encoder B'))
# The F411 aux (aux_controller 9c, aux_controller/D-12): the H723's SPI2 harness and PD10 moved from the S3 to these pins, and the
# motor roles to PA6 (TIM3 CH1), PA5, PB6/PB7 (TIM4 CH1/CH2). On I2C (9d) the H723's I2C1 lines also reach its
# I2C2, beside the S3 aux.
F411_WIRING = (('aux_cs0', 'PB12 NSS'), ('aux_sclk', 'PB13 SCK'), ('aux_miso', 'PB14 MISO'),
               ('aux_mosi', 'PB15 MOSI'), ('aux_nrst', 'NRST'))
F411_I2C_WIRING = (('aux_scl', 'PB10 SCL'), ('aux_sda', 'PB3 SDA'), ('aux_nrst', 'NRST'))
F411_MOTOR_WIRING = (('motor_pwm', 'PA6 PWM'), ('motor_dir', 'PA5 DIR'),
                     ('encoder_a', 'PB6 encoder A'), ('encoder_b', 'PB7 encoder B'))


def _aux_ends(bench: BenchFile) -> dict[str, str]:
    """Role of the main's aux lines to the board and pin at the other end."""
    aux = bench.aux
    if aux is None or aux.board is None:
        return {role: f'aux {end}' for role, end in H723_WIRING + H723_MOTOR_WIRING}
    ends = {role: f'{aux.board} {end}' for role, end in F411_WIRING + F411_I2C_WIRING + F411_MOTOR_WIRING}
    if aux.peer_console is not None:
        ends |= {role: f'{ends[role]}, {AUX_PEER} {end}' for role, end in H723_WIRING if role in ('aux_sda', 'aux_scl')}
        ends['aux_peer_nrst'] = f'{AUX_PEER} EN'
    return ends


def _board_lines(board: str, kind: str, lines: BoardLines, aux_ends: dict[str, str]) -> list[dict]:
    pin_name = h723_pins.name if kind == 'h723' else 'GPIO{}'.format
    ends = FIXTURE_ENDS[kind]
    found = [(pin_name(pin), role, f'fixture GP{ends[role]}') for role, pin in lines.fixture_roles.items()]
    if lines.reset_target is not None:
        found.append((_RESET_PINS[kind], 'reset', f'fixture GP{ends["reset"]}'))
    if lines.led is not None:
        found.append((_LED_PIN, 'led', f'fixture GP{lines.led}'))
    found += [(pin_name(pin), role, aux_ends.get(role, 'nothing'))
              for role, pin in (*lines.aux_roles.items(), *lines.motor_roles.items())]
    return [{'board': board, 'pin': pin, 'role': role, 'to': to} for pin, role, to in found]


def harness_lines(bench: BenchFile, harness: WiredHarness) -> list[dict]:
    """Every line of a harness as `board`, `pin`, `role` and `to`, for the person who checks the wires."""
    aux_ends = _aux_ends(bench)
    return [line for board, lines in harness.boards.items()
            for line in _board_lines(board, bench.mains[board].kind, lines, aux_ends)]
