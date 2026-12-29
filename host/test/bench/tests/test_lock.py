"""Tests for bench.lock."""
import json
import os
from pathlib import Path
import socket
import sys
import tempfile
import unittest
from unittest import mock

from bench.evidence import write_json
from bench.fixture import Capability, FixtureError, open_fixture_for_reset
from bench.lock import (FIXTURE_LOCK_ENV, FIXTURE_OWNER_ENV, LOCK_ENV, OWNER_ENV, BenchLock, BenchLockError,
                        LockInfo, _pid_alive, board_lock_path, fixture_lock_path, read_lock, recovery_path, require_bench_access,
                        require_fixture_access, require_fixture_reset_locks, resource_lock_path)
from bench.tests.fakes import private_locks


class BenchLockTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.lock_path = Path(folder.name) / 'hil' / 'bench.lock'

    def test_acquire_and_release_round_trip(self):
        with BenchLock(self.lock_path, command='hil-test') as lock:
            self.assertTrue(self.lock_path.is_file())
            owner = read_lock(self.lock_path)
            self.assertEqual(owner, lock.info)
            self.assertEqual(owner.pid, os.getpid())
            self.assertEqual(owner.command, 'hil-test')
            self.assertIsNone(lock.stale_takeover)
        self.assertFalse(self.lock_path.exists())
        self.assertIsNone(read_lock(self.lock_path))

    def test_live_pid_contention_raises(self):
        with BenchLock(self.lock_path, command='first'):
            second = BenchLock(self.lock_path, command='second', pid_alive=lambda _pid: True)
            with self.assertRaises(BenchLockError) as caught:
                second.acquire()
            self.assertIsNotNone(caught.exception.owner)
            self.assertEqual(caught.exception.owner.command, 'first')
        self.assertFalse(self.lock_path.exists())

    def test_foreign_host_lock_is_never_stolen(self):
        self.lock_path.parent.mkdir(parents=True, exist_ok=True)
        foreign = LockInfo(pid=999999, host='other-bench-host', command='manual', started='2026-12-08T00:00:00Z')
        self.lock_path.write_text(json.dumps(foreign.to_dict()), encoding='utf-8')
        lock = BenchLock(self.lock_path, pid_alive=lambda _pid: False)
        with self.assertRaises(BenchLockError) as caught:
            lock.acquire()
        self.assertEqual(caught.exception.owner, foreign)
        self.assertEqual(read_lock(self.lock_path), foreign)

    def test_stale_same_host_pid_is_taken_over_with_note(self):
        self.lock_path.parent.mkdir(parents=True, exist_ok=True)
        stale = LockInfo(pid=424242, host=socket.gethostname(), command='crashed-run', started='2026-12-08T00:00:00Z')
        self.lock_path.write_text(json.dumps(stale.to_dict()), encoding='utf-8')
        with BenchLock(self.lock_path, command='fresh', pid_alive=lambda pid: pid != 424242) as lock:
            self.assertIsNotNone(lock.stale_takeover)
            self.assertEqual(lock.stale_takeover['reason'], 'stale_pid')
            self.assertEqual(lock.stale_takeover['previous'], stale.to_dict())
            self.assertEqual(read_lock(self.lock_path).command, 'fresh')

    def test_corrupt_lock_fails_closed(self):
        self.lock_path.parent.mkdir(parents=True, exist_ok=True)
        self.lock_path.write_text('{broken', encoding='utf-8')
        with self.assertRaisesRegex(BenchLockError, 'corrupt bench lock'):
            BenchLock(self.lock_path, command='recover').acquire()
        self.assertEqual(self.lock_path.read_text(), '{broken')

    def test_release_does_not_unlink_replaced_lock(self):
        lock = BenchLock(self.lock_path, command='mine')
        lock.acquire()
        other = LockInfo(pid=123, host='other-host', command='other', started='2026-12-08T01:00:00Z')
        self.lock_path.write_text(json.dumps(other.to_dict()), encoding='utf-8')
        lock.release()
        self.assertEqual(read_lock(self.lock_path), other)

    def access(self, token=None):
        with mock.patch.dict(os.environ, {LOCK_ENV: str(self.lock_path)}):
            os.environ.pop(OWNER_ENV, None)
            if token:
                os.environ[OWNER_ENV] = token
            return require_bench_access()

    def test_access_refuses_a_live_foreign_owner_and_a_pending_recovery(self):
        self.assertIsNone(self.access())
        self.lock_path.parent.mkdir(parents=True, exist_ok=True)
        other = LockInfo(pid=os.getppid(), host=socket.gethostname(), command='hil.py run',
                         started='2026-12-08T00:00:00Z', token='runner', platform=sys.platform)
        write_json(self.lock_path, other.to_dict())
        with self.assertRaisesRegex(BenchLockError, 'held by pid'):
            self.access()
        self.assertEqual(self.access('runner'), other)  # runner child or WSL lend
        self.lock_path.unlink()
        write_json(recovery_path(self.lock_path), {'run': 'x'})
        with self.assertRaisesRegex(RuntimeError, 'unresolved bench recovery'):
            self.access()

    def test_access_allows_its_own_lock_and_a_stale_owner_without_recovery(self):
        with BenchLock(self.lock_path, command='direct pytest') as lock:
            self.assertEqual(self.access(), lock.info)
        stale = LockInfo(pid=2**22 + 12345, host=socket.gethostname(), command='crashed',
                         started='2026-12-08T00:00:00Z')
        self.lock_path.parent.mkdir(parents=True, exist_ok=True)
        write_json(self.lock_path, stale.to_dict())
        self.assertIsNone(self.access())

    def test_current_process_is_alive(self):
        self.assertTrue(_pid_alive(os.getpid()))
        self.assertFalse(_pid_alive(0))
        self.assertFalse(_pid_alive(-1))

    def test_inventory_reset_context_holds_both_locks_and_checks_fixture_identity(self):
        fixture_path = self.lock_path.with_name('fixture.lock')
        fixture = mock.Mock(board_id='4bda4c051b115dbb')
        fixture.reset_target_for.return_value = 0
        fixture.resolve_port.return_value = 'COM11'
        inv = mock.Mock(fixture=fixture)
        with mock.patch.dict(os.environ, {LOCK_ENV: str(self.lock_path), FIXTURE_LOCK_ENV: str(fixture_path)}), \
                mock.patch('bench.fixture.FixtureClient') as factory:
            client = factory.return_value.__enter__.return_value
            def hello(**kwargs):
                require_fixture_reset_locks()
                return mock.Mock(capabilities=Capability.RESET_LINES)

            client.hello.side_effect = hello
            with open_fixture_for_reset(inv) as bound:
                self.assertIs(bound, client)
                self.assertEqual(bound._reset_target_id, 0)
                require_fixture_reset_locks()
            client.hello.assert_called_once_with(expected_board_id=fixture.board_id)
            self.assertFalse(self.lock_path.exists())
            self.assertFalse(fixture_path.exists())
            with BenchLock(fixture_path):
                with self.assertRaisesRegex(FixtureError, 'target lock before'):
                    with open_fixture_for_reset(inv):
                        self.fail('accepted reverse lock order')

    def test_h723_reset_context_holds_the_h723_lock_and_needs_the_capability(self):
        fixture_path = self.lock_path.with_name('fixture.lock')
        h723_path = self.lock_path.with_name('bench-h723.lock')
        fixture = mock.Mock(board_id='4bda4c051b115dbb')
        fixture.reset_target_for.return_value = 2
        fixture.resolve_port.return_value = 'COM11'
        inv = mock.Mock(fixture=fixture)
        env = {LOCK_ENV: str(self.lock_path), FIXTURE_LOCK_ENV: str(fixture_path)}
        with mock.patch.dict(os.environ, env), mock.patch('bench.fixture.FixtureClient') as factory:
            os.environ.pop('DRIVELINK_H723_BENCH_LOCK', None)
            client = factory.return_value.__enter__.return_value

            def hello(**kwargs):
                self.assertTrue(h723_path.exists())
                self.assertFalse(self.lock_path.exists())
                require_fixture_reset_locks('h723')
                with self.assertRaisesRegex(BenchLockError, 'target and fixture'):
                    require_fixture_reset_locks()
                return mock.Mock(capabilities=Capability.RESET_LINES | Capability.H723_RESET)

            client.hello.side_effect = hello
            with open_fixture_for_reset(inv, 'h723') as bound:
                self.assertEqual((bound._reset_target_id, bound._reset_board_kind), (2, 'h723'))
            fixture.reset_target_for.assert_called_with('h723')
            self.assertFalse(h723_path.exists())
            self.assertFalse(fixture_path.exists())

            # A v3 fixture built without the H723 line, or a v2 build, is refused before any reset.
            client.hello.side_effect = None
            client.hello.return_value = mock.Mock(capabilities=Capability.RESET_LINES)
            with self.assertRaisesRegex(FixtureError, 'CAP_H723_RESET'):
                with open_fixture_for_reset(inv, 'h723'):
                    self.fail('accepted a fixture without the H723 capability')
            fixture.reset_target_for.side_effect = ValueError('no supported reset binding')
            with self.assertRaisesRegex(FixtureError, 'no supported reset binding'):
                with open_fixture_for_reset(inv, 'h723'):
                    self.fail('accepted an undeclared binding')

    def test_board_lock_override_cannot_name_another_resource(self):
        h723 = self.lock_path.with_name('bench-h723.lock')
        with mock.patch.dict(os.environ, {LOCK_ENV: str(self.lock_path)}):
            os.environ.pop('DRIVELINK_H723_BENCH_LOCK', None)
            self.assertEqual(board_lock_path('esp32s3'), self.lock_path.resolve())
            self.assertEqual(board_lock_path('h723'), h723.resolve())
            self.assertEqual(board_lock_path('h723', h723), h723.resolve())
            os.environ.pop('DRIVELINK_F411_BENCH_LOCK', None)
            f411 = self.lock_path.with_name('bench-f411.lock')
            self.assertEqual(board_lock_path('f411'), f411.resolve())
            # A copied S3 command with --board h723, or the reverse, must not share or skip a lock.
            for kind, wrong in (('h723', self.lock_path), ('esp32s3', h723), ('f411', h723), ('h723', f411),
                                ('esp32s3', self.lock_path.with_name('fixture.lock'))):
                with self.subTest(kind=kind, wrong=wrong.name), self.assertRaisesRegex(ValueError, 'another'):
                    board_lock_path(kind, wrong)
            with mock.patch.dict(os.environ, {'DRIVELINK_H723_BENCH_LOCK': str(self.lock_path)}):
                with self.assertRaisesRegex(ValueError, 'another'):
                    board_lock_path('h723')

    def test_resource_and_fixture_locks_are_independent_of_bench_lock(self):
        fix_path = self.lock_path.with_name('fixture.lock')
        with mock.patch.dict(os.environ, {
            LOCK_ENV: str(self.lock_path),
            FIXTURE_LOCK_ENV: str(fix_path),
        }):
            os.environ.pop(OWNER_ENV, None)
            os.environ.pop(FIXTURE_OWNER_ENV, None)
            os.environ.pop('DRIVELINK_H723_BENCH_LOCK', None)
            self.assertEqual(fixture_lock_path(), fix_path.resolve())
            self.assertEqual(resource_lock_path('h723'), self.lock_path.with_name('bench-h723.lock').resolve())
            with self.assertRaises(ValueError):
                resource_lock_path('aux')

            # Holding main bench.lock never blocks fixture access, and vice versa.
            with BenchLock(self.lock_path, command='hil.py run'):
                self.assertIsNone(require_fixture_access())
                with self.assertRaisesRegex(BenchLockError, 'target and fixture'):
                    require_fixture_reset_locks()
                with BenchLock(fix_path, command='fixture reset'):
                    require_fixture_reset_locks()
            with BenchLock(fix_path, command='bench_fw.py fixture'):
                self.assertIsNone(require_bench_access())

            other = LockInfo(pid=os.getppid(), host=socket.gethostname(), command='fixture flash',
                             started='2026-12-13T00:00:00Z', token='fix-tok', platform=sys.platform)
            write_json(fix_path, other.to_dict())
            with self.assertRaisesRegex(BenchLockError, 'held by pid'):
                require_fixture_access()
            os.environ[FIXTURE_OWNER_ENV] = 'fix-tok'
            self.assertEqual(require_fixture_access(), other)

    def test_the_tests_keep_every_lock_away_from_the_bench(self):
        """They also run on the bench PC, beside a real run (`private_locks`)."""
        folder = self.lock_path.parent.resolve()
        with mock.patch.dict(os.environ, private_locks(folder)):
            for resource in ('bench', 'h723', 'f411', 'aux-peer', 'fixture'):
                with self.subTest(resource=resource):
                    self.assertEqual(resource_lock_path(resource).parent, folder)


if __name__ == '__main__':
    unittest.main()
