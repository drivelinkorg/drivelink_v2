"""The Guide's build can run alongside the checked-in data freshness check."""
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import guide


class GuideBuildDataTest(unittest.TestCase):
    def test_build_uses_temporary_data_and_preserves_tracked_snapshot(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory).resolve()  # a Windows temp folder can have a short name
            site = root / 'guide'
            (site / 'node_modules').mkdir(parents=True)
            dist = site / 'dist'
            snapshot = site / 'src/data/generated.json'
            snapshot.parent.mkdir(parents=True)
            snapshot.write_text('{"settings": "stale"}', encoding='utf-8')
            build_inputs = []

            def prepare(args, *, output):
                output.write_text('{"settings": "current"}', encoding='utf-8')
                return output

            def build(command, *, cwd, env, check):
                self.assertEqual(command, ['npm', 'run', 'build'])
                self.assertEqual(cwd, site)
                self.assertTrue(check)
                data = Path(env['DRIVELINK_GUIDE_BUILD_DATA'])
                self.assertEqual(data.read_text(encoding='utf-8'), '{"settings": "current"}')
                self.assertEqual(snapshot.read_text(encoding='utf-8'), '{"settings": "stale"}')
                build_inputs.append(data)
                dist.mkdir()

            with (patch.object(guide, 'GUIDE', site), patch.object(guide, 'OUT', root / 'build/guide'),
                  patch.object(guide.shutil, 'which', return_value='npm'),
                  patch.object(guide, 'prepare_astro', side_effect=prepare),
                  patch.object(guide.subprocess, 'run', side_effect=build),
                  patch.object(guide, 'check_site') as check_site):
                self.assertEqual(guide.build_site(dist, object()), dist)
            check_site.assert_called_once_with(dist)
            self.assertEqual(len(build_inputs), 1)
            self.assertFalse(build_inputs[0].exists())
            self.assertEqual(snapshot.read_text(encoding='utf-8'), '{"settings": "stale"}')
