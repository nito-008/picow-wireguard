#!/usr/bin/env bash
# Requires Linux WireGuard, wireguard-tools, iproute2, python3 and a TUN device.
# Re-exec in an isolated namespace so the test cannot reach a physical network.
set -eu
if [[ ${1-} != isolated ]]; then
    exec unshare --user --map-root-user --net -- bash "$0" isolated
fi
if [[ $(readlink /proc/self/ns/net) == $(readlink /proc/1/ns/net) ]]; then
    echo "Run only in a fresh network namespace" >&2
    exit 1
fi
umask 077
td=$(mktemp -d)
trap 'if [[ -n ${pid-} ]]; then kill "$pid" 2>/dev/null || true; fi; rm -f "$td/control" "$td/log" "$td/client"; rmdir "$td"' EXIT
mkfifo "$td/control"
exec 3<>"$td/control"
wg genkey > "$td/client"
key=$(wg genkey)
pub=$(echo "$key" | wg pubkey)
TEST_PRIVATE="$key" TEST_PEER="$(wg pubkey < "$td/client")" build/host/picow-wireguard <&3 > "$td/log" &
pid=$!
for i in {1..100}; do
    if grep -qs '^ready' "$td/log"; then break; fi
    sleep .03
done
grep -q '^ready' "$td/log"
ip link set lo up
ip link set picotest up
ip -6 address add 2001:db8:77::1/64 dev picotest nodad
ip address add 192.0.2.1/24 dev picotest
ip link add wgtest type wireguard
ip address add 10.77.0.2/24 dev wgtest
wg set wgtest private-key "$td/client" peer "$pub" endpoint '[2001:db8:77::2]:51820' allowed-ips 10.77.0.1/32
ip link set wgtest up
python3 tests/check.py "$td/log"

# A fresh client with no configured endpoint must learn it from the Pico.
wg set wgtest peer "$pub" remove
wg set wgtest listen-port 51821 peer "$pub" allowed-ips 10.77.0.1/32
printf 'DIAL 127.0.0.1\nDIAL fe80::1\n%060dDIAL 2001:db8:77::1\nSTATS\n' 0 >&3
sleep .15
test "$(grep -c '^WG invalid command' "$td/log")" -eq 2
! grep -q '^WG dial started' "$td/log" || exit 1
printf 'DIAL 2001:db8:77::1\n' >&3
for i in {1..100}; do
    if wg show wgtest latest-handshakes | grep -qE '[[:space:]][1-9]'; then break; fi
    sleep .08
done
grep -q '^WG initiation attempted' "$td/log"
wg show wgtest latest-handshakes | grep -qE '[[:space:]][1-9]'
python3 - <<'CHECK'
import http.client
client = http.client.HTTPConnection("10.77.0.1", timeout=4)
client.request("GET", "/")
response = client.getresponse()
assert response.status == 200 and b"/wake" in response.read()
CHECK
printf 'STOP\n' >&3
sleep .15
grep -q '^WG passive' "$td/log"
echo 'PASS USB command validation, Pico-initiated session, HTTP and return to passive mode'
