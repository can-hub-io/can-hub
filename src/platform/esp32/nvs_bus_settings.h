#pragma once

#include <stdbool.h>

#include "protocol/ifconfig_message.h"

/*
 * What the hub configured on each bus, kept in NVS so it outlives a restart.
 * It holds for as long as the firmware declares the bus with the settings it
 * had back then: a firmware built with others starts from its own.
 */
bool NvsBusSettings_Load(const char *bus_name, const InterfaceSettings *firmware, InterfaceSettings *configured);
bool NvsBusSettings_Store(const char *bus_name, const InterfaceSettings *firmware, const InterfaceSettings *configured);
