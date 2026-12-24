# can-hub-agent — the device daemon

Runs next to the CAN hardware, dials out to the hub (NAT-friendly — no
inbound port on the device) and exports local SocketCAN interfaces.

```
can-hub-agent --connect quic://<host>:<port>|tls://<host>:<port>|tcp://<host>:<port>
              --name <agent-name> [--state-dir <path>]
              [--hub-fingerprint <hex>] [--pace-rate <bps>]
              [--log-level error|warn|info|debug] <can-if> [...]
can-hub-agent --show-identity [--state-dir <path>]
```

`--name` is the namespace the interfaces are published under
(`truck42/can0`); names must be unique per hub. Up to 16 interfaces per
agent.

## What it does

- Captures every frame on the exported buses, stamped with the time the kernel
  received it, and ships it to the hub; injects frames the hub forwards from
  authorized clients.
- Sends the frames of a bus only while something needs them: a client that has
  it open, or a bridge or group that takes frames from it. With nobody
  listening it only reports how many frames it saw, once a second.
- Injected frames are confirmed by their **bus echo**: subscribers see an
  injection only once it actually reached the wire, in real bus order. If
  the TX fails, nobody is lied to.
- Reports each bus's bit rate (and whether it carries CAN FD), so the hub
  paces what it sends to the device to what the bus can drain. A vcan has no
  bit timing: `--pace-rate <bps>` sets the rate to pace to.
- Runs [transactions](transaction-scripts.md): request/response sequences a
  client hands over, executed at the bus so each exchange costs a bus round
  trip instead of a network one, ISO-TP segmentation included.
- Reconnects forever on its own backoff. Authorizing or fixing the hub side
  while the agent is retrying is enough — no restart needed.

## Identity and pinning

On the encrypted transports the agent has a stable ED25519 identity
(`agent.crt`/`agent.key` in the state dir), generated on first start. It
pins the hub's fingerprint on first contact (`known_hubs`) and refuses a hub
whose fingerprint changed.

An agent trusts **one hub**. Dialing that hub under another address (its IP
instead of its name, a new DNS name) is accepted and the address is recorded
on the same pin. A different fingerprint under a new address is refused once
any hub is pinned: to move the agent to another hub, pass `--hub-fingerprint`
or remove `known_hubs`.

`--hub-fingerprint <hex>` (the hub's `can-hub --show-identity`) skips first
contact altogether: the agent accepts that hub and no other, and `known_hubs`
is not used. In the Debian package, put it in `AGENT_ARGS`.

`--show-identity` prints the agent's fingerprint for the hub allowlist —
public, safe to share; the private key never leaves the device. Use the same
`--state-dir` the agent runs with.

Registration rejections the agent logs:

- *agent name pinned to a different fingerprint* — the hub knows this name
  under another identity. Re-keyed device? Take its new fingerprint with
  `can-hub-agent --show-identity` and run
  `can-hub-cli pins replace <name> <fingerprint>` on the hub.
- *unknown agent* — the hub runs `--require-known-peers` and this
  fingerprint is not enrolled. See
  [security](security.md#locking-down-agents-and-clients).
- *name/interface collision or hub registry full*.

## Running as a service

The Debian package installs `can-hub-agent.service`, configured through
`/etc/can-hub/agent.conf` (`HUB_URL`, `INTERFACES`, optional `AGENT_NAME` —
defaults to the machine hostname under systemd; the bare binary always
requires `--name`). State lives in `/var/lib/can-hub-agent`.

```sh
sudo editor /etc/can-hub/agent.conf
sudo systemctl enable --now can-hub-agent
```

### Capabilities

The unit grants `CAP_NET_RAW` (raw SocketCAN sockets) and `CAP_NET_ADMIN`
(remote interface reconfiguration — `can-hub-cli interface set <agent>/<iface> ...`,
`interface up|down`, `can-hub-client configure` — applied on the device over
rtnetlink, hence `AF_NETLINK` in the address-family allowlist). If you never
reconfigure interfaces remotely, drop `CAP_NET_ADMIN` with a drop-in (the
empty assignments reset the sets, which systemd otherwise merges):

```ini
# /etc/systemd/system/can-hub-agent.service.d/no-netadmin.conf
[Service]
CapabilityBoundingSet=
CapabilityBoundingSet=CAP_NET_RAW
AmbientCapabilities=
AmbientCapabilities=CAP_NET_RAW
```

## No hardware? vcan

```sh
sudo ip link add dev vcan0 type vcan && sudo ip link set up vcan0
can-hub-agent --connect tcp://127.0.0.1:7228 --name demo vcan0
```

Anything `cansend`/`candump` does on `vcan0` flows through the hub.

## Portability

The agent core is freestanding C11 — no POSIX, heap or syscalls — and
compiles for microcontrollers as-is; only the transport and CAN adapters are
platform code. See [design](design.md) for the port architecture.

## Logging

On a healthy start the agent prints `connecting to …`, then `connected to
hub`, then `registered as <name>: <iface>=ch<channel> …` so you can see the
buses went live. Rejections print the reason (unknown agent, identity
mismatch, name/interface collision) and drops print `connection lost,
reconnecting in <n>s`. Diagnostics go to stderr at four levels — `error`,
`warn`, `info`, `debug`; set the verbosity with `--log-level <level>` (default
`info`) or the `CAN_HUB_LOG` environment variable, the flag wins. Under systemd
the lines carry a syslog priority prefix for `journalctl -p`.

`the kernel is dropping QUIC packets` means the hub sends faster than the agent
reads and the UDP receive buffer is full. The line says how to raise the limit;
see [UDP receive buffer](hub.md#udp-receive-buffer).
