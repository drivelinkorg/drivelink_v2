import json
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch

from bench import CliError, Device, run_json
from bench.cli import CdcDevice
from bench.inventory import PortSpec


def completed(code=0, stderr='', **fields):
    return subprocess.CompletedProcess([], code, json.dumps(dict(ok=code == 0, **fields)), stderr)


@patch('bench.cli.subprocess.run')
class CliTest(unittest.TestCase):
    def setUp(self):
        self.device = Device('cli', 'tcp://127.0.0.1:1234')

    def test_cdc_reconnect_follows_uid_to_new_port_and_never_retries_a_write(self, run):
        port = PortSpec('h723', usb_serial='1234', usb_id=(0x1209, 0x0010))
        device = CdcDevice('cli', port)
        run.return_value = completed(data={'device_id': '1234'})
        with patch('bench.inventory.find_port', side_effect=['COM10', None, None, 'COM12']) as find:
            self.assertEqual(device.connect()['device_id'], '1234')
            with self.assertRaisesRegex(CliError, 'not found'):
                device('save')
            self.assertEqual(device.connect()['device_id'], '1234')
        self.assertEqual([call.args[0][2] for call in run.call_args_list], ['serial://COM10', 'serial://COM12'])
        self.assertTrue(all(call.args == ('1234', port.usb_id) for call in find.call_args_list))

    @patch('bench.cli.time.sleep')
    def test_retries_only_definite_no_effect(self, sleep, run):
        run.side_effect = [completed(5, result=5, detail=15), completed(data={'changed': True})]
        self.assertEqual(self.device('set', '0:0:4=100'), {'changed': True})
        self.assertEqual(run.call_count, 2)
        sleep.assert_called_once_with(.02)

        run.reset_mock(side_effect=True)
        run.side_effect = [completed(5, result=5, detail=42), completed(data={'armed': True})]
        self.assertEqual(self.device('arm'), {'armed': True})
        self.assertEqual(run.call_count, 2)

        run.reset_mock(side_effect=True)
        run.return_value = completed(5, result=5, detail=42)
        with self.assertRaises(CliError):
            self.device('disarm')
        run.assert_called_once()

        run.reset_mock(side_effect=True)
        run.return_value = completed(5, result=5, detail=14)
        with self.assertRaises(CliError):
            self.device('action', '112:0:770')
        run.assert_called_once()

    def test_failed_save_keeps_its_diag_beside_the_transcript(self, run):
        with tempfile.TemporaryDirectory() as folder:
            transcript = Path(folder) / 'cli.jsonl'
            device = Device('cli', 'tcp://127.0.0.1:1234', transcript=transcript)
            record = {'source': 4, 'code': 8, 'error': -137, 'arg0': 0xFFFF, 'arg1': 1}
            run.side_effect = [completed(5, result=9, detail=34, diag=[record]),
                               completed(data={'uptime_us': 5}), completed(data=[{'source': 4, 'code': 8}])]
            with self.assertRaises(CliError):
                device('save')
            self.assertEqual([call.args[0][-1] for call in run.call_args_list], ['save', 'diag-info', 'diag-entries'])
            [entry] = [json.loads(line) for line in (Path(folder) / 'save-failures.jsonl').read_text().splitlines()]
            self.assertEqual(json.loads(entry['stdout'])['diag'], [record])
            self.assertEqual(entry['diag-info']['data'], {'uptime_us': 5})
            self.assertEqual(entry['diag-entries']['data'], [{'source': 4, 'code': 8}])
            self.assertEqual(len(transcript.read_text().splitlines()), 3)

            run.reset_mock(side_effect=True)
            run.return_value = completed(5, result=1, detail=25)
            with self.assertRaises(CliError):
                device('set', '0:0:4=1')
            run.assert_called_once()

    def test_failed_save_without_a_transcript_reads_nothing_more(self, run):
        run.return_value = completed(5, result=9, detail=34)
        with patch.dict('os.environ', {}, clear=False) as environ:
            environ.pop('DRIVELINK_HIL_CLI_LOG', None)
            with self.assertRaises(CliError):
                self.device('save')
        run.assert_called_once()

    def test_timeout_is_uncertain(self, run):
        run.side_effect = subprocess.TimeoutExpired('cli set', 30, stderr=b'partial stderr')
        with self.assertRaisesRegex(CliError, 'outcome unknown') as raised:
            self.device('set', '0:0:4=100')
        self.assertEqual(raised.exception.command, ('set', '0:0:4=100'))
        self.assertIsNone(raised.exception.exit_code)
        self.assertEqual(raised.exception.stderr_tail, 'partial stderr')
        run.assert_called_once()

    def test_invalid_mutation_reply_is_not_retried(self, run):
        run.return_value = subprocess.CompletedProcess([], 0, '{', 'x' * 1100)
        with self.assertRaises(CliError) as raised:
            self.device.refused('bench-stall', 0, 10)
        self.assertEqual(raised.exception.exit_code, 0)
        self.assertIsNone(raised.exception.envelope)
        self.assertEqual(raised.exception.stderr_tail, 'x' * 1000)
        run.assert_called_once()

    def test_refused_uses_one_invocation(self, run):
        run.return_value = completed(5, result=7, detail=42)
        self.assertTrue(self.device.refused('arm'))
        run.assert_called_once()

    def test_utf8_and_timeouts(self, run):
        run.return_value = subprocess.CompletedProcess([], 0, '{"ok":true,"data":{"name":"é 🚗"}}', '')
        self.assertEqual(self.device('info')['name'], 'é 🚗')
        self.assertEqual(run.call_args.kwargs['encoding'], 'utf-8')
        self.assertEqual(run.call_args.kwargs['timeout'], 30)
        self.device('ota-upload', 'app.bin', timeout=360)
        self.assertEqual(run.call_args.kwargs['timeout'], 360)

    @patch('bench.cli.time.sleep')
    def test_connect_retries_only_transient_errors(self, sleep, run):
        run.side_effect = [completed(3), completed(4), completed(6, error='device reboot during request'),
                           completed(data={'ready': True}), completed(6, error='invalid reply')]
        self.assertEqual(self.device.connect(probe='ota-status'), {'ready': True})
        self.assertEqual([call.args[0][-1] for call in run.call_args_list], ['ota-status'] * 4)
        self.assertEqual(sleep.call_count, 3)
        with self.assertRaises(CliError) as raised:
            self.device.connect()
        self.assertEqual(raised.exception.envelope['error'], 'invalid reply')
        self.assertEqual(run.call_count, 5)
        run.side_effect = None
        run.return_value = completed(5, result=5, detail=15)
        with self.assertRaises(CliError):
            self.device.connect()
        self.assertEqual(run.call_count, 6)

    @patch('bench.cli.time.sleep')
    def test_connect_reports_the_last_answer_when_the_deadline_cuts_an_attempt_off(self, _sleep, run):
        cut = subprocess.TimeoutExpired('cli', 1)
        for first, code, no_reply in ((completed(4, error='no reply'), 4, True),
                                      (completed(3, error='open: Access is denied.'), 3, False), (None, None, True)):
            with self.subTest(code=code):
                run.side_effect = [*([first] if first else []), cut]
                with self.assertRaises(CliError) as raised:
                    self.device.connect()
                self.assertEqual((raised.exception.exit_code, raised.exception.no_reply), (code, no_reply))
        run.side_effect = [completed(6, error='incompatible core protocol')]
        with self.assertRaises(CliError) as raised:
            self.device.connect()
        self.assertFalse(raised.exception.no_reply)

    @patch('bench.cli.time.sleep')
    def test_reboot_polls_without_reissuing(self, sleep, run):
        run.side_effect = [completed(), completed(), completed(3), completed(data={'booted': True})]
        self.assertEqual(self.device.reboot(), {'booted': True})
        self.assertEqual([call.args[0][-1] for call in run.call_args_list], ['save', 'reboot', 'info', 'info'])
        run.reset_mock(side_effect=True)
        for rejection in (completed(4), completed(5, result=5, detail=15)):
            run.reset_mock()
            run.return_value = rejection
            with self.assertRaises(CliError):
                self.device.reboot(save=False)
            self.assertEqual([call.args[0][-1] for call in run.call_args_list], ['reboot'])

    def test_frames_and_run_json_parse_ndjson(self, run):
        run.return_value = subprocess.CompletedProcess(
            [], 0, '{"ok":true,"data":{"status":1}}\n\n{"ok":true,"data":{"status":2}}\n', '')
        self.assertEqual(self.device.frames('status', 2), [{'status': 1}, {'status': 2}])
        self.assertEqual(run.call_args.args[0][-2:], ['status', '2'])
        self.assertEqual(run_json('cli', self.device.endpoint, 'status', 2, timeout=35),
                         [{'ok': True, 'data': {'status': 1}}, {'ok': True, 'data': {'status': 2}}])

    def test_command_loop_calls_repeat_a_lost_read_in_time(self, run):
        device = Device('cli', 'serial://COM3')
        for command in (('cmd-send', 0, 1, '0.5'), ('sub-stream', 0)):
            self.assertEqual(device.argv(*command), ['cli', '--endpoint', 'serial://COM3', '--timeout-ms', '300',
                                                     '--json', *map(str, command)])
        # A mutation's timeout is uncertain, and TCP loses no frames.
        self.assertNotIn('--timeout-ms', device.argv('set', '0:0:4=1000'))
        self.assertNotIn('--timeout-ms', self.device.argv('cmd-send', 0, 1))
        run.assert_not_called()

    def test_frames_at_a_fixed_rate_skip_rate_detection(self, run):
        device = Device('cli', 'serial://COM3')
        run.return_value = completed(data={'typed_values': [3]})
        baud = device.link_baud()
        self.assertEqual(baud, 921600)
        self.assertNotIn('--baud', run.call_args.args[0])
        device.frames('status', 2, baud=baud)
        self.assertEqual(run.call_args.args[0],
                         ['cli', '--endpoint', 'serial://COM3', '--baud', '921600', '--json', 'status', '2'])
        run.reset_mock()
        self.assertIsNone(self.device.link_baud())  # tcp:// has no rate
        run.assert_not_called()
