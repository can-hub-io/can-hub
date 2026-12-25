# Security model

What identifies a peer, who trusts whom, and how to lock both sides down.
Defaults are zero-config and TOFU; everything here tightens them.

## Identity is the TLS fingerprint

On the encrypted transports (quic, tls) every party — hub, agent, client —
has a self-signed ED25519 certificate, auto-generated under its state dir on
first start (or provisioned via `--cert`/`--key` on the hub). The SHA-256
fingerprint of that certificate **is** the identity: it is never sent inside
messages, the connection itself is authenticated. Both encrypted listeners
require client certificates (mTLS).

| Who verifies whom | Mechanism |
|---|---|
| agent → hub | pins the hub fingerprint on first contact (`known_hubs`); a changed hub fingerprint refuses the handshake; trusts one hub, so a new fingerprint under a new address is refused too; `--hub-fingerprint` replaces first contact |
| client → hub | same TOFU pin store, written on first `tls://`/`quic://` dial; may pin several hubs; `--hub-fingerprint` as on the agent |
| hub → agent | requires a client certificate; pins `agent_name → fingerprint` at first REGISTER (`hub.db`); a known name with a new fingerprint is rejected |
| hub → client | requires a client certificate; the fingerprint is the ACL subject |

One pin covers both `quic://` and `tls://` on the same host:port — the
listeners share the certificate.

## Pinning the hub

TOFU is a convenience: the first connection is trusted blindly, and an
attacker on the path at that moment becomes "the hub". The guarantee is to
give the fingerprint up front:

```sh
can-hub --show-identity                                  # on the hub
can-hub-agent --hub-fingerprint <hex> --connect quic://hub.example.com:7227 ...
can-hub-client --hub-fingerprint <hex> --connect quic://hub.example.com:7227 list
```

With `--hub-fingerprint` the agent or client accepts that hub and no other and
never reads or writes `known_hubs`. libcanhub (`hub_fingerprint`) and
python-can-hub (`hub_fingerprint=`) take the same.

Without it, `known_hubs` holds one line per hub, listing every address it was
reached under:

```
hub.example.com:7227,203.0.113.5:7227 ab12cd34...
```

Addresses are compared lowercased and without a trailing dot. A hub that
presents a pinned fingerprint under a new address is the same hub: the address
is added to its line, and no new first contact happens. A new fingerprint
under a new address is a new hub: the client pins it, while the agent, which
serves one hub, refuses it once any hub is pinned.

## What the handshake negotiates

TLS 1.3 only, ALPN `canhub/0`, ED25519 signatures, X25519 key exchange with
secp256r1 as the fallback.

AES is offered only where the CPU implements it in hardware:

| CPU | Offered, most preferred first |
|---|---|
| x86-64 with AES-NI | `TLS_AES_128_GCM_SHA256`, `TLS_AES_256_GCM_SHA384`, `TLS_CHACHA20_POLY1305_SHA256` |
| ARM with the ARMv8 crypto extensions, 64- or 32-bit | the same three |
| everything else | `TLS_CHACHA20_POLY1305_SHA256` |

Detection is at runtime, so one binary per architecture covers both cases: a
Raspberry Pi 5 offers AES, a Pi 4 offers ChaCha20.

The software AES fallback is a constant-time implementation around 600x slower
than the ChaCha20 path. A TLS 1.3 server picks from what the client offered, so
a build that never offers AES cannot be pushed onto it. There is no wire
signalling and no knob; mixed fleets work because ChaCha20 is always offered.

Interop is unaffected: an OpenSSL peer negotiates AES-GCM against a build that
offers it and ChaCha20-Poly1305 against one that does not, both RFC 8446 suites.

**QUIC Initial packets are the exception.** RFC 9001 fixes AES-128-GCM for them
whatever the connection later negotiates, so a hub with no hardware AES pays the
software cost on every connection attempt, including from peers it has never
heard of — one core saturates at roughly 250 attempts per second. Once QUIC
handshakes pile up the hub validates addresses with a Retry before decrypting
anything (see below), but on such a machine `tls://` remains the cheaper choice
for an internet-facing hub.

## Connections that never finish the handshake

A peer holds a slot from its first packet, before it has proven anything, so
the hub bounds that phase on every transport:

