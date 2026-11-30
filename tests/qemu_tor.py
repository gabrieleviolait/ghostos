#!/usr/bin/env python3
"""Test the native OR channel over OpenSSL with signed Tor CERTS cells."""

import argparse
import hashlib
import socket
import ssl
import struct
import subprocess
import tempfile
import time
from pathlib import Path

from qemu_tcp import Qemu
from qemu_tls import drive_tls, handshake_flight


def run_openssl(*args):
    return subprocess.run(['openssl', *map(str, args)], check=True, capture_output=True).stdout


def make_ed_key(directory, name):
    key = directory / f'{name}.pem'
    run_openssl('genpkey', '-algorithm', 'ED25519', '-out', key)
    spki = run_openssl('pkey', '-in', key, '-pubout', '-outform', 'DER')
    assert spki.startswith(bytes.fromhex('302a300506032b6570032100'))
    return key, spki[-32:]


def tor_ed_certificate(cert_type, expiry, subject, signer, signer_key, path):
    key_type = 1 if cert_type == 4 else 3
    content = struct.pack('!BBIB', 1, cert_type, expiry, key_type) + subject
    content += b'\x01\x00\x20\x04\x00' + signer if cert_type == 4 else b'\x00'
    path.write_bytes(content)
    signature = run_openssl('pkeyutl', '-sign', '-rawin', '-inkey', signer_key, '-in', path)
    return content + signature


def var_cell(command, body):
    return struct.pack('!IBH', 0, command, len(body)) + body


def fixed_cell(command, body):
    return struct.pack('!IB', 0, command) + body.ljust(509, b'\0')


CLIENT_VERSIONS = bytes.fromhex('000007000400040005')
SERVER_VERSIONS = bytes.fromhex('0000070006000500030004')
ADDR = b'\x04\x04\x0a\x00\x02\x02'


def read_exact(peer, incoming, tls, length):
    data = bytearray()
    while len(data) < length:
        chunk = drive_tls(peer, incoming, lambda: tls.read(length - len(data)))
        assert chunk, 'TLS closed before receiving the expected cell'
        data.extend(chunk)
    return bytes(data)


def run_case(args, context, identity, certificates, case):
    capture = args.capture if case == 'verified' else args.capture.with_stem(f'{args.capture.stem}-{case}')
    with socket.create_server(('127.0.0.1', 0)) as server, Qemu(args.qemu, args.image, capture, cpu='max') as guest:
        server.settimeout(20)
        guest.boot_shell()
        guest.type_line(f'torpin {identity.hex()}')
        guest.wait_screen('Tor relay identity set')
        guest.type_line(f'torlink 10.0.2.2 {server.getsockname()[1]}')
        peer, _ = server.accept()
        with peer:
            peer.settimeout(45)
            tls, incoming, outgoing, flight = handshake_flight(peer, context)
            peer.sendall(flight)
            drive_tls(peer, incoming, tls.do_handshake)
            assert read_exact(peer, incoming, tls, len(CLIENT_VERSIONS)) == CLIENT_VERSIONS
            cells = (SERVER_VERSIONS + var_cell(128, bytes(200)) + var_cell(129, certificates)
                     + var_cell(130, bytes(32) + b'\x00\x01\x00\x03')
                     + fixed_cell(8, bytes(4) + ADDR + b'\x01' + ADDR))
            # Split the first header and the CERTS body across TLS records.
            for fragment in (cells[:3], cells[3:242], cells[242:]):
                tls.write(fragment)
            peer.sendall(outgoing.read())
            if case == 'verified':
                assert read_exact(peer, incoming, tls, 514) == fixed_cell(8, bytes(4) + ADDR + b'\0')
                guest.wait_screen('Tor channel authenticated, link=5', timeout=45)
                guest.type_line('torstop')
                guest.wait_screen('Tor channel closed')
            else:
                guest.wait_screen('Tor relay CERTS verification failed', timeout=45)
                try:
                    assert drive_tls(peer, incoming, tls.read) == b'', 'Guest emitted a cell after CERTS rejection'
                except ConnectionResetError:
                    pass
                guest.type_line('torstatus')
                guest.wait_screen('Tor channel closed')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--qemu', default='qemu-system-i386')
    parser.add_argument('--image', type=Path, default=Path('build/ghostos.img'))
    parser.add_argument('--capture', type=Path, default=Path('build/tor-channel.pcap'))
    args = parser.parse_args()
    args.capture.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        directory = Path(tmp)
        cert, key = directory / 'link.pem', directory / 'link-key.pem'
        run_openssl('req', '-new', '-x509', '-newkey', 'rsa:2048', '-nodes', '-days', '1',
                    '-subj', '/CN=ghostos-tor.local', '-out', cert, '-keyout', key)
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.minimum_version = ssl.TLSVersion.TLSv1_3
        context.num_tickets = 0
        context.load_cert_chain(cert, key)
        leaf_hash = hashlib.sha256(ssl.PEM_cert_to_DER_cert(cert.read_text(encoding='ascii'))).digest()
        identity_key, identity = make_ed_key(directory, 'identity')
        signing_key, signing = make_ed_key(directory, 'signing')
        now = int(time.time()) // 3600
        data = directory / 'signed.bin'
        def chain(cert_expiry, digest, *, bad_signature=False):
            first = tor_ed_certificate(4, cert_expiry, signing, identity, identity_key, data)
            second = tor_ed_certificate(5, now + 2, digest, signing, signing_key, data)
            if bad_signature:
                second = second[:-1] + bytes((second[-1] ^ 1,))
            return b'\x02' + struct.pack('!BH', 4, len(first)) + first + struct.pack('!BH', 5, len(second)) + second

        valid = chain(now + 2, leaf_hash)
        run_case(args, context, identity, valid, 'verified')
        run_case(args, context, signing, valid, 'wrong-identity')
        run_case(args, context, identity, chain(now - 1, leaf_hash), 'expired')
        run_case(args, context, identity, chain(now + 2, bytes(32)), 'wrong-leaf')
        run_case(args, context, identity, chain(now + 2, leaf_hash, bad_signature=True), 'bad-signature')
    print(f'GhostOS QEMU Tor channel authentication and CERTS rejection passed ({args.capture})')


if __name__ == '__main__':
    main()
