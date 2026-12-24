# can-hub agent for ESP32

The can-hub agent as an ESP-IDF component: it exports the chip's CAN
controllers to a hub over QUIC, with the same core, protocol and TLS stack as
the Linux agent. Work in progress (#192): it runs in QEMU, it has not been
tried on a board yet.

| Chip | Buses | |
|---|---|---|
| ESP32-S3 | 1, classic CAN | runs in QEMU |
| ESP32-C5 | 2, classic CAN and CAN FD | builds, never run |

Do not connect a classic controller to a bus that carries CAN FD frames: it
takes them for errors and disturbs the bus.

## Example

Needs ESP-IDF 6.1.1 and a CAN transceiver. Run in `examples/agent`:

```sh
idf.py set-target esp32s3        # or esp32c5
idf.py menuconfig                # hub, CAN pins and bitrates: "can-hub agent example"
                                 # Wi-Fi: "Example Connection Configuration"
idf.py flash monitor
```

The hub is pinned by the SHA-256 fingerprint of its certificate:

```sh
openssl x509 -in /var/lib/can-hub/hub.crt -outform der | sha256sum
```

The agent prints its own fingerprint when it starts. A hub that only takes known
peers needs it: `can-hub-cli pins add <agent> <fingerprint>`.

## In your firmware

Add `components` to `EXTRA_COMPONENT_DIRS`, require `can_hub_agent`, and see
`components/can_hub_agent/include/can_hub_agent.h`. The agent creates no task: it
runs in the one that calls it, on the core and with the priority you choose. Give
that task 32 KB of stack (21 KB used in QEMU).

Buffer sizes are in menuconfig, under "can-hub agent buffers". They bound long
transfers over a slow network, not the delay of single frames.

The agent waits on lwIP's `select`, which is as fine as the FreeRTOS tick: set
`CONFIG_FREERTOS_HZ=1000`.

## Configuring a bus

`can-hub-cli interface set esp32/can0 bitrate 250000` and clients with an `rwa`
grant work as with a Linux agent. What this one takes: bitrate and sample point of
both phases, `fd`, `listen-only`, `loopback`, `one-shot`, `restart-ms` and the
link. It refuses raw bit timing, `triple-sampling`, `berr-reporting`,
`txqueuelen` and `termination`.

- The change lasts until the chip restarts, which goes back to the firmware's.
- Frames still waiting to be sent are lost.
- The bitrate shown is the one the clock can make; the sample point, the one asked
  for.

After a bus-off the bus restarts by itself in 100 ms; `restart-ms` changes that, and
0 leaves it off until the link is set up again.

## Missing

- Clock synchronisation: timestamps count from 1970 unless your firmware sets it
- The lookup of a hub given by name blocks the agent's task

## QEMU

`sdkconfig.qemu` swaps the network for QEMU's emulated Ethernet (S3 only):

```sh
idf.py -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.qemu" build
```

QEMU's CAN controller joins a SocketCAN interface with
`-object can-bus,id=canbus0 -object can-host-socketcan,id=h0,if=vcan0,canbus=canbus0
-global driver=esp32s3.twai,property=canbus,value=canbus0`.
