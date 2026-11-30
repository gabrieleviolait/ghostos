#!/usr/bin/env python3
"""Exercise native CREATE2, EXTEND2 and onion layers against a local peer."""

import argparse
import hashlib
import hmac
import ipaddress
import socket
import ssl
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path

from qemu_tcp import Qemu
from qemu_tls import drive_tls, handshake_flight
from qemu_tor import (ADDR, CLIENT_VERSIONS, SERVER_VERSIONS, fixed_cell, make_ed_key,
                      read_exact, run_openssl, tor_ed_certificate, var_cell)

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
from mktorpath import encode


NTOR_PROTOCOL = b'ntor-curve25519-sha256-1'


def mac(key, data):
    return hmac.digest(key, data, 'sha256')


class Counter:
    def __init__(self, key):
        self.key = key
        self.used = 0

    def apply(self, data):
        prefix = self.used % 16
        iv = (self.used // 16).to_bytes(16, 'big')
        self.used += len(data)
        process = subprocess.run(
            ['openssl', 'enc', '-aes-128-ctr', '-K', self.key.hex(), '-iv', iv.hex(), '-nopad'],
            input=b'\0' * prefix + data, check=True, capture_output=True,
        )
        return process.stdout[prefix:]


class Hop:
    def __init__(self, keys):
        self.forward_hash = hashlib.sha1(keys[:20])
        self.backward_hash = hashlib.sha1(keys[20:40])
        self.forward_key = Counter(keys[40:56])
        self.backward_key = Counter(keys[56:72])


class Relay:
    def __init__(self, directory, index, ed_key, port):
        self.directory = directory
        self.node_id = hashlib.sha1(b'GhostOS circuit test' + bytes((index,))).digest()
        self.onion_key, self.onion_public = self.x_key(f'onion-{index}')
        self.ephemeral_key, self.ephemeral_public = self.x_key(f'ephemeral-{index}')
        self.record = {'ipv4': f'10.0.2.{2 + index}', 'orport': port,
                       'rsa_id': self.node_id.hex(), 'ntor': self.onion_public.hex(),
                       'ed25519': ed_key.hex()}

    def x_key(self, name):
        key = self.directory / f'{name}.pem'
        run_openssl('genpkey', '-algorithm', 'X25519', '-out', key)
        spki = run_openssl('pkey', '-in', key, '-pubout', '-outform', 'DER')
        return key, spki[-32:]

    def derive(self, request):
        assert len(request) == 84 and request[:52] == self.node_id + self.onion_public
        client = request[52:]
        client_pem = self.directory / 'client.der'
        client_pem.write_bytes(bytes.fromhex('302a300506032b656e032100') + client)

        def dh(key):
            return run_openssl('pkeyutl', '-derive', '-inkey', key,
                               '-peerkey', client_pem, '-peerform', 'DER')

        y = self.ephemeral_public
        secret = dh(self.ephemeral_key) + dh(self.onion_key) + request + y + NTOR_PROTOCOL
        verify = mac(NTOR_PROTOCOL + b':verify', secret)
        auth = mac(NTOR_PROTOCOL + b':mac', verify + request[:52] + y + client + NTOR_PROTOCOL + b'Server')
        seed = mac(NTOR_PROTOCOL + b':key_extract', secret)
        keys, block = b'', b''
        for counter in range(1, 4):
            block = mac(seed, block + NTOR_PROTOCOL + b':key_expand' + bytes((counter,)))
            keys += block
        return y + auth, Hop(keys)


def pack_cell(circuit, command, body):
    return struct.pack('!IB', circuit, command) + body.ljust(509, b'\0')


def unpack_relay(cell, circuit, hops, outer_command):
    assert cell[:5] == struct.pack('!IB', circuit, outer_command)
    body = cell[5:]
    for hop in hops:
        body = hop.forward_key.apply(body)
    command, token, stream, digest, length = struct.unpack('!BHH4sH', body[:11])
    assert token == 0 and length <= 498
    normalized = body[:5] + bytes(4) + body[9:]
    hops[-1].forward_hash.update(normalized)
    assert digest == hops[-1].forward_hash.digest()[:4]
    return command, stream, body[11:11 + length]


def pack_relay(circuit, hops, command, stream, data):
    body = (struct.pack('!BHH4sH', command, 0, stream, bytes(4), len(data)) + data).ljust(509, b'\0')
    hops[-1].backward_hash.update(body)
    body = body[:5] + hops[-1].backward_hash.digest()[:4] + body[9:]
    for hop in reversed(hops):
        body = hop.backward_key.apply(body)
    return pack_cell(circuit, 3, body)


def extend_verification(relay, body):
    expected = (b'\x03\x00\x06' + ipaddress.IPv4Address(relay.record['ipv4']).packed
                + struct.pack('!H', relay.record['orport']) + b'\x02\x14' + relay.node_id
                + b'\x03\x20' + bytes.fromhex(relay.record['ed25519']) + b'\x00\x02\x00\x54')
    assert body.startswith(expected), body.hex()
    return relay.derive(body[len(expected):])


def build_fixture(directory, port, build):
    tls_cert, tls_key = directory / 'link.pem', directory / 'link-key.pem'
    run_openssl('req', '-new', '-x509', '-newkey', 'rsa:2048', '-nodes', '-days', '1',
                '-subj', '/CN=ghostos-circuit.local', '-out', tls_cert, '-keyout', tls_key)
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.minimum_version = ssl.TLSVersion.TLSv1_3
    context.num_tickets = 0
    context.load_cert_chain(tls_cert, tls_key)
    leaf_hash = hashlib.sha256(ssl.PEM_cert_to_DER_cert(tls_cert.read_text(encoding='ascii'))).digest()
    id_key, identity = make_ed_key(directory, 'identity')
    sig_key, signing = make_ed_key(directory, 'signing')
    now = int(time.time()) // 3600
    data = directory / 'signed.bin'
    cert4 = tor_ed_certificate(4, now + 2, signing, identity, id_key, data)
    cert5 = tor_ed_certificate(5, now + 2, leaf_hash, signing, sig_key, data)
    certs = b'\x02' + struct.pack('!BH', 4, len(cert4)) + cert4 + struct.pack('!BH', 5, len(cert5)) + cert5
    relays = [Relay(directory, 0, identity, port)]
    for index in (1, 2):
        _, relay_id = make_ed_key(directory, f'identity-{index}')
        relays.append(Relay(directory, index, relay_id, 9001 + index))
    route = directory / 'TORPATH.BIN'
    route.write_bytes(encode([relay.record for relay in relays]))
    image = directory / 'circuit.img'
    subprocess.run([sys.executable, 'tools/mkfat12.py', str(image), str(build / 'boot.bin'),
                    str(build / 'kernel.bin'), str(route)], check=True)
    return image, context, certs, relays


def run_case(args, directory, case):
    capture = args.capture if case == 'verified' else args.capture.with_stem(f'{args.capture.stem}-{case}')
    with socket.create_server(('127.0.0.1', 0)) as server:
        server.settimeout(20)
        image, context, certs, relays = build_fixture(directory, server.getsockname()[1], args.build)
        with Qemu(args.qemu, image, capture, cpu='max') as guest:
            guest.boot_shell()
            guest.type_line('torstart')
            peer, _ = server.accept()
            with peer:
                peer.settimeout(60)
                tls, incoming, outgoing, flight = handshake_flight(peer, context)
                peer.sendall(flight)
                drive_tls(peer, incoming, tls.do_handshake)
                assert read_exact(peer, incoming, tls, len(CLIENT_VERSIONS)) == CLIENT_VERSIONS

                def send(data):
                    tls.write(data)
                    peer.sendall(outgoing.read())

                def cell():
                    return read_exact(peer, incoming, tls, 514)

                send(SERVER_VERSIONS + var_cell(129, certs) + var_cell(130, bytes(34))
                     + fixed_cell(8, bytes(4) + ADDR + b'\x01' + ADDR))
                assert cell() == fixed_cell(8, bytes(4) + ADDR + b'\0')
                create = cell()
                circuit, command, handshake_type, length = struct.unpack('!IBHH', create[:9])
                assert circuit & 0x80000000 and (command, handshake_type, length) == (10, 2, 84)
                response, hop = relays[0].derive(create[9:93])
                if case == 'bad-auth':
                    response = response[:-1] + bytes((response[-1] ^ 1,))
                send(pack_cell(circuit, 11, struct.pack('!H', len(response)) + response))
                if case == 'bad-auth':
                    guest.wait_screen('Tor circuit setup failed', timeout=60)
                    return
                hops = [hop]
                for relay in relays[1:]:
                    cmd, stream, body = unpack_relay(cell(), circuit, hops, 9)
                    assert (cmd, stream) == (14, 0)
                    response, next_hop = extend_verification(relay, body)
                    send(pack_relay(circuit, hops, 15, 0, struct.pack('!H', len(response)) + response))
                    hops.append(next_hop)
                guest.wait_screen('Tor circuit established, hops=3', timeout=60)
                guest.type_line('torstop')
                guest.wait_screen('Tor channel closed')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--qemu', default='qemu-system-i386')
    parser.add_argument('--build', type=Path, default=Path('build'))
    parser.add_argument('--capture', type=Path, default=Path('build/tor-circuit.pcap'))
    args = parser.parse_args()
    args.capture.parent.mkdir(parents=True, exist_ok=True)
    for case in ('verified', 'bad-auth'):
        with tempfile.TemporaryDirectory() as temp:
            run_case(args, Path(temp), case)
    print(f'GhostOS QEMU native three-hop circuit and ntor AUTH rejection passed ({args.capture})')


if __name__ == '__main__':
    main()