- **One host, four at a time.** A source address may have at most four
  connections mid-handshake on each encrypted listener, and four peers awaiting
  HELLO hub-wide. Further attempts are refused until one completes or expires.
- **Handshakes have their own room.** Each encrypted listener holds 64
  handshakes in flight on top of the 512 peers the hub admits, so a full hub
  still has room to hear who is connecting. Peers awaiting HELLO may fill at
  most half of the hub's table.
- **Stalled handshakes expire.** TLS and QUIC handshakes are dropped after
  10 s, and a peer that has not sent HELLO after 5 s.
- **QUIC Retry under pressure.** With eight or more QUIC handshakes in flight,
  an Initial without a valid Retry token gets a Retry instead of a slot, so a
  spoofed source never gets a slot or a TLS session. Below that the hub answers
  directly and connecting costs no extra round trip.
- **The QUIC peer address is the validated path.** The hub sends to the address
  ngtcp2 has validated for the connection, not to the source of whichever packet
  arrived last, so a rewritten source address cannot redirect a live session.
- **QUIC Stateless Reset after a crash.** A hub that comes back without its
  connections answers their packets with a Stateless Reset (RFC 9000 §10.3), so
  agents and clients reconnect at once instead of waiting for the idle timeout.
  The reset carries a token derived from the hub's private key and the listening
  address, which only the two ends of the connection know. It is always smaller
  than the packet it answers, an Initial never gets one, and each listener sends
  at most 1000 per second.

These bounds only cover the phase before HELLO. In TOFU mode a peer that
completes the handshake with a self-signed certificate and says HELLO holds its
slot like any other: a connection that finished the handshake is not a trusted
one. With `--require-known-peers` an unknown client is turned away at HELLO and
an unknown agent at REGISTER.

## Known peers displace unknown ones

When the table is full, a known peer still gets in: the hub closes an unknown
one to make room, with a `HUB_FULL` error that says so. An unknown peer arriving
at a full table is turned away.

Only an admin act makes a peer known. In TOFU mode anyone can be pinned on
first contact by registering a new agent name, so such a pin proves nothing.

- **Known** is a local peer, a plaintext peer (network-trusted, see below), a
  fingerprint the admin enrolled with `can-hub-cli pins add`, or a fingerprint
  an ACL rule names.
- **Displaced first** is a peer that has not finished HELLO, or an agent that
  has not registered. Then an unknown client with no open channel, then one
  with open channels, and last an agent pinned on first contact. Within each
  group, the most recently connected goes first.
- **Never displaced:** enrolled agents, clients an ACL names, local and
  plaintext peers.

The same rule guards the interface catalogue, which holds 256 interfaces (an
agent declares up to 16). An enrolled agent that does not fit closes agents
pinned on first contact, newest first, until it does.

First contact can pin at most 1024 agents. Past that, a new agent is turned
away at REGISTER and listed in `can-hub-cli pending`. Enroll it with `pins add`,
or free room with `pins delete`. Enrolled pins have no limit.

In a TOFU-only hub nobody is enrolled, so these rules have nobody to favour.
On an exposed hub, enroll the agents you rely on, or run `--require-known-peers`.

Pins that existed before this rule (schema version 6) count as enrolled.
`pins add` on a name already pinned on first contact, with the same
fingerprint, enrolls it. A re-keyed agent is turned away as a fingerprint
mismatch; `pins replace <name> <fingerprint>` swaps its pin in one step, so
the name is never left open for the first agent to claim it. In TOFU mode
legitimate and hostile clients look alike, so add an ACL rule for a client that
must keep its slot. An enrollment or rule added while the peer is connected
counts from its next connection.

## Plaintext transports are network-trusted

Plain `tcp://` and the unix socket carry no identity: no pinning, no
allowlist, no ACLs — peers there are trusted with full read, write and
interface configuration, and can register under any agent name.

- Plain tcp binds 127.0.0.1 by default. Expose it
  (`--listen tcp://0.0.0.0:7228`) only on a trusted network or VPN; the hub
  warns at startup whenever plain tcp binds anything but a loopback address,
  with or without `--require-known-peers`.
