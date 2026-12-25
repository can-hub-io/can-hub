#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "settings.h"

/*
 * The web page that asks for the settings. It answers any address, which is
 * what makes a phone open it on joining the network.
 */
typedef struct {
    const Settings *settings;
    const char *agent_fingerprint;
    const char (*networks)[SETTINGS_SSID_SIZE];
    uint8_t network_count;
    bool asks_for_wifi;
    bool (*save)(const Settings *settings);
} SetupPageConfig;

bool SetupPage_Serve(const SetupPageConfig *config);
bool SetupPage_IsDone(void);
