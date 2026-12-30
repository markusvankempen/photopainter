import contextlib
import io
import sys
import unittest
from unittest import mock

from scripts import sync_time


class SyncTimeTests(unittest.TestCase):
    def test_sync_sends_utc_and_requires_confirmation(self):
        serial_port = mock.MagicMock()
        serial_port.__enter__.return_value = serial_port
        serial_port.read.return_value = b"queued: syncutc\r\n> synced 2026-12-25 18:00:00\r\n"
        with mock.patch.object(sync_time.serial, "Serial", return_value=serial_port), \
             mock.patch.object(sync_time.time, "sleep"), contextlib.redirect_stdout(io.StringIO()):
            self.assertTrue(sync_time.sync_once("port"))
        self.assertRegex(serial_port.write.call_args_list[1].args[0].decode(),
                         r"^syncutc \d{4}-\d\d-\d\d \d\d:\d\d:\d\d\n$")

    def test_old_firmware_is_not_reported_as_success(self):
        serial_port = mock.MagicMock()
        serial_port.__enter__.return_value = serial_port
        serial_port.read.return_value = b"unknown command\r\n"
        with mock.patch.object(sync_time.serial, "Serial", return_value=serial_port), \
             mock.patch.object(sync_time.time, "sleep"), contextlib.redirect_stdout(io.StringIO()):
            self.assertFalse(sync_time.sync_once("port"))

    def test_missing_port_returns_failure(self):
        with mock.patch.object(sys, "argv", ["sync_time.py"]), \
             mock.patch.object(sync_time, "find_port", return_value=None), \
             contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(sync_time.main(), 1)


if __name__ == "__main__":
    unittest.main()
