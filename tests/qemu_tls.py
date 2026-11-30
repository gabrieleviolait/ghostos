#!/usr/bin/env python3
"""Exercise the native server-flight diagnostic against OpenSSL in QEMU."""

import argparse
import hashlib
import socket
import ssl
import subprocess
import tempfile
from pathlib import Path

from qemu_tcp import Qemu


def fixture_config():
    # This certificate spans TLS records and exercises a full-size record.
    return ('[req]\nprompt=no\ndistinguished_name=dn\nx509_extensions=ext\n'
            '[dn]\nCN=ghostos.local\n[ext]\n1.2.3.4=ASN1:UTF8String:' + 'x' * 18000 + '\n')


def make_certificate(directory):
    config = directory / 'cert.cnf'
    config.write_text(fixture_config(), encoding='ascii')
    cert, key = directory / 'cert.pem', directory / 'key.pem'
    subprocess.run(['openssl', 'req', '-new', '-x509', '-newkey', 'rsa:2048', '-nodes',
                    '-days', '1', '-config', str(config), '-out', str(cert), '-keyout', str(key)],
                   check=True, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    return cert, key


def handshake_flight(peer, context):
    incoming, outgoing = ssl.MemoryBIO(), ssl.MemoryBIO()
    tls = context.wrap_bio(incoming, outgoing, server_side=True)
    while True:
        data = peer.recv(4096)
        assert data, 'Guest closed before sending a ClientHello'
        incoming.write(data)
        try:
            tls.do_handshake()
        except ssl.SSLWantReadError:
            if outgoing.pending:
                return tls, incoming, outgoing, outgoing.read()


def split_server_hello(flight, corrupt):
    assert flight[0] == 0x16
    hello_end = 5 + int.from_bytes(flight[3:5], 'big')
    hello = flight[5:hello_end]
    suffix = bytearray(flight[hello_end:])
    records = []
    pos = 0
    while pos < len(suffix):
        size = int.from_bytes(suffix[pos + 3:pos + 5], 'big')
        end = pos + 5 + size
        assert end <= len(suffix)
        if suffix[pos] == 0x17:
            records.append((pos, end, size))
        pos = end
    assert records, 'OpenSSL did not send encrypted records'
    if corrupt:
        suffix[records[0][1] - 1] ^= 1
    # Record headers are excluded from the TLS transcript. Make the
    # ServerHello message header itself straddle a record boundary.
    wire = bytearray()
    for chunk in (hello[:2], hello[2:]):
        wire += flight[:3] + len(chunk).to_bytes(2, 'big') + chunk
    return wire + suffix, max(size for _, _, size in records)


def drive_tls(peer, incoming, operation):
    while True:
        try:
            return operation()
        except ssl.SSLWantReadError:
            data = peer.recv(4096)
            assert data, 'Peer closed before TLS operation completed'
            incoming.write(data)


def run_case(args, context, pin, case):
    capture = args.capture if case == 'pinned' else args.capture.with_stem(f'{args.capture.stem}-{case}')
    with socket.create_server(('127.0.0.1', 0)) as server, Qemu(args.qemu, args.image, capture, cpu='max') as guest:
        server.settimeout(8)
        guest.boot_shell()
        guest.type_line(f'tcpconnect 10.0.2.2 {server.getsockname()[1]}')
        guest.wait_screen('TCP state: ESTABLISHED')
        peer, _ = server.accept()
        with peer:
            peer.settimeout(8)
            if case in ('pinned', 'wrong-pin'):
                fingerprint = pin if case == 'pinned' else '0' * 64
                guest.type_line(f'tlspin {fingerprint}')
                guest.wait_screen('TLS certificate pin set')
            guest.type_line('tlshello')
            guest.wait_screen('TLS ClientHello sent')
            tls, incoming, outgoing, flight = handshake_flight(peer, context)
            flight, max_record = split_server_hello(flight, case == 'bad-tag')
            assert max_record >= 16384, max_record
            guest.type_line('tlsrecv')
            peer.sendall(flight)
            if case == 'bad-tag':
                screen = guest.wait_screen('TLS rejected encrypted server record')
                assert 'TLS EncryptedExtensions opened' not in screen
            elif case == 'wrong-pin':
                screen = guest.wait_screen('TLS certificate pin mismatch')
                assert 'TLS established with pinned peer' not in screen
            elif case == 'no-pin':
                screen = guest.wait_screen('TLS peer identity unverified')
                assert 'TLS server Finished verified' in screen
            else:
                guest.wait_screen('TLS established with pinned peer')
                drive_tls(peer, incoming, tls.do_handshake)
                assert tls.cipher()[0] == 'TLS_CHACHA20_POLY1305_SHA256'
                peer.sendall(outgoing.read())  # any NewSessionTicket records
                guest.type_line('tlsget')
                request = drive_tls(peer, incoming, tls.read)
                assert request == b'GET / HTTP/1.0\r\nHost: ghostos.local\r\n\r\n', request
                tls.write(b'HTTP/1.0 200 OK\r\nContent-Length: 17\r\n\r\n')
                tls.write(b'ghostos-tls-works')
                try:
                    tls.unwrap()
                except ssl.SSLWantReadError:
                    pass
                peer.sendall(outgoing.read())
                screen = guest.wait_screen('TLS close_notify received')
                assert 'HTTP/1.0 200 OK' in screen and 'ghostos-tls-works' in screen
                drive_tls(peer, incoming, tls.unwrap)
            guest.type_line('tcpstat')
            guest.wait_screen('state=CLOSED')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--qemu', default='qemu-system-i386')
    parser.add_argument('--image', type=Path, default=Path('build/ghostos.img'))
    parser.add_argument('--capture', type=Path, default=Path('build/tls-test.pcap'))
    parser.add_argument('--cert', type=Path)
    parser.add_argument('--key', type=Path)
    args = parser.parse_args()
    if bool(args.cert) != bool(args.key):
        parser.error('--cert and --key must be supplied together')
    args.capture.parent.mkdir(parents=True, exist_ok=True)
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.minimum_version = ssl.TLSVersion.TLSv1_3
    if args.cert:
        pin = load_certificate(context, args.cert, args.key)
    else:
        with tempfile.TemporaryDirectory() as tmp:
            pin = load_certificate(context, *make_certificate(Path(tmp)))
    for case in ('pinned', 'wrong-pin', 'no-pin', 'bad-tag'):
        run_case(args, context, pin, case)
    print(f'GhostOS QEMU pinned TLS 1.3 handshake, HTTPS and rejection tests passed ({args.capture})')


def load_certificate(context, cert, key):
    context.load_cert_chain(cert, key)
    leaf = ssl.PEM_cert_to_DER_cert(cert.read_text(encoding='ascii'))
    return hashlib.sha256(leaf).hexdigest()


if __name__ == '__main__':
    main()
