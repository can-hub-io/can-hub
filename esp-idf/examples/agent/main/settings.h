#pragma once

#include <stdbool.h>

/*
 * What a board needs to reach its hub. It comes from menuconfig until the setup
 * page saves something else in NVS, and again if a firmware with other
 * menuconfig values is flashed.
 */

#define SETTINGS_SSID_SIZE 33
#define SETTINGS_PASSWORD_SIZE 64
#define SETTINGS_HOST_SIZE 128
#define SETTINGS_PORT_SIZE 6
#define SETTINGS_FINGERPRINT_SIZE 65
#define SETTINGS_NAME_SIZE 64

typedef struct {
    char wifi_ssid[SETTINGS_SSID_SIZE];
    char wifi_password[SETTINGS_PASSWORD_SIZE];
    char hub_host[SETTINGS_HOST_SIZE];
    char hub_port[SETTINGS_PORT_SIZE];
    char hub_fingerprint[SETTINGS_FINGERPRINT_SIZE];
    char agent_name[SETTINGS_NAME_SIZE];
} Settings;

void Settings_Load(const Settings *firmware, Settings *settings);
bool Settings_Save(const Settings *firmware, const Settings *settings);
bool Settings_AreComplete(const Settings *self, bool needs_wifi);

/*
 * The settings with what a submitted form changes. Returns what is wrong with
 * it, NULL when nothing is. A Wi-Fi password left empty keeps the current one,
 * unless the network changes.
 */
const char *Settings_ApplyForm(Settings *self, const char *form, bool needs_wifi);

/* A request for the setup page that outlives one restart. */
bool Settings_RequestSetup(void);
bool Settings_TakeSetupRequest(void);
