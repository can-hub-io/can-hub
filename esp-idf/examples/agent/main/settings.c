#include "settings.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <nvs.h>

#include "form.h"

#define NVS_NAMESPACE "setup"
#define SETTINGS_ENTRY "settings"
#define REQUEST_ENTRY "requested"
#define RECORD_LAYOUT 1
#define PASSWORD_LENGTH_MIN 8
#define FINGERPRINT_LENGTH (SETTINGS_FINGERPRINT_SIZE - 1)
#define PORT_MAX 65535
#define DECIMAL 10

typedef struct {
    uint32_t layout;
    Settings firmware;
    Settings saved;
} Record;

static const char *applyWifi(Settings *settings, const char *form);
static const char *applyHub(Settings *settings, const char *form);
static const char *applyName(Settings *settings, const char *form);
static bool isPort(const char *text);
static bool normalizeFingerprint(char *fingerprint);
static bool isName(const char *text);
static bool haveSameContent(const Settings *left, const Settings *right);

/* ---------- public ---------- */

void Settings_Load(const Settings *firmware, Settings *settings)
{
    static Record record;
    size_t record_size = sizeof(record);
    nvs_handle_t storage;
    esp_err_t result;

    *settings = *firmware;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &storage) != ESP_OK) {
        return;
    }
    result = nvs_get_blob(storage, SETTINGS_ENTRY, &record, &record_size);
    nvs_close(storage);

    if (result == ESP_OK && record_size == sizeof(record) && record.layout == RECORD_LAYOUT
        && haveSameContent(&record.firmware, firmware)) {
        *settings = record.saved;
    }
}

bool Settings_Save(const Settings *firmware, const Settings *settings)
{
    static Record record;
    nvs_handle_t storage;
    bool saved;

    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &storage) != ESP_OK) {
        return false;
    }
    record.layout = RECORD_LAYOUT;
    record.firmware = *firmware;
    record.saved = *settings;
    saved = nvs_set_blob(storage, SETTINGS_ENTRY, &record, sizeof(record)) == ESP_OK && nvs_commit(storage) == ESP_OK;
    nvs_close(storage);

    return saved;
}

bool Settings_AreComplete(const Settings *self, bool needs_wifi)
{
    return self->hub_host[0] != '\0' && (!needs_wifi || self->wifi_ssid[0] != '\0');
}

const char *Settings_ApplyForm(Settings *self, const char *form, bool needs_wifi)
{
    Settings changed = *self;
    const char *problem = needs_wifi ? applyWifi(&changed, form) : NULL;

    if (problem == NULL) {
        problem = applyHub(&changed, form);
    }
    if (problem == NULL) {
        problem = applyName(&changed, form);
    }
    if (problem == NULL) {
        *self = changed;
    }

    return problem;
}

bool Settings_RequestSetup(void)
{
    static const uint8_t requested = 1;
    nvs_handle_t storage;
    bool stored;

    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &storage) != ESP_OK) {
        return false;
    }
    stored = nvs_set_blob(storage, REQUEST_ENTRY, &requested, sizeof(requested)) == ESP_OK
        && nvs_commit(storage) == ESP_OK;
    nvs_close(storage);

    return stored;
}

bool Settings_TakeSetupRequest(void)
{
    nvs_handle_t storage;
    bool taken;

    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &storage) != ESP_OK) {
        return false;
    }
    taken = nvs_erase_key(storage, REQUEST_ENTRY) == ESP_OK && nvs_commit(storage) == ESP_OK;
    nvs_close(storage);

    return taken;
}

/* ---------- private ---------- */

static const char *applyWifi(Settings *settings, const char *form)
{
    char ssid[SETTINGS_SSID_SIZE];
    char password[SETTINGS_PASSWORD_SIZE];
    bool same_network;

    if (!Form_Read(form, "ssid", ssid, sizeof(ssid)) || ssid[0] == '\0') {
        return "The Wi-Fi network needs a name of up to 32 characters.";
    }
    if (!Form_Read(form, "password", password, sizeof(password))
        || (password[0] != '\0' && strlen(password) < PASSWORD_LENGTH_MIN)) {
        return "A Wi-Fi password has between 8 and 63 characters.";
    }

    same_network = strcmp(ssid, settings->wifi_ssid) == 0;
    strcpy(settings->wifi_ssid, ssid);
    if (password[0] != '\0' || !same_network) {
        strcpy(settings->wifi_password, password);
    }

    return NULL;
}

static const char *applyHub(Settings *settings, const char *form)
{
    if (!Form_Read(form, "hub", settings->hub_host, sizeof(settings->hub_host)) || settings->hub_host[0] == '\0'
        || strpbrk(settings->hub_host, " /:") != NULL) {
        return "The hub needs an address: a name or an IPv4, without the port.";
    }
    if (!Form_Read(form, "port", settings->hub_port, sizeof(settings->hub_port)) || !isPort(settings->hub_port)) {
        return "The port is a number between 1 and 65535.";
    }
    if (!Form_Read(form, "fingerprint", settings->hub_fingerprint, sizeof(settings->hub_fingerprint))
        || !normalizeFingerprint(settings->hub_fingerprint)) {
        return "The fingerprint of the hub has 64 hexadecimal digits.";
    }

    return NULL;
}

static const char *applyName(Settings *settings, const char *form)
{
    if (!Form_Read(form, "name", settings->agent_name, sizeof(settings->agent_name)) || !isName(settings->agent_name)) {
        return "The agent needs a name of up to 63 characters, without spaces or slashes.";
    }

    return NULL;
}

static bool isPort(const char *text)
{
    char *end;
    unsigned long port;

    if (text[0] < '0' || text[0] > '9') {
        return false;
    }
    port = strtoul(text, &end, DECIMAL);

    return *end == '\0' && port >= 1 && port <= PORT_MAX;
}

static bool normalizeFingerprint(char *fingerprint)
{
    size_t length = strlen(fingerprint);
    size_t i;

    for(i=0; i<length; i++) {
        if (fingerprint[i] >= 'A' && fingerprint[i] <= 'F') {
            fingerprint[i] = (char)(fingerprint[i] - 'A' + 'a');
        }
    }

    return length == 0 || (length == FINGERPRINT_LENGTH && strspn(fingerprint, "0123456789abcdef") == length);
}

static bool isName(const char *text)
{
    const char *position;

    for(position=text; *position!='\0'; position++) {
        if (*position <= ' ' || *position > '~' || *position == '/') {
            return false;
        }
    }

    return position != text;
}

static bool haveSameContent(const Settings *left, const Settings *right)
{
    return strcmp(left->wifi_ssid, right->wifi_ssid) == 0 && strcmp(left->wifi_password, right->wifi_password) == 0
        && strcmp(left->hub_host, right->hub_host) == 0 && strcmp(left->hub_port, right->hub_port) == 0
        && strcmp(left->hub_fingerprint, right->hub_fingerprint) == 0
        && strcmp(left->agent_name, right->agent_name) == 0;
}
