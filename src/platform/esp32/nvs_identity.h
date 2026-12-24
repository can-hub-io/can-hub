#pragma once

#include <stdbool.h>

#include "platform/linux/shared/tls_defaults.h"

/*
 * The agent's ED25519 identity in NVS: minted on the first start, the same one
 * from then on. A stored identity that cannot be read is an error, never a
 * reason to mint another: the hub would refuse it as an impostor.
 */
bool NvsIdentity_LoadOrCreate(const char *common_name, TlsIdentityDer *identity);
