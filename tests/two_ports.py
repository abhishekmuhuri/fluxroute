"""Run the Linux event loop without TAP permissions."""
import ipaddress
import signal
import socket
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

a = bytes.fromhex('020000000a02')
b = bytes.fromhex('020000001402')
left = bytes.fromhex('020000000a01')
right = bytes.fromhex('020000001401')
ip_a, ip_b, gw_a, gw_b = [
    ipaddress.IPv4Address(ip).packed
    for ip in ('10.10.0.2', '10.20.0.2', '10.10.0.1', '10.20.0.1')
]
routes = '10.10.0.0/24 0 direct\n10.20.0.0/24 1 direct\n'


def arp(src, ip, target, dest=None):
    op = 2 if dest else 1
    return ((dest or b'\xff' * 6) + src + bytes.fromhex('0806 0001 0800 0604')
            + struct.pack('!H', op) + src + ip + (dest or bytes(6)) + target)


def packet(src, dst, ttl, tag=0):
    payload = struct.pack('!HHHHI', 7000, 7001, 12, 0, tag)
    header = struct.pack('!BBHHHBBH4s4s', 0x45, 0, 32, 10, 0, ttl, 17, 0, src, dst)
    total = sum(struct.unpack('!10H', header))
    while total > 65535:
        total = (total >> 16) + (total & 65535)
    return b'\x08\x00' + header[:10] + struct.pack('!H', 65535 - total) + header[12:] + payload


def test(proc, first, second, path):
    assert 'ready' in proc.stderr.readline()
    first.send(arp(a, ip_a, gw_a))
    assert first.recv(2048) == arp(left, gw_a, ip_a, a)
    first.send(left + a + packet(ip_a, ip_b, 64))
    assert second.recv(2048) == arp(right, gw_b, ip_b)
    second.send(arp(b, ip_b, gw_b, right))
    assert second.recv(2048) == b + right + packet(ip_a, ip_b, 63)
    second.send(right + b + packet(ip_b, ip_a, 32))
    assert first.recv(2048) == a + left + packet(ip_b, ip_a, 31)

    # TTL 1 must be discarded before the next good packet.
    first.send(left + a + packet(ip_a, ip_b, 1))
    for tag in range(32):
        first.send(left + a + packet(ip_a, ip_b, 40, tag))
    for tag in range(32):
        assert second.recv(2048) == b + right + packet(ip_a, ip_b, 39, tag)

    remote = socket.inet_aton('192.0.2.10')
    for config, message in [(routes + '192.0.2.0/24 1 10.20.0.2\n', 'routes reloaded'),
                            ('invalid', 'keeping old routes')]:
        path.write_text(config)
        proc.send_signal(signal.SIGHUP)
        while True:
            line = proc.stderr.readline()
            assert line, 'router stopped'
            if message in line:
                break
        first.send(left + a + packet(ip_a, remote, 64))
        assert second.recv(2048) == b + right + packet(ip_a, remote, 63)


with tempfile.TemporaryDirectory() as tmp:
    path = Path(tmp) / 'routes.conf'
    path.write_text(routes)
    first, port0 = socket.socketpair(type=socket.SOCK_DGRAM)
    second, port1 = socket.socketpair(type=socket.SOCK_DGRAM)
    first.settimeout(3)
    second.settimeout(3)
    fds = (port0.fileno(), port1.fileno())
    with subprocess.Popen([sys.argv[1], '--fds', *map(str, fds), '4', str(path)],
                          pass_fds=fds, stderr=subprocess.PIPE, text=True) as proc:
        try:
            test(proc, first, second, path)
        finally:
            proc.terminate()
            assert proc.wait(timeout=3) == 0
