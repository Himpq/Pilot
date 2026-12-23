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


class WindowsTransportDiagnosticsTests(unittest.TestCase):
    def test_issue_77_usb_storage_does_not_mean_raw_usb_access(self):
        with patch.object(sys, "platform", "win32"), patch.object(
            transport, "list_sony", return_value=[]
        ), patch.object(transport, "windows_sony_bindings", return_value=[(0x0e76, "USBSTOR")]), patch.object(
            transport, "SonySenserAuthDevice"
        ) as auth:
            with self.assertRaisesRegex(RuntimeError, r"054C:0E76.*USBSTOR"):
                with transport.Session():
                    pass
            auth.assert_not_called()

    def test_service_interface_has_no_binding(self):
        message = transport.windows_transport_error("service", [(0x0336, "")])
        self.assertIn("present", message)
        self.assertIn("staged INF", message)

    def test_service_interface_with_winusb(self):
        message = transport.windows_transport_error("service", [(0x0336, "WinUSB")])
        self.assertIn("cannot be opened/authenticated", message)

    def test_service_not_yet_present(self):
        self.assertIn("did not enumerate", transport.windows_transport_error("service", []))

    def test_no_sony_device_keeps_existing_error(self):
        self.assertIsNone(transport.windows_transport_error("initial", []))

    def test_present_bindings_parser(self):
        with patch.object(sys, "platform", "win32"), patch.object(
            transport.subprocess, "run",
            return_value=Mock(returncode=0, stdout='[{"pid":"0E76","service":"USBSTOR"}]')
        ) as run:
            self.assertEqual(transport.windows_sony_bindings(), [(0x0e76, "USBSTOR")])
        self.assertIn("Present = TRUE", run.call_args.args[0][-1])

    def test_pnp_unavailable_is_not_missing_camera(self):
        with patch.object(sys, "platform", "win32"), patch.object(
            transport.subprocess, "run", side_effect=OSError("unavailable")
        ):
            self.assertIsNone(transport.windows_sony_bindings())

    def test_non_windows_does_not_query_pnp(self):
        with patch.object(sys, "platform", "linux"), patch.object(transport.subprocess, "run") as run:
            self.assertIsNone(transport.windows_sony_bindings())
        run.assert_not_called()
