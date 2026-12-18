#!/usr/bin/env python3
"""Create Worker secrets locally, then provision the Worker hostname and phone QR codes."""
import argparse
import json
import os
from pathlib import Path
import re
import secrets
import subprocess

from pair import endpoint
from setup_ddns import write_header


def setup(directory, hostname, custom_domain=False):
    if directory.is_symlink() or directory.stat().st_mode & 0o077:
        raise ValueError("Expected a private pairing directory")
    cfg = (directory / "phone.conf").read_text()
    keys = directory / "worker.json"
    if not keys.exists():
        with keys.open("x") as f:
            json.dump({name: secrets.token_hex(32) for name in ["PICO_KEY", "PHONE_KEY"]}, f)
    secrets_map = json.loads(keys.read_text())
    if set(secrets_map) != {"PICO_KEY", "PHONE_KEY"} or len(set(secrets_map.values())) != 2 or not all(
            re.fullmatch(r"[a-f0-9]{64}", key) for key in secrets_map.values()):
        raise ValueError("Invalid worker.json")
    if not hostname:
        print("Worker secrets ready. Deploy the Worker and re-run with its hostname.")
        return
    host = endpoint(hostname)
    if host.startswith("["):
        raise ValueError("Use the HTTPS hostname of the deployed Worker")
    if not custom_domain and not re.fullmatch(r"[a-z0-9-]+\.[a-z0-9-]+\.workers\.dev", host):
        raise ValueError("Use the workers.dev hostname or explicitly select --custom-domain")
    header = directory / "connect.h"
    if header.exists() and f'"{host}"' not in header.read_text():
        raise ValueError("Refusing to send existing credentials to a different Worker")
    write_header(header, host, secrets_map["PICO_KEY"])
    cfg = re.sub(r"(?m)^ListenPort\s*=.*\n", "", cfg)
    cfg = cfg.replace("[Interface]\n", "[Interface]\nListenPort = 51821\n")
    (directory / "mobile.conf").write_text(cfg)
    invite = "https://" + host + "/#" + secrets_map["PHONE_KEY"]
    for name, data in [("mobile", cfg), ("connect", invite)]:
        subprocess.run(["qrencode", "-s", "9", "-o", str(directory / (name + ".png"))],
                       input=data, text=True, check=True)
    print("Created mobile.png for WireGuard and connect.png for the phone browser. Keep both private.")


if __name__ == "__main__":
    os.umask(0o077)
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("hostname", nargs="?")
    parser.add_argument("--custom-domain", action="store_true",
                        help="use a verified custom domain attached to this Worker")
    parser.add_argument("--demo", action="store_true")
    args = parser.parse_args()
    setup(Path("build/demo-config" if args.demo else "local"), args.hostname, args.custom_domain)
