"""Shared helpers for DriveLink bench and virtual-device tests."""
from .cli import CliError, Device, retryable_rejection, run_json
from .console import capture, open_console
from .endpoints import as_endpoint, find_port, is_serial, is_vdev
from .evidence import read_json, write_json
from .fixture import (BulkEdgeChunk, BulkEdgeFlag, CAPTURE_CYCLES_PER_TICK, Capability, CaptureFlag,
                      CaptureReadResult, CaptureStartResult, CaptureStopResult, CapturedEdge, ChannelKind,
                      ChannelRole, ChannelSummary, ClockReading, DecodedFrame, FIXTURE_USB_PID,
                      FIXTURE_USB_VID, FixtureChannel, FixtureClient, FixtureError, FixtureHello,
                      GpioConfigResult, GpioMode, GpioReadResult, GpioWriteResult, MAX_BULK_EDGE_WORDS,
                      MAX_CAPTURE_CHANNELS, MsgType, PROTO_VERSION, PwmQualMeasurement, QuadGlitchResult,
                      QuadQualMeasurement, QuadStartResult, QuadStatusResult, QuadStopResult, ResetAction,
                      ResetTargetResult, SelfQualResult, Status, check_disarm_to_safe, check_reversal_rule,
                      find_fixture_port, measure_watchdog_active_window, open_fixture_for_reset,
                      summarize_edges, verify_host_clock)
from .inventory import (AuxBoard, Equipment, FixtureSpec, Harness, Inventory, KNOWN_TAGS, MainBoard,
                        PortSpec, inventory_path, load_inventory, read_bench)
from .layout import (Snapshot, layout_keys, preflight, preserve_layout, recovery_instruction,
                     require_saved_layout, restore, save_recovery)
from .lock import (BenchLock, BenchLockError, DEFAULT_LOCK_PATH, FIXTURE_LOCK_ENV, FIXTURE_OWNER_ENV,
                   LockInfo, fixture_lock_path, main_board_lock, read_lock, require_bench_access, require_fixture_access,
                   resource_lock_path)
from .stacks import STACK_MIN, parse, require_free
from .vdev import Vdev
from .wait import sustained, wait_until, wait_watchdog

__all__ = [
    'as_endpoint', 'AuxBoard', 'BenchLock', 'BenchLockError', 'BulkEdgeChunk', 'BulkEdgeFlag', 'Capability',
    'capture', 'CAPTURE_CYCLES_PER_TICK', 'CapturedEdge', 'CaptureFlag', 'CaptureReadResult', 'CaptureStartResult',
    'CaptureStopResult', 'ChannelKind', 'ChannelRole', 'ChannelSummary', 'check_disarm_to_safe',
    'check_reversal_rule', 'CliError', 'ClockReading', 'DecodedFrame', 'DEFAULT_LOCK_PATH',
    'Device', 'Equipment', 'find_fixture_port', 'find_port', 'FIXTURE_LOCK_ENV',
    'fixture_lock_path', 'FIXTURE_OWNER_ENV', 'FIXTURE_USB_PID', 'FIXTURE_USB_VID', 'FixtureChannel',
    'FixtureClient', 'FixtureError', 'FixtureHello', 'FixtureSpec', 'GpioConfigResult', 'GpioMode',
    'GpioReadResult', 'GpioWriteResult', 'Harness', 'Inventory', 'inventory_path', 'is_serial', 'is_vdev', 'KNOWN_TAGS',
    'layout_keys', 'load_inventory', 'LockInfo', 'main_board_lock', 'MainBoard', 'MAX_BULK_EDGE_WORDS', 'MAX_CAPTURE_CHANNELS',
    'measure_watchdog_active_window', 'MsgType', 'open_console', 'open_fixture_for_reset', 'parse', 'PortSpec',
    'preflight', 'preserve_layout', 'PROTO_VERSION', 'PwmQualMeasurement', 'QuadGlitchResult',
    'QuadQualMeasurement', 'QuadStartResult', 'QuadStatusResult', 'QuadStopResult', 'read_bench', 'read_json', 'read_lock',
    'recovery_instruction', 'require_bench_access', 'require_fixture_access', 'require_free',
    'require_saved_layout', 'ResetAction', 'ResetTargetResult', 'resource_lock_path', 'restore',
    'retryable_rejection', 'run_json', 'save_recovery', 'SelfQualResult', 'Snapshot', 'STACK_MIN', 'Status',
    'summarize_edges', 'sustained', 'Vdev', 'verify_host_clock', 'wait_until', 'wait_watchdog', 'write_json',
]
