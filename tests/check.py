import http.client
import ipaddress
from pathlib import Path
import re
import socket
import sys
import time

log = Path(sys.argv[1])
ip = "10.77.0.1"
magic = bytes.fromhex("ff"*6 + "020000000001"*16)


def check_output(n):
    time.sleep(0.25)
    outputs = [bytes.fromhex(line[4:]) for line in log.read_text().splitlines() if line.startswith("OUT ")]
    assert len(outputs) == n, f"expected {n} WoL messages, got {len(outputs)}"
    for p in outputs:
        assert p[9] == 17 and p[22:24] == b"\x00\x09"
        assert ipaddress.ip_address(p[16:20]) == ipaddress.ip_address("192.0.2.255")
        assert p[28:] == magic


def request(method, path, origin="http://" + ip):
    c = http.client.HTTPConnection(ip, timeout=5)
    c.request(method, path, headers={"Origin": origin})
    response = c.getresponse()
    data = response.read()
    c.close()
    return response.status, data


with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as udp:
    udp.sendto(magic, ("192.0.2.7", 9))
    check_output(0)
    status, body = request("GET", "/")
    assert status == 200 and b"/wake" in body
    print("PASS IPv6 WireGuard handshake and HTTP over tunnel IPv4")
    assert request("GET", "/wake")[0] == 403
    assert request("POST", "/wake", "http://invalid.test")[0] == 403
    udp.sendto(magic[:-1], (ip, 9))
    udp.sendto(magic[:-1] + b"\x02", (ip, 9))
    check_output(0)
    print("PASS ignored LAN, foreign origin and wrong targets")
    assert request("POST", "/wake")[0] == 200
    udp.sendto(magic, (ip, 9))
    check_output(1)
    print("PASS button -> 102-byte directed broadcast and duplicate suppression")
    time.sleep(3)
    udp.sendto(magic, (ip, 9))
    check_output(2)
    print("PASS WoL app -> directed broadcast")
    reports = re.findall(r"WG udp=(\d+) auth=(\d+) inner=(\d+) http=(\d+)", log.read_text())
    rx, auth, inner, http = (int(n) for n in reports[-1])
    assert rx >= inner > 0 and auth >= 1 and http == 4
    print("PASS USB diagnostic counters distinguish authentication and HTTP")
