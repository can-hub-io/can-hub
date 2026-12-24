#pragma once

#include <stdbool.h>

#include "protocol/ifconfig_message.h"

/*
 * What a bus is asked to become: the current settings with the requested ones
 * on top. Returns false, with the reason in detail (IFCONFIG_DETAIL_SIZE
 * bytes), when the on-chip controller or its driver has no such setting.
 */
bool TwaiSettings_Merge(
    const InterfaceSettings *current,
    const InterfaceSettings *requested,
    bool supports_fd,
    InterfaceSettings *merged,
    char *detail
);
bool TwaiSettings_HasMode(const InterfaceSettings *self, uint32_t ctrlmode);