- The unix socket's access control is its filesystem permissions; it is also
  the only place the admin role is accepted (an admin HELLO over TCP or QUIC
  is disconnected).

## Locking down agents and clients

Default is TOFU: the first agent to claim a name pins it, and any client
connects. To accept only peers you authorized, run the hub with
`--require-known-peers`. It covers both roles at once:

| Role | Known when |
|---|---|
| agent | its name is pinned to its fingerprint (`can-hub-cli pins add`) |
| client | at least one ACL rule names its fingerprint, at any level, `none` included (`can-hub-cli acl add <fp> …`) |

A `*` rule does not make a client known. Agents enroll `authorized_keys`-style:

```sh
# on the device — public, safe to share; the private key never leaves it
can-hub-agent --show-identity
9abfc913fddfe9bad4cab50ba024210d81dba02140103d5019923b29adf818e1

# on the hub host
can-hub-cli pins add truck42 9abfc913fddfe9bad4cab50ba024210d81dba02140103d5019923b29adf818e1
```

An unknown fingerprint is rejected with **no server state created**
(flood-proof, unlike an approval queue). The agent keeps retrying on its
backoff, so authorizing it while it retries is enough. For a re-keyed device,
`can-hub-cli pins replace <name> <fingerprint>` swaps the pin in one step;
`pins delete` would leave the name open to the first agent that claims it.

A client is enrolled the same way: `can-hub-client --show-identity` on its
side, `can-hub-cli acl add <fingerprint> <agent>/<iface> r` on the hub. An
unknown client is disconnected right after its HELLO with
`client fingerprint not in the hub allowlist`.

The allowlist applies to quic/tls only — plain tcp carries no fingerprint
and bypasses it (see above).

### Enrolling what knocked

Rather than fetching a fingerprint from the device, let it try and authorize
what the hub turned away:

```sh
can-hub-cli pending
role     name        origin             reason               attempts last-seen fingerprint
agent    truck42     203.0.113.5:40000  not-allowed          12       8s        9abfc913…
client   laptop      198.51.100.7:51234 not-allowed          3        1m0s      51c2…
```

The web console shows the same list under **Pending**, with Authorize (agent)
and Grant (client) buttons. Agents whose name is pinned to another
fingerprint are listed too, in TOFU mode as well: a re-keyed device, or an
impostor, which the list cannot tell apart. Check the fingerprint with the
device before you trust it.

The list holds the last 16 identities, in memory, one per fingerprint and
role; it never touches the database and costs nothing per rejection beyond
the handshake the peer already paid for. A flood of fresh certificates evicts
other one-shot entries first, not a device that keeps retrying.

## Client ACLs

Defaults: any client may read every interface, none may inject. Grants
override that per client and per interface:

```sh
can-hub-client --show-identity                # the subject fingerprint

can-hub-cli acl add '*' '*/*' rw              # everyone read+write everywhere
can-hub-cli acl add <fp> 'truck42/*' r        # this client: truck42 read-only
can-hub-cli acl add <fp> truck42/can1 rwa     # ...and may reconfigure can1
can-hub-cli acl add <fp> truck42/can0 none    # ...except can0, fully denied
can-hub-cli acl delete <fp> truck42/can0
can-hub-cli acl
```

- Subject: a client fingerprint or `*`. Object: `agent/iface` with `*` on
  either side. Level: `none` (no read, no write), `r`, `rw`, or `rwa`, which
  adds reconfiguring the interface (bit rate, modes, link): that disrupts
  every client on the bus, so it is a separate grant.
- Resolution is most-specific-wins with the subject dominating: a rule
  naming the fingerprint always beats a `*` rule; within the same subject
  rank the narrower object wins (`agent/can0` > `agent/*` > `*/*`). No
  matching rule → read yes, write no.
- Enforcement is at OPEN (read/write denied up front) **and** at the frame
  boundary: an injected frame on a non-writable channel is dropped even if
  the client lied at OPEN.
- Clients on plaintext transports carry no fingerprint and always get full
  access — ACLs only bind on tls/quic.

## Scope

Pre-1.0: the wire protocol is version 0 and unfrozen
([protocol](protocol.md)). can-hub is designed for telemetry, diagnostics
and bus replication — explicitly **not** for control loops over the WAN.
