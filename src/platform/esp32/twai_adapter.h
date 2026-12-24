#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "agent/ports/can_events.h"
#include "agent/ports/can_port.h"
#include "can_hub_agent.h"

/*
 * The on-chip CAN controllers behind CanPort, one per bus. Interrupts only copy
 * frames into the queue of their bus; Drain hands them to the core from the
 * agent task. A frame the controller has finished sending is queued the same
 * way: that is the echo SocketCAN gives the Linux agent.
 */
bool TwaiAdapter_Open(const CanHubAgentBus *buses, uint8_t bus_count);
CanPort *TwaiAdapter_Port(void);
uint16_t TwaiAdapter_FdInterfaces(void);
void TwaiAdapter_Drain(const CanEvents *events);
uint32_t TwaiAdapter_FramesDropped(void);
