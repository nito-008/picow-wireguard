import ipaddress
import os
from pathlib import Path
import re
import subprocess
from tempfile import TemporaryDirectory
import unittest

from tools import pair


class PairTest(unittest.TestCase):
    def test_inputs(self):
        self.assertEqual(pair.parse_mac("02-00-00-00-00-01"), bytes.fromhex("020000000001"))
        for bad in ("192.0.2.1", "00:00:00:00:00:00", "01:00:00:00:00:00"):
            with self.assertRaises(ValueError):
                pair.parse_mac(bad)
        self.assertEqual(pair.endpoint("Example.Com."), "example.com")
        self.assertEqual(pair.endpoint("2001:db8::1"), "[2001:db8::1]")
        for bad in ("https://test.example.com", "192.0.2.3", "host.example\nAddress=bad"):
            with self.assertRaises(ValueError):
                pair.endpoint(bad)

    def test_pair(self):
        with TemporaryDirectory() as root:
            directory = Path(root) / "provision"
            args = (directory, "example.com", "02:00:00:00:00:01", 'hello"世界', 'abcde\\fg')
            old = os.umask(0o077)
            try:
                pair.provision(*args)
                with self.assertRaises(ValueError):
                    pair.provision(*args)
            finally:
                os.umask(old)
            header, client = directory / "secrets.h", directory / "phone.conf"
            self.assertEqual(header.stat().st_mode & 0o777, 0o600)
            self.assertEqual(client.stat().st_mode & 0o777, 0o600)
            data = header.read_text()
            self.assertNotIn('hello', data)
            settings = dict(line.split(" = ", 1) for line in client.read_text().splitlines() if " = " in line)
            self.assertEqual(ipaddress.ip_network(settings["AllowedIPs"]).num_addresses, 1)

            def public(key):
                return subprocess.check_output(["wg", "pubkey"], text=True, input=key + "\n").strip()

            private = re.search(r'pico_private_key\[\] = "([^"]+)"', data)[1]
            self.assertTrue(public(private) == settings["PublicKey"])
            self.assertTrue(public(settings["PrivateKey"]) in data)
            self.assertFalse(settings["PrivateKey"] in data or private in client.read_text())
