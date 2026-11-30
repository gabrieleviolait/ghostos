#!/usr/bin/env python3
"""Package three explicitly trusted Tor relay descriptors for GhostOS."""

import argparse
import ipaddress
import json
import struct
from pathlib import Path


def key(record, name, size):
    value = bytes.fromhex(record[name])
    if len(value) != size or not any(value):
        raise ValueError(f'{name} must contain {size} nonzero key bytes')
    return value


def encode(records):
    if not isinstance(records, list) or len(records) != 3:
        raise ValueError('supply exactly three relays in guard, middle, exit order')
    keys = [set(), set(), set(), set()]
    path = bytearray(b'GTP1' + struct.pack('<I', 3))
    for record in records:
        address = ipaddress.IPv4Address(record['ipv4'])
        if address.is_unspecified or address.is_multicast or address.is_reserved or address.packed[0] == 0:
            raise ValueError(f'invalid relay IPv4 address {address}')
        port = record['orport']
        if type(port) is not int or not 1 <= port <= 65535:
            raise ValueError('orport must be an integer from 1 to 65535')
        rsa = key(record, 'rsa_id', 20)
        onion = key(record, 'ntor', 32)
        ed = key(record, 'ed25519', 32)
        for seen, value in zip(keys, (address, rsa, onion, ed)):
            if value in seen:
                raise ValueError('relay identities, onion keys and addresses must be distinct')
            seen.add(value)
        path.extend(address.packed + struct.pack('!H', port) + rsa + onion + ed)
    return path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    if args.output.name.upper() != 'TORPATH.BIN':
        parser.error('the image file must be named TORPATH.BIN')
    try:
        route = encode(json.loads(args.source.read_text(encoding='utf-8')))
    except (KeyError, TypeError, ValueError) as error:
        parser.error(str(error))
    args.output.write_bytes(route)


if __name__ == '__main__':
    main()
