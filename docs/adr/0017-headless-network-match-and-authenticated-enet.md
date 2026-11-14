# ADR 0017: authenticated ENet and the headless match regression slice

Date: 2026-11-14. Status: superseded in part by ADR 0018. The transport,
the AEAD record layer, the network simulator and the decision to impair UDP
below ENet stand. The ground-plane match, the shared-key identity, the
fixed-struct snapshot codec and the 2D hitbox history are replaced.

ENet is private behind `INetTransport`, pinned to 1.3.18 at
[2662c0d](https://github.com/lsalzman/enet/tree/2662c0de09e36f2a2030ccc2c528a3e4c9e8138a)
(MIT). OpenSSL 3 is a platform dependency (Apache-2.0) providing the random,
HMAC-SHA256 and ChaCha20-Poly1305 primitives. Its patch version follows the OS
security updates; it is not fetched or bundled by CPM. This is an explicit
exception to D-08's fetched-dependency pinning policy. Installed consumers resolve
OpenSSL::Crypto, including headless consumers.

Transport reliability and authentication are separate. ENet reliable ordered
messages carry handshake and RPC traffic; snapshots and inputs are sequenced
unreliable messages. Every application message after authentication is AEAD
protected. PSK challenge proofs authenticate fresh X25519 public keys. The ephemeral
shared secret and transcript derive separate keys per direction. Per-channel nonce counters and receive replay windows avoid
cross-channel interference. Keys must be provisioned out of band. PSK identity still trusts every provisioned key holder as an authenticator;
active on-path impersonation by a current key holder requires a per-client
identity/pinned-server design. This is not a finished public matchmaking
security design.

Use the same fixed-step player simulation for authority and prediction. Start
with a bounded ground-plane match to exercise real network state, not standalone
codec tests. Reflection drives the quantized player snapshot fields; acknowledged
snapshots alone select delta baselines. Visibility removes occluded players from
the outgoing world, including explicit removal from old baselines. This must be
extended to the actual 3D physics/animation world before Capstone A is complete.

All tests and soak infrastructure operate headless. The UDP proxy impairs the
wire below ENet; simulating loss after ENet would silently lose reliable RPCs
without testing ENet retransmission. Deterministic demo playback checks a hash
after each simulation tick. Long-run evidence is distinguished from short smoke
runs; no task or milestone is marked fully verified merely because infrastructure
exists.

Verification found three null-pointer member offset calculations in upstream
ENet protocol.c. A generated build copy replaces just those expressions with
standard `offsetof` and includes `<stddef.h>`; the pinned source cache is never
modified. This fixes a real Clang UBSan failure on the first received packet,
without suppressing the sanitizer for transport code. The raw ENet fuzz harness
includes that same generated protocol source with deterministic send/receive I/O.
