#include "platform/esp32/nvs_pin_store.h"

#include <string.h>

#include <nvs.h>

#include "platform/linux/shared/log.h"
#include "platform/linux/shared/pin_store.h"

#define NVS_NAMESPACE "can_hub"
#define PIN_ENTRY "hub.pin"

static bool readPin(char *fingerprint_hex);
static esp_err_t readEntry(char *fingerprint_hex);

/* ---------- public ---------- */

bool PinStore_Lookup(const char *path, const char *key, char *fingerprint_hex)
{
    (void)path;
    (void)key;

    return readPin(fingerprint_hex);
}

bool PinStore_KnowsFingerprint(const char *path, const char *fingerprint_hex)
{
    char pinned[PIN_STORE_FINGERPRINT_HEX_SIZE];

    (void)path;

    return readPin(pinned) && strcmp(pinned, fingerprint_hex) == 0;
}

bool PinStore_IsEmpty(const char *path)
{
    char pinned[PIN_STORE_FINGERPRINT_HEX_SIZE];

    (void)path;

    return !readPin(pinned);
}

bool PinStore_Pin(const char *path, const char *key, const char *fingerprint_hex)
{
    nvs_handle_t storage;
    bool stored = false;

    (void)path;
    (void)key;

    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &storage) == ESP_OK) {
        stored = nvs_set_blob(storage, PIN_ENTRY, fingerprint_hex, PIN_STORE_FINGERPRINT_HEX_SIZE) == ESP_OK
            && nvs_commit(storage) == ESP_OK;
        nvs_close(storage);
    }
    if (!stored) {
        LOG_ERROR("could not store the fingerprint of the hub, the next start trusts whichever answers");
    }

    return stored;
}

bool NvsPinStore_Forget(void)
{
    nvs_handle_t storage;
    esp_err_t result;

    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &storage) != ESP_OK) {
        return false;
    }
    result = nvs_erase_key(storage, PIN_ENTRY);
    if (result == ESP_OK) {
        result = nvs_commit(storage);
    }
    nvs_close(storage);

    return result == ESP_OK || result == ESP_ERR_NVS_NOT_FOUND;
}

/* ---------- private ---------- */

/*
 * A pin that is there but cannot be read counts as one no hub matches: taking
 * it for a missing one would trust whichever hub answers next.
 */
static bool readPin(char *fingerprint_hex)
{
    esp_err_t result = readEntry(fingerprint_hex);

    if (result == ESP_ERR_NVS_NOT_FOUND) {
        return false;
    }
    if (result != ESP_OK) {
        LOG_ERROR("could not read the fingerprint of the hub: %s", esp_err_to_name(result));
        fingerprint_hex[0] = '\0';
    }

    return true;
}

static esp_err_t readEntry(char *fingerprint_hex)
{
    nvs_handle_t storage;
    size_t size = PIN_STORE_FINGERPRINT_HEX_SIZE;
    esp_err_t result = nvs_open(NVS_NAMESPACE, NVS_READONLY, &storage);

    if (result != ESP_OK) {
        return result;
    }
    result = nvs_get_blob(storage, PIN_ENTRY, fingerprint_hex, &size);
    nvs_close(storage);

    return result;
}
