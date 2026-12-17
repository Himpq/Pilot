import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from verify_module_release import RELEASES, inspect_module, verify_release


class ModuleReleaseTests(unittest.TestCase):
    data = (b"\x7fELF\x02\x01".ljust(16, b"\0") + b"\x03\0\xb7\0").ljust(64, b"\0") + (
        b"@PILOT_META@id=video_modes;ver=1.2.3-test.1;caps=pm_hub=1@")
    tag = "video-modes-v1.2.3-test.1"
    filename = "pilot_video_modes.so"

    def setUp(self):
        self.info = inspect_module(self.data, "video_modes")
        self.entry = dict(self.info, modules=[self.filename], release_tag=self.tag,
                          releases=f"{RELEASES}/tag/{self.tag}",
                          download_url=f"{RELEASES}/download/{self.tag}/{self.filename}")

    def test_prerelease(self):
        verify_release(self.info, self.filename, self.tag, {"modules": [self.entry]})

    def test_reject_wrong_tag_and_stale_fields(self):
        with self.assertRaises(ValueError):
            verify_release(self.info, self.filename, "video-modes-v1.2.3", {"modules": [self.entry]})
        for field in self.entry:
            with self.subTest(field=field), self.assertRaises(ValueError):
                verify_release(self.info, self.filename, self.tag,
                               {"modules": [{**self.entry, field: "old"}]})

    def test_reject_invalid_metadata(self):
        for data in (self.data[:64], self.data * 2, self.data.replace(b"1.2.3", b"01.2.3"),
                     self.data.replace(b"video_modes", b"utils"), self.data[:-1]):
            with self.assertRaises(ValueError):
                inspect_module(data, "video_modes")
