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
from .inventory import (AuxBoard, DEFAULT_INVENTORY_PATH, Equipment, FixtureSpec, Harness,
                        Inventory, KNOWN_TAGS, MainBoard, PortSpec, load_inventory)
from .layout import (Snapshot, layout_keys, preflight, preserve_layout, recovery_instruction,
                     require_saved_layout, restore, save_recovery)
from .lock import (BenchLock, BenchLockError, DEFAULT_LOCK_PATH, FIXTURE_LOCK_ENV, FIXTURE_OWNER_ENV,
                   LockInfo, fixture_lock_path, read_lock, require_bench_access, require_fixture_access,
                   resource_lock_path)
from .stacks import STACK_MIN, parse, require_free
from .vdev import Vdev
from .wait import sustained, wait_until, wait_watchdog
