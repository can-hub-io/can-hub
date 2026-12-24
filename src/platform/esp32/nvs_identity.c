#include "platform/esp32/nvs_identity.h"

#include <nvs.h>

#include "platform/linux/shared/log.h"
#include "platform/linux/shared/tls_identity_backend.h"

#define NVS_NAMESPACE "can_hub"
#define CERTIFICATE_ENTRY "agent.crt"
#define KEY_ENTRY "agent.key"

static uint8_t certificate[TLS_IDENTITY_BACKEND_DER_MAX];
static uint8_t key[TLS_IDENTITY_BACKEND_DER_MAX];

static esp_err_t load(nvs_handle_t storage, TlsIdentityDer *identity);
static bool create(nvs_handle_t storage, const char *common_name, TlsIdentityDer *identity);

/* ---------- public ---------- */

bool NvsIdentity_LoadOrCreate(const char *common_name, TlsIdentityDer *identity)
{
    nvs_handle_t storage;
    esp_err_t result;
    bool ready = false;

    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &storage) != ESP_OK) {
        LOG_ERROR("could not open the NVS storage: call nvs_flash_init() first");
        return false;
    }

    identity->certificate = certificate;
    identity->key = key;
    result = load(storage, identity);
    if (result == ESP_OK) {
        ready = true;
    } else if (result == ESP_ERR_NVS_NOT_FOUND) {
        ready = create(storage, common_name, identity);
    } else {
        LOG_ERROR("could not read the agent identity: %s", esp_err_to_name(result));
    }
    nvs_close(storage);

    return ready;
}

/* ---------- private ---------- */

static esp_err_t load(nvs_handle_t storage, TlsIdentityDer *identity)
{
    esp_err_t result;

    identity->key_size = sizeof(key);
    result = nvs_get_blob(storage, KEY_ENTRY, key, &identity->key_size);
    if (result != ESP_OK) {
        return result;
    }

    identity->certificate_size = sizeof(certificate);
    return nvs_get_blob(storage, CERTIFICATE_ENTRY, certificate, &identity->certificate_size);
}

static bool create(nvs_handle_t storage, const char *common_name, TlsIdentityDer *identity)
{
    bool minted = TlsIdentityBackend_GenerateDer(
        common_name,
        certificate,
        sizeof(certificate),
        &identity->certificate_size,
        key,
        sizeof(key),
        &identity->key_size
    );

    if (!minted) {
        LOG_ERROR("could not create the agent identity");
        return false;
    }
    if (nvs_set_blob(storage, CERTIFICATE_ENTRY, certificate, identity->certificate_size) != ESP_OK
        || nvs_set_blob(storage, KEY_ENTRY, key, identity->key_size) != ESP_OK
        || nvs_commit(storage) != ESP_OK) {
        LOG_ERROR("could not store the agent identity");
        return false;
    }

    return true;
}
