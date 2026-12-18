import sys
import unittest
from pathlib import Path
from unittest.mock import Mock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import cpload_run as transport


class UsbCleanupTests(unittest.TestCase):
    def test_session_cleanup(self):
        for platform, failure, expected in [
            ("darwin", None, ["stop", "dispose"]),
            ("darwin", "body", ["stop", "dispose"]),
            ("darwin", "stop", ["stop", "dispose"]),
            ("darwin", "enter", ["dispose"]),
            ("darwin", "transport", ["dispose"]),
            ("win32", None, ["stop"]),
        ]:
            with self.subTest(platform=platform, failure=failure):
                self.check_session(platform, failure, expected)

    def check_session(self, platform, failure, expected):
        driver, events = Mock(), Mock()
        if failure == "stop":
            events.stop.side_effect = OSError("disconnected")

        def connect(session):
            ctx = session.ctxs[0]
            ctx.listDevices = Mock(return_value=[Mock()])
            ctx.openDevice = Mock(return_value=driver)
            transport.list_sony([ctx])
            if failure == "enter":
                raise ValueError("enter")
            session.auth = events
            return session

        with patch.object(sys, "platform", platform), patch.object(
            transport.Session, "_connect", connect
        ), patch.object(transport.usb.util, "dispose_resources", events.dispose):
            try:
                with transport.Session() as session:
                    if failure == "body":
                        raise ValueError("body")
                    if failure == "transport":
                        session.call(Mock(side_effect=ValueError("transport")))
            except ValueError as exc:
                self.assertEqual(str(exc), failure)
        self.assertEqual([call[0] for call in events.method_calls], expected)
        if platform == "darwin":
            events.dispose.assert_called_once_with(driver.backend.dev)
