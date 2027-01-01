"""Board-specific raw links and fixture wiring used by the measured HIL cases."""
from __future__ import annotations

from contextlib import contextmanager
from dataclasses import dataclass
import sys
import time
from typing import TYPE_CHECKING

from .wait import wait_until

if TYPE_CHECKING:
    from smoke_core_firmware import Client

SAFETY_PWM_HZ = 5000


@dataclass(frozen=True)
class FixtureProfile:
    """Pico channel map and differences justified by the target hardware."""

    pwm_chan: int
    dir_chan: int
    servo_chan: int
    quad_pins: tuple[int, int]
    quad_target: int
    encoder_reject_hz: int
    encoder_pass_hz: int
    # Absolute duty tolerance can grow with PWM frequency on a quantized output.
    pwm_duty_quantization_hz: float | None = None
    safety_cadence_hz: float | None = None
    extra_pwm_chan: int | None = None
    # The STM32 timer reports when a filter request exceeds its maximum.
    encoder_filter_caps: bool = False
    # CDC can order a TIME_PING behind a command and bracket the target clock.
    compare_target_clock: bool = False
    # Retire PIO operations before restoring a shared-timer pin layout.
    stop_signals: bool = False
    full_self_qualification: bool = False

    def pwm_duty_tolerance(self, hz: float) -> float:
        limit = 0.01
        if self.pwm_duty_quantization_hz is not None:
            limit = max(limit, hz / self.pwm_duty_quantization_hz)
        return limit


@contextmanager
def stop_signals_on_exit(fix):
    """Retire Pico operations before the layout guard restores pins."""
    try:
        yield
    finally:
        failure = sys.exception()
        try:
            fix.stop_signals()
        except Exception as cleanup:
            if failure is None:
                raise
            failure.add_note(f'Pico cleanup also failed: {cleanup}')


def protocol_client(ser, *, identity: str | None = None, uid: str | None = None) -> Client:
    """A smoke_core_firmware Client on a port that is open already."""
    from smoke_core_firmware import S3_DEVKIT, Client
    from protocol import UartCommProto

    *numbers, image = (identity or S3_DEVKIT).split(',')
    client = Client.__new__(Client)
    client.identity = tuple(map(int, numbers))
    client.cores = client.identity[1]
    client.image = image
    client.port = getattr(ser, 'port', None)
    client.baud = getattr(ser, 'baudrate', 921600)
    client.uid = uid and uid.casefold()
    client.serial = ser
    client.proto = UartCommProto(ser)
    client.seq = 0
    return client


def open_uart_client(port: str, timeout_s: float = 3.0) -> Client:
    import serial

    deadline = time.monotonic() + timeout_s
    while True:
        ser = serial.Serial(baudrate=921600, timeout=0.1)
        ser.port = port
        ser.dtr = False
        ser.rts = False
        try:
            ser.open()
            break
        except (serial.SerialException, PermissionError, OSError):
            try:
                ser.close()
            except Exception:
                pass
            if time.monotonic() >= deadline:
                raise
            time.sleep(0.05)
    client = protocol_client(ser)
    try:
        client.connect()
    except BaseException:
        ser.close()
        raise
    return client


def open_usb_client(port_spec, timeout_s: float = 15.0) -> Client:
    from smoke_h723_cdc import open_cdc

    port = wait_until(lambda: port_spec.resolve(), 'H723 USB CDC protocol port', timeout=timeout_s)
    ser = open_cdc(port, retry_s=3.0)
    client = protocol_client(ser)
    deadline = time.monotonic() + timeout_s
    try:
        while True:
            try:
                client.request(1, 1)
                return client
            except (TimeoutError, AssertionError):
                if time.monotonic() >= deadline:
                    raise
                time.sleep(0.2)
    except BaseException:
        ser.close()
        raise
