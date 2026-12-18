import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from fix_opengate_container import fix, main, sps_dimensions

# SPS from a real ILCE-6700 2K OpenGate clip (FW 2.00, VideoModes v0.1.5,
# NTSC, XAVC S HD slot, 23.976p). The stream is 1920x1280.
SPS_2K_OG = bytes.fromhex(
    "27640034acd301e00a1b016a020202800009c68001d4c076400072700000f42"
    "4177971b2000393800007a120bbcb87c2211458")


def box(typ, payload):
    return struct.pack(">I4s", 8 + len(payload), typ) + payload


def avc_trak(container_w=1920, container_h=1080, sps=SPS_2K_OG, tkhd_version=0):
    tkhd_prefix = bytes([tkhd_version]) + bytes(87 if tkhd_version == 1 else 75)
    tkhd = box(b"tkhd", tkhd_prefix + struct.pack(
        ">II", container_w << 16, container_h << 16))
    avcc = box(b"avcC", bytes([1, 0x64, 0, 0x34, 0xFF, 0xE1])
               + struct.pack(">H", len(sps)) + sps + bytes([0]))
    avc1 = box(b"avc1", bytes(24) + struct.pack(">HH", container_w, container_h)
               + bytes(50) + avcc)
    stsd = box(b"stsd", bytes(4) + struct.pack(">I", 1) + avc1)
    return box(b"trak", tkhd + box(b"mdia", box(b"minf", box(b"stbl", stsd))))


def hevc_trak(container_w=3840, container_h=2160):
    tkhd = box(b"tkhd", bytes(76) + struct.pack(
        ">II", container_w << 16, container_h << 16))
    hvc1 = box(b"hvc1", bytes(24) + struct.pack(">HH", container_w, container_h)
               + bytes(50))
    stsd = box(b"stsd", bytes(4) + struct.pack(">I", 1) + hvc1)
    return box(b"trak", tkhd + box(b"mdia", box(b"minf", box(b"stbl", stsd))))


def rtmd_trak():
    tkhd = box(b"tkhd", bytes(84))  # width=0, height=0
    rtmd = box(b"rtmd", bytes(16))
    stsd = box(b"stsd", bytes(4) + struct.pack(">I", 1) + rtmd)
    return box(b"trak", tkhd + box(b"mdia", box(b"minf", box(b"stbl", stsd))))


def synthetic_mp4(container_w=1920, container_h=1080, mdat_payload=b"", extra_traks=b"",
                  tkhd_version=0):
    ftyp = box(b"ftyp", b"XAVC" + bytes(12))
    mdat = box(b"mdat", mdat_payload) if mdat_payload else b""
    moov = box(b"moov", avc_trak(container_w, container_h, tkhd_version=tkhd_version) + extra_traks)
    return ftyp + mdat + moov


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

    def test_skips_mdat_and_preserves_other_tracks(self):
        with tempfile.TemporaryDirectory() as d:
            p = Path(d) / "C0004.MP4"
            mdat_payload = b"\xAA\xBB\xCC\xDD" * 4096
            other_video = hevc_trak(3840, 2160)
            meta_track = rtmd_trak()
            original = synthetic_mp4(
                1920, 1080,
                mdat_payload=mdat_payload,
                extra_traks=other_video + meta_track,
                tkhd_version=1,
            )
            p.write_bytes(original)
            self.assertTrue(fix(p))
            updated = p.read_bytes()
            self.assertEqual(len(updated), len(original))
            # Exactly 4 bytes changed (2 in tkhd height + 2 in avc1 height).
            diff_bytes = sum(a != b for a, b in zip(original, updated))
            self.assertEqual(diff_bytes, 4)
            # mdat, HEVC track, and rtmd track remain untouched.
            self.assertIn(mdat_payload, updated)
            self.assertIn(other_video, updated)
            self.assertIn(meta_track, updated)

    def test_corrupted_file_is_skipped_cleanly(self):
        with tempfile.TemporaryDirectory() as d:
            p = Path(d) / "CORRUPT.MP4"
            bad_avcc = box(b"avcC", bytes([1, 0x64, 0, 0x34, 0xFF, 0xE1, 0x00, 0xFF]))
            avc1 = box(b"avc1", bytes(78) + bad_avcc)
            stsd = box(b"stsd", bytes(4) + struct.pack(">I", 1) + avc1)
            trak = box(b"trak", box(b"mdia", box(b"minf", box(b"stbl", stsd))))
            raw = box(b"ftyp", b"XAVC" + bytes(12)) + box(b"moov", trak)
            p.write_bytes(raw)
            self.assertFalse(fix(p))
            self.assertEqual(p.read_bytes(), raw)

    def test_main_skips_macos_appledouble_and_reports_missing_path(self):
        with tempfile.TemporaryDirectory() as d:
            good = Path(d) / "C0005.MP4"
            dot = Path(d) / "._C0005.MP4"
            good.write_bytes(synthetic_mp4())
            dot.write_bytes(b"\x00\x05\x16\x07" + bytes(32))
            self.assertEqual(main([d]), 0)
            self.assertFalse(fix(good))
            self.assertEqual(dot.read_bytes(), b"\x00\x05\x16\x07" + bytes(32))
            self.assertEqual(main([str(Path(d) / "missing.MP4")]), 1)


if __name__ == "__main__":
    unittest.main()
