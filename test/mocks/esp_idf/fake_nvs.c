#include "fake_nvs.h"

#include <string.h>

#include "nvs.h"

#define ENTRIES_MAX 8
#define VALUE_MAX 1024

typedef struct {
    char key[NVS_KEY_NAME_MAX_SIZE];
    uint8_t value[VALUE_MAX];
    size_t length;
} Entry;

static Entry entries[ENTRIES_MAX];
static uint8_t entry_count;
static bool fails_reads;
static bool fails_writes;

static Entry *find(const char *key);

/* ---------- public ---------- */

void FakeNvs_Erase(void)
{
    entry_count = 0;
    fails_reads = false;
    fails_writes = false;
}

void FakeNvs_FailReads(bool fail)
{
    fails_reads = fail;
}

void FakeNvs_FailWrites(bool fail)
{
    fails_writes = fail;
}

esp_err_t nvs_open(const char *namespace_name, nvs_open_mode_t mode, nvs_handle_t *handle)
{
    (void)namespace_name;

    if (mode == NVS_READONLY && entry_count == 0) {
        return ESP_ERR_NVS_NOT_FOUND;
    }
    *handle = 1;

    return ESP_OK;
}

esp_err_t nvs_get_blob(nvs_handle_t handle, const char *key, void *value, size_t *length)
{
    const Entry *entry = find(key);

    (void)handle;

    if (entry == NULL) {
        return ESP_ERR_NVS_NOT_FOUND;
    }
    if (fails_reads || *length < entry->length) {
        return ESP_FAIL;
    }
    memcpy(value, entry->value, entry->length);
    *length = entry->length;

    return ESP_OK;
}

esp_err_t nvs_set_blob(nvs_handle_t handle, const char *key, const void *value, size_t length)
{
    Entry *entry = find(key);

    (void)handle;

    if (fails_writes || length > VALUE_MAX || strlen(key) >= NVS_KEY_NAME_MAX_SIZE) {
        return ESP_FAIL;
    }
    if (entry == NULL) {
        if (entry_count == ENTRIES_MAX) {
            return ESP_FAIL;
        }
        entry = &entries[entry_count++];
        strcpy(entry->key, key);
    }
    memcpy(entry->value, value, length);
    entry->length = length;

    return ESP_OK;
}

esp_err_t nvs_erase_key(nvs_handle_t handle, const char *key)
{
    Entry *entry = find(key);

    (void)handle;

    if (entry == NULL) {
        return ESP_ERR_NVS_NOT_FOUND;
    }
    *entry = entries[--entry_count];

    return ESP_OK;
}

esp_err_t nvs_commit(nvs_handle_t handle)
{
    (void)handle;

    return ESP_OK;
}

void nvs_close(nvs_handle_t handle)
{
    (void)handle;
}

const char *esp_err_to_name(esp_err_t code)
{
    return code == ESP_OK ? "ESP_OK" : "ERROR";
}

/* ---------- private ---------- */

static Entry *find(const char *key)
{
    uint8_t i;

    for(i=0; i<entry_count; i++) {
        if (strcmp(entries[i].key, key) == 0) {
            return &entries[i];
        }
    }

    return NULL;
}
