"""Offline tests for GitHub artifact range downloads."""
import io
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch
from scripts import gh_dl_mt as download

class RangeTests(unittest.TestCase):
    data = bytes(range(251)) * 9000
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
    def serve(self, request, timeout=60):
        total = len(self.data)
        headers = {'Accept-Ranges': 'bytes', 'Content-Length': str(total)}
        status, data = 200, self.data
        if request.get_method() == 'HEAD':
            data = b''
        else:
            value = request.get_header('Range')
            if value:
                start, end = map(int, value[6:].split('-'))
                data = self.data[start:end + 1]
                headers = {'Content-Range': f'bytes {start}-{end}/{total}'}
                status = 206
        response = io.BytesIO(data)
        response.headers = headers
        response.status = status
        return response
    def test_complete_range_download(self):
        path = self.root / 'artifact.zip'
        with patch.object(download.urllib.request, 'urlopen', self.serve):
            download.download_range_mt('https://example.invalid', path, 3)
        self.assertEqual(path.read_bytes(), self.data)
    def test_range_ignored_falls_back_to_stream(self):
        path = self.root / 'artifact.zip'
        def ignored(request, timeout=60):
            if not isinstance(request, str) and request.get_method() == 'HEAD':
                return self.serve(request, timeout)
            response = io.BytesIO(self.data)
            response.headers = {'Content-Length': str(len(self.data))}
            response.status = 200
            return response
        with patch.object(download.urllib.request, 'urlopen', ignored):
            download.download_range_mt('https://example.invalid', path, 3)
        self.assertEqual(path.read_bytes(), self.data)
    def test_invalid_worker_count(self):
        with self.assertRaises(ValueError):
            download.download_range_mt('https://example.invalid', self.root / 'x', 0)

if __name__ == '__main__':
    unittest.main()