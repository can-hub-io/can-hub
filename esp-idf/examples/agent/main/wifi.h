#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "settings.h"

#define WIFI_NETWORKS_MAX 16

/* Joins a network, retrying for as long as it takes. Returns once it has an address. */
void Wifi_Join(const char *ssid, const char *password);

/*
 * Opens a network for the setup page, without a password when it is empty, and
 * lists the ones in reach, strongest first. Returns how many.
 */
uint8_t Wifi_OpenSetupNetwork(const char *ssid, const char *password, char networks[][SETTINGS_SSID_SIZE]);
