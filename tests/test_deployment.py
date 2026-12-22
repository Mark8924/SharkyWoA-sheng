"""Offline checks for release downloads and Windows deployment staging."""
import io
import subprocess
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest.mock import patch

from scripts import gh_dl_mt as download
from scripts import prepare_win11_deploy as deploy


class Workspace(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)


class DeploymentTests(Workspace):
    def fixture(self):
        dist = self.root / 'dist'
        for driver in deploy.verify.REQUIRED_DRIVERS:
            d = dist / 'drivers' / driver
            d.mkdir(parents=True)
            for ext in ('inf', 'cat'):
                (d / (driver + '.' + ext)).write_bytes(b'fixture')
        for name in ('firmware', 'umd', 'umd_x86', 'tools', 'compat'):
            (dist / name).mkdir()
            (dist / name / 'sample').write_bytes(b'payload')
        for name in deploy.UEFI:
            (dist / name).write_bytes(b'boot image')
        scripts = self.root / 'scripts'
        scripts.mkdir()
        for name in ('WinShengInit.ps1', 'Configure-GptGuard.ps1', 'FixWcn7850PciePm.ps1', 'unattend.xml'):
            (scripts / name).write_text('fixture')

    def test_bundle_refresh_and_failure(self):
        self.fixture()
        bundle = deploy.prepare(self.root, False)
        for path in ('WinSheng/Configure-GptGuard.ps1', 'WinSheng/umd_x86/sample', 'WinSheng/umd/sample',
                     'WinSheng/firmware/sample', 'uefi/UEFI-sheng-16gb.img', 'Windows/Panther/unattend.xml'):
            self.assertTrue((bundle / path).is_file())
        (bundle / 'old').touch()
        deploy.prepare(self.root, False)
        self.assertFalse((bundle / 'old').exists())
        self.assertEqual(len(list((self.root / 'out').glob('*/old'))), 1)
        (self.root / 'dist/UEFI-sheng.img').unlink()
        with self.assertRaises(FileNotFoundError):
            deploy.prepare(self.root, False)
        self.assertTrue((bundle / 'uefi/UEFI-sheng.img').is_file())

    @patch.object(subprocess, 'run')
    @patch.object(subprocess, 'check_output')
    def test_exact_workflow_and_artifact(self, lookup, pull):
        lookup.return_value = '12345\n'
        archive = self.root / 'SharkyWoA-sheng-installer-test.zip'
        with zipfile.ZipFile(archive, 'w') as z:
            z.writestr('SharkyWoA-sheng/dist/drivers/QcomAudio/winsheng_test.cer', b'cert')
        sidecar = archive.with_suffix('.zip.sha256')
        sidecar.write_text('bad digest')
        with self.assertRaisesRegex(ValueError, 'checksum'):
            deploy.pull_installer(self.root)
        self.assertIn('release-ci.yml', lookup.call_args.args[0])
        self.assertIn('main', lookup.call_args.args[0])
        self.assertIn('verified-installer', pull.call_args.args[0])
        self.assertTrue(pull.call_args.kwargs['check'])
        sidecar.write_text(f'{deploy.verify.sha256_file(archive)}  {archive.name}\n')
        source = deploy.pull_installer(self.root)
        self.assertTrue(source.is_dir())

    @patch.object(subprocess, 'check_output', return_value='')
    def test_no_successful_run(self, lookup):
        with self.assertRaisesRegex(RuntimeError, 'No successful'):
            deploy.pull_installer(self.root)
