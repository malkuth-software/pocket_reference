# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""The download's architecture name (tools/package.py host_architecture).

Run: python3 -B tools/test_package.py
"""
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import package  # noqa: E402


class HostArchitectureTests(unittest.TestCase):
    def test_windows_takes_the_named_target_first(self):
        # An x64 Python under emulation on an arm64 runner reports AMD64.
        self.assertEqual(package.host_architecture("win32", "AMD64", {"HARNESS_WINDOWS_ARCH": "arm64"}), "arm64")
        self.assertEqual(package.host_architecture("msys", "AMD64", {"HARNESS_WINDOWS_ARCH": "arm64"}), "arm64")
        self.assertEqual(package.host_architecture("win32", "AMD64", {}), "x64")
        self.assertEqual(package.host_architecture("win32", "ARM64", {"HARNESS_WINDOWS_ARCH": ""}), "arm64")

    def test_other_hosts_name_their_machine(self):
        self.assertEqual(package.host_architecture("darwin", "arm64", {"HARNESS_WINDOWS_ARCH": "x64"}), "arm64")
        self.assertEqual(package.host_architecture("linux", "x86_64", {}), "x64")
        self.assertEqual(package.host_architecture("linux", "aarch64", {}), "arm64")


if __name__ == "__main__":
    unittest.main()
