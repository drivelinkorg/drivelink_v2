"""What each line of a harness connects: the fixture's or the aux's end for every role of the bench file."""
from __future__ import annotations

from . import h723_pins
from .inventory import S3_AUX, BenchFile, BoardLines, WiredHarness

# The Pico's end of the lines of a main, by its kind (fixture/src/board_pins.hpp; a test compares them).
FIXTURE_ENDS = {
    'esp32s3': {'pwm': 6, 'dir': 7, 'servo': 8, 'enc_a': 9, 'enc_b': 10, 'reset': 18},
    'h723': {'pwm': 4, 'dir': 5, 'pwm_b': 27, 'servo': 11, 'enc_a': 14, 'enc_b': 15, 'reset': 22, 'led': 26},
}
_RESET_PINS = {'esp32s3': 'EN', 'h723': 'NRST'}
_LED_PIN = 'PE3'  # of the WeAct H723

# The aux's end of `roles` and `motor_roles`. The S3 aux:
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


# By the kind of aux. The F411's BOOT0 line ends at nothing yet (`h723_pins.AUX_ROLES`).
AUX_ENDS = {S3_AUX: dict(H723_WIRING + H723_MOTOR_WIRING),
            'f411': dict(F411_WIRING + F411_I2C_WIRING + F411_MOTOR_WIRING)}


def _board_lines(bench: BenchFile, board: str, lines: BoardLines) -> list[dict]:
    kind = bench.mains[board].kind
    pin_name = h723_pins.name if kind == 'h723' else 'GPIO{}'.format
    ends = FIXTURE_ENDS[kind]
    found = [(pin_name(pin), role, f'fixture GP{ends[role]}') for role, pin in lines.fixture_roles.items()]
    if lines.reset_target is not None:
        found.append((_RESET_PINS[kind], 'reset', f'fixture GP{ends["reset"]}'))
    if lines.led is not None:
        found.append((_LED_PIN, 'led', f'fixture GP{lines.led}'))
    for name, aux in lines.aux.items():
        ends = AUX_ENDS[bench.auxes[name].kind]
        found += [(pin_name(pin), role, f'{name} {ends[role]}' if role in ends else 'nothing')
                  for role, pin in (*aux.roles.items(), *aux.motor_roles.items())]
    return [{'board': board, 'pin': pin, 'role': role, 'to': to} for pin, role, to in found]


def harness_lines(bench: BenchFile, harness: WiredHarness) -> list[dict]:
    """Every line of a harness as `board`, `pin`, `role` and `to`, for the person who checks the wires."""
    return [line for board, lines in harness.boards.items() for line in _board_lines(bench, board, lines)]
