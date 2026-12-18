import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from fix_opengate_container import fix, sps_dimensions

# SPS from a real ILCE-6700 2K OpenGate clip (FW 2.00, VideoModes v0.1.5,
# NTSC, XAVC S HD slot, 23.976p). The stream is 1920x1280.
SPS_2K_OG = bytes.fromhex(
    "27640034acd301e00a1b016a020202800009c68001d4c076400072700000f42"
    "4177971b2000393800007a120bbcb87c2211458")


def box(typ, payload):
    return struct.pack(">I4s", 8 + len(payload), typ) + payload


def synthetic_mp4(container_w=1920, container_h=1080):
    tkhd = box(b"tkhd", bytes(76) + struct.pack(
        ">II", container_w << 16, container_h << 16))
    avcc = box(b"avcC", bytes([1, 0x64, 0, 0x34, 0xFF, 0xE1])
               + struct.pack(">H", len(SPS_2K_OG)) + SPS_2K_OG + bytes([0]))
    avc1 = box(b"avc1", bytes(24) + struct.pack(">HH", container_w, container_h)
               + bytes(50) + avcc)
    stsd = box(b"stsd", bytes(4) + struct.pack(">I", 1) + avc1)
    trak = box(b"trak", tkhd + box(b"mdia", box(b"minf", box(b"stbl", stsd))))
    return box(b"ftyp", b"XAVC" + bytes(12)) + box(b"moov", trak)


class TestFixOpengateContainer(unittest.TestCase):
    def test_sps_dimensions(self):
        self.assertEqual(sps_dimensions(SPS_2K_OG), (1920, 1280))

    def test_fix_patches_container_and_is_idempotent(self):
        with tempfile.TemporaryDirectory() as d:
            p = Path(d) / "C0001.MP4"
            p.write_bytes(synthetic_mp4())
            self.assertTrue(fix(p))
            data = p.read_bytes()
            self.assertIn(struct.pack(">II", 1920 << 16, 1280 << 16), data)
            self.assertIn(struct.pack(">HH", 1920, 1280), data)
            self.assertNotIn(struct.pack(">HH", 1920, 1080), data)
            self.assertFalse(fix(p))

    def test_matching_container_is_untouched(self):
        with tempfile.TemporaryDirectory() as d:
            p = Path(d) / "C0002.MP4"
            original = synthetic_mp4(1920, 1280)
            p.write_bytes(original)
            self.assertFalse(fix(p))
            self.assertEqual(p.read_bytes(), original)

    def test_dry_run_writes_nothing(self):
        with tempfile.TemporaryDirectory() as d:
            p = Path(d) / "C0003.MP4"
            original = synthetic_mp4()
            p.write_bytes(original)
            self.assertTrue(fix(p, dry_run=True))
            self.assertEqual(p.read_bytes(), original)


if __name__ == "__main__":
    unittest.main()
