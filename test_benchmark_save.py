"""Synthetic save headers only. No installed game or personal saves required."""

import datetime as dt
from pathlib import Path
import struct
import tempfile
import unittest

from benchmark_save import custom_window, read_date


TOKEN = bytes.fromhex('45 32 01 00 0c 00')


class SaveDateTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.path = Path(folder.name) / 'input.v3'

    def save(self, fmt, meta, *, tail=b'', newline=b'\n'):
        header = f'SAV01{fmt}abcdef12{len(meta):08x}'.encode('ascii')
        self.path.write_bytes(header + newline + meta + tail)
        return read_date(self.path)

    def test_binary_header_excludes_payload(self):
        field = TOKEN + struct.pack('<i', 59_944_680)
        prefix = bytes.fromhex('ad 55 01 00 03 00')
        self.assertEqual(self.save('03', prefix + field + b'\x04\x00', tail=field),
                         dt.datetime(1843, 1, 1))
        hours = ((1908 + 5000) * 365 + 59) * 24 + 18
        self.assertEqual(self.save('03', prefix + TOKEN + struct.pack('<i', hours) + b'\x04\x00'),
                         dt.datetime(1908, 3, 1, 18))

    def test_text_header(self):
        meta = b'meta_data={\n\tgame_date=1908.2.28\n\treal_date=126.1.1\n}\n'
        self.assertEqual(self.save('00', meta, tail=b'game_date=1909.1.1\n'), dt.datetime(1908, 2, 28))
        self.assertEqual(self.save('00', b' game_date = 1894.01.03.6\r\n', newline=b'\r\n'),
                         dt.datetime(1894, 1, 3, 6))

    def test_invalid_binary(self):
        field = TOKEN + struct.pack('<i', 59_944_680)
        for meta in (b'no date', field[:-1], field + TOKEN + struct.pack('<i', 59_944_686),
                     TOKEN + struct.pack('<i', -1), TOKEN + struct.pack('<i', 59_944_681)):
            with self.subTest(meta=meta), self.assertRaises(ValueError):
                self.save('03', meta)

    def test_invalid_text(self):
        for meta in (b'real_date=126.1.1', b'game_date=1908.2.29', b'game_date=1843.13.1',
                     b'game_date=1843.1.1.24', b'game_date=1843.1.1 junk',
                     b'game_date=1843.1.1\ngame_date=1844.1.1'):
            with self.subTest(meta=meta), self.assertRaises(ValueError):
                self.save('00', meta)

    def test_invalid_header(self):
        for data in (b'', b'SAV0100abcdef12000000ff\ngame_date=1836.1.1\n',
                     b'SAV0103abcdef12ffffffff\n', b'unknown\ngame_date=1836.1.1\n'):
            self.path.write_bytes(data)
            with self.subTest(data=data), self.assertRaises(ValueError):
                read_date(self.path)


class WindowTest(unittest.TestCase):
    def test_full_window(self):
        self.assertEqual(custom_window(dt.datetime(1843, 1, 1)),
                         (dt.datetime(1843, 2, 1), dt.datetime(1843, 6, 1), '1843.6.2'))
        self.assertEqual(custom_window(dt.datetime(1908, 1, 31, 18)),
                         (dt.datetime(1908, 2, 1), dt.datetime(1908, 6, 1), '1908.6.2'))

    def test_year_rollover_and_no_february_29(self):
        self.assertEqual(custom_window(dt.datetime(1907, 12, 31), 58),
                         (dt.datetime(1908, 1, 1), dt.datetime(1908, 2, 28), '1908.3.1'))
        self.assertEqual(custom_window(dt.datetime(1907, 11, 30), 365)[1:],
                         (dt.datetime(1908, 12, 1), '1908.12.2'))

    def test_invalid_window(self):
        for days in (0, -1, True, 1.5):
            with self.subTest(days=days), self.assertRaises(ValueError):
                custom_window(dt.datetime(1843, 1, 1), days)
        with self.assertRaises(ValueError):
            custom_window(dt.datetime(1908, 2, 29))


if __name__ == '__main__':
    unittest.main()
