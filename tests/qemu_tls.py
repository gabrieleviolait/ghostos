#!/usr/bin/env python3
"""Exercise the native server-flight diagnostic against OpenSSL in QEMU."""

import argparse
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
                return outgoing.read()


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


def run_case(args, context, corrupt):
    capture = args.capture.with_stem(args.capture.stem + '-bad-tag') if corrupt else args.capture
    with socket.create_server(('127.0.0.1', 0)) as server, Qemu(args.qemu, args.image, capture, cpu='max') as guest:
        server.settimeout(8)
        guest.boot_shell()
        guest.type_line(f'tcpconnect 10.0.2.2 {server.getsockname()[1]}')
        guest.wait_screen('TCP state: ESTABLISHED')
        peer, _ = server.accept()
        with peer:
            peer.settimeout(8)
            guest.type_line('tlshello')
            guest.wait_screen('TLS ClientHello sent')
            flight, max_record = split_server_hello(handshake_flight(peer, context), corrupt)
            assert max_record >= 16384, max_record
            guest.type_line('tlsrecv')
            peer.sendall(flight)
            if corrupt:
                screen = guest.wait_screen('TLS rejected encrypted server record')
                assert 'TLS EncryptedExtensions opened' not in screen
            else:
                screen = guest.wait_screen('TLS peer identity unverified')
                assert 'TLS server Finished verified' in screen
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
        context.load_cert_chain(args.cert, args.key)
    else:
        with tempfile.TemporaryDirectory() as tmp:
            context.load_cert_chain(*make_certificate(Path(tmp)))
    run_case(args, context, corrupt=False)
    run_case(args, context, corrupt=True)
    print(f'GhostOS QEMU TLS 1.3 server flight, Finished and bad-tag rejection passed ({args.capture})')


if __name__ == '__main__':
    main()
