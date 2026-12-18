#!/usr/bin/env python3
"""Provision a Pico W and one WireGuard client entirely offline."""
import argparse
import getpass
import ipaddress
import os
from pathlib import Path
import re
import secrets
import subprocess


def endpoint(host):
    host = host.lower().rstrip(".")
    try:
        return f"[{ipaddress.IPv6Address(host)}]"
    except ValueError:
        pass
    if len(host) > 253 or "." not in host or host.split(".")[-1].isdigit() or not all(
        re.fullmatch(r"[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?", label)
        for label in host.split(".")
    ):
        raise ValueError("Specify an ASCII hostname or an IPv6 address")
    return host


def parse_mac(mac):
    if not re.fullmatch(r"(?:[a-fA-F0-9]{2}[:-]){5}[a-fA-F0-9]{2}", mac):
        raise ValueError("Expected MAC like 02:00:00:00:00:01")
    octets = bytes.fromhex(mac.replace(":", "").replace("-", ""))
    if octets[0] & 1 or not any(octets):
        raise ValueError("Expected a unicast MAC")
    return octets


def key_pair():
    private = subprocess.check_output(["wg", "genkey"], text=True)
    public = subprocess.check_output(["wg", "pubkey"], text=True, input=private)
    return private.strip(), public.strip()


def c_literal(value):
    return '"' + "".join(f"\\{x:03o}" for x in value.encode()) + '"'


def provision(directory, host, mac, ssid, password):
    host = endpoint(host)
    target = ", ".join(f"0x{x:02x}" for x in parse_mac(mac))
    if not 1 <= len(ssid.encode()) <= 32 or "\0" in ssid:
        raise ValueError("Invalid SSID length")
    if not 8 <= len(password.encode()) <= 63 or "\0" in password:
        raise ValueError("Expected an 8–63 byte WPA2 passphrase")
    directory.mkdir(mode=0o700, parents=True, exist_ok=True)
    if directory.is_symlink() or directory.stat().st_mode & 0o077:
        raise ValueError("Use a private directory (mode 0700)")
    header = directory / "secrets.h"
    client = directory / "phone.conf"
    if header.exists() or client.exists():
        raise ValueError("Pairing files already exist. Move them to a safe place before re-pairing.")
    pico_private, pico_public = key_pair()
    phone_private, phone_public = key_pair()
    with header.open("x") as output:
        output.write(f"""#pragma once
static const char wifi_ssid[] = {c_literal(ssid)};
static const char wifi_password[] = {c_literal(password)};
static const char pico_private_key[] = "{pico_private}";
static const char phone_public_key[] = "{phone_public}";
static const unsigned char board_seed[] = "{secrets.token_hex(32)}";
static const unsigned char target_mac[6] = {{{target}}};
""")
    with client.open("x") as output:
        output.write(f"""[Interface]
PrivateKey = {phone_private}
Address = 10.77.0.2/32
ListenPort = 51821
MTU = 1280

[Peer]
PublicKey = {pico_public}
Endpoint = {host}:51820
AllowedIPs = 10.77.0.1/32
PersistentKeepalive = 25
""")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--demo", action="store_true", help="use test-only values under build/demo-config")
    args = parser.parse_args()
    os.umask(0o077)
    try:
        if args.demo:
            provision(Path("build/demo-config"), "wake.example.com", "02:00:00:00:00:01",
                      "example", "example-password")
        else:
            provision(Path("local"), input("Endpoint hostname (or IPv6): ").strip(),
                      input("Wired MAC of PC: ").strip(), input("Wi-Fi SSID: "),
                      getpass.getpass("Wi-Fi passphrase: "))
        print("Created secrets.h and phone.conf. Keep both files and firmware private.")
    except (ValueError, OSError, subprocess.CalledProcessError) as exc:
        parser.error(str(exc))
