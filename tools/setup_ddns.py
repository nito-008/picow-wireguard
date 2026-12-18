#!/usr/bin/env python3
"""Create local TLS trust anchors and a separate Worker credential for optional DDNS."""
import argparse
import json
import os
from pathlib import Path
import re
import secrets
import ssl

from pair import endpoint


def configure(directory, host):
    host = endpoint(host)
    if host.startswith("["):
        raise ValueError("Use the HTTPS Worker hostname only")
    if not (directory / "secrets.h").is_file():
        raise ValueError("Pair the Pico first")
    if directory.is_symlink() or directory.stat().st_mode & 0o077:
        raise ValueError("Use a private directory (mode 0700)")
    key_file = directory / "update.key"
    if key_file.exists():
        key = key_file.read_text().strip()
        if not re.fullmatch("[a-f0-9]{64}", key):
            raise ValueError("Invalid update.key")
        if (directory / "ddns.h").exists() and f'"{host}"' not in (directory / "ddns.h").read_text():
            raise ValueError("Rotate update.key and remove ddns.h before changing Worker host")
    else:
        key = secrets.token_hex(32)
        with key_file.open("x") as f:
            f.write(key + "\n")

    write_header(directory / "ddns.h", host, key)
    print(f"Configured {host}. Store update.key as the Worker UPDATE_KEY secret.")


def write_header(path, host, key):
    roots = {"GTS Root R1", "GTS Root R2", "GTS Root R3", "GTS Root R4", "ISRG Root X1", "ISRG Root X2"}
    ctx = ssl.create_default_context()
    pem = []
    for cert, der in zip(ctx.get_ca_certs(), ctx.get_ca_certs(binary_form=True), strict=True):
        if any(k == "commonName" and v in roots for rdn in cert["subject"] for k, v in rdn):
            pem.append(ssl.DER_cert_to_PEM_cert(der))
    if not pem:
        raise ValueError("Install a CA bundle containing Google Trust Services or ISRG roots")
    with path.open("w") as f:
        f.write(f'#define WORKER_HOST "{host}"\n#define WORKER_KEY "{key}"\n')
        f.write("static const unsigned char roots[] =\n")
        for line in "".join(pem).splitlines(keepends=True):
            f.write(json.dumps(line) + "\n")
        f.write(";\n")


if __name__ == "__main__":
    os.umask(0o077)
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("hostname")
    parser.add_argument("--demo", action="store_true")
    args = parser.parse_args()
    configure(Path("build/demo-config" if args.demo else "local"), args.hostname)
