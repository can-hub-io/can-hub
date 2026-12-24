#pragma once

#include <stdbool.h>
#include <stdint.h>

/*
 * Ends the agent task's wait, from an interrupt or another task. Clear it before
 * looking at what they left: signals that arrive meanwhile are kept.
 */
bool Wakeup_Open(void);
int32_t Wakeup_Fd(void);
void Wakeup_Signal(void);
void Wakeup_Clear(void);
