#pragma once

#include <stdbool.h>
#include <stdint.h>

/*
 * Ends the agent task's wait from a CAN interrupt. Clear it before looking at
 * what the interrupts left: signals that arrive meanwhile are kept.
 */
bool Wakeup_Open(void);
int32_t Wakeup_Fd(void);
void Wakeup_SignalFromInterrupt(void);
void Wakeup_Clear(void);
