# Native Tor: remaining implementation milestones

The target remains a standalone x86 GhostOS guest with a native Tor client,
not a SOCKS proxy or daemon running on the host. An operational browser is
not claimed yet.

## Current branch

- Hardware random bytes for network ClientHello and X25519 private scalar.
- Only offer ChaCha20-Poly1305 (the implemented cipher).
- Preserve the exact complete ServerHello handshake message; exclude TLS
  record headers from transcript hashing.
- Reject an all-zero X25519 result.
- Bounded authenticated AEAD open and TLS handshake record opening; reject
  modified tags before exposing plaintext. Record limit is 1536 bytes.
- Assembly test harness: RFC 8439 ciphertext/tag, tamper rejection,
  TLS sequence nonce, padding, truncated record, wrong sequence and bad tag.

Build and test on Linux: `make img && make test-crypto`.
The harness directly executes the kernel Assembly routines as a Linux
i386 ELF; it does not boot the OS or contact a real Tor relay.

The reserved kernel region is now 224 sectors (BPB 225 reserved sectors); the bootloader relocates to 0x37C00 rather than into the kernel load range. The image builder checks the BPB for layout drift.

## Required before declaring the browser functional

1. Extend GhostNet beyond the tested single connection. The current code
   validates peer addresses, checksums and sequence numbers, retries SYNs and
   unacknowledged data, and exposes a bounded ordered byte stream. It discards
   gaps and requests retransmission with cumulative ACKs. `make test-tcp`
   verifies local HTTP, SYN retries, timeout, RST and passive FIN close in QEMU.
2. Complete TLS records (up to protocol limits), handshake reassembly,
   certificate/signature verification, Finished and application traffic.
3. Tor TLS channel handshake with VERSIONS, CERTS, AUTH_CHALLENGE and NETINFO;
   verify relay identities, not merely IP addresses.
4. Authenticated directory consensus and descriptors with freshness checks.
5. Native CREATE2/EXTEND2 and verified ntor, per-hop encryption/digests,
   guard/middle/exit path, circuit and stream flow control.
6. RELAY_BEGIN/DATA/END; resolve hostnames through Tor, never local DNS;
   validate HTTPS certificates separately from the Tor link.
7. Terminal HTTP client, bounded parser and text renderer; redirects must
   stay on Tor; no direct HTTP or DNS fallback.
8. End-to-end QEMU tests against a controlled Tor network and then the public
   network; confirm no destination traffic escapes the circuit.

Planned terminal UX: `torstart`, `torstatus`, `browse https://example.org`,
`torstop`. These are **planned interfaces**, not commands added by this branch.
The current `torconn` and `torversions` are debug-only.

References include [the Tor protocol specification](https://spec.torproject.org/tor-spec/),
[RFC 9293 for TCP](https://www.rfc-editor.org/rfc/rfc9293), and
[RFC 9846 for TLS 1.3](https://www.rfc-editor.org/rfc/rfc9846.html).
