#!/usr/bin/env python3
"""Run the kernel's ntor handshake vectors on the emulated x86 guest."""

import argparse
from pathlib import Path

from qemu_tcp import Qemu


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--qemu', default='qemu-system-i386')
    parser.add_argument('--image', type=Path, default=Path('build/ghostos.img'))
    args = parser.parse_args()
    capture = args.image.with_name('ntor-test.pcap')
    with Qemu(args.qemu, args.image, capture, restricted=True, cpu='max') as guest:
        guest.boot_shell()
        guest.type_line('ntortest')
        guest.wait_screen('Tor ntor PASS', timeout=45)
        guest.type_line('torcelltest')
        guest.wait_screen('Tor cells PASS')
    print('GhostOS QEMU Tor cell framing, ntor key schedule and AUTH rejection passed')


if __name__ == '__main__':
    main()
