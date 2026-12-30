"""emulator/cic/fat.py: a folder to a FAT32 image and back, also with an image that a program in the unit has tampered with.
  python3 tests/test_fat.py"""
import os
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'emulator'))
from cic import fat  # noqa: E402


def utf16(name: str) -> bytes:
    return name.encode('utf-16-le') + b'\0\0'


def folder_entry(image: bytearray) -> int:
    """offset of the 8.3 entry of the folder Qzwk, right behind its one long name entry"""
    at = image.index(utf16('Qzwk')) - 1 + 32
    assert image[at + 11] & 0x10
    return at


class FatTest(unittest.TestCase):
    def extract(self, files: dict, tamper=lambda image: None) -> dict:
        """files -> image -> tampered with -> extracted; every file found, by its path from the output folder"""
        with tempfile.TemporaryDirectory() as d:
            for name, data in files.items():
                p = os.path.join(d, 'src', name)
                os.makedirs(os.path.dirname(p), exist_ok=True)
                with open(p, 'wb') as f:
                    f.write(data)
            img, top = os.path.join(d, 'img'), os.path.join(d, 'top')
            fat.make(os.path.join(d, 'src'), img)
            with open(img, 'rb') as f:
                image = bytearray(f.read())
            tamper(image)
            with open(img, 'wb') as f:
                f.write(image)
            out = os.path.join(top, 'a', 'b', 'out')
            fat.extract(img, out)
            found = {}
            for path, _, names in os.walk(top):
                for n in names:
                    with open(os.path.join(path, n), 'rb') as f:
                        found[os.path.relpath(os.path.join(path, n), out)] = f.read()
            return found

    def test_round_trip(self):
        files = {'a.txt': b'one', 'empty': b'', '..x': b'dots', 'Dir/A long name.bin': bytes(range(256)) * 300, 'Dir/sub/b': b'two'}
        self.assertEqual(self.extract(files), files)

    def test_no_name_leaves_the_folder(self):
        def long_name(old, new):
            def tamper(image):
                self.assertIn(utf16(old), image)
                image[:] = image.replace(utf16(old), utf16(new))
            return tamper

        def short_name(image):
            at = folder_entry(image)
            image[at - 32] = 0xe5                       # no long name
            image[at:at + 11] = b'/..        '

        ok = {'ok.txt': b'ok'}
        for files, tamper in (({'Qz/evil': b'x'}, long_name('Qz', '..')), ({'Qz/Qz/evil': b'x'}, long_name('Qz', '..')),
                              ({'Qzwk/evil': b'x'}, long_name('Qzwk', 'x/..')), ({'Qzwk/evil': b'x'}, short_name)):
            self.assertEqual(self.extract({**ok, **files}, tamper), ok)

    def test_a_folder_that_leads_back_to_itself(self):
        def loop(image):
            root = struct.unpack_from('<I', image, fat.START * fat.SECTOR + 44)[0]
            at = folder_entry(image)
            struct.pack_into('<H', image, at + 20, root >> 16)
            struct.pack_into('<H', image, at + 26, root & 0xffff)
        self.assertEqual(self.extract({'ok.txt': b'ok', 'Qzwk/x': b'x'}, loop), {'ok.txt': b'ok'})


if __name__ == '__main__':
    unittest.main()
