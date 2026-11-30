#!/usr/bin/env python3
"""Drive the stock GhostOS shell and inspect packets recorded by QEMU."""

import argparse
import json
import queue
import re
import socket
import struct
import subprocess
import threading
import time
from pathlib import Path


class Qemu:
    def __init__(self, executable, image, capture, *, restricted=False, cpu='qemu32'):
        backend = 'user,id=net,restrict=on' if restricted else 'user,id=net'
        self.process = subprocess.Popen(
            [executable, '-cpu', cpu, '-display', 'none', '-monitor', 'none', '-serial', 'none',
             '-qmp', 'stdio', '-boot', 'a',
             '-drive', f'file={image},format=raw,if=floppy,snapshot=on',
             '-netdev', backend, '-device', 'rtl8139,netdev=net',
             '-object', f'filter-dump,id=capture,netdev=net,file={capture}'],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, encoding='ascii',
        )
        self.messages = queue.Queue()
        threading.Thread(target=self.read_messages, daemon=True).start()

    def read_messages(self):
        for line in self.process.stdout:
            self.messages.put(json.loads(line))
        self.messages.put(None)

    def receive(self):
        message = self.messages.get(timeout=5)
        if message is None:
            raise RuntimeError(f'QEMU exited with status {self.process.wait()}')
        return message

    def command(self, name, **arguments):
        self.process.stdin.write(json.dumps({'execute': name, 'arguments': arguments}) + '\n')
        self.process.stdin.flush()
        while True:
            result = self.receive()
            if 'error' in result:
                raise RuntimeError(result['error'])
            if 'return' in result:
                return result['return']

    def __enter__(self):
        try:
            self.receive()
            self.command('qmp_capabilities')
        except BaseException:
            self.process.kill()
            self.process.wait()
            raise
        return self

    def __exit__(self, *_):
        if self.process.poll() is None:
            try:
                self.command('quit')
                self.process.wait(timeout=5)
            except (RuntimeError, OSError, queue.Empty, subprocess.TimeoutExpired):
                self.process.kill()
                self.process.wait()
        self.process.stdin.close()
        self.process.stdout.close()

    def type_line(self, line):
        keys = {' ': 'spc', '.': 'dot', '\n': 'ret'}
        for char in line + '\n':
            self.command('send-key', keys=[{'type': 'qcode', 'data': keys.get(char, char)}],
                         **{'hold-time': 15})
            time.sleep(0.035)

    def screen(self):
        dump = self.command('human-monitor-command', **{'command-line': 'xp /2000hx 0xb8000'})
        data = ''.join(chr(int(word, 16) & 0xff) for word in re.findall(r'\b0x[0-9a-f]{4}\b', dump))
        if len(data) != 2000:
            raise RuntimeError(f'Unexpected VGA memory dump ({len(data)} cells)')
        return '\n'.join(data[i:i + 80].rstrip() for i in range(0, len(data), 80))

    def wait_screen(self, text, timeout=10):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            screen = self.screen()
            if text in screen:
                return screen
            time.sleep(0.1)
        raise AssertionError(f'Guest did not display {text!r}\n{screen}')

    def boot_shell(self):
        self.wait_screen('ghost>')
        self.type_line('pmode')
        self.wait_screen('ghost32')


def tcp_packets(path):
    with path.open('rb') as capture:
        magic = capture.read(4)
        endian = {b'\xd4\xc3\xb2\xa1': '<', b'\xa1\xb2\xc3\xd4': '>'}[magic]
        capture.read(20)
        while header := capture.read(16):
            _, _, size, _ = struct.unpack(endian + '4I', header)
            frame = capture.read(size)
            if frame[12:14] != b'\x08\x00' or len(frame) < 54 or frame[23] != 6:
                continue
            ip_length = (frame[14] & 15) * 4
            end = 14 + int.from_bytes(frame[16:18], 'big')
            tcp = frame[14 + ip_length:end]
            source, destination, sequence, ack, offset, flags = struct.unpack('!HHIIBB', tcp[:14])
            if frame[26:30] == bytes((10, 0, 2, 15)):
                assert checksum(frame[14:14 + ip_length]) == 0xffff, 'Invalid guest IPv4 checksum'
                pseudo = frame[26:34] + struct.pack('!BBH', 0, 6, len(tcp))
                assert checksum(pseudo + tcp) == 0xffff, 'Invalid guest TCP checksum'
            yield source, destination, sequence, ack, flags, tcp[(offset >> 4) * 4:]


