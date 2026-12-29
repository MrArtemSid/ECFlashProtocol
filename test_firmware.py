"""Offline integrity checks for the unmerged Samsung EC payload."""

import hashlib
import unittest
from pathlib import Path


class VendorImage(unittest.TestCase):
    def test_p06aal(self):
        image = Path(__file__).parent / "firmware" / "NP350V5C_P06AAL_EC.bin"
        data = image.read_bytes()
        self.assertEqual(len(data), 0x20000)
        self.assertEqual(data[0x4000:0x400B], bytes.fromhex("cf060041000956434c4135"))
        self.assertEqual(
            hashlib.sha256(data).hexdigest(),
            "1f071a173fe5f175f5a2f56e4163c2cb6308dcb3ca93e7374e6ccfddf23f23b1",
        )
