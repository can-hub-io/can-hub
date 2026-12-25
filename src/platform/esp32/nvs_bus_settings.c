#include "platform/esp32/nvs_bus_settings.h"

#include <string.h>

#include <nvs.h>

#define NVS_NAMESPACE "can_hub_buses"
#define RECORD_LAYOUT 1

/* NVS keys hold 15 characters, exactly what an interface name does. */
_Static_assert(REGISTER_INTERFACE_NAME_SIZE <= NVS_KEY_NAME_MAX_SIZE, "a bus name must fit in an NVS key");

typedef struct {
    uint32_t layout;
    InterfaceSettings firmware;
    InterfaceSettings configured;
} BusRecord;

/* ---------- public ---------- */

bool NvsBusSettings_Load(const char *bus_name, const InterfaceSettings *firmware, InterfaceSettings *configured)
{
    nvs_handle_t storage;
    BusRecord record;
    size_t record_size = sizeof(record);
    esp_err_t result;

    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &storage) != ESP_OK) {
        return false;
    }
    result = nvs_get_blob(storage, bus_name, &record, &record_size);
    nvs_close(storage);

    if (result != ESP_OK || record_size != sizeof(record) || record.layout != RECORD_LAYOUT) {
        return false;
    }
    if (memcmp(&record.firmware, firmware, sizeof(*firmware)) != 0) {
        return false;
    }
    *configured = record.configured;

    return true;
}

bool NvsBusSettings_Store(const char *bus_name, const InterfaceSettings *firmware, const InterfaceSettings *configured)
{
    nvs_handle_t storage;
    BusRecord record = { .layout = RECORD_LAYOUT, .firmware = *firmware, .configured = *configured };
    bool stored;

    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &storage) != ESP_OK) {
        return false;
    }
    stored = nvs_set_blob(storage, bus_name, &record, sizeof(record)) == ESP_OK && nvs_commit(storage) == ESP_OK;
    nvs_close(storage);

    return stored;
}
