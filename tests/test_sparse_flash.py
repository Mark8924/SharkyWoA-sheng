"""Replay fastboot sparse slices against an already used partition in memory."""
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest
from unittest.mock import patch
from types import SimpleNamespace

from installer import flash_raw_sparse as sparse


class SparseFlash(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.image = Path(tmp.name) / 'stage.img'
        fb = patch.object(subprocess, 'check_call')
        self.send = fb.start()
        self.addCleanup(fb.stop)

    def replay(self, image, chunk):
        self.image.write_bytes(image)
        target = bytearray(b'\x55' * len(image))

        def flash(args):
            self.assertEqual(args[1:-1], ['-s', 'fake', 'flash', 'winstage'])
            data = Path(args[-1]).read_bytes()
            header = struct.unpack_from('<IHHHHIIII', data)
            self.assertEqual(header[:7], (0xed26ff3a, 1, 0, 28, 12, 4096, len(image) // 4096))
            pos, offset = 28, 0
            for _ in range(header[7]):
                kind, _, blocks, size = struct.unpack_from('<HHII', data, pos)
                payload = data[pos + 12:pos + size]
                length = blocks * 4096
                if kind == 0xcac1:
                    self.assertEqual(len(payload), length)
                    target[offset:offset + length] = payload
                elif kind == 0xcac2:
                    self.assertEqual(len(payload), 4)
                    target[offset:offset + length] = payload * (length // 4)
                else:
                    self.assertEqual((kind, size), (0xcac3, 12))
                pos += size
                offset += length
            self.assertEqual((pos, offset), (len(data), len(image)))

        self.send.side_effect = flash
        sparse.flash_raw_in_sparse_chunks(self.image, 'winstage', 'fake', chunk)
        self.assertFalse(list(self.image.parent.glob('*.simg')))
        self.assertTrue(target == image, 'sparse replay differs from input image')

    def test_zero_slices_and_short_tail(self):
        self.replay(b'a' * 2**20 + bytes(2**20) + b'b' * 2**20 + bytes(4096), 1)

    def test_zero_only(self):
        self.replay(bytes(4096), 1)

    def test_coalesced_raw_and_fill(self):
        self.replay(b'x' * 2**21 + bytes(2**21) + b'y' * 4096, 5)

    def test_invalid_geometry_never_flashes(self):
        for length, chunk in ((0, 1), (1, 1), (4096, 0), (4096, -1), (4096, 4096)):
            with self.subTest(length=length, chunk=chunk), self.assertRaises(ValueError):
                self.image.write_bytes(bytes(length))
                sparse.flash_raw_in_sparse_chunks(self.image, 'fake', chunk_mib=chunk)
        self.send.assert_not_called()

    def test_low_disk_shrinks_chunks_or_stops(self):
        with patch.object(sparse.shutil, 'disk_usage', return_value=SimpleNamespace(free=129 << 20)):
            self.replay(b'a' * 2**21, 448)
        self.assertEqual(self.send.call_count, 2)
        self.send.reset_mock()
        with patch.object(sparse.shutil, 'disk_usage', return_value=SimpleNamespace(free=128 << 20)):
            with self.assertRaises(OSError):
                sparse.flash_raw_in_sparse_chunks(self.image, 'fake')
        self.send.assert_not_called()

    def test_short_read_stops_before_transfer(self):
        self.image.write_bytes(bytes(4096))
        with patch.object(Path, 'stat', return_value=SimpleNamespace(st_size=8192)):
            with self.assertRaisesRegex(OSError, 'Short read'):
                sparse.flash_raw_in_sparse_chunks(self.image, 'fake')
        self.send.assert_not_called()

    def test_failed_transfer_stops_and_cleans_up(self):
        self.image.write_bytes(b'a' * 2**21)
        self.send.side_effect = subprocess.CalledProcessError(1, 'fake')
        with self.assertRaises(subprocess.CalledProcessError):
            sparse.flash_raw_in_sparse_chunks(self.image, 'fake', chunk_mib=1)
        self.send.assert_called_once()
        self.assertFalse(list(self.image.parent.glob('*.simg')))