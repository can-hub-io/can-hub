# can-hub agent for ESP32

The can-hub agent as an ESP-IDF component: it exports the chip's CAN
controllers to a hub over QUIC, with the same core, protocol and TLS stack as
the Linux agent. Experimental (#192): it runs in QEMU, it has not been tried on
a board yet.

| Chip | Buses | |
|---|---|---|
| ESP32-S3 | 1, classic CAN | runs in QEMU |
| ESP32-C5 | 2, classic CAN and CAN FD | builds, never run |

## Wiring

The chip has the CAN controller but not the transceiver, so each bus needs one
with 3.3 V logic, rated for CAN FD if the bus uses it:

| Chip | Transceiver | Example default |
|---|---|---|
| CAN TX GPIO | TXD | GPIO 4 |
| CAN RX GPIO | RXD | GPIO 5 |
| GND | GND | |

CANH and CANL go to the bus, which needs 120 ohms at each of its two ends and
nowhere else.

Do not connect a classic controller to a bus that carries CAN FD frames: it
takes them for errors and disturbs the bus.

## Ready-made firmware

[can-hub.io/esp32](https://can-hub.io/esp32/) has the example built for each chip, with
how to flash and update it. It uses the default pins above; for others, build it as
below. `scripts/build-esp32-firmware.sh esp32s3` makes the same files.

## Example

Needs ESP-IDF 6.1.1 and a CAN transceiver. Run in `examples/agent`:

```sh
idf.py set-target esp32s3        # or esp32c5
idf.py menuconfig                # CAN pins and bitrates: "can-hub agent example"
idf.py flash monitor
```

## Setup

1. A new board opens the Wi-Fi network `can-hub-xxxxxx`. Join it with a phone or a
   laptop: the setup page opens by itself, or at http://192.168.4.1.
2. Choose the Wi-Fi network and give the address of the hub and a name for the agent.
3. Save. The board restarts, connects, and its network goes away.

To change them, hold the BOOT button for 5 seconds and let go. The page closes after
10 minutes if nobody saves. A board that cannot join its Wi-Fi keeps trying and never
opens the page by itself.

The setup network is open and the page is not encrypted: while it is there, anyone
nearby can see the Wi-Fi password being typed or set the board up first. Set a
password for that network in menuconfig if that matters.

The network, the hub and the name can also be set in menuconfig, and then the page
only opens with the button. What the page saves is used until a firmware with other
values is flashed.

Over Ethernet ("Example Connection Configuration") there is no network to choose: the
page is at the board's address, which it prints when it starts.

Like the Linux agent, it trusts the first hub that answers and only that one from
then on. To not depend on that first contact, give the hub's fingerprint under
"Advanced"; `can-hub --show-identity` prints it on the hub.

A hub that lost its identity, or another hub, is refused until the setup page is
saved again. In your firmware, that is `CanHubAgent_ForgetHub()`.

The setup page shows the version of the firmware and the fingerprint of the agent, which also prints it when it
starts. A hub that only takes known peers needs it:
`can-hub-cli pins add <agent> <fingerprint>`.

The private key behind that fingerprint and the Wi-Fi password are stored in NVS, in
the clear unless the firmware turns on NVS or flash encryption: whoever can read the
flash can take them.

## In your firmware

Add `components` to `EXTRA_COMPONENT_DIRS`, require `can_hub_agent`, and see
`components/can_hub_agent/include/can_hub_agent.h`. The agent creates no task: it
runs in the one that calls it, on the core and with the priority you choose. Give
that task 32 KB of stack (21 KB used in QEMU).

Buffer sizes are in menuconfig, under "can-hub agent buffers". They bound long
transfers over a slow network, not the delay of single frames.

The agent waits on lwIP's `select`, which is as fine as the FreeRTOS tick: set
`CONFIG_FREERTOS_HZ=1000`.

Frames are timestamped with the system clock, which is the firmware's to set. The
example does it over NTP; until the first answer, timestamps count from 1970.

## Configuring a bus

`can-hub-cli interface set esp32/can0 bitrate 250000` and clients with an `rwa`
grant work as with a Linux agent. What this one takes: bitrate and sample point of
both phases, `fd`, `listen-only`, `loopback`, `one-shot`, `restart-ms` and the
link. It refuses raw bit timing, `triple-sampling`, `berr-reporting`,
`txqueuelen` and `termination`.

- The change is kept in NVS and survives a restart. Flashing a firmware that declares
  the bus with other settings drops it.
- Frames still waiting to be sent are lost.
- The bitrate shown is the one the clock can make; the sample point, the one asked
  for.

A node with a wrong bitrate disturbs the bus, so the example starts it in
listen-only: it sends and acknowledges nothing. Once frames arrive, the bitrate is
right and `can-hub-cli interface set esp32/can0 listen-only off` lets it send, from
then on. In your firmware, that is `listen_only` in `CanHubAgentBus`.

After a bus-off the bus restarts by itself in 100 ms; `restart-ms` changes that, and
0 leaves it off until the link is set up again.

## Limits

- One agent per chip, with as many buses as the chip has CAN controllers
- One transaction at a time for the whole agent
- QUIC over IPv4 only
- CAN pins are fixed when the firmware is built

## QEMU

`sdkconfig.qemu` swaps the network for QEMU's emulated Ethernet (S3 only):

```sh
idf.py -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.qemu" build
```

QEMU's CAN controller joins a SocketCAN interface with
`-object can-bus,id=canbus0 -object can-host-socketcan,id=h0,if=vcan0,canbus=canbus0
-global driver=esp32s3.twai,property=canbus,value=canbus0`.
