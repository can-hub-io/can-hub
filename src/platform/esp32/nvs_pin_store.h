#pragma once

#include <stdbool.h>

/*
 * PinStore over NVS, for the pinned server verifier. The agent serves one hub,
 * so there is one fingerprint and no file: paths and keys are ignored, and that
 * hub is trusted under any address.
 */
#define NVS_PIN_STORE_PATH "nvs"

bool NvsPinStore_Forget(void);
