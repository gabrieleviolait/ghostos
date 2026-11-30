# Native Tor: remaining implementation milestones

The target remains a standalone x86 GhostOS guest with a native Tor client,
not a SOCKS proxy or daemon running on the host. An operational browser is
not claimed yet.

## Verified in QEMU

- Hardware random bytes for network ClientHello and X25519 private scalar.
- Only offer ChaCha20-Poly1305 (the implemented cipher).
- Preserve the exact complete ServerHello handshake message; exclude TLS
  record headers from transcript hashing.
- Reject an all-zero X25519 result.
- TLS reads complete records from the ordered TCP stream, including protected
  records up to the TLS 1.3 wire limit. Invalid tags are rejected before
  plaintext is exposed. The server-flight diagnostic reassembles handshake
  messages across record boundaries and verifies the server Finished.
- TLS validates the configured SHA-256 leaf pin and RSA-PSS CertificateVerify,
  sends the encrypted client Finished, and exchanges application records.
- `make test-tls` drives the guest over QMP and uses an OpenSSL loopback server.
  It checks a split ServerHello, a certificate spanning records, a pinned
  HTTPS round trip with `close_notify`, and rejection for an incorrect or
  missing pin or a modified AEAD tag.
- `make test-ntor` exercises the client-side ntor handshake without extensions.
  The guest checks an independent `CREATED2` vector, matches all 92 bytes of
  circuit key material, and rejects an altered AUTH and a low-order peer key.
  The same test checks link 4/5 negotiation and fixed and variable cell framing.
- Assembly test harness: RFC 8439 ciphertext/tag, tamper rejection,
  TLS sequence nonce, padding, truncated record, wrong sequence and bad tag.

Run `make test-tcp test-tls test-ntor test-crypto` on Linux. The three QEMU
targets boot the guest. `test-crypto` executes the kernel Assembly routines in
an i386 ELF harness. The ntor and cell tests use local vectors.

The reserved kernel region is now 224 sectors (BPB 225 reserved sectors); the bootloader relocates to 0x37C00 rather than into the kernel load range. The image builder checks the BPB for layout drift.

## Required before declaring the browser functional

1. Extend GhostNet beyond the tested single connection. The current code
   validates peer addresses, checksums and sequence numbers, retries SYNs and
   unacknowledged data, and exposes a bounded ordered byte stream. It discards
   gaps and requests retransmission with cumulative ACKs. `make test-tcp`
   verifies local HTTP, SYN retries, timeout, RST and passive FIN close in QEMU.
2. Add public Web PKI and hostname validation for HTTPS destinations. The
   pinned TLS client supports one RSA-2048 leaf, an explicit DER fingerprint,
   and ChaCha20-Poly1305. Certificate chains, KeyUpdate, and connection
   resumption remain pending.
3. Authenticate the Tor TLS channel by validating the Ed25519 CERTS chain and
   its binding to the presented TLS certificate. Complete AUTH_CHALLENGE and NETINFO.
4. Validate directory authority signatures, consensus freshness and descriptor
   digests. `TORRELAYS.GHT` contains demonstration entries.
5. Wire the native CREATE2/CREATED2 and ntor code to authenticated channels.
   Add EXTEND2, per-hop encryption and digests, guard/middle/exit path
   selection, and circuit and stream flow control.
6. RELAY_BEGIN/DATA/END; resolve hostnames through Tor, never local DNS;
   validate HTTPS certificates separately from the Tor link.
7. Terminal HTTP client, bounded parser and text renderer; redirects must
   stay on Tor; no direct HTTP or DNS fallback.
8. End-to-end QEMU tests against a controlled Tor network and then the public
   network; confirm no destination traffic escapes the circuit.

Planned terminal UX: `torstart`, `torstatus`, `browse https://example.org`,
`torstop`. These are **planned interfaces**, not commands added by this branch.
The current `torconn` and `torversions` are debug-only.

Protocol references are [Tor cells](https://spec.torproject.org/tor-spec/cell-packet-format.html),
[Tor channel authentication](https://spec.torproject.org/tor-spec/negotiating-channels.html),
[Tor circuit creation and ntor](https://spec.torproject.org/tor-spec/create-created-cells.html),
[RFC 9293 for TCP](https://www.rfc-editor.org/rfc/rfc9293),
[RFC 9846 for TLS 1.3](https://www.rfc-editor.org/rfc/rfc9846.html), and
[RFC 8017 for RSA-PSS](https://www.rfc-editor.org/rfc/rfc8017.html).
