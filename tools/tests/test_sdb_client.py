"""Interactive SDB shell helper tests (no camera needed)."""
from __future__ import annotations

import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))

from tools import sdb


class InteractiveShellHelpers(unittest.TestCase):
    def test_wrap_without_cwd(self):
        line = sdb._wrap_interactive_shell_line("ls /tmp", "")
        self.assertTrue(line.startswith("{ ls /tmp; printf "))
        self.assertIn("__SDB_CWD__=%s", line)
        self.assertTrue(line.endswith('; }'))

    def test_wrap_with_cwd_uses_shell_quoting(self):
        line = sdb._wrap_interactive_shell_line("pwd", "/tmp/my dir")
        self.assertIn("cd '/tmp/my dir' 2>/dev/null; pwd;", line)
        line = sdb._wrap_interactive_shell_line("pwd", "/tmp/it's")
        self.assertIn("cd '/tmp/it'\"'\"'s' 2>/dev/null; pwd;", line)

    def test_split_marker_from_regular_output(self):
        body, cwd = sdb._split_interactive_shell_output(
            b"hello\n\n__SDB_CWD__=/tmp/my dir\n")
        self.assertEqual(body, b"hello\n")
        self.assertEqual(cwd, "/tmp/my dir")

    def test_split_marker_without_trailing_newline_or_output(self):
        body, cwd = sdb._split_interactive_shell_output(b"foo\n__SDB_CWD__=/tmp\n")
        self.assertEqual(body, b"foo")
        self.assertEqual(cwd, "/tmp")
        body, cwd = sdb._split_interactive_shell_output(b"\n__SDB_CWD__=/\n")
        self.assertEqual(body, b"")
        self.assertEqual(cwd, "/")

    def test_no_marker_keeps_data(self):
        self.assertEqual(
            sdb._split_interactive_shell_output(b"plain output\n"),
            (b"plain output\n", None),
        )


if __name__ == "__main__":
    unittest.main()