def checksum(data):
    data += b'\0' * (len(data) % 2)
    total = sum(word for word, in struct.iter_unpack('!H', data))
    while total > 0xffff:
        total = (total & 0xffff) + (total >> 16)
    return total


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--qemu', default='qemu-system-i386')
    parser.add_argument('--image', type=Path, default=Path('build/ghostos.img'))
    parser.add_argument('--capture', type=Path, default=Path('build/tcp-test.pcap'))
    args = parser.parse_args()

    args.capture.parent.mkdir(parents=True, exist_ok=True)
    with socket.create_server(('127.0.0.1', 0)) as server:
        port = server.getsockname()[1]
        server.settimeout(5)
        with Qemu(args.qemu, args.image, args.capture) as guest:
            guest.boot_shell()
            guest.type_line(f'tcpconnect 10.0.2.2 {port}')
            guest.wait_screen('TCP state: ESTABLISHED')
            peer, _ = server.accept()
            with peer:
                peer.settimeout(5)
                guest.type_line('tcpget')
                request = b''
                while b'\r\n\r\n' not in request and len(request) < 4096:
                    if not (data := peer.recv(4096)):
                        break
                    request += data
                assert request.startswith(b'GET / HTTP/1.0\r\n'), request
                marker = b'ghostos-qemu-tcp-ok'
                body = b'x' * 10000 + b'\r' + marker
                response = b'HTTP/1.0 200 OK\r\nContent-Length: %d\r\n\r\n' % len(body) + body
                guest.type_line('tcprecvall')
                time.sleep(0.25)
                peer.sendall(response)
                guest.wait_screen(marker.decode())
                peer.shutdown(socket.SHUT_WR)
                guest.wait_screen('TCP state: CLOSED')
            guest.command('object-add', **{'qom-type': 'filter-buffer', 'id': 'delay',
                                           'netdev': 'net', 'queue': 'tx', 'interval': 20000000})
            guest.type_line(f'tcpconnect 10.0.2.2 {port}')
            guest.wait_screen('TCP timeout: no SYN-ACK')
            guest.type_line('tcpstat')
            guest.wait_screen('state=CLOSED')
        refusal_capture = args.capture.with_stem(args.capture.stem + '-refused')
        with Qemu(args.qemu, args.image, refusal_capture, restricted=True) as guest:
            guest.boot_shell()
            guest.type_line(f'tcpconnect 10.0.2.2 {port}')
            guest.wait_screen('TCP refused: RST received')

    packets = list(tcp_packets(args.capture))
    client_port, _, client_seq, _, _, _ = next(p for p in packets if p[1] == port and p[4] == 0x02)
    next_client = (client_seq + 1) & 0xFFFFFFFF
    _, _, server_seq, _, _, _ = next(p for p in packets if p[:2] == (port, client_port)
                                    and p[3:5] == (next_client, 0x12))
    next_server = (server_seq + 1) & 0xFFFFFFFF
    assert any(p[:5] == (client_port, port, next_client, next_server, 0x10) for p in packets), packets
    chunks = {((seq - next_server) & 0xffffffff): data
              for source, dest, seq, _, _, data in packets if (source, dest) == (port, client_port) and data}
    offset = 0
    for start, chunk in sorted(chunks.items()):
        assert start == offset and response[start:start + len(chunk)] == chunk, (start, offset)
        offset += len(chunk)
    assert len(chunks) > 1 and offset == len(response)
    final_server = (next_server + len(response) + 1) & 0xFFFFFFFF
    final_client = (next_client + len(request) + 1) & 0xFFFFFFFF
    assert (client_port, port, (final_client - 1) & 0xffffffff, final_server, 0x11, b'') in packets
    assert (port, client_port, final_server, final_client, 0x10, b'') in packets
    assert any(p[0] == port and p[4] == 0x14 for p in tcp_packets(refusal_capture)), 'Missing refusal RST'
    retries = [p for p in packets if p[1] == port and p[0] != client_port and p[4] == 0x02]
    assert len(retries) == 3 and len(set(retries)) == 1, retries
    print(f'GhostOS QEMU TCP handshake, HTTP stream, FIN, RST and SYN retry passed ({args.capture})')


if __name__ == '__main__':
    main()
