"""CPU-only packer checks. Run: python3 tools/assets/test_pack_gles_programs.py"""
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

import pack_gles_programs as pg


class PackTest(unittest.TestCase):
    def setUp(self):
        tmp = TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.dir = Path(tmp.name)
        for key, slot in enumerate(reversed(pg.SLOTS)):
            payload = slot.encode()
            check = pg.checksum(key, pg.ADRENO_FORMAT, payload)
            header = pg.RECORD.pack(b'AGPB', 1, key, check, pg.ADRENO_FORMAT, len(payload))
            (self.dir / slot).write_bytes(header + payload)

    def test_index_and_allowlist(self):
        blob = pg.pack(self.dir)
        # Even another valid AGPB and an interrupted write must not enter the pack.
        (self.dir / 'debug-lit-0').write_bytes((self.dir / 'lit-0').read_bytes())
        (self.dir / '.pending').write_bytes(b'junk')
        self.assertEqual(pg.pack(self.dir), blob)
        self.assertEqual(pg.HEADER.unpack_from(blob), (b'AGPK', 1, pg.DRIVER, len(pg.SLOTS), len(blob)))
        end = pg.HEADER.size + pg.ENTRY.size * len(pg.SLOTS)
        for i, slot in enumerate(reversed(pg.SLOTS)):
            key, check, off, fmt, size = pg.ENTRY.unpack_from(blob, pg.HEADER.size + i * pg.ENTRY.size)
            self.assertEqual((key, off, fmt, size), (i, (end + 7) & ~7, pg.ADRENO_FORMAT, len(slot)))
            end = off + size
            self.assertEqual(blob[off:end], slot.encode())
            self.assertEqual(check, pg.checksum(i, fmt, slot.encode()))
        self.assertEqual(end, len(blob))

    def test_invalid_input(self):
        slot = self.dir / 'lit-0'
        good = slot.read_bytes()
        for byte in (0, 4, 16, 24, 28, len(good) - 1):  # magic, version, checksum, format, size, binary
            bad = bytearray(good)
            bad[byte] ^= 1
            slot.write_bytes(bad)
            with self.subTest(byte=byte), self.assertRaises(ValueError):
                pg.pack(self.dir)
        slot.write_bytes((self.dir / 'lit-1').read_bytes())
        with self.assertRaisesRegex(ValueError, 'duplicate key'):
            pg.pack(self.dir)
        slot.unlink()
        with self.assertRaises(FileNotFoundError):
            pg.pack(self.dir)
        slot.symlink_to('lit-1')
        with self.assertRaises(OSError):
            pg.pack(self.dir)


if __name__ == '__main__':
    unittest.main()
