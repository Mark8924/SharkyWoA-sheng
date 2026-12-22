from __future__ import annotations

from pathlib import Path
import tempfile
import unittest

from scripts.driver_inf_labels import DEVICE_KEYS, DEVICE_LABELS, stage_inf


class DriverInfLabels(unittest.TestCase):
    def test_all_mapped_driver_keys(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            for package, key in DEVICE_KEYS.items():
                source = root / f'{package}.inf'
                destination = root / 'staged' / source.name
                source.write_text(
                    '[Version]\nProvider = %Provider%\nDriverVer = 01/01/2020,1.0.0.0\n'
                    f'[Strings]\nProvider = "Original"\n{key} = "Original device"\n',
                    encoding='ascii',
                )
                destination.parent.mkdir(exist_ok=True)
                stage_inf(source, destination)
                text = destination.read_text(encoding='ascii')
                self.assertIn(f'{key} = "{DEVICE_LABELS[package]}"', text)
                self.assertIn('Provider = %Provider%', text)
                self.assertIn('DriverVer = 01/01/2020,1.0.0.0', text)

    def test_device_label_changes_without_provider_or_version_changes(self) -> None:
        source_text = (
            '[Version]\r\n'
            'Provider = %ManufacturerName%\r\n'
            'DriverVer = 12/22/2026,2.3.4.0\r\n'
            '[Manufacturer]\r\n'
            '%ManufacturerName% = Standard,NTARM64\r\n'
            '[Standard.NTARM64]\r\n'
            '%DeviceDesc% = Demo_Inst, ACPI\\SHNG0001\r\n'
            '[Strings]\r\n'
            'ManufacturerName = "Sheng"\r\n'
            'DeviceDesc = "Qualcomm SM8550 EPSS DVFS & TSENS Thermal Governor"\r\n'
            '[Extra]\r\n'
            'Value = "unchanged"\r\n'
        )
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source = root / 'SM8550Perf.inf'
            destination = root / 'dist' / source.name
            destination.parent.mkdir()
            source.write_bytes(b'\xef\xbb\xbf' + source_text.encode('utf-8'))
            stage_inf(source, destination)
            result = destination.read_bytes()
            self.assertTrue(result.startswith(b'\xef\xbb\xbf'))
            text = result.decode('utf-8-sig')
            self.assertIn('Provider = %ManufacturerName%', text)
            self.assertIn('DriverVer = 12/22/2026,2.3.4.0', text)
            self.assertIn('DeviceDesc = "Qualcomm(R) CPU Performance and Thermal Management Device"', text)
            self.assertIn('Value = "unchanged"', text)

    def test_unmapped_inf_is_byte_for_byte_copy(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source = root / 'M80pKeys.inf'
            destination = root / 'copy.inf'
            data = b'\xff\xfe[Version]\r\nProvider="Original"\r\n'
            source.write_bytes(data)
            stage_inf(source, destination)
            self.assertEqual(destination.read_bytes(), data)

    def test_missing_device_key_fails_closed(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source = root / 'QcomUsb.inf'
            destination = root / 'copy.inf'
            source.write_text('[Version]\nDriverVer=1\n[Strings]\nOther="value"\n', encoding='ascii')
            with self.assertRaisesRegex(ValueError, 'DeviceDesc'):
                stage_inf(source, destination)


if __name__ == '__main__':
    unittest.main()
